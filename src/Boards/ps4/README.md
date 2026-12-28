# PureDarwin for PlayStation 4

This is the PS4 bring-up port. A GoldHEN PayLoader ELF reads a boot kernel
collection and a root disk image from the console's `/data`, copies the image
into RAM, builds the XNU boot information and device tree, and enters XNU. The
`PDPS4BlockDevice` kext exposes the RAM image as a 512-byte-sector block device
so XNU can find the ext4 root partition and start the minimal userland to a
shell. The root image has the minimal image's programs and libraries, without
Swift, OpenGL or CoreGraphics.

The loader probes the active PS4 display controller, takes over its scanout
with linear 32-bit ARGB pixels at handoff, and writes its log to the TV before
entering XNU. XNU uses the same physical framebuffer for its text boot console,
and `PDPS4Framebuffer` publishes it to IOKit as an `IOFramebuffer`. UART is
optional.

## Files

The `nix build .#image-ps4` output contains:

- `ps4_loader.elf` - the loader, sent to GoldHEN PayLoader.
- `puredarwin-ps4-kernel` - the XNU kernel collection with the PS4 platform
  expert, block device and framebuffer kexts.
- `puredarwin-ps4-root.img` - the GPT disk image with a 399 MB ext4 root.
- `ps4-send.py` - the host-side payload sender.
- `README.md` - this file.

## Console requirements

- A PS4 jailbroken with GoldHEN 2.4b (or newer) and network access.
- In GoldHEN Server Settings, enable **FTP Server** (port 2121) and
  **PayLoader Server** (port 9090).
- About 500 MB free in `/data` for the two uploaded files.

## Sending the image

From a machine on the same network:

```sh
python3 ps4-send.py 192.168.1.50
```

The script uploads `/data/puredarwin-ps4-kernel` and
`/data/puredarwin-ps4-root.img` over FTP, then POSTs `ps4_loader.elf` to the
GoldHEN PayLoader server at `http://192.168.1.50:9090/`. Use `--raw` to stream
the ELF over TCP for an older BinLoader or an ELF loader on another port.

## Persistent root on USB

By default the loader copies the root image into RAM, so changes to `/var/log`
and to the rest of the root filesystem are lost on reboot. To keep them:

1. Write `puredarwin-ps4-root.img` to a USB disk, for example with
   `sudo dd if=puredarwin-ps4-root.img of=/dev/sdX bs=4M conv=fsync` on Linux
   or WSL, or with a raw disk writer on Windows. The USB disk must be at least
   as large as the image and holds the GPT layout with the ext4 root partition.
2. Insert the disk into the PS4.
3. Run `python3 ps4-send.py --usb-root 192.168.1.50`. This uploads only the
   kernel, creates the empty marker `/data/puredarwin-ps4-usb-root`, and
   starts the loader.

The loader then skips `/data/puredarwin-ps4-root.img`, publishes no RAM block
device, and XNU waits for the USB disk's partition with the expected UUID.
ext4 mounts it read-write, so `/var/log` and other changes persist on the
USB disk. The ext4 partition can be read from Linux or WSL by mounting the
USB disk normally. USB root needs the PS4 xHCI host controller and
`IOUSBMassStorage` to enumerate the disk.

Run `python3 ps4-send.py 192.168.1.50` (or `--ram-root`) to remove the marker
and return to the RAM root.

The loader shows its log on the TV framebuffer when it takes over the display,
including on a fatal error, and also writes to its klog ring. XNU boots in
framebuffer text mode, so the kernel log and first shell are visible on
the TV. If a UART is found, `mmio_uart=0x...` is added and serial output is
mirrored as well.

## Source layout

- `src/Boards/ps4/loader` - freestanding loader ELF source and linker script.
- `src/Kernel/Extensions/Platform/PDPS4PlatformExpert` - platform expert, single boot
  CPU and its interrupt controller, and RAM-backed NVRAM controller.
- `src/Kernel/Extensions/Storage/PDPS4BlockDevice` - RAM-backed root block device.
- `src/Kernel/Extensions/USB/PDPS4XHCIPort` - xHCI host controller driver for
  the PS4 southbridge.
- `src/Kernel/Extensions/Graphics/PDPS4Framebuffer` - IOFramebuffer driver for the
  boot framebuffer.
- `nix/pkgs/boot/ps4-loader.nix` - loader ELF build.

## Status

The loader, the XNU platform expert, the boot framebuffer and the RAM block
device bring up the kernel to the Darwin console shell on PS4 hardware over
the TV framebuffer. The PS4 xHCI host controller driver works: a USB keyboard
and a USB boot stick work on both USB ports, and the USB persistent root mode
above has been verified on hardware.
