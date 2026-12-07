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

#include <ctype.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../aaruremote.h"
#include "freebsd.h"

/* Whether a device name is an mmcsd(4) card, such as mmcsd0, and not one of its partitions */
int IsMmcsdName(const char *name)
{
    size_t i;

    if(strncmp(name, "mmcsd", 5) != 0 || name[5] == '\0') return 0;

    for(i = 5; name[i]; i++)
        if(!isdigit((unsigned char)name[i])) return 0;

    return 1;
}

/* Gets the description mmcsd(4) gives a card's disk, such as "SDHC SD08G 3.0 SN 12345678 MFG 08/2015 by 3 SD", from
 * the GEOM configuration */
int GetMmcsdDescription(const char *name, char *descr, size_t len)
{
    char       *xml;
    char        tag[64];
    const char *pos;
    const char *end;
    const char *geom_end;
    size_t      size = 0;
    size_t      i;

    descr[0] = '\0';

    if(sysctlbyname("kern.geom.confxml", NULL, &size, NULL, 0) != 0 || size == 0) return 0;

    xml = malloc(size + 1);

    if(!xml) return 0;

    if(sysctlbyname("kern.geom.confxml", xml, &size, NULL, 0) != 0)
    {
        free(xml);
        return 0;
    }

    xml[size] = '\0';
    snprintf(tag, sizeof(tag), "<name>%s</name>", name);
    pos = strstr(xml, tag);

    if(pos)
    {
        geom_end = strstr(pos, "</geom>");
        pos      = strstr(pos, "<descr>");
        end      = pos ? strstr(pos, "</descr>") : NULL;

        if(pos && end && (!geom_end || pos < geom_end))
        {
            pos += 7;

            for(i = 0; pos + i < end && i < len - 1; i++) descr[i] = pos[i];

            descr[i] = '\0';
        }
    }

    free(xml);

    return descr[0] != '\0';
}

#ifdef HAS_MMC_IOCTL
/* Response and command type flags, the same in FreeBSD and Linux */
#define AARU_MMC_RSP_R1 0x15
#define AARU_MMC_RSP_R2 0x07
#define AARU_MMC_CMD_AC 0x00
#define AARU_MMC_CMD_ADTC 0x20

#define SD_SEND_CSD 9
#define SD_SEND_CID 10
#define SD_APP_SEND_SCR 51

static double Milliseconds(const struct timespec *tp)
{
    return (double)tp->tv_sec * 1000.0 + (double)tp->tv_nsec / 1000000.0;
}

/* mmcsd(4) has no command or data timeouts for the requests, so the clients' are not used */
static void FillCommand(struct mmc_ioc_cmd *cmd, uint8_t command, uint8_t write, uint8_t application, uint32_t flags,
                        uint32_t argument, uint32_t block_size, uint32_t blocks, char *buffer)
{
    memset(cmd, 0, sizeof(struct mmc_ioc_cmd));
    cmd->write_flag = write;
    cmd->is_acmd    = application;
    cmd->opcode     = command;
    cmd->arg        = argument;
    cmd->flags      = flags;
    cmd->blksz      = block_size;
    cmd->blocks     = blocks;
    mmc_ioc_cmd_set_data(*cmd, buffer);
}

int32_t SendSdhciCommand(void *device_ctx, uint8_t command, uint8_t write, uint8_t application, uint32_t flags,
                         uint32_t argument, uint32_t block_size, uint32_t blocks, char *buffer, uint32_t buf_len,
                         uint32_t timeout, uint32_t *response, uint32_t *duration, uint32_t *sense)
{
    DeviceContext     *ctx = device_ctx;
    struct mmc_ioc_cmd cmd;
    struct timespec    start_tp;
    struct timespec    end_tp;
    int                clock_error;
    int32_t            error = 0;

    *duration = 0;
    *sense    = 0;

    if(!ctx || !ctx->mmc_type) return -1;

    memset(response, 0, sizeof(uint32_t) * 4);
    FillCommand(&cmd, command, write, application, flags, argument, block_size, blocks, buffer);

    clock_error = clock_gettime(CLOCK_REALTIME_PRECISE, &start_tp);

    if(ioctl(ctx->fd, MMC_IOC_CMD, &cmd) < 0)
    {
        error  = errno;
        *sense = 1;
    }

    if(!clock_error && !clock_gettime(CLOCK_REALTIME_PRECISE, &end_tp))
        *duration = (uint32_t)(Milliseconds(&end_tp) - Milliseconds(&start_tp));

    memcpy(response, cmd.response, sizeof(uint32_t) * 4);

    return error;
}

int32_t SendMultiSdhciCommand(void *device_ctx, uint64_t count, MmcSingleCommand commands[], uint32_t *duration,
                              uint32_t *sense)
{
    DeviceContext            *ctx = device_ctx;
    struct mmc_ioc_multi_cmd *multi;
    struct timespec           start_tp;
    struct timespec           end_tp;
    int                       clock_error;
    int32_t                   error = 0;
    uint64_t                  i;

    *duration = 0;
    *sense    = 0;

    if(!ctx || !ctx->mmc_type) return -1;

    if(count > MMC_IOC_MAX_CMDS)
    {
        *sense = 1;
        return EINVAL;
    }

    multi = malloc(sizeof(struct mmc_ioc_multi_cmd) + sizeof(struct mmc_ioc_cmd) * count);

    if(!multi)
    {
        *sense = 1;
        return ENOMEM;
    }

    multi->num_of_cmds = count;

    for(i = 0; i < count; i++)
        FillCommand(&multi->cmds[i],
                    commands[i].command,
                    commands[i].write,
                    commands[i].application,
                    commands[i].flags,
                    commands[i].argument,
                    commands[i].block_size,
                    commands[i].blocks,
                    commands[i].buffer);

    clock_error = clock_gettime(CLOCK_REALTIME_PRECISE, &start_tp);

    if(ioctl(ctx->fd, MMC_IOC_MULTI_CMD, multi) < 0)
    {
        error  = errno;
        *sense = 1;
    }

    if(!clock_error && !clock_gettime(CLOCK_REALTIME_PRECISE, &end_tp))
        *duration = (uint32_t)(Milliseconds(&end_tp) - Milliseconds(&start_tp));

    for(i = 0; i < count; i++) memcpy(commands[i].response, multi->cmds[i].response, sizeof(uint32_t) * 4);

    free(multi);

    return error;
}

