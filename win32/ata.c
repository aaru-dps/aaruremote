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

#include <errno.h>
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

/* IOCTL_IDE_PASS_THROUGH, which atapi.sys takes since Windows 2000 without it being documented. It carries only the
 * 28-bit task file, data from the device and one DRQ block of it, by PIO, so READ SECTORS of more than one sector and
 * DMA commands return no data. */
#define AARUREMOTE_IOCTL_IDE_PASS_THROUGH 0x0004D028

#define ATA_STATUS_ERR            0x01
#define ATA_STATUS_DRQ            0x08
#define ATA_ERROR_ABRT            0x04
#define ATA_DEVICE_LBA            0x40
#define ATA_READ_SECTORS          0x20
#define ATA_READ_SECTORS_NO_RETRY 0x21

#pragma pack(push, 1)

typedef struct
{
    UCHAR task_file[8];
    ULONG data_size;
    UCHAR data[1];
} IdePassThrough;

#pragma pack(pop)

/* IOCTL_ATA_PASS_THROUGH came with Windows XP SP2 and Server 2003, so earlier releases use IOCTL_IDE_PASS_THROUGH */
static int UseIdePassThrough(void)
{
    static int     checked = 0;
    static int     use_ide = 0;
    OSVERSIONINFOA osvi;

    if(checked) return use_ide;

    checked = 1;
    memset(&osvi, 0, sizeof(osvi));
    osvi.dwOSVersionInfoSize = sizeof(osvi);

    if(!GetVersionExA(&osvi) || osvi.dwPlatformId != VER_PLATFORM_WIN32_NT) return use_ide;

    if(osvi.dwMajorVersion < 5 || (osvi.dwMajorVersion == 5 && osvi.dwMinorVersion == 0))
        use_ide = 1;
    else if(osvi.dwMajorVersion == 5 && osvi.dwMinorVersion == 1)
        use_ide = strncmp(osvi.szCSDVersion, "Service Pack ", 13) != 0 || atoi(osvi.szCSDVersion + 13) < 2;

    return use_ide;
}

/* Reports a command that could not be sent or did not finish as aborted by the device */
static void AbortTaskFile(UCHAR *task_file)
{
    memset(task_file, 0, 8);
    task_file[TASK_FILE_FEATURES] = ATA_ERROR_ABRT;
    task_file[TASK_FILE_COMMAND]  = ATA_STATUS_ERR;
}

/* Sends one command with IOCTL_IDE_PASS_THROUGH. One that left the device still wanting to transfer data failed. */
static int32_t SendIdeCommand(DeviceContext *ctx, UCHAR *task_file, char *buffer, uint32_t buf_len, DOUBLE *duration)
{
    IdePassThrough *ide;
    DWORD           len;
    DWORD           returned = 0;
    int32_t         error    = 0;
    BOOL            has_error;
    LARGE_INTEGER   frequency;
    LARGE_INTEGER   start;
    LARGE_INTEGER   end;

    len = sizeof(IdePassThrough) - 1 + buf_len;
    ide = malloc(len);

    if(!ide) return -1;

    memset(ide, 0, len);
    memcpy(ide->task_file, task_file, 8);
    ide->data_size = buf_len;

    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    has_error = !DeviceIoControl(ctx->handle, AARUREMOTE_IOCTL_IDE_PASS_THROUGH, ide, len, ide, len, &returned, NULL);
    QueryPerformanceCounter(&end);

    *duration += (DOUBLE)(end.QuadPart - start.QuadPart) / frequency.QuadPart * 1000.0;

    if(has_error)
    {
        error = Win32ErrorToErrno(GetLastError());
        AbortTaskFile(task_file);
    }
    else if(returned < len || (ide->task_file[TASK_FILE_COMMAND] & ATA_STATUS_DRQ))
    {
        error = EIO;
        AbortTaskFile(task_file);
    }
    else
    {
        memcpy(task_file, ide->task_file, 8);

        if(buf_len) memcpy(buffer, ide->data, buf_len);
    }

    free(ide);

    return error;
}

/* Sends the task file with IOCTL_IDE_PASS_THROUGH. Commands it cannot carry, writing or DMA or 48-bit, are refused.
 * READ SECTORS by LBA of more than one sector is sent one sector at a time, as only one DRQ block comes back. */
static int32_t SendIdePassThrough(DeviceContext *ctx, UCHAR *current_task_file, USHORT flags, char *buffer,
                                  uint32_t *duration, uint32_t *buf_len)
{
    UCHAR    task_file[8];
    uint32_t sectors;
    uint32_t lba;
    uint32_t i;
    int32_t  error         = 0;
    DOUBLE   duration_msec = 0;

    *duration = 0;

    if(!ctx) return -1;

    if(flags & (ATA_FLAGS_DATA_OUT | ATA_FLAGS_USE_DMA | ATA_FLAGS_48BIT_COMMAND))
    {
        AbortTaskFile(current_task_file);
        return ENOTSUP;
    }

    if(!buffer) *buf_len = 0;

    sectors = current_task_file[TASK_FILE_SECTOR_COUNT] ? current_task_file[TASK_FILE_SECTOR_COUNT] : 256;

    if((current_task_file[TASK_FILE_COMMAND] != ATA_READ_SECTORS &&
        current_task_file[TASK_FILE_COMMAND] != ATA_READ_SECTORS_NO_RETRY) ||
       !(current_task_file[TASK_FILE_DEVICE_HEAD] & ATA_DEVICE_LBA) || sectors == 1 || *buf_len != sectors * 512)
    {
        error     = SendIdeCommand(ctx, current_task_file, buffer, *buf_len, &duration_msec);
        *duration = (uint32_t)duration_msec;

        return error;
    }

    lba = current_task_file[TASK_FILE_LBA_LOW] | (current_task_file[TASK_FILE_LBA_MID] << 8) |
          (current_task_file[TASK_FILE_LBA_HIGH] << 16) | ((current_task_file[TASK_FILE_DEVICE_HEAD] & 0x0F) << 24);

    for(i = 0; i < sectors; i++, lba++)
    {
        memcpy(task_file, current_task_file, 8);
        task_file[TASK_FILE_SECTOR_COUNT] = 1;
        task_file[TASK_FILE_LBA_LOW]      = (UCHAR)lba;
        task_file[TASK_FILE_LBA_MID]      = (UCHAR)(lba >> 8);
        task_file[TASK_FILE_LBA_HIGH]     = (UCHAR)(lba >> 16);
        task_file[TASK_FILE_DEVICE_HEAD]  = (UCHAR)((task_file[TASK_FILE_DEVICE_HEAD] & 0xF0) | ((lba >> 24) & 0x0F));

        error = SendIdeCommand(ctx, task_file, buffer + i * 512, 512, &duration_msec);

        if(error || (task_file[TASK_FILE_COMMAND] & ATA_STATUS_ERR)) break;
    }

    memcpy(current_task_file, task_file, 8);
    *duration = (uint32_t)duration_msec;

    return error;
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

    if(UseIdePassThrough()) return SendIdePassThrough(ctx, current_task_file, flags, buffer, duration, buf_len);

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
