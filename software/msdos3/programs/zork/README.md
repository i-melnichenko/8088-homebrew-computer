# Zork I

Start `ZORK1` from the [system HDD](../../README.md#programs-on-c) or from the
[program floppy](../../README.md#programs-on-b) `zork.img`. The build
downloads its inputs once.

```text
open mailbox
read leaflet
save
restore
quit
```

Press Enter at the filename prompt to use `C:\ZORK1\ZORK1.SAV` on the HDD or
`B:\ZORK1.SAV` on the floppy. Saving needs read/write access.

## Build inputs

[`upstream.json`](upstream.json) pins and verifies:

- the [Zork I story](https://github.com/historicalsource/zork1), release 119, serial 880429,
  MIT license, included as `ZORKLIC.TXT`
- Infocom's [MS-DOS interpreter version G](https://github.com/erkyrath/infocom-zcode-terps/tree/master/msdos)

[`build.py`](build.py) changes the interpreter's fixed file names to ZORK1 and moves its
uninitialized segment to the end. [JWasm](../../../../build/README.md) assembles it. Files stay in `private/build/zork-upstream/`.
[Emulator tests](../../../../test/test_zork.py) cover play, save
and restore.
