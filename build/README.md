# Build tools

Each directory is a tool in a Docker image. The [Makefile](../Makefile) runs them on the
sources in the repository, results go to `private/build/`,
programs for this computer to `bin/`.

| Directory | Tool |
| --- | --- |
| [`8088-assembler`](8088-assembler/Dockerfile) | NASM, [JWasm](https://github.com/JWasm/JWasm) for Zork, the ROM size report |
| [`8088-disk-builder`](8088-disk-builder/Dockerfile) | FAT12 and FAT16 disks for HOME8088 and MS-DOS, the QNX disk |
| [`8088-mainboard-emulator`](8088-mainboard-emulator/Dockerfile) | Unicorn for the [tests](../test), TFT screenshots |
| [`golang`](golang/Dockerfile) | Go for [boardctl](../tools/boardctl/README.md) |
| [`kicad`](kicad/Dockerfile) | KiCad 10 without its window for the boards in [`hardware/`](../hardware): Gerbers, ERC, DRC and netlists |
| [`platformio`](platformio/Dockerfile) | PlatformIO with the ESP32-S3 packages, the keys and Wi-Fi updates of the [Smart I/O Module](../firmware/smart-io-module/README.md#flash-over-usb), esptool for this computer |

The images are on [Docker Hub](https://hub.docker.com/r/imelnichenko/8088-homebrew-computer/tags),
one tag per directory: `8088-assembler-latest`, `8088-disk-builder-latest`,
`8088-mainboard-emulator-latest`, `golang-latest`, `kicad-latest` and `platformio-latest`.
`make` downloads a missing image on first use.

| Command | Action |
| --- | --- |
| `make pull` | Download the current images |
| `make images` | Build them for amd64 and arm64 under the same tags. `PLATFORMS=linux/arm64` builds only one |
| `make publish` | `make images`, then push. Needs `docker login` |

`make image-8088-assembler`, `publish-8088-assembler` and `pull-8088-assembler` handle one
image, the same works for the others. After a change in one of the directories run
`make images` and the tests, then `make publish`. GitHub Actions uses the published
images. For two platforms Docker needs the containerd image store, the default in
Docker Desktop and in new installations of Docker 29.
