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

#include <sys/param.h>
#include <sys/ioctl.h>
#include <sys/sysctl.h>

#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* FreeBSD 8.0 replaced the USB stack */
#if __FreeBSD_version >= 800000
#define AARU_NEW_USB_STACK
#include <dev/usb/usb.h>
#include <dev/usb/usb_ioctl.h>
#else
#include <dev/usb/usb.h>
#endif

#include "../aaruremote.h"
#include "freebsd.h"

#define USB_DESCRIPTORS_MAX 65535
#define USB_DEVICE_DESCRIPTOR_LEN 18
#define USB_LANGUAGE_ENGLISH 0x0409

typedef struct
{
    uint16_t* desc_len;
    char*     descriptors;
    uint16_t* id_vendor;
    uint16_t* id_product;
    char*     manufacturer;
    char*     product;
    char*     serial;
} UsbData;

/* Copies a string descriptor, UTF-16LE, keeping ASCII and writing anything else as '?' */
static void CopyStringDescriptor(const unsigned char* desc, int len, char* str)
{
    int i;
    int pos = 0;

    str[0] = '\0';

    if(len < 2 || desc[1] != UDESC_STRING) return;

    if(desc[0] < len) len = desc[0];

    for(i = 2; i + 1 < len && pos < 255; i += 2) str[pos++] = desc[i + 1] == 0 && desc[i] >= 0x20 && desc[i] < 0x7F
                                                                      ? (char)desc[i]
                                                                      : '?';

    while(pos > 0 && str[pos - 1] == ' ') pos--;

    str[pos] = '\0';
}

/* Appends a descriptor to the output, as Linux gives them: the device descriptor, then each configuration */
static void AppendDescriptor(UsbData* data, const unsigned char* desc, int len)
{
    if(len <= 0) return;

    if(*data->desc_len + len > USB_DESCRIPTORS_MAX) len = USB_DESCRIPTORS_MAX - *data->desc_len;

    memcpy(data->descriptors + *data->desc_len, desc, len);
    *data->desc_len = (uint16_t)(*data->desc_len + len);
}

#ifdef AARU_NEW_USB_STACK
static int ReadUgenString(int fd, int index, uint16_t language, char* str)
{
    struct usb_gen_descriptor gd;
    unsigned char             buf[256];

    str[0] = '\0';

    if(index == 0) return 0;

    memset(&gd, 0, sizeof(gd));
    memset(buf, 0, sizeof(buf));
    gd.ugd_data         = buf;
    gd.ugd_maxlen       = sizeof(buf);
    gd.ugd_string_index = (uint8_t)index;
    gd.ugd_lang_id      = language;

    if(ioctl(fd, USB_GET_STRING_DESC, &gd) != 0) return 0;

    CopyStringDescriptor(buf, gd.ugd_actlen ? gd.ugd_actlen : buf[0], str);

    return 1;
}

/* Reads the descriptors and strings of the device a ugen(4) node is */
static uint8_t ReadUgen(int fd, UsbData* data)
{
    struct usb_device_descriptor dev;
    struct usb_gen_descriptor    gd;
    unsigned char*               buf;
    unsigned char                languages[256];
    uint16_t                     language = USB_LANGUAGE_ENGLISH;
    int                          i;

    memset(&dev, 0, sizeof(dev));

    if(ioctl(fd, USB_GET_DEVICE_DESC, &dev) != 0) return 0;

    *data->id_vendor  = UGETW(dev.idVendor);
    *data->id_product = UGETW(dev.idProduct);
    AppendDescriptor(data, (unsigned char*)&dev, USB_DEVICE_DESCRIPTOR_LEN);

    buf = malloc(USB_DESCRIPTORS_MAX);

    if(buf)
    {
        for(i = 0; i < dev.bNumConfigurations; i++)
        {
            memset(&gd, 0, sizeof(gd));
            gd.ugd_data         = buf;
            gd.ugd_maxlen       = USB_DESCRIPTORS_MAX;
            gd.ugd_config_index = (uint8_t)i;

            if(ioctl(fd, USB_GET_FULL_DESC, &gd) == 0) AppendDescriptor(data, buf, gd.ugd_actlen);
        }

        free(buf);
    }

    /* The first language the device has, string descriptor 0 */
    memset(&gd, 0, sizeof(gd));
    memset(languages, 0, sizeof(languages));
    gd.ugd_data   = languages;
    gd.ugd_maxlen = sizeof(languages);

    if(ioctl(fd, USB_GET_STRING_DESC, &gd) == 0 && languages[0] >= 4 && languages[1] == UDESC_STRING)
        language = (uint16_t)(languages[2] | (languages[3] << 8));

    ReadUgenString(fd, dev.iManufacturer, language, data->manufacturer);
    ReadUgenString(fd, dev.iProduct, language, data->product);
    ReadUgenString(fd, dev.iSerialNumber, language, data->serial);

    return 1;
}

