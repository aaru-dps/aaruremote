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
#include <sys/sysctl.h>

#include <ctype.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../aaruremote.h"
#include "freebsd.h"

#define PCMCIA_MAX_PARENTS 16
#define PCMCIA_CIS_MAX 65535

/* Splits a newbus name such as "ata2" into its driver and unit */
static int SplitDeviceName(const char* name, char* driver, size_t driver_len, unsigned* unit)
{
    size_t len = strlen(name);
    size_t digits;

    for(digits = 0; digits < len && isdigit((unsigned char)name[len - 1 - digits]); digits++);

    if(digits == 0 || digits == len || len - digits >= driver_len) return 0;

    memcpy(driver, name, len - digits);
    driver[len - digits] = '\0';
    *unit                = (unsigned)strtoul(name + len - digits, NULL, 10);

    return 1;
}

static int GetNewbusSysctl(const char* driver, unsigned unit, const char* name, char* value, size_t len)
{
    char   oid[64];
    size_t size = len - 1;

    snprintf(oid, sizeof(oid), "dev.%s.%u.%s", driver, unit, name);
    memset(value, 0, len);

    return sysctlbyname(oid, value, &size, NULL, 0) == 0 && value[0] != '\0';
}

/* The PCI function of a CardBus card's device, from its location, "slot=0 function=1 ..." */
static unsigned GetCardBusFunction(const char* driver, unsigned unit)
{
    char        location[256];
    const char* pos;

    if(!GetNewbusSysctl(driver, unit, "%location", location, sizeof(location))) return 0;

    pos = strstr(location, "function=");

    return pos ? (unsigned)strtoul(pos + 9, NULL, 0) : 0;
}

/* Reads a whole CIS device, which gives the card's tuples one after another: code, length and data, or the code alone
 * for the end of chain */
static uint16_t ReadCisDevice(const char* path, char* cis)
{
    int     fd;
    ssize_t got;
    size_t  len = 0;

    fd = open(path, O_RDONLY);

    if(fd < 0) return 0;

    while(len < PCMCIA_CIS_MAX && (got = read(fd, cis + len, PCMCIA_CIS_MAX - len)) > 0) len += (size_t)got;

    close(fd);

    return (uint16_t)len;
}

/* Gets the Card Information Structure of the PC Card a device is on, walking up the device tree from the device's
 * controller to its pccard(4) or cardbus(4) bus.
 * 16-bit PC Cards have their CIS in /dev/pccardN.cis from FreeBSD 6 until FreeBSD 13 removed pccard(4); FreeBSD 5 has
 * no such device, so no CIS is returned there. It holds the CIS of the card's first function. CardBus cards have
 * /dev/cardbusN.F.cis for each function, or /dev/cardbusN.cis for the first one where that is all there is.
 * /dev/pccardN.cis can only be open once at a time. */
uint8_t GetPcmciaData(void *device_ctx, uint16_t *cis_len, char *cis)
{
    DeviceContext* ctx = device_ctx;
    char           name[64];
    char           parent[64];
    char           driver[64];
    char           child_driver[64];
    char           path[96];
    const char*    base;
    unsigned       unit;
    unsigned       child_unit = 0;
    int            level;

    *cis_len = 0;

    if(!ctx) return 0;

    /* The controller for CAM devices, otherwise the ata(4) disk itself, such as ad4 */
    if(ctx->device)
        snprintf(name, sizeof(name), "%s%u", ctx->device->sim_name, ctx->device->sim_unit_number);
    else
    {
        base = strrchr(ctx->device_path, '/');
        snprintf(name, sizeof(name), "%s", base ? base + 1 : ctx->device_path);
    }

    child_driver[0] = '\0';

    for(level = 0; level < PCMCIA_MAX_PARENTS; level++)
    {
        if(!SplitDeviceName(name, driver, sizeof(driver), &unit)) return 0;

        if(strcmp(driver, "pccard") == 0)
        {
            snprintf(path, sizeof(path), "/dev/pccard%u.cis", unit);
            *cis_len = ReadCisDevice(path, cis);

            return 1;
        }

        if(strcmp(driver, "cardbus") == 0)
        {
            snprintf(path,
                     sizeof(path),
                     "/dev/cardbus%u.%u.cis",
                     unit,
                     child_driver[0] ? GetCardBusFunction(child_driver, child_unit) : 0);
            *cis_len = ReadCisDevice(path, cis);

            if(*cis_len == 0)
            {
                snprintf(path, sizeof(path), "/dev/cardbus%u.cis", unit);
                *cis_len = ReadCisDevice(path, cis);
            }

            return 1;
        }

        if(!GetNewbusSysctl(driver, unit, "%parent", parent, sizeof(parent))) return 0;

        memcpy(child_driver, driver, sizeof(child_driver));
        child_unit = unit;
        memcpy(name, parent, sizeof(name));
    }

    return 0;
}
