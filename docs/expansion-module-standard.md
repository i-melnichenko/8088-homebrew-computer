# Expansion Module Standard Rev.2

Mechanical and electrical contract for modules in the `Exp0` and `Exp1` slots.
Existing modules: [Display](display-module.md), [Smart I/O](smart-io-module.md).

## Mechanical specification

![Mechanical drawing with dimensions in mils](./expansion-module-mechanical.svg?3)

- Outline **4800 × 2900 mil** (121.92 × 73.66 mm), corner radius 4 mm.
- Origin: top-left corner seen from the connector side (`F.Cu`), X right, Y down.
- Connectors go on `F.Cu`, other components on either side.

| Feature | Type | X, mm | Y, mm |
| --- | --- | ---: | ---: |
| Connector A, pad 1 | Right-angle 2×20 male header, 2.54 mm | 101.60 | 68.58 |
| Connector B, pad 1 | Right-angle 2×10 male header, 2.54 mm | 43.18 | 68.58 |
| H1 centre | M3, 3.2 mm drill, 6.4 mm plated GND pad, 6.9 mm courtyard | 116.84 | 68.58 |

Pad 1 is rectangular, marked on silkscreen and sits at the **upper right** when the
connectors are at the lower edge. The header tails extend past that edge.

```text
A (2×20):  upper  39 ... 1     lower  40 ... 2
B (2×10):  upper  19 ... 1     lower  20 ... 2
```

## Electrical rules

- +5 V TTL power and levels. Not hot-pluggable.
- Never drive `VCC`. Drive `D0…D7` only during a read cycle that selects the module.
- Put a 33 Ω series resistor on each data line the module can drive, close to the
  connector or bus driver. Modules that only read the bus may omit them.
- Each decoded device needs its own chip-select and each interrupt source its own
  `EXP_IRQ*` line, not shared with another module. Make both selectable by jumpers.
- Match the interrupt request to the PIC mode set by the firmware.

## Connector A — system bus

Direction is from the module's side. `#` marks active-low signals.

| Pin | Signal | Direction | Function |
| ---: | --- | --- | --- |
| 1, 10, 19, 20 | GND | | |
| 2 | VCC | In | +5 V |
| 3 | IOM | In | High for I/O, low for memory |
| 4 | WR# | In | Write strobe |
| 5 | RD# | In | Read strobe |
| 6 | RDY | Bidirectional | Low adds wait states |
| 7 | RESET | In | Active high |
| 8 | NMI | Out | Rising edge |
| 9 | ALE | In | Address latch enable, active high |
| 11–18 | D7…D0 | Bidirectional | Data, D7 on pin 11 |
| 21–40 | A19…A0 | In | Address, A19 on pin 21 |

## Connector B — arbitration, chip-selects and interrupts

| Pin | Signal | Direction | Function |
| ---: | --- | --- | --- |
| 1, 10, 19, 20 | GND | | |
| 2 | CLK | In | 8088 clock |
| 3 | HOLD | Out | Bus request, active high |
| 4 | HLDA | In | Bus granted, active high |
| 5 | DT_R | In | High from CPU to bus, low from bus to CPU |
| 6 | DEN# | In | Data transceiver enable |
| 7–9 | EXP_IO_CS4#…CS6# | In | I/O chip-selects |
| 11, 12 | EXP_MEM_CS5#, CS6# | In | Memory chip-selects |
| 13–15 | EXP_IRQ1…IRQ3 | Out | PIC IR1–IR3, high or rising edge |
| 16–18 | EXP_IRQ5…IRQ7 | Out | PIC IR5–IR7, high or rising edge |

## Release checklist

- Pad 1 and H1 match the table, pin 1 is marked, the module fits the mainboard.
- ERC and DRC pass. Gerbers show the outline, the hole pad and the protruding headers.
- The module document lists its chip-select, IRQ and addresses.