/* Gets a value from a newbus "key=value key=value" string */
static int GetNewbusValue(const char* str, const char* key, char* value, size_t len)
{
    const char* pos;
    size_t      key_len = strlen(key);
    size_t      i;

    for(pos = strstr(str, key); pos; pos = strstr(pos + 1, key))
    {
        if((pos != str && pos[-1] != ' ') || pos[key_len] != '=') continue;

        pos += key_len + 1;

        if(*pos == '"') pos++;

        for(i = 0; i < len - 1 && pos[i] && pos[i] != ' ' && pos[i] != '"'; i++) value[i] = pos[i];

        value[i] = '\0';

        return 1;
    }

    return 0;
}

static int GetDriverSysctl(const char* driver, unsigned unit, const char* name, char* value, size_t len)
{
    char   oid[64];
    size_t size = len - 1;

    snprintf(oid, sizeof(oid), "dev.%s.%u.%s", driver, unit, name);
    memset(value, 0, len);

    return sysctlbyname(oid, value, &size, NULL, 0) == 0;
}

/* Opens the ugen(4) node of the device a USB driver instance is attached to. Since FreeBSD 10 its location names the
 * node; before, the node is the one with the device address whose vendor and product match. */
static int OpenUgenForDriver(const char* driver, unsigned unit)
{
    char                   location[256];
    char                   pnpinfo[512];
    char                   value[64];
    char                   path[MAXPATHLEN];
    unsigned long          addr;
    unsigned long          vendor;
    unsigned long          product;
    struct usb_device_info info;
    DIR*                   dir;
    struct dirent*         entry;
    int                    fd;

    if(!GetDriverSysctl(driver, unit, "%location", location, sizeof(location))) return -1;

    if(GetNewbusValue(location, "ugen", value, sizeof(value)))
    {
        snprintf(path, sizeof(path), "/dev/%s", value);

        return open(path, O_RDWR);
    }

    if(!GetNewbusValue(location, "devaddr", value, sizeof(value))) return -1;

    addr = strtoul(value, NULL, 0);

    if(!GetDriverSysctl(driver, unit, "%pnpinfo", pnpinfo, sizeof(pnpinfo)) ||
       !GetNewbusValue(pnpinfo, "vendor", value, sizeof(value)))
        return -1;

    vendor = strtoul(value, NULL, 0);

    if(!GetNewbusValue(pnpinfo, "product", value, sizeof(value))) return -1;

    product = strtoul(value, NULL, 0);
    dir     = opendir("/dev");

    if(!dir) return -1;

    fd = -1;

    while((entry = readdir(dir)) != NULL && fd < 0)
    {
        if(strncmp(entry->d_name, "ugen", 4) != 0) continue;

        snprintf(path, sizeof(path), "/dev/%s", entry->d_name);
        fd = open(path, O_RDWR);

        if(fd < 0) continue;

        memset(&info, 0, sizeof(info));

        if(ioctl(fd, USB_GET_DEVICEINFO, &info) == 0 && info.udi_addr == addr && info.udi_vendorNo == vendor &&
           info.udi_productNo == product)
            break;

        close(fd);
        fd = -1;
    }

    closedir(dir);

    return fd;
}

static uint8_t GetUsbDataForDriver(const char* driver, unsigned unit, UsbData* data)
{
    int     fd;
    uint8_t found;

    fd = OpenUgenForDriver(driver, unit);

    if(fd < 0) return 0;

    found = ReadUgen(fd, data);
    close(fd);

    return found;
}
#else
static int UsbRequestDescriptor(int fd, int addr, int type, int index, uint16_t language, unsigned char* buf, int len)
{
    struct usb_ctl_request req;

    memset(&req, 0, sizeof(req));
    memset(buf, 0, len);
    req.ucr_addr                       = addr;
    req.ucr_request.bmRequestType      = UT_READ_DEVICE;
    req.ucr_request.bRequest           = UR_GET_DESCRIPTOR;
    USETW2(req.ucr_request.wValue, type, index);
    USETW(req.ucr_request.wIndex, language);
    USETW(req.ucr_request.wLength, len);
    req.ucr_data  = buf;
    req.ucr_flags = USBD_SHORT_XFER_OK;

    if(ioctl(fd, USB_REQUEST, &req) != 0) return 0;

    return req.ucr_actlen;
}

static void ReadUsbString(int fd, int addr, int index, uint16_t language, char* str)
{
    unsigned char buf[256];
    int           len;

    str[0] = '\0';

    if(index == 0) return;

    len = UsbRequestDescriptor(fd, addr, UDESC_STRING, index, language, buf, 255);
    CopyStringDescriptor(buf, len, str);
}

