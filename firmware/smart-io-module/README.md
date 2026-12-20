# Smart IO

ESP32-S3 firmware for the 8088 [BIOS](../8088-mainboard/README.md).
It provides a BLE keyboard, a 40×30 ILI9341 text console, 320×200
graphics in 4 or 256 colors and a writable microSD floppy drive.
[Digger](../../software/msdos/digger/README.md) and
[Prince of Persia 1.4](../../software/msdos/pop1_4/README.md) use the
[graphics protocol](../../docs/smart-io-module.md#graphics) under MS-DOS.

Run commands from `firmware/smart-io-module`. Replace the example serial
ports with your own.

## Flash over USB

Power off the 8088. Remove the DevKit and connect its native USB port.
Install PlatformIO, Python 3 and OpenSSL.

```sh
python3 ota.py wifi  # Optional. Configure 2.4 GHz Wi-Fi for updates.
pio run -e n16r8 -t upload --upload-port /dev/cu.usbmodem21201
```

Back up `.ota/` privately. Losing it requires reflashing over USB.
Both `.ota/` and `.pio/build/` contain secrets.

## Install

Disconnect power before wiring. Leave both DevKit USB ports unplugged
while the module is installed. Do not press BOOT in the slot.

- Bridge **JP2** (CS6, C0h) and leave JP1 open. Fit U2 (74HC595) for TFT,
  microSD or keyboard interrupts. D3 (HOLD) is unused.
- D4 (NMI) enables an asynchronous [F12 break](../../docs/smart-io-module.md#f12-debugger)
  even when an application disables interrupts. It needs no IRQ jumper.
- For keyboard interrupts, check D2 (BAT54WS) and bridge **JP3** if IRQ5
  is free. JP4 selects IRQ6 instead. Never bridge both. Leave both open
  for polling. See the [hardware guide](../../docs/smart-io-module.md#interrupt-request).
- **The power pin order differs** between J1 and the 2.8-inch SPI TFT V1.2.
  Connect J1 pin 1 to TFT pin 2 (GND) and J1 pin 2 to TFT pin 1 (3.3 V).
  Match pins 3–8 by number. Leave J1 pins 9–10, TFT SDO and touch pins open.

Update the ESP32 and mainboard BIOS once. The same images handle either
IRQ jumper and polling. After startup, open **Info** and look for
`SMART KBD: IRQ5`, `SMART KBD: IRQ6` or `SMART KBD: POLLING`. If polling
persists with a jumper, check that `TIMER: IRQ0 18.2Hz` is present and
verify the route through D2 with power off.

## Game FPS

Press **F11** on the BLE keyboard in graphics mode to show or hide the
counter in the upper black border. It starts hidden on each mode change.
The ESP32 handles the shortcut locally and uses its own millisecond clock.
No change to the BIOS, DOS image or games is needed.

The display estimates visual updates per second in Digger and Prince of
Persia. It counts at most one update per held-key poll (control 4Dh)
when pixels or the palette changed since the preceding poll. A static
scene or a program without these polls can show zero. The measurement
excludes TFT repainting and does not measure panel refresh.

## Debug an OS program

Update the BIOS and Smart IO firmware, boot HOME8088 or MS-DOS with
the 40×30 TFT and press **F12** on the BLE keyboard. With D4 omitted,
the request waits for the next BIOS keyboard poll. **F8** opens memory,
**F9** opens the stack and **Esc** returns to the registers. **F5** restores
the program screen and continues. See the [debugger controls](../8088-mainboard/README.md#f12-debugger).

## microSD

The V1.2 socket gets power through the TFT. Connect J2 pins 3–6 to
`SD_CS`, `SD_MOSI`, `SD_MISO` and `SD_SCK` in that order. Leave pins 1–2
open. Insert or remove the card only with power off.

Copy complete 1,474,560-byte floppy images to the FAT32 root, for example
`../8088-mainboard/build/home8088.img`. Use up to 16 printable ASCII
characters per filename, including `.img`.

The default BIOS moves its menu to the TFT when Smart IO responds.
Select **Boot → microSD images**, choose an image with Up/Down and press
Enter. All 16 entries fit on the TFT. A paired keyboard and TFT allow
booting without an LCD or boardctl. Press F2 to switch to the optional
20×4 LCD, for example when the TFT is disconnected.

Update both the mainboard BIOS and Smart IO firmware to enable writes.
`MICROSD A: READ/WR` means that writes to A: update the selected file
in place. Keep a backup and let file operations finish before power-off.
Set the FAT read-only attribute on the `.img` file to protect it.
Protected images and older firmware show `MICROSD A: READ ONLY`.

To test with MS-DOS, run `COPY HELLO.TXT SAVED.TXT`, wait for the prompt,
reboot the same image and run `TYPE SAVED.TXT`. HOME8088's shell only reads
its filesystem.

## Pair a keyboard

For pairing and updates, boot the standard [HOME8088 image](../../software/home8088/README.md)
over the mainboard UART. This keeps C0h free for the utilities. The build requires
Make, NASM, Python 3 and Go.

```sh
make -C ../8088-mainboard os
go -C ../../tools/boardctl build -o boardctl ./cmd
../../tools/boardctl/boardctl -port /dev/cu.usbserial-0001 terminal \
  --disk ../8088-mainboard/build/home8088.img --disk-readonly --boot
```

1. Enter `RUN KBD` in boardctl and put the BLE keyboard in pairing mode.
2. Press Tab in boardctl and select the keyboard by its number. If prompted,
   type the passkey on the BLE keyboard and press Enter.
3. Type a few letters to test input. Wait for `Keyboard saved`, then press
   Esc. The keyboard reconnects automatically on subsequent boots.

Use `RUN VIDEO` to test the TFT. If using JP1 (CS5, A0h) instead of JP2,
only `RUN KBD5` and `RUN OTA5` are available through that port.

## Update over Wi-Fi

Enter `RUN OTA` in HOME8088 over UART. At `OTA ready`, run the following
command in a second terminal within five minutes.

```sh
pio run -t ota
```

If the board starts its fallback access point, run `python3 ota.py ap` to
get the credentials, join that network and run
`SMART_IO_HOST=192.168.4.1 pio run -t ota`.

Keep power on until the ESP32 restarts, then press Space in boardctl.
