Aaru Remote
===========

Aaru Remote lets [Aaru](https://github.com/aaru-dps/Aaru) use drives that are connected to another computer.

You run the small Aaru Remote server on the machine that has the drive, and run Aaru anywhere else on your network.
Aaru sends the commands over the network, Aaru Remote passes them to the drive, and sends the results back. Dumping,
getting device information and every other Aaru command that works with a device work the same way as with a local
drive.

This is useful when:

- The drive only works on an old computer or operating system that cannot run a modern Aaru.
- The drive is attached to a machine where .NET is not available, such as FreeBSD, an old Mac, or a Nintendo Wii.
- You prefer to keep Aaru on your main computer while the drive sits on a dedicated machine.

Aaru Remote is a small C program with no runtime to install, so it runs on systems as old as Linux 2.6, FreeBSD 5.5,
Windows 2000 and Mac OS X 10.1.

Quick start
===========

1. **Get Aaru Remote on the machine with the drive.** Build it as described in [Building from source](#building-from-source).
2. **Start it as root or Administrator:**

   ```
   sudo ./aaruremote
   ```

   It prints the IP addresses it is listening on, for example `192.168.1.10 port 6666`.
3. **Check the connection from the machine running Aaru:**

   ```
   aaru remote 192.168.1.10
   ```

4. **List the remote drives:**

   ```
   aaru device list 192.168.1.10
   ```

5. **Use a drive** by giving Aaru a device path of the form `aaru://<IP address>/<device path>`:

   ```
   aaru device info aaru://192.168.1.10/dev/sr0
   aaru media dump aaru://192.168.1.10/dev/sr0 disc.aaruf
   ```

Running the server
==================

Aaru Remote listens for one Aaru connection at a time on TCP port **6666**. When a session ends it waits for the next
one, so you can leave it running.

**Run it with administrator rights.** Sending raw commands to drives needs root on Linux, FreeBSD and macOS, and
Administrator on Windows. Without them only some SCSI devices work.

While it is waiting for a connection:

| Platform              | List the local drives | Quit                |
|-----------------------|-----------------------|---------------------|
| Linux, FreeBSD, macOS | Press **D**           | Ctrl+C              |
| Windows               | Press **D**           | Ctrl+C              |
| Nintendo Wii          | Press **A**           | Press **Home**      |

If Aaru cannot connect, make sure the firewall on the server machine allows incoming TCP connections on port 6666.

Device paths
============

The part after the IP address in an `aaru://` path is the device path on the server. The easiest way to find it is
`aaru device list <IP address>`, which prints the complete `aaru://` paths, or pressing **D** on the server.

| Server OS    | Typical device paths                                                                       |
|--------------|--------------------------------------------------------------------------------------------|
| Linux        | `/dev/sr0` (optical), `/dev/sda` (disks), `/dev/sg0` (SCSI generic), `/dev/mmcblk0` (SD/MMC) |
| FreeBSD      | `/dev/pass0`, `/dev/mmcsd0` (SD/MMC), or `/dev/ad0` and `/dev/acd0` on FreeBSD 8 and older |
| macOS        | `/dev/rdisk2` (CD and DVD writers only, see [Supported platforms](#supported-platforms))   |
| Windows      | `\\.\PhysicalDrive0`, `\\.\CdRom0`, `\\.\Tape0`                                            |
| Nintendo Wii | `/dev/flash` (NAND), `/dev/sdio/slot0` (SD card)                                           |

For example `aaru://192.168.1.10/dev/sr0`, or `aaru://192.168.1.20/\\.\CdRom0` for a Windows server. Remember to quote
Windows paths in your shell.

Security
========

Aaru Remote has **no authentication and no encryption**. Anyone who can reach port 6666 can send any command to any
drive on that machine, including commands that write to or erase it, with the administrator rights the server runs
with.

- Only run it on a network you trust, never on a machine reachable from the internet.
- Use a firewall to allow port 6666 only from the computer running Aaru.
- Stop it when you are done.

Supported platforms
===================

|              | Minimum OS<sup>*1</sup> | SCSI                       | CHS ATA           | 28-bit LBA ATA    | 48-bit LBA ATA    | Secure Digital    | MultiMediaCard    | USB              | FireWire              | PCMCIA            | Special<sup>*2</sup> |
|--------------|-------------------------|----------------------------|-------------------|-------------------|-------------------|-------------------|-------------------|------------------|-----------------------|-------------------|----------------------|
| FreeBSD      | 5.5                     | Yes                        | Yes<sup>*6</sup>  | Yes<sup>*6</sup>  | Yes<sup>*6</sup>  | Yes<sup>*7</sup>  | Yes<sup>*7</sup>  | Yes<sup>*8</sup> | Yes<sup>*9</sup>      | Yes<sup>*10</sup> |                      |
| Linux        | 2.6                     | Yes                        | Yes               | Yes               | Yes               | Yes               | Yes               | Yes              | Yes                   | Yes<sup>*5</sup>  |                      |
| macOS        | 10.1                    | Writers only<sup>*11</sup> | No<sup>*12</sup>  | No<sup>*12</sup>  | No<sup>*12</sup>  | Not yet           | Not yet           | Yes              | Yes                   | No                |                      |
| Nintendo Wii | 4.3                     | No<sup>*3</sup>            | No<sup>*3</sup>   | No<sup>*3</sup>   | No<sup>*3</sup>   | Not yet           | Not yet           | Not yet          | No<sup>*3</sup>       | No<sup>*3</sup>   | Not yet              |
| Windows NT   | 2000                    | Yes                        | Yes<sup>*13</sup> | Yes<sup>*13</sup> | Yes<sup>*13</sup> | Yes<sup>*14</sup> | Yes<sup>*14</sup> | Yes              | Partial<sup>*15</sup> | No<sup>*4</sup>   |                      |

1. Oldest operating system version aaruremote has been tested on. Earlier versions may work.
2. Special storage media only available on that environment.
3. Hardware not available or supported by the operating system.
4. As ATA device, not possible to retrieve special data.
5. Only ATA devices, not linear memory devices.
6. Tested from FreeBSD 5.5 to 15.0. Through CAM (`ada(4)`, the default from FreeBSD 9), CHS, 28-bit and 48-bit
   commands are sent, and the status and error registers are returned. Through the legacy `ata(4)` driver (FreeBSD 5
   to 8, and later kernels built without `ATA_CAM`), only 28-bit commands can be sent, `ata(4)` chooses between PIO and
   DMA, timeouts are rounded up to whole seconds, and a failed command only reports the error bit of the status
   register. ATAPI drives work through `ata(4)` from FreeBSD 6, and need a kernel built with `atapicam` on FreeBSD 5.
7. Cards attached to `mmcsd(4)`, from FreeBSD 10.4 and 11.1. The client's timeouts are not used, CMD3 and CMD7 are
   refused by the driver, and the card registers are asked to the card itself: the SCR is returned, but most cards do
   not return the CSD and CID while selected, and the OCR is never returned. Cards attached through `sdda(4)`
   (`MMCCAM` kernels) are not supported.
8. `umass(4)` devices, on both the old (FreeBSD 5 to 7) and the new (FreeBSD 8 and later) USB stacks.
9. `sbp(4)` devices. The configuration ROM is read from the bus, but `sbp(4)` does not say which node a device is, so
   it is guessed from the kernel messages or the node order. Not yet tested with a real FireWire device.
10. The CIS of 16-bit PC Cards (FreeBSD 6 to 12) and CardBus cards. FreeBSD 5 has no way to read it, so it is returned
    empty. Not yet tested with a real card.
11. Mac OS X only lets user programs send SCSI commands to CD and DVD writers, through their MMC authoring interface,
    and to devices no driver has claimed. Other drives are listed as not supported. Not yet tested with a real writer.
12. Mac OS X gives user programs no way to send commands that read an ATA disk, so ATA disks are listed as not
    supported and every ATA command is refused.
13. Windows XP SP2, Server 2003 and later use `IOCTL_ATA_PASS_THROUGH`. Earlier versions use the undocumented
    `IOCTL_IDE_PASS_THROUGH`, which only reads by PIO and carries no 48-bit commands: commands that write, use DMA or
    are 48-bit are refused, and multi-sector reads are sent one sector at a time, which is slow.
14. Cards in SD host controllers driven by Windows' own SD storage driver. Card readers on USB appear as SCSI devices.
15. Windows does not let user programs read a FireWire device's configuration ROM, so the GUID, vendor ID and names are
    taken from the device's IDs in the device tree. The model ID is always 0. Not yet tested with a real FireWire
    device.

Troubleshooting
===============

- **Aaru cannot connect:** check the IP address printed by the server, that both machines are on the same network,
  and that port 6666 is allowed through the server's firewall.
- **"Error 98 binding socket" when starting:** another program, or a previous Aaru Remote that just exited, is still
  using port 6666. Wait a minute and start it again.
- **A drive is missing from the list, or commands fail:** make sure the server runs as root or Administrator.
- **The connection closes unexpectedly:** the server and Aaru must speak the same protocol. Update both to recent
  versions.
- **Windows asks whether to allow the program through the firewall:** allow it, or Aaru cannot connect. Windows asks
  again whenever the program is renamed or moved.
- **The Windows server stops printing or answering:** clicking in a console window starts selecting text, which pauses
  the program. Press Esc to let it run again.
- **A drive is listed but every command fails on macOS:** only CD and DVD writers can take commands there, see
  [Supported platforms](#supported-platforms).

Building from source
====================

You need a C compiler. Aaru Remote is written in C90, so very old compilers work too.

The resulting program is called `aaruremote` (`aaruremote.exe` on Windows). Its version is `1.1-<git commit>` when built
from a git checkout, or `1.1-unknown` otherwise.

With CMake
----------

CMake 2.8 or newer builds every supported platform:

```
cmake .
make
```

On Linux, install the libudev development files first, if available, for better device listing.

Without CMake
-------------

For systems where CMake is not available, there are ready-made makefiles in `projects/makefile`. They build into a
`build` directory next to the makefile, and support `make install` (with `PREFIX` and `DESTDIR`) and `make clean`.

| System  | Directory                    | Command |
|---------|------------------------------|---------|
| Linux   | `projects/makefile/linux`    | `make`  |
| FreeBSD | `projects/makefile/freebsd`  | `make`  |
| macOS   | `projects/makefile/darwin`   | `make`  |

```
cd projects/makefile/linux
make
sudo make install
```

By default, the binaries are built for the oldest CPU of each architecture, so they run on any machine of that
architecture. Pass `BASELINE_ISA=no` to use the compiler's defaults instead. On Linux, `UDEV=no` builds without libudev.

Windows
-------

Open the Visual Studio solution for your version from `projects/msvc2005`, `projects/msvc2017` or `projects/msvc2019`,
or use CMake.

Older compilers work from the command line too. Visual C++ 6.0 (with a newer Platform SDK), .NET 2002, 2005 and 2010
have been tested, compiling every `.c` file in the top directory and in `win32` and linking with `ws2_32.lib`,
`version.lib`, `setupapi.lib`, `advapi32.lib` and `user32.lib`. The result runs on Windows 2000 and later, and needs no
runtime other than the one that comes with Windows.

MinGW-w64 builds with CMake and its toolchain file, for x86, x64, ARMv7 and ARM64, with no DLLs other than Windows':

```
cmake -DCMAKE_TOOLCHAIN_FILE=/usr/share/mingw/toolchain-x86_64-w64-mingw32.cmake .
make
```

macOS
-----

Use the makefile in `projects/makefile/darwin`, with the developer tools of any Mac OS X from 10.1. On Mac OS X 10.4 a
universal binary for PowerPC and Intel can be built with the 10.4u SDK, building each architecture into its own
directory and joining them with `lipo`:

```
cd projects/makefile/darwin
for a in ppc i386; do
  make BUILDDIR=build-$a CC="gcc -arch $a -isysroot /Developer/SDKs/MacOSX10.4u.sdk -mmacosx-version-min=10.4"
done
lipo -create build-ppc/aaruremote build-i386/aaruremote -output aaruremote
```

Nintendo Wii
------------

Install [devkitPro](https://devkitpro.org/) with devkitPPC and libogc, then run `./build.sh`, which also builds the Wii
version when devkitPro is found. Copy the result to your SD card and start it from the Homebrew Channel.

For developers
==============

- The protocol, packet structures and the functions each platform must implement are in `aaruremote.h`.
- `worker.c` contains the network loop and packet handling shared by all platforms. Each platform lives in its own
  directory (`linux`, `freebsd`, `macos`, `win32`, `wii`), with code shared by Unix-like systems in `unix`.
- Errors returned to Aaru are `errno` values on every platform. Windows maps its own error codes to them.
- [AGENTS.md](AGENTS.md) describes the architecture, coding conventions and how to add a new platform.

Planned work:

- Support PSP
- Support Wii
- Support Wii U
- Support connections through serial port
- Timing under Linux

License
=======

Aaru Remote is licensed under the [GNU General Public License v3](LICENSE).
