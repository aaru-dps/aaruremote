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

#include <windows.h>

#include <stdlib.h>
#include <string.h>

#include "win32.h"
#include "../aaruremote.h"
#include "ntioctl.h"

/* Offsets in ATA_PASS_THROUGH_EX's task files. On return, the features byte holds the error and the command the
 * status. */
#define TASK_FILE_FEATURES 0
#define TASK_FILE_SECTOR_COUNT 1
#define TASK_FILE_LBA_LOW 2
#define TASK_FILE_LBA_MID 3
#define TASK_FILE_LBA_HIGH 4
#define TASK_FILE_DEVICE_HEAD 5
#define TASK_FILE_COMMAND 6

static USHORT AtaProtocolToFlags(uint8_t protocol)
{
    switch(protocol)
    {
        case AARUREMOTE_ATA_PROTOCOL_PIO_IN: return ATA_FLAGS_DATA_IN;
        case AARUREMOTE_ATA_PROTOCOL_PIO_OUT: return ATA_FLAGS_DATA_OUT;
        case AARUREMOTE_ATA_PROTOCOL_DMA:
        case AARUREMOTE_ATA_PROTOCOL_DMA_QUEUED:
        case AARUREMOTE_ATA_PROTOCOL_FPDMA:
        case AARUREMOTE_ATA_PROTOCOL_UDMA_IN: return ATA_FLAGS_DATA_IN | ATA_FLAGS_USE_DMA;
        case AARUREMOTE_ATA_PROTOCOL_UDMA_OUT: return ATA_FLAGS_DATA_OUT | ATA_FLAGS_USE_DMA;
        default: return 0;
    }
}

/* Sends the task files with IOCTL_ATA_PASS_THROUGH, with the data right after the structure, and returns the task
 * files the device left in them */
static int32_t SendAtaPassThrough(DeviceContext* ctx,
                                  UCHAR*         previous_task_file,
                                  UCHAR*         current_task_file,
                                  USHORT         flags,
                                  char*          buffer,
                                  uint32_t       timeout,
                                  uint32_t*      duration,
                                  uint32_t*      buf_len)
{
    PATA_PASS_THROUGH_EX apte;
    char*                apte_and_buffer;
    DWORD                apte_and_buffer_len;
    DWORD                k     = 0;
    DWORD                error = 0;
    BOOL                 has_error;
    LARGE_INTEGER        frequency;
    LARGE_INTEGER        start;
    LARGE_INTEGER        end;
    DOUBLE               interval;

    *duration = 0;

    if(!ctx) return -1;

    if(!buffer) *buf_len = 0;

    apte_and_buffer_len = sizeof(ATA_PASS_THROUGH_EX) + *buf_len;
    apte_and_buffer     = malloc(apte_and_buffer_len);

    if(!apte_and_buffer) return -1;

    memset(apte_and_buffer, 0, apte_and_buffer_len);

    apte                     = (PATA_PASS_THROUGH_EX)apte_and_buffer;
    apte->Length             = sizeof(ATA_PASS_THROUGH_EX);
    apte->AtaFlags           = flags | ATA_FLAGS_DRDY_REQUIRED;
    apte->DataTransferLength = *buf_len;
    apte->TimeOutValue       = timeout;
    apte->DataBufferOffset   = sizeof(ATA_PASS_THROUGH_EX);
    memcpy(apte->PreviousTaskFile, previous_task_file, 8);
    memcpy(apte->CurrentTaskFile, current_task_file, 8);

    if(*buf_len) memcpy(apte_and_buffer + sizeof(ATA_PASS_THROUGH_EX), buffer, *buf_len);

    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    has_error = !DeviceIoControl(ctx->handle,
                                 IOCTL_ATA_PASS_THROUGH,
                                 apte_and_buffer,
                                 apte_and_buffer_len,
                                 apte_and_buffer,
                                 apte_and_buffer_len,
                                 &k,
                                 NULL);
    QueryPerformanceCounter(&end);

    interval  = (DOUBLE)(end.QuadPart - start.QuadPart) / frequency.QuadPart;
    *duration = (uint32_t)(interval * 1000.0);

    if(has_error) error = Win32ErrorToErrno(GetLastError());

    if(*buf_len) memcpy(buffer, apte_and_buffer + sizeof(ATA_PASS_THROUGH_EX), *buf_len);

    memcpy(previous_task_file, apte->PreviousTaskFile, 8);
    memcpy(current_task_file, apte->CurrentTaskFile, 8);

    free(apte_and_buffer);

    return error;
}

