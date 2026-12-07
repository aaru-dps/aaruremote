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

#include <setupapi.h>
#include <stdlib.h>
#include <string.h>

#include "win32.h"
#include "../aaruremote.h"
#include "ntioctl.h"
#include "usb.h"

#define FIREWIRE_ID_SIZE 1024
#define FIREWIRE_MAX_PARENTS 16
#define STORAGE_BUS_TYPE_1394 4

static int IsFireWire(HANDLE handle)
{
    STORAGE_PROPERTY_QUERY     query;
    PSTORAGE_DEVICE_DESCRIPTOR descriptor;
    char*                      buf;
    DWORD                      returned;
    int                        is_firewire = 0;

    buf = malloc(1000);

    if(!buf) return 0;

    memset(buf, 0, 1000);
    memset(&query, 0, sizeof(query));
    query.PropertyId = StorageDeviceProperty;
    query.QueryType  = PropertyStandardQuery;

    if(DeviceIoControl(
           handle, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(STORAGE_PROPERTY_QUERY), buf, 1000, &returned, NULL))
    {
        descriptor  = (PSTORAGE_DEVICE_DESCRIPTOR)buf;
        is_firewire = descriptor->BusType == STORAGE_BUS_TYPE_1394;
    }

    free(buf);

    return is_firewire;
}

/* Finds the device tree node of the storage device open in handle, matching its device number against the disk,
 * CD-ROM, tape and floppy interfaces */
static int FindDeviceInstance(HANDLE handle, DWORD* dev_inst)
{
    GUID                             guids[4];
    HDEVINFO                         h;
    SP_DEVICE_INTERFACE_DATA         dia;
    SP_DEVINFO_DATA                  da;
    PSP_DEVICE_INTERFACE_DETAIL_DATA didd;
    DWORD                            dev_num;
    DWORD                            required;
    DWORD                            i;
    int                              g;
    int                              found = 0;

    dev_num = GetDeviceNumberWithHandle(handle);

    if(dev_num == (DWORD)-1) return 0;

    didd = malloc(FIREWIRE_ID_SIZE + sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA));

    if(!didd) return 0;

    guids[0] = GUID_DEVINTERFACE_DISK;
    guids[1] = GUID_DEVINTERFACE_CDROM;
    guids[2] = GUID_DEVINTERFACE_TAPE;
    guids[3] = GUID_DEVINTERFACE_FLOPPY;

    for(g = 0; g < 4 && !found; g++)
    {
        h = SetupDiGetClassDevs(&guids[g], NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);

        if(h == INVALID_HANDLE_VALUE) continue;

        for(i = 0; !found; i++)
        {
            memset(&dia, 0, sizeof(SP_DEVICE_INTERFACE_DATA));
            dia.cbSize = sizeof(SP_DEVICE_INTERFACE_DATA);

            if(!SetupDiEnumDeviceInterfaces(h, NULL, &guids[g], i, &dia)) break;

            memset(&da, 0, sizeof(SP_DEVINFO_DATA));
            da.cbSize = sizeof(SP_DEVINFO_DATA);
            memset(didd, 0, FIREWIRE_ID_SIZE + sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA));
            didd->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA);
            required     = 0;

            if(!SetupDiGetDeviceInterfaceDetail(h, &dia, didd, FIREWIRE_ID_SIZE, &required, &da)) continue;

            if(GetDeviceNumber(didd->DevicePath) != dev_num) continue;

            *dev_inst = da.DevInst;
            found     = 1;
        }

        SetupDiDestroyDeviceInfoList(h);
    }

    free(didd);

    return found;
}

static int IsHexString(const char* str, size_t len)
{
    size_t i;

    if(len == 0) return 0;

    for(i = 0; i < len; i++)
        if(!((str[i] >= '0' && str[i] <= '9') || (str[i] >= 'A' && str[i] <= 'F') || (str[i] >= 'a' && str[i] <= 'f')))
            return 0;

    return 1;
}

static uint64_t ParseHex(const char* str, size_t len)
{
    uint64_t value = 0;
    size_t   i;
    char     c;

    for(i = 0; i < len; i++)
    {
        c     = str[i];
        value = value << 4;

        if(c >= '0' && c <= '9')
            value |= (uint64_t)(c - '0');
        else if(c >= 'A' && c <= 'F')
            value |= (uint64_t)(c - 'A' + 10);
        else
            value |= (uint64_t)(c - 'a' + 10);
    }

    return value;
}

