# Microsoft QuickBASIC 4.5

Copy these files of the English 1988 release to
`private/originals/quickbasic/`, with uppercase names. The
[builder](build.py) checks them against [SHA256SUMS](SHA256SUMS).

```text
QB.EXE       BC.EXE       LINK.EXE     BCOM45.LIB
BRUN45.EXE   BRUN45.LIB   QB.BI        QB.LIB
QB.QLB       QB45QCK.HLP  QB45ENER.HLP QB45ADVR.HLP
```

On the [system HDD](../../README.md#programs-on-c), enter `QB` at `C>`. For floppy use,
[build and mount](../../README.md#programs-on-b) `qb45.img` in B. QuickBASIC needs the
Smart IO TFT and a writable disk to save or compile.

## Compile and run

Enter `CD \QB45` on C or `B:` for the program floppy. Run the compiler from that
directory so it uses the QuickBASIC linker and libraries.

```dos
BUILD BUBBLE
BUBBLE
```

[BUILD.BAT](BUILD.BAT) takes a name without extension and creates a standalone EXE.

| Example | Content |
| --- | --- |
| [BUBBLE](BUBBLE.BAS) | Bubble sort in text mode |
| [CUBE](CUBE.BAS) | Rotating cube in mode 13h through INT 10h, **Space** stops it. Falls back to text after four display failures |

## Editor

Start `QB` or `QB BUBBLE.BAS`.

| Key | Action |
| --- | --- |
| Esc | Close the welcome dialog |
| F5 | Run |
| Alt or F10 | Menu, F10, F, X exits |
| Shift+arrows | Select |
| Ctrl+Ins, Shift+Del, Shift+Ins | Copy, cut, paste |
| F10 twice, then Esc | Redraw a blank screen |
| F1 | Help |

`QB` loads `C:\QB45\QB.QLB` on the HDD or `B:\QB.QLB` on the floppy for `INTERRUPTX`
unless you pass `/L`.

## Adaptation

[QB.COM](smart.asm) starts the patched editor `QB.OVL`. The editor draws to a text page in
RAM, [smart-screen.inc](smart-screen.inc) sends the changes through the BIOS. In BASIC
programs PRINT uses the BIOS. Programs that use PC video RAM or hardware ports need changes:
draw through INT 10h as in CUBE.

`make -C firmware/8088-mainboard test-quickbasic` tests the editor, compiler and examples.