int32_t SendAtaChsCommand(void*                 device_ctx,
                          AtaRegistersChs       registers,
                          AtaErrorRegistersChs* error_registers,
                          uint8_t               protocol,
                          uint8_t               transfer_register,
                          char*                 buffer,
                          uint32_t              timeout,
                          uint8_t               transfer_blocks,
                          uint32_t*             duration,
                          uint32_t*             sense,
                          uint32_t*             buf_len)
{
    UCHAR   previous[8];
    UCHAR   current[8];
    int32_t error;

    *duration = 0;
    *sense    = 0;

    memset(previous, 0, 8);
    memset(current, 0, 8);

    current[TASK_FILE_FEATURES]     = registers.feature;
    current[TASK_FILE_SECTOR_COUNT] = registers.sector_count;
    current[TASK_FILE_LBA_LOW]      = registers.sector;
    current[TASK_FILE_LBA_MID]      = registers.cylinder_low;
    current[TASK_FILE_LBA_HIGH]     = registers.cylinder_high;
    current[TASK_FILE_DEVICE_HEAD]  = registers.device_head;
    current[TASK_FILE_COMMAND]      = registers.command;

    error = SendAtaPassThrough(
        device_ctx, previous, current, AtaProtocolToFlags(protocol), buffer, timeout, duration, buf_len);

    if(error == -1) return error;

    error_registers->error         = current[TASK_FILE_FEATURES];
    error_registers->sector_count  = current[TASK_FILE_SECTOR_COUNT];
    error_registers->sector        = current[TASK_FILE_LBA_LOW];
    error_registers->cylinder_low  = current[TASK_FILE_LBA_MID];
    error_registers->cylinder_high = current[TASK_FILE_LBA_HIGH];
    error_registers->device_head   = current[TASK_FILE_DEVICE_HEAD];
    error_registers->status        = current[TASK_FILE_COMMAND];

    *sense = error_registers->error != 0 || (error_registers->status & 0xA5) != 0;

    return error;
}

int32_t SendAtaLba28Command(void*                   device_ctx,
                            AtaRegistersLba28       registers,
                            AtaErrorRegistersLba28* error_registers,
                            uint8_t                 protocol,
                            uint8_t                 transfer_register,
                            char*                   buffer,
                            uint32_t                timeout,
                            uint8_t                 transfer_blocks,
                            uint32_t*               duration,
                            uint32_t*               sense,
                            uint32_t*               buf_len)
{
    UCHAR   previous[8];
    UCHAR   current[8];
    int32_t error;

    *duration = 0;
    *sense    = 0;

    memset(previous, 0, 8);
    memset(current, 0, 8);

    current[TASK_FILE_FEATURES]     = registers.feature;
    current[TASK_FILE_SECTOR_COUNT] = registers.sector_count;
    current[TASK_FILE_LBA_LOW]      = registers.lba_low;
    current[TASK_FILE_LBA_MID]      = registers.lba_mid;
    current[TASK_FILE_LBA_HIGH]     = registers.lba_high;
    current[TASK_FILE_DEVICE_HEAD]  = registers.device_head;
    current[TASK_FILE_COMMAND]      = registers.command;

    error = SendAtaPassThrough(
        device_ctx, previous, current, AtaProtocolToFlags(protocol), buffer, timeout, duration, buf_len);

    if(error == -1) return error;

    error_registers->error        = current[TASK_FILE_FEATURES];
    error_registers->sector_count = current[TASK_FILE_SECTOR_COUNT];
    error_registers->lba_low      = current[TASK_FILE_LBA_LOW];
    error_registers->lba_mid      = current[TASK_FILE_LBA_MID];
    error_registers->lba_high     = current[TASK_FILE_LBA_HIGH];
    error_registers->device_head  = current[TASK_FILE_DEVICE_HEAD];
    error_registers->status       = current[TASK_FILE_COMMAND];

    *sense = error_registers->error != 0 || (error_registers->status & 0xA5) != 0;

    return error;
}