/* Reads the descriptors and strings of the device at an address with control requests through its usb(4) bus */
static uint8_t ReadUsbAddress(int fd, int addr, UsbData* data)
{
    unsigned char  dev[USB_DEVICE_DESCRIPTOR_LEN];
    unsigned char  header[9];
    unsigned char  languages[256];
    unsigned char* buf;
    uint16_t       language = USB_LANGUAGE_ENGLISH;
    int            len;
    int            i;

    if(UsbRequestDescriptor(fd, addr, UDESC_DEVICE, 0, 0, dev, USB_DEVICE_DESCRIPTOR_LEN) !=
       USB_DEVICE_DESCRIPTOR_LEN)
        return 0;

    *data->id_vendor  = (uint16_t)(dev[8] | (dev[9] << 8));
    *data->id_product = (uint16_t)(dev[10] | (dev[11] << 8));
    AppendDescriptor(data, dev, USB_DEVICE_DESCRIPTOR_LEN);

    buf = malloc(USB_DESCRIPTORS_MAX);

    if(buf)
    {
        /* Each configuration, with all its descriptors, after reading its total length */
        for(i = 0; i < dev[17]; i++)
        {
            if(UsbRequestDescriptor(fd, addr, UDESC_CONFIG, i, 0, header, 9) < 4) continue;

            len = UsbRequestDescriptor(fd, addr, UDESC_CONFIG, i, 0, buf, header[2] | (header[3] << 8));
            AppendDescriptor(data, buf, len);
        }

        free(buf);
    }

    len = UsbRequestDescriptor(fd, addr, UDESC_STRING, 0, 0, languages, 255);

    if(len >= 4 && languages[1] == UDESC_STRING) language = (uint16_t)(languages[2] | (languages[3] << 8));

    ReadUsbString(fd, addr, dev[14], language, data->manufacturer);
    ReadUsbString(fd, addr, dev[15], language, data->product);
    ReadUsbString(fd, addr, dev[16], language, data->serial);

    return 1;
}

/* Finds the usb(4) bus and address of the device a USB driver instance, such as "umass0", is attached to */
static int FindUsbAddressForDriver(const char* name, int* addr)
{
    struct usb_device_info info;
    char                   path[32];
    int                    bus;
    int                    a;
    int                    i;
    int                    fd;

    for(bus = 0; bus < 16; bus++)
    {
        snprintf(path, sizeof(path), "/dev/usb%d", bus);
        fd = open(path, O_RDWR);

        if(fd < 0) continue;

        for(a = 1; a < USB_MAX_DEVICES; a++)
        {
            memset(&info, 0, sizeof(info));
            info.udi_addr = a;

            if(ioctl(fd, USB_DEVICEINFO, &info) != 0) continue;

            for(i = 0; i < USB_MAX_DEVNAMES; i++)
                if(strncmp(info.udi_devnames[i], name, USB_MAX_DEVNAMELEN) == 0)
                {
                    *addr = a;
                    return fd;
                }
        }

        close(fd);
    }

    return -1;
}

static uint8_t GetUsbDataForDriver(const char* driver, unsigned unit, UsbData* data)
{
    char    name[USB_MAX_DEVNAMELEN + 16];
    int     fd;
    int     addr = 0;
    uint8_t found;

    snprintf(name, sizeof(name), "%s%u", driver, unit);
    fd = FindUsbAddressForDriver(name, &addr);

    if(fd < 0) return 0;

    found = ReadUsbAddress(fd, addr, data);
    close(fd);

    return found;
}
#endif

/* Gets the descriptors and strings of the USB device of a umass(4) disk. The USB device nodes need root. */
uint8_t GetUsbData(void *device_ctx, uint16_t *desc_len, char *descriptors, uint16_t *id_vendor, uint16_t *id_product,
                   char *manufacturer, char *product, char *serial)
{
    DeviceContext* ctx = device_ctx;
    UsbData        data;

    if(!ctx || !ctx->device) return 0;

    if(strcmp(ctx->device->sim_name, "umass") != 0) return 0;

    *desc_len       = 0;
    *id_vendor      = 0;
    *id_product     = 0;
    manufacturer[0] = '\0';
    product[0]      = '\0';
    serial[0]       = '\0';

    data.desc_len     = desc_len;
    data.descriptors  = descriptors;
    data.id_vendor    = id_vendor;
    data.id_product   = id_product;
    data.manufacturer = manufacturer;
    data.product      = product;
    data.serial       = serial;

    return GetUsbDataForDriver("umass", ctx->device->sim_unit_number, &data);
}
