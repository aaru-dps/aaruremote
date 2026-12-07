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

#ifndef AARUREMOTE_MACOS_MACOS_H_
#define AARUREMOTE_MACOS_MACOS_H_

#ifndef AARUREMOTE_NO_AVAILABILITYMACROS_H
#include <AvailabilityMacros.h>
#endif
#include <IOKit/IOBSD.h>
#include <IOKit/IOKitLib.h>
#include <stddef.h>
#include <stdint.h>

typedef struct
{
    int     fd;
    char    device_path[4096];
    char    bsd_name[256];
    int32_t cached_type;
} DeviceContext;

// Storage properties that older SDKs do not define, with the values newer ones give them. Include the IOKit storage
// headers before this one.

#ifndef kIOPropertyDeviceCharacteristicsKey
#define kIOPropertyDeviceCharacteristicsKey "Device Characteristics"
#endif

#ifndef kIOPropertyProtocolCharacteristicsKey
#define kIOPropertyProtocolCharacteristicsKey "Protocol Characteristics"
#endif

#ifndef kIOPropertyVendorNameKey
#define kIOPropertyVendorNameKey "Vendor Name"
#endif

#ifndef kIOPropertyProductNameKey
#define kIOPropertyProductNameKey "Product Name"
#endif

#ifndef kIOPropertyPhysicalInterconnectTypeKey
#define kIOPropertyPhysicalInterconnectTypeKey "Physical Interconnect"
#endif

#ifndef kIOPropertyPhysicalInterconnectTypeATA
#define kIOPropertyPhysicalInterconnectTypeATA "ATA"
#endif

#ifndef kIOPropertyPhysicalInterconnectTypeATAPI
#define kIOPropertyPhysicalInterconnectTypeATAPI "ATAPI"
#endif

#ifndef kIOPropertyPhysicalInterconnectTypeUSB
#define kIOPropertyPhysicalInterconnectTypeUSB "USB"
#endif

#ifndef kIOPropertyPhysicalInterconnectTypeFireWire
#define kIOPropertyPhysicalInterconnectTypeFireWire "FireWire"
#endif

#ifndef kIOPropertyPhysicalInterconnectTypeSCSIParallel
#define kIOPropertyPhysicalInterconnectTypeSCSIParallel "SCSI Parallel Interface"
#endif

#ifndef kIOPropertyPhysicalInterconnectTypeFibreChannel
#define kIOPropertyPhysicalInterconnectTypeFibreChannel "Fibre Channel Interface"
#endif

#ifndef kIOPropertyPhysicalInterconnectTypeVirtual
#define kIOPropertyPhysicalInterconnectTypeVirtual "Virtual Interface"
#endif

#ifndef kIOPropertyProductSerialNumberKey
#define kIOPropertyProductSerialNumberKey "Serial Number"
#endif

#ifndef kIOPropertyBridgeVendorNameKey
#define kIOPropertyBridgeVendorNameKey "Bridge Vendor Name"
#endif

#ifndef kIOPropertyPhysicalInterconnectTypeSerialATA
#define kIOPropertyPhysicalInterconnectTypeSerialATA "SATA"
#endif

#ifndef kIOPropertyPhysicalInterconnectTypeSerialAttachedSCSI
#define kIOPropertyPhysicalInterconnectTypeSerialAttachedSCSI "SAS"
#endif

#ifndef kIOPropertyPhysicalInterconnectTypeSecureDigital
#define kIOPropertyPhysicalInterconnectTypeSecureDigital "Secure Digital"
#endif

#ifndef kIOPropertyPhysicalInterconnectTypePCIExpress
#define kIOPropertyPhysicalInterconnectTypePCIExpress "PCI-Express"
#endif

#ifndef kIOPropertyPhysicalInterconnectTypeAppleFabric
#define kIOPropertyPhysicalInterconnectTypeAppleFabric "Apple Fabric"
#endif

// IO_OBJECT_NULL came with Mac OS X 10.4
#ifndef IO_OBJECT_NULL
#define IO_OBJECT_NULL ((io_object_t)0)
#endif

// SCSITaskSGElement came with Mac OS X 10.5; before, SCSI task scatter-gather lists are IOVirtualRanges
#if !defined(MAC_OS_X_VERSION_MAX_ALLOWED) || MAC_OS_X_VERSION_MAX_ALLOWED < 1050
#define AARUREMOTE_SCSI_SG_ELEMENT IOVirtualRange
#define AARUREMOTE_SCSI_SG_ADDRESS(buffer) ((IOVirtualAddress)(buffer))
#else
#define AARUREMOTE_SCSI_SG_ELEMENT SCSITaskSGElement
#define AARUREMOTE_SCSI_SG_ADDRESS(buffer) ((mach_vm_address_t)(buffer))
#endif

#ifndef __MAC_12_0
#define __MAC_12_0 120000
#endif

// Before Mac OS X 10.2 the IOKit master port has to be asked for
#ifdef AARUREMOTE_NO_IOMASTERPORTDEFAULT
mach_port_t AaruGetIOKitPort(void);
#define AARUREMOTE_IOKIT_PORT AaruGetIOKitPort()
#elif defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= __MAC_12_0
#define AARUREMOTE_IOKIT_PORT kIOMainPortDefault
#else
#define AARUREMOTE_IOKIT_PORT kIOMasterPortDefault
#endif

int          HasScsiTaskInterface(io_service_t service);
void         ExtractBsdName(const char *device_path, char *bsd_name, size_t bsd_name_len);
io_service_t FindDeviceServiceByPath(const char *device_path);
int     CopyRegistryStringProperty(io_registry_entry_t service, const char *dictionary_key, const char *property_key,
                                   char *buffer, size_t buffer_len);
int     CopyRegistryUInt64Property(io_registry_entry_t service, const char *dictionary_key, const char *property_key,
                                   uint64_t *value);
void    PopulateDeviceProperties(io_registry_entry_t service, char *vendor, size_t vendor_len, char *model,
                                 size_t model_len, char *serial, size_t serial_len, char *bus, size_t bus_len);
int     GetBusForService(io_registry_entry_t service, char *buffer, size_t buffer_len);
int     AaruServiceTreeContainsClass(io_registry_entry_t service, const char *class_name_part);
int32_t DetermineDeviceType(io_registry_entry_t service, const char *device_path);

#endif  // AARUREMOTE_MACOS_MACOS_H_