int32_t SendAtaLba48Command(void*                   device_ctx,
                            AtaRegistersLba48       registers,
                            AtaErrorRegistersLba48* error_registers,
                            uint8_t                 protocol,
                            uint8_t                 transfer_register,
                            char*                   buffer,
                            uint32_t                timeout,
                            uint8_t                 transfer_blocks,
                            uint32_t*               duration,
                            uint32_t*               sense,
                            uint32_t*               buf_len)
{
    UCHAR   previous[8];
    UCHAR   current[8];
    int32_t error;

    *duration = 0;
    *sense    = 0;

    memset(previous, 0, 8);
    memset(current, 0, 8);

    previous[TASK_FILE_FEATURES]     = (UCHAR)((registers.feature & 0xFF00) >> 8);
    previous[TASK_FILE_SECTOR_COUNT] = (UCHAR)((registers.sector_count & 0xFF00) >> 8);
    previous[TASK_FILE_LBA_LOW]      = registers.lba_low_prev;
    previous[TASK_FILE_LBA_MID]      = registers.lba_mid_prev;
    previous[TASK_FILE_LBA_HIGH]     = registers.lba_high_prev;

    current[TASK_FILE_FEATURES]     = (UCHAR)(registers.feature & 0xFF);
    current[TASK_FILE_SECTOR_COUNT] = (UCHAR)(registers.sector_count & 0xFF);
    current[TASK_FILE_LBA_LOW]      = registers.lba_low_cur;
    current[TASK_FILE_LBA_MID]      = registers.lba_mid_cur;
    current[TASK_FILE_LBA_HIGH]     = registers.lba_high_cur;
    current[TASK_FILE_DEVICE_HEAD]  = registers.device_head;
    current[TASK_FILE_COMMAND]      = registers.command;

    error = SendAtaPassThrough(device_ctx,
                               previous,
                               current,
                               (USHORT)(AtaProtocolToFlags(protocol) | ATA_FLAGS_48BIT_COMMAND),
                               buffer,
                               timeout,
                               duration,
                               buf_len);

    if(error == -1) return error;

    error_registers->error = current[TASK_FILE_FEATURES];
    error_registers->sector_count =
        (uint16_t)((previous[TASK_FILE_SECTOR_COUNT] << 8) + current[TASK_FILE_SECTOR_COUNT]);
    error_registers->lba_low_prev  = previous[TASK_FILE_LBA_LOW];
    error_registers->lba_low_cur   = current[TASK_FILE_LBA_LOW];
    error_registers->lba_mid_prev  = previous[TASK_FILE_LBA_MID];
    error_registers->lba_mid_cur   = current[TASK_FILE_LBA_MID];
    error_registers->lba_high_prev = previous[TASK_FILE_LBA_HIGH];
    error_registers->lba_high_cur  = current[TASK_FILE_LBA_HIGH];
    error_registers->device_head   = current[TASK_FILE_DEVICE_HEAD];
    error_registers->status        = current[TASK_FILE_COMMAND];

    *sense = error_registers->error != 0 || (error_registers->status & 0xA5) != 0;

    return error;
}
