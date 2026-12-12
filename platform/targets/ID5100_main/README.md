# Icom ID-5100 main unit (Renesas RX610)

The radio half of OpenRTX on the ID-5100. The UI, settings and codeplug run on the
controller head (`ID5100_head`). This target runs:

- the rtx stage (`openrtx/src/rtx`, FM);
- the radio and RTC drivers;
- the main end of the head link (`platform/drivers/id5100_link`).

It is receive-only unless built with `-Did5100_tx=true`.

## Build

You need the `rx-miosix-elf` toolchain: GCC 9.2.0 with the Miosix mp3.2 patches plus
the RX target, built with the rx-elf toolchain recipe in Miosix mode. Put its `bin` in
`PATH`.

```
meson setup build_rx610 --cross-file cross_rx610.txt \
      -Did5100_stock_image=/path/to/stock/MAIN_image.bin   # optional
ninja -C build_rx610 openrtx_id5100_main_app.bin
```

This produces two images:

- `openrtx_id5100_main_app.bin` is the application area, 0xFFF00000–0xFFFFBFFF (1008 KB).
- `openrtx_id5100_main_full.bin` is the 1 MB flash image with Icom's boot block copied
  from the stock MAIN image you give at configure time. It is never committed. Only
  built when `id5100_stock_image` is set.

`scripts/id5100_image.py` checks the boot-block contract. It fails the build if any
section reaches 0xFFFFC000.

## Flash layout

The top 16 KB (0xFFFFC000–0xFFFFFFFF) is Icom's boot block and is never written. It holds:

- the reset vector;
- the update loader;
- the interrupt trampolines.

It starts the application only when `Icom Inc\0` is at 0xFFFFBFF0. It then jumps to
word 31 of the 32-word table whose address is at 0xFFFFBFE8.

| Address | Content |
|---|---|
| 0xFFF00000 | interrupt table (INTB, set by our startup) |
| 0xFFF00400 | 32-word fixed table: exceptions 20–30, reset 31 |
| 0xFFF00480, 0xFFF00489 | version strings `1.21-E00` / `1.20-000`, as stock e7, so the loader accepts OpenRTX over stock and stock e7 over OpenRTX |
| 0xFFF00500 | code |
| 0xFFFFBFE8 / EC / F0 | fixed-table pointer, interrupt-table pointer, `Icom Inc\0` |

The startup does three things before anything else:

- drives PCON (P55) high, which keeps the radio's supply rails on;
- jumps to the boot block's loader if the application asked for it (RAM word
  `recovery_request` = "LOAD");
- copies `.data` and starts Miosix.

## Runtime

- **Miosix**, RX610 port in `lib/miosix-kernel/miosix/arch/rx610`:
  - CMT0 1 kHz tick;
  - yield through `INT #1`;
  - interrupts masked with PSW.I.
- **Threads**:
  - the rtx thread (`rtx_task()` plus the radio driver, 4 KB);
  - the radio housekeeping thread (squelch debounce every 10 ms);
  - Miosix's main thread: head link on SCI1 and the [DATA] port on SCI5.
- **[DATA] port** (SCI5, 38400 8N1). The bytes `34 84 00` hand over to Icom's loader, as
  the stock firmware does, so the PC update tool always works. Text lines drive a debug
  console:

| Command | Action |
|---|---|
| `a <hz>` / `b <hz>`, `a off` / `b off` | tune or switch off receiver A / B |
| `sql a\|b <0-255>` | squelch knob |
| `vol a\|b <0-255>` | volume knob |
| `bw a\|b n\|w` | narrow (12.5 kHz) / wide (25 kHz) filter |
| `audio a\|b on\|off` | audio gate |
| `st` | frequencies, squelch, RSSI, expander word, squelch thresholds |
| `time [YY MM DD hh mm ss]` | read or set the RTC (UTC) |

## Radio driver (`platform/drivers/baseband/Id5100*`)

| Part | Status |
|---|---|
| SUB CPU (H8S, PLLs) over port H, ACK handshake, ~600 kbit/s | done; frames only after the first RTX_CONFIG |
| CD4094 expanders (front-end, VCO, IF filter switching, both receivers) | done |
| SC-1445 init and FM receive registers, squelch thresholds from the calibration | done |
| EEPROM calibration block (M24M02, 588 B at 0x3FB80): REF trims, squelch, S-meter points | done; defaults if blank |
| L_SQL / R_SQL debounce into the SUB's L/R_RMUTE (band B and the Receiver API; band A follows OpenRTX's RSSI squelch) | done |
| M61545 volume, one channel per receiver | done |
| R2A20169: TX_MUTE = 0, ATT = 0, fan off | done |
| R2A20169 BPF tuning | mid-scale; the stock calibration interpolation is not decoded yet |
| RSSI from AN13 / AN2 through the S-meter points | done; dBm scale is an estimate |
| CTCSS/DCS decode, temperature compensation | not yet |
| TX keying (stock sequence) | behind `id5100_tx`, untested; only 144–148 / 420–450 MHz |

Receiver A serves the rtx stage. Receiver B is reachable through the driver API and the
debug console.

## RTC

The S-35390A is on its own bit-banged bus (P35/P36). It holds UTC.

- **Power-up**: after a power-on or low-voltage flag the chip is reset and set to 24 h
  mode.
- **Link**: TIME goes to the head every second. SET_TIME from the head (GPS time) sets
  the clock.
