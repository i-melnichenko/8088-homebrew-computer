# Smart IO firmware

ESP32-S3 firmware for the [Smart I/O Module](../../docs/smart-io-module.md): BLE keyboard,
40×25 and 80×25 text, 320×200 graphics, two floppy images and a hard disk image on microSD, UTC clock and Wi-Fi updates.
Set the [jumpers and wiring](../../docs/smart-io-module.md#jumpers) first.

## Flash over USB

Requires PlatformIO, Python 3 and OpenSSL. **Power off the 8088 and remove the DevKit.**
Hold **BOOT** while connecting its native USB port, then release it.

```sh
cd firmware/smart-io-module
python3 ota.py wifi  # optional default 2.4 GHz network
pio run -e n16r8 -t upload --upload-port /dev/cu.usbmodemXXXX
```

Back up `.ota/`, without it Wi-Fi updates no longer work. `.ota/` and `.pio/build/`
contain secrets.

## BLE keyboard

Requires a BLE HID keyboard with passkey entry and eight-byte reports or Boot mode.

1. Switch off the previous keyboard, power up and leave the computer at the POST prompt.
2. Put the new keyboard in pairing mode within 90 seconds. A saved keyboard has the first
   10 seconds to itself.
3. Type the six digits from the TFT **on that keyboard** and press **Enter**. If asked,
   tap **Shift**. Wait for `Keyboard saved`.

The saved keyboard reconnects at any time. To pair again, power-cycle the board.

- US layout. **Alt** with keypad digits enters a CP437 code, **Ctrl+Pause** or
  **Ctrl+Scroll Lock** is Ctrl+Break.
- **Ctrl+Alt+Del** requests a [warm boot](../8088-mainboard/docs/bios-api.md#warm-boot)
  from A or C after the OS starts. Either Delete key works, including keypad Del with Num Lock on.
- Held keys [repeat](../8088-mainboard/docs/bios-api.md#int-16h--keyboard) once an OS runs.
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
   ASCII characters including `.img`, the list shows 16 images.
2. Insert the card with power off.
3. Press **F2** or **Del** during POST and open **Drive A → Select image**.
   For a second disk also open **Drive B**.
   A file can be in only one drive.
4. Return to the main screen and choose **Exit & restart → Restart**. Press Enter at POST.

[SMARTIO](../../software/msdos3/README.md#smart-io-utility) on MS-DOS changes A and B and creates
blank floppy and hard disk images on the card. `SMARTIO.TMP` is an unfinished one, the next new
image replaces it.

A and B can hold different sizes. The drive page shows the [capacity](../8088-mainboard/docs/bios-api.md#int-13h--virtual-floppy).
Keep original images at their exact size and use a copy or select **Read only**.

The module saves names and access modes. Images open read/write unless the file has the
FAT read-only attribute, **Access mode** protects them. Writes change the file in place:
keep a backup and let them finish before power-off.

### Hard disk C

In BIOS Setup open **Drive C → Select image** and select a hard disk image in the
root of the card. The BIOS boots from C only when A is empty.

- DOS keeps the disk layout in memory. Only BIOS Setup changes C.
  [SMARTIO](../../software/msdos3/README.md#hard-disk-c) creates images and shows
  the current disk with `SMARTIO STATUS`.
- Any size up to 504 MB. Of a larger file the first 504 MB are used. The list shows 16 files
  larger than a floppy image.
- `make -C firmware/8088-mainboard msdos3-hdd` builds a [bootable DOS hard disk](../../software/msdos3/README.md#hard-disk-c)
  named `hdd-331-all.img` (32 MB by default). All DOS programs run with A and B empty.
- SMARTIO creates a formatted disk of up to 256 MB. `make -C firmware/8088-mainboard hard-disk`
  creates an empty file on the host for `FDISK` and `FORMAT`.
- Copy a file to a card with enough free space in one piece. With more than 128 fragments the menu
  shows **Unavailable**. Copy the file again to an empty card.
- The FAT read-only attribute protects it. It is also read-only if its partition table does
  not show how many [heads and sectors](../8088-mainboard/docs/bios-api.md#hard-disk-c) the disk has.

## Wi-Fi

Use [SMARTIO](../../software/msdos3/README.md#smart-io-utility) on MS-DOS or
[INT 60h](../8088-mainboard/docs/bios-api.md#smart-io-requests). The module saves one network
after a successful connection. On power-up it automatically tries that network, or
the build default if no profile has been stored. `SMARTIO WIFI OFF` disconnects for
this session. `SMARTIO WIFI FORGET` also disables automatic connection, including
the build default, until another network is saved.

After obtaining an IP address the ESP32 synchronizes its clock over SNTP in the
background. The clock reports **UTC** and keeps running if Wi-Fi disconnects.
After a module restart the first successful synchronization is required again.

## Update over Wi-Fi

1. Save your work and run `SMARTIO OTA`.
2. When the TFT shows **READY**, upload within five minutes:

   ```sh
   pio run -t ota
   ```

3. Keep power on until the module restarts.

- If `smart-io.local` does not resolve, set `SMART_IO_HOST` to the displayed address.
- Without a network the module starts an access point. Get its password with
  `python3 ota.py ap`, join it and use `SMART_IO_HOST=192.168.4.1`.
- The upload needs the `.ota/` directory of the installed firmware.
- If the module does not boot, [flash it over USB](#flash-over-usb).
