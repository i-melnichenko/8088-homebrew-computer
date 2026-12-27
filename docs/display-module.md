# Display Module

HD44780 character LCD interface. [KiCad project](../hardware/kicad/display-module/display-module.kicad_pro),
[slot standard](expansion-module-standard.md).

## Configuration

Bridge exactly one jumper. The BIOS requires `JP1`.

| Jumper | Signal | I/O window |
| --- | --- | --- |
| `JP1` | `EXP_IO_CS4#` | `80h–9Fh`, command register `80h`, data register `81h` |
| `JP2` | `EXP_IO_CS5#` | `A0h–BFh` |

- Use a **20×4** display such as the LCD2004. The WC1604A named in the KiCad project
  is 16×4 and has other row addresses.
- `R/W` is tied to GND, so software cannot detect the display or read its busy flag.
  The BIOS always writes with fixed delays and works without the module.
- The module uses no IRQ or NMI line.

The BIOS shows [system status](../firmware/8088-mainboard/README.md#lcd) on it.
Programs write to it through [INT 60h](../firmware/8088-mainboard/docs/bios-api.md#int-60h--board-services).

## Bill of materials

| Designators | Qty. | Part / value | Footprint / notes |
| --- | ---: | --- | --- |
| DS1 | 1 | WC1604A LCD | 1×16, 2.54 mm horizontal header footprint |
| U1 | 1 | 74LS373 | DIP-20, 7.62 mm socket footprint |
| U2 | 1 | 74LS02 | DIP-14, 7.62 mm socket footprint |
| R1 | 1 | 650 Ω | THT axial, DIN0207, 7.62 mm pitch |
| RV1 | 1 | 10 kΩ | Runtron RM-065 vertical trimmer |
| C1 | 1 | 220 µF electrolytic | Radial, 2.00 mm pitch |
| C2, C3 | 2 | 100 nF ceramic | THT disc, 5.00 mm pitch |
| J1 | 1 | Expansion connector A | Right-angle 2×20 male header, 2.54 mm pitch |
| J2 | 1 | Expansion connector B | Right-angle 2×10 male header, 2.54 mm pitch |