/* Asks the card for a 128-bit register, CSD or CID, returned as the bytes of the response, most significant first */
static uint32_t ReadLongRegister(DeviceContext *ctx, uint8_t command, char **reg)
{
    struct mmc_ioc_cmd cmd;
    int                i;

    *reg = NULL;

    /* mmcsd(4) puts the card's relative address in the argument */
    FillCommand(&cmd, command, 0, 0, AARU_MMC_RSP_R2 | AARU_MMC_CMD_AC, 0, 0, 0, NULL);

    if(ioctl(ctx->fd, MMC_IOC_CMD, &cmd) < 0) return 0;

    *reg = malloc(16);

    if(!*reg) return 0;

    for(i = 0; i < 4; i++)
    {
        (*reg)[i * 4]     = (char)(cmd.response[i] >> 24);
        (*reg)[i * 4 + 1] = (char)(cmd.response[i] >> 16);
        (*reg)[i * 4 + 2] = (char)(cmd.response[i] >> 8);
        (*reg)[i * 4 + 3] = (char)cmd.response[i];
    }

    return 16;
}

/* Asks an SD card for its SCR, which it sends as 8 bytes of data */
static uint32_t ReadScr(DeviceContext *ctx, char **scr)
{
    struct mmc_ioc_cmd cmd;

    *scr = malloc(8);

    if(!*scr) return 0;

    memset(*scr, 0, 8);
    FillCommand(&cmd, SD_APP_SEND_SCR, 0, 1, AARU_MMC_RSP_R1 | AARU_MMC_CMD_ADTC, 0, 8, 1, *scr);

    if(ioctl(ctx->fd, MMC_IOC_CMD, &cmd) < 0)
    {
        free(*scr);
        *scr = NULL;
        return 0;
    }

    return 8;
}

/* FreeBSD does not give the card registers to user space, so they are asked to the card. The CSD and CID can only be
 * sent by a card in standby, and mmcsd(4) keeps it selected without letting it be deselected, so they are not
 * returned by cards that follow the specification. The SCR is returned by SD cards. The OCR cannot be asked without
 * initializing the card again, so it is never returned. */
int32_t GetSdhciRegisters(void *device_ctx, char **csd, char **cid, char **ocr, char **scr, uint32_t *csd_len,
                          uint32_t *cid_len, uint32_t *ocr_len, uint32_t *scr_len)
{
    DeviceContext *ctx = device_ctx;

    *csd     = NULL;
    *cid     = NULL;
    *ocr     = NULL;
    *scr     = NULL;
    *csd_len = 0;
    *cid_len = 0;
    *ocr_len = 0;
    *scr_len = 0;

    if(!ctx) return -1;

    if(!ctx->mmc_type) return 0;

    *csd_len = ReadLongRegister(ctx, SD_SEND_CSD, csd);
    *cid_len = ReadLongRegister(ctx, SD_SEND_CID, cid);

    if(ctx->mmc_type == AARUREMOTE_DEVICE_TYPE_SECURE_DIGITAL) *scr_len = ReadScr(ctx, scr);

    return *csd_len != 0 || *cid_len != 0 || *scr_len != 0;
}

/* Whether a card answers SEND_SCR, which only SD cards have */
int IsSecureDigitalCard(int fd)
{
    struct mmc_ioc_cmd cmd;
    char               scr[8];

    FillCommand(&cmd, SD_APP_SEND_SCR, 0, 1, AARU_MMC_RSP_R1 | AARU_MMC_CMD_ADTC, 0, 8, 1, scr);

    return ioctl(fd, MMC_IOC_CMD, &cmd) == 0;
}
#else
int32_t SendSdhciCommand(void *device_ctx, uint8_t command, uint8_t write, uint8_t application, uint32_t flags,
                         uint32_t argument, uint32_t block_size, uint32_t blocks, char *buffer, uint32_t buf_len,
                         uint32_t timeout, uint32_t *response, uint32_t *duration, uint32_t *sense)
{
    return -1;
}

int32_t GetSdhciRegisters(void *device_ctx, char **csd, char **cid, char **ocr, char **scr, uint32_t *csd_len,
                          uint32_t *cid_len, uint32_t *ocr_len, uint32_t *scr_len)
{
    *csd     = NULL;
    *cid     = NULL;
    *ocr     = NULL;
    *scr     = NULL;
    *csd_len = 0;
    *cid_len = 0;
    *ocr_len = 0;
    *scr_len = 0;

    return 0;
}

int32_t SendMultiSdhciCommand(void *device_ctx, uint64_t count, MmcSingleCommand commands[], uint32_t *duration,
                              uint32_t *sense)
{
    return -1;
}
#endif
