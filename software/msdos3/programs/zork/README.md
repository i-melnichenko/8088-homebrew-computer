# Zork I

[Build and mount](../../README.md#programs-on-b) `zork.img`, then start `ZORK1`. The build
needs a host C compiler (`CC`) and downloads its inputs once.

```text
open mailbox
read leaflet
save
restore
quit
```

Press Enter at the filename prompt to use `B:\ZORK1.SAV`. Saving needs read/write access.

## Build inputs

[`upstream.json`](upstream.json) pins and verifies:

- the [Zork I story](https://github.com/historicalsource/zork1), release 119, serial 880429,
  MIT license, included as `ZORKLIC.TXT`
- Infocom's [MS-DOS interpreter version G](https://github.com/erkyrath/infocom-zcode-terps/tree/master/msdos)
- the [JWasm](https://github.com/JWasm/JWasm) assembler

[`build.py`](build.py) changes the interpreter's fixed file names to ZORK1 and moves its
uninitialized segment to the end. Files stay in `build/zork-upstream/`.
[Emulator tests](../../../../firmware/8088-mainboard/tests/test_zork.py) cover play, save
and restore.
