/*
 * This file is part of the Aaru Remote Server.
 * Copyright (c) 2019-2026 Natalia Portillo.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 3.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
 */

#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/sysctl.h>

#include <dev/firewire/firewire.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../aaruremote.h"
#include "freebsd.h"

/* A configuration ROM is at most 1 KiB */
#define CROM_QUADS 256

#define CROM_KEY_VENDOR 0x03
#define CROM_KEY_MODEL 0x17
#define CROM_KEY_SPECIFIER_ID 0x12
#define CROM_KEY_VERSION 0x13
#define CROM_KEY_TEXT_LEAF 0x81
#define CROM_KEY_UNIT_DIRECTORY 0xD1

#define SBP2_SPECIFIER_ID 0x00609E
#define SBP2_VERSION 0x010483

typedef struct
{
    uint32_t id_vendor;
    uint32_t id_model;
    char     vendor[256];
    char     model[256];
    int      is_sbp2;
} CromData;

static int IsHexDigit(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static uint32_t HexValue(char c)
{
    if(c >= '0' && c <= '9') return (uint32_t)(c - '0');
    if(c >= 'a' && c <= 'f') return (uint32_t)(c - 'a' + 10);
    return (uint32_t)(c - 'A' + 10);
}

/* sbp(4) prints "sbpU:T:L ... EUI:xxxxxxxxxxxxxxxx" for each target it finds. The newest such line for the target in
 * the kernel message buffer gives its EUI-64. */
static int FindEuiInMessageBuffer(uint32_t unit, uint32_t target, struct fw_eui64* eui)
{
    char*       msgbuf;
    size_t      len = 0;
    char        tag[32];
    const char* pos;
    const char* line_end;
    const char* text;
    int         found = 0;
    int         i;

    if(sysctlbyname("kern.msgbuf", NULL, &len, NULL, 0) != 0 || len == 0) return 0;

    msgbuf = malloc(len + 1);

    if(!msgbuf) return 0;

    if(sysctlbyname("kern.msgbuf", msgbuf, &len, NULL, 0) != 0)
    {
        free(msgbuf);
        return 0;
    }

    msgbuf[len] = '\0';
    snprintf(tag, sizeof(tag), "sbp%u:%u:", (unsigned)unit, (unsigned)target);

    for(pos = strstr(msgbuf, tag); pos; pos = strstr(pos + 1, tag))
    {
        line_end = strchr(pos, '\n');
        text     = strstr(pos, "EUI:");

        if(!text || (line_end && text > line_end)) continue;

        text += 4;

        for(i = 0; i < 16; i++)
            if(!IsHexDigit(text[i])) break;

        if(i < 16) continue;

        eui->hi = 0;
        eui->lo = 0;

        for(i = 0; i < 8; i++) eui->hi = (eui->hi << 4) | HexValue(text[i]);
        for(i = 8; i < 16; i++) eui->lo = (eui->lo << 4) | HexValue(text[i]);

        found = 1;
    }

    free(msgbuf);

    return found;
}

/* Opens the FireWire bus sbp(4) unit is on, its parent in the device tree */
static int OpenFireWireBus(uint32_t unit)
{
    char   name[64];
    char   parent[64];
    char   path[64];
    size_t len = sizeof(parent) - 1;
    int    bus;
    int    fd;

    snprintf(name, sizeof(name), "dev.sbp.%u.%%parent", (unsigned)unit);
    memset(parent, 0, sizeof(parent));

    if(sysctlbyname(name, parent, &len, NULL, 0) != 0 || sscanf(parent, "firewire%d", &bus) != 1) return -1;

    snprintf(path, sizeof(path), "/dev/fw%d.0", bus);
    fd = open(path, O_RDWR);

    if(fd >= 0) return fd;

    snprintf(path, sizeof(path), "/dev/fw%d", bus);

    return open(path, O_RDWR);
}

/* Reads the configuration ROM of a node, in host order quadlets */
static uint32_t ReadCrom(int fd, struct fw_eui64 eui, uint32_t* crom)
{
    struct fw_crom_buf buf;

    memset(&buf, 0, sizeof(buf));
    memset(crom, 0, CROM_QUADS * 4);
    buf.eui = eui;
    buf.len = CROM_QUADS * 4;
    buf.ptr = crom;

    if(ioctl(fd, FW_GCROM, &buf) != 0) return 0;

    return buf.len / 4 > CROM_QUADS ? CROM_QUADS : buf.len / 4;
}

/* Copies the text of the textual descriptor leaf at index leaf: minimal ASCII, packed big endian after two quadlets
 * of descriptor and character set information */
static void ReadTextLeaf(const uint32_t* crom, uint32_t quads, uint32_t leaf, char* text)
{
    uint32_t length;
    uint32_t i;
    size_t   pos = 0;
    char     c;

    text[0] = '\0';

    if(leaf + 3 > quads) return;

    length = crom[leaf] >> 16;

    if(crom[leaf + 1] != 0 || crom[leaf + 2] != 0) return;

    for(i = leaf + 3; i <= leaf + length && i < quads && pos < 255; i++)
    {
        c = (char)(crom[i] >> 24);
        if(!c) break;
        text[pos++] = c;
        c = (char)(crom[i] >> 16);
        if(!c || pos >= 255) break;
        text[pos++] = c;
        c = (char)(crom[i] >> 8);
        if(!c || pos >= 255) break;
        text[pos++] = c;
        c = (char)crom[i];
        if(!c || pos >= 255) break;
        text[pos++] = c;
    }

    while(pos > 0 && text[pos - 1] == ' ') pos--;

    text[pos] = '\0';
}

/* Reads the vendor and model IDs, the text leaves that follow them, and whether a unit directory is SBP-2 */
static void ParseDirectory(const uint32_t* crom, uint32_t quads, uint32_t dir, CromData* data, int depth)
{
    uint32_t length;
    uint32_t i;
    uint32_t key;
    uint32_t value;
    uint32_t spec    = 0;
    uint32_t version = 0;

    if(dir >= quads || depth > 2) return;

    length = crom[dir] >> 16;

    for(i = dir + 1; i <= dir + length && i < quads; i++)
    {
        key   = crom[i] >> 24;
        value = crom[i] & 0xFFFFFF;

        switch(key)
        {
            case CROM_KEY_VENDOR:
                if(data->id_vendor) break;
                data->id_vendor = value;
                if(i + 1 < quads && crom[i + 1] >> 24 == CROM_KEY_TEXT_LEAF)
                    ReadTextLeaf(crom, quads, i + 1 + (crom[i + 1] & 0xFFFFFF), data->vendor);
                break;
            case CROM_KEY_MODEL:
                if(data->id_model) break;
                data->id_model = value;
                if(i + 1 < quads && crom[i + 1] >> 24 == CROM_KEY_TEXT_LEAF)
                    ReadTextLeaf(crom, quads, i + 1 + (crom[i + 1] & 0xFFFFFF), data->model);
                break;
            case CROM_KEY_SPECIFIER_ID: spec = value; break;
            case CROM_KEY_VERSION: version = value; break;
            case CROM_KEY_UNIT_DIRECTORY: ParseDirectory(crom, quads, i + value, data, depth + 1); break;
        }
    }

    if(spec == SBP2_SPECIFIER_ID && version == SBP2_VERSION) data->is_sbp2 = 1;
}

/* The root directory follows the bus information block, whose length is in the first quadlet */
static void ParseCrom(const uint32_t* crom, uint32_t quads, CromData* data)
{
    memset(data, 0, sizeof(CromData));

    if(quads < 2) return;

    ParseDirectory(crom, quads, 1 + (crom[0] >> 24), data, 0);
}

/* Finds the node of an sbp(4) target from the bus's node list. When the bus has a single SBP-2 node it is that one.
 * Otherwise sbp(4) gives targets the lowest free number in node list order, so the target number is taken as the
 * position among the SBP-2 nodes, which is wrong if a device was detached since. */
static int FindEuiInNodeList(int fd, uint32_t target, struct fw_eui64* eui, uint32_t* crom)
{
    struct fw_devlstreq* list;
    struct fw_eui64      first;
    CromData             data;
    uint32_t             quads;
    int                  i;
    int                  sbp2_nodes = 0;
    int                  found      = 0;

    memset(&first, 0, sizeof(first));

    list = malloc(sizeof(struct fw_devlstreq));

    if(!list) return 0;

    memset(list, 0, sizeof(struct fw_devlstreq));

    if(ioctl(fd, FW_GDEVLST, list) != 0)
    {
        free(list);
        return 0;
    }

    /* The first node is the local controller */
    for(i = 1; i < list->info_len && i < FW_MAX_DEVLST; i++)
    {
        if(!list->dev[i].status) continue;

        quads = ReadCrom(fd, list->dev[i].eui, crom);
        ParseCrom(crom, quads, &data);

        if(!data.is_sbp2) continue;

        if(sbp2_nodes == 0) first = list->dev[i].eui;

        if((uint32_t)sbp2_nodes == target)
        {
            *eui  = list->dev[i].eui;
            found = 1;
        }

        sbp2_nodes++;
    }

    free(list);

    if(sbp2_nodes == 1)
    {
        *eui = first;
        return 1;
    }

    return found;
}

/* Reads the configuration ROM of the FireWire node of an sbp(4) device, through the firewire(4) bus it is on, which
 * needs root.
 * sbp(4) does not tell user space which node is which target, so the node is found by the EUI-64 sbp(4) printed for
 * the target in the kernel message buffer. When the buffer no longer has that line, it is the bus's only SBP-2 node,
 * or with several the one at the target's position among them, which is wrong if a device was detached since. */
uint8_t GetFireWireData(void *device_ctx, uint32_t *id_model, uint32_t *id_vendor, uint64_t *guid, char *vendor,
                        char *model)
{
    DeviceContext*  ctx = device_ctx;
    struct fw_eui64 eui;
    uint32_t*       crom;
    uint32_t        quads;
    CromData        data;
    int             fd;
    int             found;

    if(!ctx || !ctx->device) return 0;

    if(strcmp(ctx->device->sim_name, "sbp") != 0) return 0;

    memset(&eui, 0, sizeof(eui));

    *id_model  = 0;
    *id_vendor = 0;
    *guid      = 0;
    vendor[0]  = '\0';
    model[0]   = '\0';

    fd = OpenFireWireBus(ctx->device->sim_unit_number);

    if(fd < 0) return 1;

    crom = malloc(CROM_QUADS * 4);

    if(!crom)
    {
        close(fd);
        return 1;
    }

    found = FindEuiInMessageBuffer(ctx->device->sim_unit_number, ctx->device->target_id, &eui);

    if(!found) found = FindEuiInNodeList(fd, ctx->device->target_id, &eui, crom);

    if(found)
    {
        quads = ReadCrom(fd, eui, crom);
        ParseCrom(crom, quads, &data);

        *guid      = ((uint64_t)eui.hi << 32) | eui.lo;
        *id_vendor = data.id_vendor;
        *id_model  = data.id_model;
        memcpy(vendor, data.vendor, 256);
        memcpy(model, data.model, 256);
    }

    free(crom);
    close(fd);

    return 1;
}
