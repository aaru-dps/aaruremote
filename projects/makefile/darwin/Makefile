# Makefile for building the Aaru Remote Server on macOS / Mac OS X without CMake.
# Works with the GNU make shipped with every Mac OS X developer tools release.
#
# Usage:
#   make                    Build build/aaruremote
#   make BASELINE_ISA=no    Do not pin -march/-mcpu to the architecture baseline
#   make install            Install to $(DESTDIR)$(PREFIX)/bin
#   make clean              Remove the build directory
#
# CC, CFLAGS, CPPFLAGS, LDFLAGS and LDLIBS can be overridden as usual.

SRCDIR   := ../../..
BUILDDIR := build
TARGET   := $(BUILDDIR)/aaruremote

PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin

CC     ?= cc
CFLAGS ?= -O2 -g

BASELINE_ISA ?= yes

CORE_SOURCES  := hex2bin.c list_devices.c main.c worker.c
MACOS_SOURCES := ata.c device.c ieee1394.c list_devices.c pcmcia.c scsi.c sdhci.c usb.c
UNIX_SOURCES  := hello.c network.c unix.c

# Objects are kept per source directory, as list_devices.c exists in more than one
OBJECTS := $(addprefix $(BUILDDIR)/core/,$(CORE_SOURCES:.c=.o)) \
           $(addprefix $(BUILDDIR)/macos/,$(MACOS_SOURCES:.c=.o)) \
           $(addprefix $(BUILDDIR)/unix/,$(UNIX_SOURCES:.c=.o))

