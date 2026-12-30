# Smart IO firmware

ESP32-S3 firmware for the [Smart I/O Module](../../docs/smart-io-module.md): BLE keyboard,
40×25 and 80×25 text, 320×200 graphics, two floppy images and a hard disk image on microSD, UTC clock and Wi-Fi updates.
Set the [jumpers and wiring](../../docs/smart-io-module.md#jumpers) first.

## Flash over USB

Requires make and Docker. **Power off the 8088 and remove the DevKit.**
Hold **BOOT** while connecting its native USB port, then release it. In the repository root run:

```sh
make smart-io-wifi  # optional default 2.4 GHz network
make smart-io-flash SERIAL_PORT=/dev/cu.usbmodemXXXX
```

`make serial-ports` lists the ports. The flash keeps the saved network, keyboard and drives.

For an existing board, copy `identity.json` and, if present, `wifi.json` from
`firmware/smart-io-module/.ota/` to `private/smart-io/` before the first build.
Keep a backup of the old directory.

The first build creates the board keys in `private/smart-io/`. Back up this directory for
future Wi-Fi updates. Each build restricts `private/smart-io/` and `private/build/smart-io/`
to their owner. Keep the firmware files private too. They contain the keys and any
Wi-Fi password supplied at build time.

`make smart-io` only builds the firmware, `make test-smart-io` tests the parts that need no ESP32.

## BLE keyboard

Requires a BLE HID keyboard with passkey entry and eight-byte reports or Boot mode.

1. Switch off the previous keyboard, power up and leave the computer at the POST prompt.
2. Put the new keyboard in pairing mode within 90 seconds. A saved keyboard has the first
   10 seconds to itself.
3. Type the six digits from the display **on that keyboard** and press **Enter**. If asked,
   tap **Shift**. Wait for `Keyboard saved`.

The saved keyboard reconnects at any time. To pair again, power-cycle the board.

- US layout. **Alt** with keypad digits enters a CP437 code, **Ctrl+Pause** or
  **Ctrl+Scroll Lock** is Ctrl+Break.
- **Ctrl+Alt+Del** requests a [warm boot](../../docs/bios-api.md#warm-boot)
  from A or C after the OS starts. Either Delete key works, including keypad Del with Num Lock on.
- Held keys [repeat](../../docs/bios-api.md#int-16h--keyboard) once an OS runs.
  BIOS Setup and games that read held keys disable repeat.
- **F11** toggles the [frame counter](#frame-counter), **F12** opens the
  [debugger](../8088-mainboard/README.md#f12-debugger). With Ctrl or Alt they go to the
  program.
- **Info → Keyboard** in BIOS Setup shows the interrupt route.

## Screen

### Video mode notice

A new video mode is named in the top right corner for 3 seconds.

### Frame counter

**F11** shows updates per second in graphics modes. It counts held-key polls (INT 16h/AH=80h)
after which the picture changed, so it works for Digger and Prince of Persia. Other
programs can show zero.

## microSD

1. Copy raw 360 KB, 720 KB or 1.44 MB floppy images to the root of a FAT32 card. Names have up to 16
   ASCII characters including `.img`, BIOS Setup shows the first 16 images.
2. Insert the card with power off.
3. Press **F2** or **Del** during POST and open **Drive A → Select image**.
   For a second disk also open **Drive B**.
   A file can be in only one drive.
4. Return to the main screen and choose **Exit & restart → Restart**. Press Enter at POST.

[SMARTIO](../../software/msdos3/README.md#smart-io-utility) on MS-DOS changes A and B and creates,
renames and deletes floppy and hard disk images on the card. `SMARTIO.TMP` is an unfinished
new one, the next new image replaces it.

A and B can hold different sizes. The exact file size selects the
[format](../../docs/bios-api.md#int-13h--virtual-floppy), the drive page shows it.

The module saves names and access modes. Images open read/write unless the file has the
FAT read-only attribute, **Access mode** protects them. Writes change the file in place:
keep a backup and let them finish before power-off.

### Hard disk C

In BIOS Setup open **Drive C → Select image** and select a hard disk image in the
root of the card. The BIOS boots from C only when A is empty.

- Only BIOS Setup changes C, because DOS keeps the disk layout in memory.
  `SMARTIO STATUS` shows the current image.
- Any size up to 504 MB. Of a larger file the first 504 MB are used. The list shows 16 files
  larger than a floppy image.
- `make msdos3-hdd` builds a [bootable disk](../../software/msdos3/README.md#hard-disk-c)
  with DOS and all programs, `make hard-disk` an empty file for
  `FDISK` and `FORMAT`. [SMARTIO](../../software/msdos3/README.md#smart-io-utility) creates
  formatted disks of up to 256 MB.
- Copy a file to a card with enough free space in one piece. With more than 128 fragments the menu
  shows **Unavailable**. Copy the file again to an empty card.
- The FAT read-only attribute protects the image. It is also read-only if its partition table does
  not show how many [heads and sectors](../../docs/bios-api.md#hard-disk-c) the disk has.

## Wi-Fi

Use [SMARTIO](../../software/msdos3/README.md#smart-io-utility) on MS-DOS or
[INT 60h](../../docs/bios-api.md#smart-io-requests). The module saves one network
after a successful connection. On power-up it automatically tries that network, or
the build default if no profile has been stored. `SMARTIO WIFI OFF` disconnects for
this session. `SMARTIO WIFI FORGET` also disables automatic connection, including
the build default, until another network is saved.

After obtaining an IP address the ESP32 synchronizes its clock over SNTP in the
background. The clock reports **UTC** and keeps running if Wi-Fi disconnects.
After a module restart the first successful synchronization is required again.

## Update over Wi-Fi

1. Save your work and run `SMARTIO OTA`.
2. When the display shows **READY**, upload within five minutes:

   ```sh
   make smart-io-ota
   ```

3. Keep power on until the module restarts.

- If `smart-io.local` does not resolve, add `SMART_IO_HOST=` with the displayed address.
- Without a network the module starts an access point. Get its password with
  `make smart-io-ap`, join it and use `SMART_IO_HOST=192.168.4.1`.
- `make smart-io-status` checks the connection without an upload.
- The upload needs the `private/smart-io/` of the installed firmware.
- If the module does not boot, [flash it over USB](#flash-over-usb).