/* Copies a name from a device ID, where Windows wrote its spaces as underscores */
static void CopyName(const char* start, size_t len, char* name)
{
    size_t i;

    if(len > 255) len = 255;

    for(i = 0; i < len; i++) name[i] = start[i] == '_' ? ' ' : start[i];

    name[len] = '\0';
}

/* Reads the vendor and model names from "BUS\Vendor&Model[&...][\instance]". A 1394 device without name strings has
 * "1394\UnitSpecId&UnitSwVersion" instead, two hexadecimal numbers, which are not names, so two hexadecimal numbers
 * are never taken as names. */
static int ParseNames(const char* id, size_t prefix_len, char* vendor, char* model)
{
    const char* vendor_start = id + prefix_len;
    const char* vendor_end;
    const char* model_start;
    size_t      model_len;

    vendor_end = strchr(vendor_start, '&');

    if(!vendor_end || vendor_end == vendor_start) return 0;

    model_start = vendor_end + 1;
    model_len   = strcspn(model_start, "&\\");

    if(model_len == 0) return 0;

    if(IsHexString(vendor_start, (size_t)(vendor_end - vendor_start)) && IsHexString(model_start, model_len)) return 0;

    CopyName(vendor_start, (size_t)(vendor_end - vendor_start), vendor);
    CopyName(model_start, model_len, model);

    return 1;
}

/* Windows gives user mode no access to the configuration ROM of a FireWire storage device, so what is returned comes
 * from the device tree, walking from the storage device up to its 1394 node:
 * - The GUID is the instance part of the 1394 node's ID, which is the node's 64-bit unique ID. Microsoft does not
 *   document this, so it is only used when it is exactly 16 hexadecimal digits.
 * - The vendor and model names come from the SBP-2 device ID, "SBP2\Vendor&Model&LUNn", or else from the 1394 node's
 *   device ID, "1394\Vendor&Model", both built by Windows from the configuration ROM. Windows writes the spaces in
 *   them as underscores; they are turned back into spaces, which also changes any underscore the names really had.
 *   A device without name strings in its configuration ROM gets no names.
 * - The vendor ID is the company ID in the top 24 bits of the GUID. It is normally the same as the configuration
 *   ROM's module vendor ID, but it does not have to be.
 * - The model ID cannot be read and is always 0.
 * The device tree and its IDs differ between Windows versions, and this has not been tried with a real FireWire
 * device. */
uint8_t GetFireWireData(void*     device_ctx,
                        uint32_t* id_model,
                        uint32_t* id_vendor,
                        uint64_t* guid,
                        char*     vendor,
                        char*     model)
{
    DeviceContext* ctx = device_ctx;
    char*          id;
    const char*    instance;
    DWORD          dev_inst;
    DWORD          parent;
    int            level;
    int            have_names = 0;

    if(!ctx) return 0;

    *id_model  = 0;
    *id_vendor = 0;
    *guid      = 0;
    vendor[0]  = '\0';
    model[0]   = '\0';

    if(!IsFireWire(ctx->handle)) return 0;

    if(!FindDeviceInstance(ctx->handle, &dev_inst)) return 1;

    id = malloc(FIREWIRE_ID_SIZE);

    if(!id) return 1;

    for(level = 0; level < FIREWIRE_MAX_PARENTS; level++)
    {
        if(CM_Get_Parent(&parent, dev_inst, 0) != 0) break;

        dev_inst = parent;
        memset(id, 0, FIREWIRE_ID_SIZE);

        if(CM_Get_Device_ID(dev_inst, id, FIREWIRE_ID_SIZE - 1, 0) != 0) break;

        if(!have_names && _strnicmp(id, "SBP2\\", 5) == 0) have_names = ParseNames(id, 5, vendor, model);

        if(_strnicmp(id, "1394\\", 5) != 0) continue;

        if(!have_names) ParseNames(id, 5, vendor, model);

        instance = strrchr(id, '\\');

        if(instance && strlen(instance + 1) == 16 && IsHexString(instance + 1, 16))
        {
            *guid      = ParseHex(instance + 1, 16);
            *id_vendor = (uint32_t)(*guid >> 40);
        }

        break;
    }

    free(id);

    return 1;
}