HEADERS := $(wildcard $(SRCDIR)/*.h $(SRCDIR)/macos/*.h $(SRCDIR)/unix/*.h)

# Version, matching the CMake build: <base>-<short git commit>, or <base>-unknown when git or its metadata is
# unavailable. git -C and command -v are avoided as old versions of git and sh do not support them.
VERSION_BASE := 1.1
GIT_COMMIT   := $(shell (cd $(SRCDIR) && git rev-parse --short HEAD) 2>/dev/null)
ifeq ($(GIT_COMMIT),)
VERSION := $(VERSION_BASE)-unknown
else
VERSION := $(VERSION_BASE)-$(GIT_COMMIT)
endif

# Old compilers do not know -std
AARU_CFLAGS   := $(shell echo 'int main(void){return 0;}' | \
                   $(CC) -std=gnu89 -x c - -o /dev/null >/dev/null 2>&1 && echo -std=gnu89)
AARU_CPPFLAGS := -DAARUREMOTE_VERSION=\"$(VERSION)\"
AARU_LIBS     := -framework IOKit -framework CoreFoundation

# What old Mac OS X releases lack, so the sources can do without it. Nothing is defined on current releases.
HAS_HEADER = $(shell printf '\#include <$(1)>\n' | $(CC) -x c -c - -o /dev/null >/dev/null 2>&1 && echo yes)

ifneq ($(call HAS_HEADER,AvailabilityMacros.h),yes)
AARU_CPPFLAGS += -DAARUREMOTE_NO_AVAILABILITYMACROS_H
endif

ifneq ($(call HAS_HEADER,IOKit/storage/IOStorageDeviceCharacteristics.h),yes)
AARU_CPPFLAGS += -DAARUREMOTE_NO_IOSTORAGEDEVICECHARACTERISTICS_H
endif

ifneq ($(call HAS_HEADER,IOKit/storage/IOStorageProtocolCharacteristics.h),yes)
AARU_CPPFLAGS += -DAARUREMOTE_NO_IOSTORAGEPROTOCOLCHARACTERISTICS_H
endif

# The SCSI task user client headers were in IOKit/scsi-commands until Mac OS X 10.3. Mac OS X 10.0 has no SCSI task
# user client, so no device could take commands there.
ifneq ($(call HAS_HEADER,IOKit/scsi/SCSITaskLib.h),yes)
ifeq ($(call HAS_HEADER,IOKit/scsi-commands/SCSITaskLib.h),yes)
AARU_CPPFLAGS += -DAARUREMOTE_SCSI_COMMANDS_HEADERS
else
$(error Mac OS X 10.1 or later is required, as earlier releases have no SCSI task user client)
endif
endif

ifneq ($(call HAS_HEADER,ifaddrs.h),yes)
AARU_CPPFLAGS += -DAARUREMOTE_NO_IFADDRS_H
endif

# Functions old releases declare but whose libraries lack them, which only linking finds out. The linker of Mac OS X
# 10.1 cannot write to /dev/null, so the probe is linked here and removed.
HAS_FUNCTION = $(shell printf 'char $(1)();\nint main(void){return $(1)() != 0;}\n' > aaru-probe.c && \
                 $(CC) aaru-probe.c -o aaru-probe $(2) >/dev/null 2>&1 && echo yes; rm -f aaru-probe aaru-probe.c)

ifneq ($(call HAS_FUNCTION,pread),yes)
AARU_CPPFLAGS += -DAARUREMOTE_NO_PREAD
endif

ifneq ($(call HAS_FUNCTION,strtoull),yes)
AARU_CPPFLAGS += -DAARUREMOTE_NO_STRTOULL
endif

ifneq ($(call HAS_FUNCTION,IOServiceGetMatchingService,-framework IOKit),yes)
AARU_CPPFLAGS += -DAARUREMOTE_NO_IOSERVICEGETMATCHINGSERVICE
endif

# kIOMasterPortDefault came with Mac OS X 10.2
HAVE_IOMASTERPORTDEFAULT := $(shell printf '\#include <IOKit/IOKitLib.h>\nint main(void){return kIOMasterPortDefault;}\n' | \
                              $(CC) -x c -c - -o /dev/null >/dev/null 2>&1 && echo yes)
ifneq ($(HAVE_IOMASTERPORTDEFAULT),yes)
AARU_CPPFLAGS += -DAARUREMOTE_NO_IOMASTERPORTDEFAULT
endif

# The preprocessor of Mac OS X before 10.3 cannot parse the packed structures, and falls back to the standard one after
# printing bogus errors, so use the standard one from the start where it can be chosen. The probes only compile, as the
# linker of Mac OS X 10.1 cannot write to /dev/null.
NO_CPP_PRECOMP := $(shell echo 'int main(void){return 0;}' | \
                    $(CC) -no-cpp-precomp -x c -c - -o /dev/null >/dev/null 2>&1 && echo -no-cpp-precomp)
AARU_CFLAGS += $(NO_CPP_PRECOMP)

HAVE_SOCKLEN_T := $(shell printf '\#include <sys/types.h>\n\#include <sys/socket.h>\nsocklen_t x;\n' | \
                    $(CC) -x c -c - -o /dev/null >/dev/null 2>&1 && echo yes)
ifneq ($(HAVE_SOCKLEN_T),yes)
AARU_CPPFLAGS += -DAARUREMOTE_NO_SOCKLEN_T
endif

# There is no <endian.h>, so tell endian.h the byte order. Apple compilers define __BIG_ENDIAN__ on PowerPC.
# Stripped, as the preprocessor of Mac OS X 10.2 ends the line with a space
BIG_ENDIAN := $(strip $(shell echo __BIG_ENDIAN__ | $(CC) -E -x c - 2>/dev/null | tail -n 1))
ifeq ($(BIG_ENDIAN),1)
AARU_CPPFLAGS += -D__BYTE_ORDER=4321
else
AARU_CPPFLAGS += -D__BYTE_ORDER=1234
endif

# Compile for the baseline instruction set of the target architecture, so binaries run on any CPU of it
ifeq ($(BASELINE_ISA),yes)
MACHINE := $(shell $(CC) -dumpmachine 2>/dev/null | cut -d- -f1)

# Separate conditionals, as GNU make before 3.81 has no "else ifneq"
ifneq ($(filter x86_64 amd64,$(MACHINE)),)
ISA_FLAG := -march=x86-64
endif
ifneq ($(filter i386 i486 i586 i686,$(MACHINE)),)
ISA_FLAG := -march=i386
endif
ifneq ($(filter aarch64 arm64,$(MACHINE)),)
ISA_FLAG := -march=armv8-a
endif
ifneq ($(filter ppc64 powerpc64,$(MACHINE)),)
ISA_FLAG := -mcpu=powerpc64
endif
ifneq ($(filter ppc powerpc,$(MACHINE)),)
ISA_FLAG := -mcpu=powerpc
endif

ifneq ($(ISA_FLAG),)
ISA_SUPPORTED := $(shell echo 'int main(void){return 0;}' | \
                   $(CC) $(ISA_FLAG) -x c - -o /dev/null >/dev/null 2>&1 && echo yes)

ifeq ($(ISA_SUPPORTED),yes)
AARU_CFLAGS += $(ISA_FLAG)
endif
endif
endif

.PHONY: all clean install

all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CC) $(AARU_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJECTS) $(AARU_LIBS) $(LDLIBS)

# Each rule makes its directory, as GNU make before 3.80 has no order-only prerequisites
$(BUILDDIR)/core/%.o: $(SRCDIR)/%.c $(HEADERS)
	mkdir -p $(BUILDDIR)/core
	$(CC) $(AARU_CFLAGS) $(CFLAGS) $(AARU_CPPFLAGS) $(CPPFLAGS) -c -o $@ $<

$(BUILDDIR)/macos/%.o: $(SRCDIR)/macos/%.c $(HEADERS)
	mkdir -p $(BUILDDIR)/macos
	$(CC) $(AARU_CFLAGS) $(CFLAGS) $(AARU_CPPFLAGS) $(CPPFLAGS) -c -o $@ $<

$(BUILDDIR)/unix/%.o: $(SRCDIR)/unix/%.c $(HEADERS)
	mkdir -p $(BUILDDIR)/unix
	$(CC) $(AARU_CFLAGS) $(CFLAGS) $(AARU_CPPFLAGS) $(CPPFLAGS) -c -o $@ $<

install: $(TARGET)
	mkdir -p $(DESTDIR)$(BINDIR)
	cp $(TARGET) $(DESTDIR)$(BINDIR)/aaruremote
	chmod 755 $(DESTDIR)$(BINDIR)/aaruremote

clean:
	rm -rf $(BUILDDIR)
