QuickBASIC 4.5 for Smart IO / MS-DOS 3.31

Use a writable disk. Switch to B for the QuickBASIC floppy, or
enter CD \QB45 on the hard disk. Compile and run the examples here.

  BUILD BUBBLE
  BUBBLE
  BUILD CUBE
  CUBE

Press Space to stop the cube. F5 repeats are ignored.
If Smart IO graphics fails four times in a row, the cube switches
to text and shows which step failed (mode 13h, palette or row).

Open a source file in the editor with either command.

  QB BUBBLE.BAS
  QB CUBE.BAS

QB alone opens the welcome dialog. Press Esc for a new program.
QB loads QB.QLB for INTERRUPTX, including when you use File > Open.
F5 runs the program. Alt or F10 activates the menu. Alt+F, X exits.
Shift with the arrows selects text. Ctrl+Ins copies, Shift+Ins pastes.
If the display loses text, press F10 twice, then Esc to resume editing.
BUILD takes a base name without the .BAS extension and creates a standalone
EXE with BC /O and LINK. Use a working copy to keep your changes.
