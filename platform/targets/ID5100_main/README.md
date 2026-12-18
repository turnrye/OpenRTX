<!--
SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors

SPDX-License-Identifier: GPL-3.0-or-later
-->

# Icom ID-5100 main unit (Renesas RX610)

The radio half of OpenRTX on the ID-5100. The UI runs on the controller head
(`ID5100_head`). This target runs:

- the OpenRTX state, its settings and VFO, and the rtx stage (`openrtx/src/rtx`, FM);
- the radio and RTC drivers;
- the head's settings and the codeplug, kept in the EEPROM for the head;
- the radio end of `core/peer` on the head link (SCI1, 38400 8N1), which keeps the
  head's copy of the state in step with this one and serves the head's storage.

> [!warning] Back up the EEPROM before the first boot of a build that writes it.
> OpenRTX keeps its settings and codeplug in the first 192 KB of the M24M02, where the
> stock firmware keeps its own data. A fresh build writes nothing until `eeinit`, but
> run `scripts/id5100_eeprom.py backup PORT stock_eeprom.bin` first and keep the file:
> it is the only way back to the stock channels and settings.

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

- jumps to the boot block's loader (0xFFFFC650) if the application asked for it (RAM
  word `recovery_request` = "LOAD");
- jumps there too if the PC holds the [DATA] line in break from power-on and then lets
  go (below);
- copies `.data` and starts Miosix.

**[DATA] break.** RX232 (PC6/RxD5) is the output of the MAX3221 (IC318), an inverting
RS-232 receiver on 3VS, which PCON switches. With the supply good (PDV high) the startup
raises PCON and polls PC6: idle, an open jack or a closed port read high and end the
check at once (PCON low again after the few ms 3VS takes to rise). Low for at least
200 ms, then high within at least 120 s, starts Icom's loader, which then takes the
stock updater or the flasher on [DATA]. This needs none of OpenRTX's code, so it works
when OpenRTX hangs at power-on:

```
openrtx-flasher id5100 flash-main openrtx_id5100_main_full.bin --enter-loader break --port PORT --write
```

It holds the break, asks for the DC cable to be unplugged for a minute and plugged in
again, and lets go two seconds after you confirm.

PCON (P55), which holds the radio's supply rails on, stays low until `power.cpp`
decides the radio comes on (see Power).

## Power

The CPU runs from its own 3.3 V supply, which is always on while DC is connected. "Off"
is PCON low (rails off, the head unpowered, as its 8 V comes from them) with the CPU in
software standby, as stock. `power.cpp` follows the stock firmware:

| Event | What happens |
|---|---|
| DC connect | On if the radio was on when DC was lost (or the EEPROM area is not initialised); off if it was switched off with the key |
| Key while off | The key (PWRSW, P30/IRQ0) wakes the CPU, which reboots; the radio comes on only if the key is held for 300 ms |
| Key while on | Held for 400 ms, after being released once since power-on: POWER_OFF to the head, which saves its settings to this unit and answers SHUTDOWN (2 s at most), then off |
| Supply failing (PDV, P11/IRQ1, low) | The CPU reboots at once and stays off, with nothing sent or saved; it comes back on when PDV returns |

Off, the ports take the stock standby values: PCON low, the SUB held in reset (PH7 low),
DSP_PD released, every module stopped. Only IRQ0 (key) and IRQ1 (supply back) can wake
the CPU. The power state for DC connect is one EEPROM byte (0x000FF), written only when
it changes. The key is debounced over 20 ms.

QEMU does not model software standby: there the CPU waits in WAIT for the same interrupts.

## Runtime

- **Miosix**, RX610 port in `lib/miosix-kernel/miosix/arch/rx610`:
  - CMT0 1 kHz tick;
  - yield through `INT #1`;
  - interrupts masked with PSW.I.
- **Threads**:
  - the rtx thread (`rtx_task()` plus the radio driver, 4 KB);
  - the radio housekeeping thread (squelch debounce every 10 ms);
  - Miosix's main thread: `core/peer` on SCI1 (`peer_main.cpp`: the state, the
    radio's readings, the mic keys and the head's storage), the [DATA] port on SCI5
    and the power key.
- **[DATA] port** (SCI5, 38400 8N1). The bytes `34 84 00` hand over to Icom's loader, as
  the stock firmware does, so the PC update tool always works. `34 84 02` updates the
  head through this port, as stock does: the main answers `AA`, sends the head both
  OpenRTX's loader frame (`id5100_ports.h`) and stock's `FE 00 00 01 FD` (each head ignores the other),
  then passes bytes both ways unchanged until the head's loader ends with `EXIT `,
  `RESET` or `ERROR`, or nothing moves for a minute; 2 s later it resets. Text lines
  drive a debug console:

| Command | Action |
|---|---|
| `a <hz>` / `b <hz>`, `a off` / `b off` | tune or switch off receiver A / B |
| `sql a\|b <0-255>` | squelch knob |
| `vol a\|b <0-255>` | volume knob |
| `bw a\|b n\|w` | narrow (12.5 kHz) / wide (25 kHz) filter |
| `audio a\|b on\|off` | audio gate |
| `st` | frequencies, squelch, RSSI, expander word, squelch thresholds |
| `time [YY MM DD hh mm ss]` | read or set the RTC (UTC) |
| `eest` | storage state, codeplug generation and counts, whether a backup ran |
| `eedump [addr len]` | stream the EEPROM out (backup), see below |
| `eerestore` | write a backup back, see below |
| `eeinit [force]` | write an empty OpenRTX area; refused until a whole `eedump` has run since power-up, unless `force` |
| `memdump rom\|dflash [off len]` | stream on-chip flash out, read only, see below |
| `fsk ...` | direct-carrier FSK and the discriminator stream, see below (`fsk help`) |

## Settings and codeplug (EEPROM)

The head has no storage of its own: its `nvmem.h` and `cps_io.h` reach this unit through
`core/peer`'s storage messages (`peer.proto`). This unit's own settings and VFO are kept
in a second area, through `nvmem_ID5100.c`. `store.c` keeps them all in the M24M02 (IC301,
256 KB, P56/P57). The driver (`platform/drivers/NVM/M24M02.c`) is given 0x3FB00–0x3FFFF
as its protected range (`STORE_ICOM_CAL_START`/`_END` in `store.h`) and refuses any write
to it before touching the bus, so Icom's per-unit calibration (588 bytes at 0x3FB80) can
never be written; `store.c` also never writes past 0x2FFFF.

| Address | Content |
|---|---|
| 0x00000 / 0x00100 | header, two copies: tag `ORTX`, layout 3, counts |
| 0x000FF | power state: 0 after a power-off with the key, else on |
| 0x00200–0x003FF | the head's settings area (512 B): its VFO and two copies of its settings |
| 0x00400–0x283FF | 1024 channels, 160-byte slots (158 used) |
| 0x28400–0x2ABFF | 256 contacts, 40-byte slots (39 used) |
| 0x2AC00–0x2FDFF | 41 banks, 512-byte slots (239 channels each) |
| 0x2FE00–0x2FFFF | this unit's settings area (512 B), laid out as the head's |
| 0x30000–0x3FFFF | not used by OpenRTX; Icom's calibration at 0x3FB80 |

A header copy is `tag[4], seq u32, len u16, data, crc16` in one page; the newer valid
copy wins and writes alternate, so a write cut by a power loss leaves the previous one.
The settings areas have no framing of their own: `settings.c` keeps two checked copies of
the settings in each, and `vfo.c` checks each slice of the VFO. The head's area is stored
as the head sends it. This unit saves its own at power-off by the key.

**First boot.** With no valid header (a blank or stock EEPROM) nothing is written: the
NVM area the head sends is held in RAM, the codeplug is empty, this unit's settings
are not saved, the radio always comes on at DC connect and the head is told "not
initialised" (the store state). The flasher runs `eedump` (backup to the PC), then
`eeinit`, which writes the header, the head's area held in RAM and the power state "on";
after that settings, codeplug and power state persist. An OpenRTX area of another layout
version is reported as unsupported and left alone too.

**Layout 2** had a 42nd bank where layout 3 keeps this unit's settings. A layout 2 area
with at most 41 banks is taken as layout 3 and its header rewritten so; with the 42nd bank
in use it reads as unsupported.

**Layout 1** (link v2: 94-byte channels in 128-byte slots, 512 contacts, 62 banks, the
head's settings record at 0x00200/0x00300) reads as unsupported: nothing in it is read
or written. Keep its `eedump` backup, run `eeinit`, and load the codeplug again
(`scripts/id5100_peer.py store PORT load IN.json`).

### `eedump` / `eerestore` framing

The [DATA] port carries text lines ending in `\r\n` from the radio; commands end in `\r`
(or `\n`). Hex is upper case. The port must never send `34 84 00` or `34 84 02` (they
enter the updater or the head relay), so data towards the radio is hex text.

**Backup** - send `eedump\r` (or `eedump AAAAA LLLLL\r` for a range, hex). The radio
answers:

```
EEDUMP 00000 40000\r\n          start and length, 5 hex digits each
<length raw bytes>
EEDUMP CRC32 XXXXXXXX\r\n       CRC-32 (ISO-HDLC, as zlib.crc32) of the raw bytes
```

or `EEDUMP ERR IO\r\n` in place of the CRC line if the EEPROM stops answering (the
bytes sent so far are then short). Read the header line, then exactly `length` bytes
whatever they contain, then the CRC line. A whole dump (`eedump` with no range) takes
about 70 s at 38400 baud and allows `eeinit` until the next power-up.

**On-chip flash** - `memdump rom\r` sends the program flash (0xFFF00000, 1 MB, Icom's
boot block included) and `memdump dflash\r` the data flash (0x00100000, 32 KB);
`memdump rom OOOOO LLLLL\r` takes an offset and length in hex. Same framing as `eedump`,
with an 8-digit address:

```
MEMDUMP FFF00000 100000\r\n     address and length, hex
<length raw bytes>
MEMDUMP CRC32 XXXXXXXX\r\n       CRC-32 (as zlib.crc32) of the raw bytes
```

Only these two regions can be read, never an arbitrary address. Data-flash reads are off
after reset; `memdump dflash` turns them on (DFLRE, hardware manual §27.2.4) for the dump
only. Erased data-flash cells read as undefined values, not 0xFF (§27), so the dump
alone can't tell an erased block from data. The whole ROM takes about 4½ minutes at
38400 baud.

**Restore** - send `eerestore\r`; the radio answers `EERESTORE READY\r\n` and then takes
one line at a time, answering each before the next is sent:

```
W AAAAA HH..HH CCCC\r      address (5 hex), 1-64 data bytes (hex), CRC-16 of the data
END\r                      leave restore mode
```

CRC-16 is CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF), as in the store's headers. Answers:
`OK AAAAA` (written and read back, or already equal), `SKIP AAAAA` (inside
0x3FB00–0x3FFFF: the calibration is never written, whatever the backup holds),
`ERR AAAAA CRC|FORMAT|ADDR|IO` (resend the line on CRC), `ERR FORMAT` (unreadable line),
and for `END` `EERESTORE DONE <written> <skipped>`. A line must not straddle 0x3FB00.
Other commands are not taken until `END`. `scripts/id5100_eeprom.py restore` dumps
first and sends only the 64-byte lines that differ.

**Initialise** - `eeinit\r` answers `EEINIT OK`, `EEINIT ERR run eedump first, or eeinit
force` or `EEINIT ERR <errno>`. `eest\r` answers `store <ok|not-initialised|unsupported|
failed> gen N ch N ct N b N dumped <yes|no>`.

`scripts/id5100_eeprom.py backup|restore|init|status PORT` does all of this from a PC
(PORT a serial device, or `socket://host:port` for QEMU); `show IMAGE.bin` decodes the
OpenRTX area of a backup.

## Radio driver (`platform/drivers/baseband/Id5100*`)

| Part | Status |
|---|---|
| SUB CPU (H8S, PLLs) over port H, ACK handshake, ~600 kbit/s | done; frames only after the first RTX_CONFIG |
| CD4094 expanders (front-end, VCO, IF filter switching, both receivers) | done |
| SC-1445 init and FM receive registers, squelch thresholds from the calibration | done |
| EEPROM calibration block (M24M02, 588 B at 0x3FB80): REF trims, squelch, S-meter points | done; defaults if blank; never written |
| L_SQL / R_SQL debounce into the SUB's L/R_RMUTE (band B and the Receiver API; band A follows OpenRTX's RSSI squelch) | done |
| M61545 volume, one channel per receiver | done |
| R2A20169: TX_MUTE = 0, ATT = 0, fan off | done |
| R2A20169 BPF tuning | mid-scale; the stock calibration interpolation is not decoded yet |
| RSSI from AN13 / AN2 through the S-meter points | done; dBm scale is an estimate |
| CTCSS/DCS decode, temperature compensation | not yet |
| TX keying (stock sequence) | behind `id5100_tx`; stock's wide table, 137–174 / 400–470 MHz |
| Direct-carrier FSK: REFC (SUB reg 0x1C / 0x1D) and DA0 keyed from a table | behind `id5100_tx`; 144–148 / 420–450 MHz, Low only; Hz per count from the bench |

Receiver A serves the rtx stage. Receiver B is reachable through the driver API and the
debug console.

## Direct-carrier FSK (`fsk.h`)

Experimental, built only with `-Did5100_digimodes=true` (otherwise `fsk` answers
`fsk ERR off`).

FT8, FT4, Q65, JT65, WSPR, RTTY and QRSS / DFCW go out as a single carrier moved in frequency,
not as audio on FM: the PLL sits on a 5 kHz grid point and the TCXO trim (REFC, SUB
reg 0x1C for band A / VHF, 0x1D for band B / UHF, written with no retune) carries the
tones; DA0 can carry what one REFC count cannot. A host (`scripts/id5100_digi.py`)
uploads the symbol table, then the engine's own thread plays it on the 1 ms tick.

| Command | Action |
|---|---|
| `fsk` | state, and both bands' values |
| `fsk par [a\|b [k\|c\|d\|t\|g <v>]]` | k: REFC mHz per count (signed, 0 = uncalibrated, refuses to key); c: REFC centre (-1 = stock's REF trim); d: DA0 mHz per count (0 = DA0 unused); t: DA0 time constant, ms (0 = no pre-compensation); g: SC-1445 reg 6 while keyed (-1 = stock's FM-wide) |
| `fsk max <1-120>` | the key-up ceiling, s (30 at power-up) |
| `fsk cal <hz>` | key a steady carrier at Low, REFC at the centre; `fsk trim <0-255>`, `fsk da <-511..511>` move it |
| `fsk load <mode> <unit us> <spacing mHz> <n> [ramp ms]` | start a table of n symbols |
| `fsk sym <TTUU...>` | append symbols, 4 hex digits each: tone, then duration in units |
| `fsk sum` | symbols loaded and their CRC-16/CCITT-FALSE |
| `fsk go <hz> <offset Hz> [delay ms]` | key at Low, hold tone 0 for the delay, play; `FSK END <why> ...` when it ends |
| `fsk stop` | unkey |
| `fsk rx a\|b` | stream the band's discriminator: `R <line> <25 x 4 hex>` at 250 samples/s, each the sum of 16 A/D readings; any byte stops it |
| `fsk id` | `fsk id <CRC-32> cal factory\|default`: the unit's id (its factory calibration block's CRC), which the host keeps its calibration under |
| `fsk par ... h <v>`, `v <v>` | h: the DSP TX DAC's carrier mHz per DAC count (0 = uncalibrated, the DSP path refuses to key); v: SC-1445 reg 6 on the DV path (-1 = the DV cal's) |
| `fsk dsp` | the id5100-dsp firmware's FSK state (`ERR nodsp` without it) |
| `fsk dload <mode> <period ns> <ramp ns> <n> [tau ms]` | take the DSP (M17 pauses) and start a table of n symbols on it: one period each, raised-cosine transitions, tau = the DV path's coupling to pre-compensate |
| `fsk dsym <S...>` | append symbols, one hex digit (symbol value 0-15) each |
| `fsk dsum` | `fsk dsum ok <have>/<want> <crc> dsp <loaded> <crc>`, or `fsk ERR sum ...` when the DSP's copy differs |
| `fsk dlev <mHz> ...` | up to 16 levels: symbol value i moves the carrier this far from where REFC holds it |
| `fsk dgo <hz> <refc counts> [delay ms] [repeat]` | key at Low on the DV path, REFC this many counts from its centre (the table's mean), the DSP plays the table `repeat` times; `FSK END <why> sym ... dsp <reason>` |
| `fsk drx a\|b [decim]` | the band's discriminator through the DSP's 24 kHz capture, decimated (32-96, default 48: 500 S/s): `D <line> <25 x 4 hex>` (int16), `G <n>` when the DSP lost frames; any byte stops it |
| `fsk drel` | give the DSP back to M17 (or idle) |

Enforced whatever the host sends: TX builds only; carrier and tones inside
144–148 or 420–450 MHz; Low power (`Radio::transmitData()`), the mic off the
modulator, no CTCSS; the ceiling; a table stops on any console byte but LF (that
byte and the rest of its line are dropped), on the mic's PTT, on `fsk stop` or if
something else unkeys; refused while the radio transmits or PTT is held. At unkey
REFC goes back to the calibration's value, DA0 to mid-scale, the mic back on.

The DSP path (`dsp_fsk.h`, the id5100-dsp firmware's branch `digimodes`): the DSP's
TX DAC (SC-1445) reaches the modulator through MAIN_DASEL (SUB reg 0x18 bit 1, the DV
path), flat to about 11.6 kHz and AC-coupled, so it carries the fast symbols (MSK144,
FSK441, POCSAG, 9600 bd G3RUH, PSK31's phase pulses, FT4) while REFC holds the mean.
The same limits hold, with the whole excursion (REFC plus the largest level) checked
against the band; the DSP's end report, or a NAK, or no report by the end, ends the
key-up too, and the DSP has its own ceiling. Without the DSP every `d` command
answers `fsk ERR nodsp` and nothing keys.

The discriminator stream reads L_DTCSIN (AN12) / R_DTCSIN (AN1): the FM detector
through IC119 and the CTCSS low-pass (R506 / R499 / R492 68k, C718 / C700 / C704,
Q126, then R488 / C694 and R470 / C688; service manual p51). No series capacitor
shows on that path, so it should follow the carrier's offset down to DC; its gain
and DC coupling are bench items (`id5100_digi.py disc-cal`).

## RTC

The S-35390A is on its own bit-banged bus (P35/P36), `rtc_i2c` in `hwconfig.cpp`. It
holds UTC.

- **Power-up**: after a power-on or low-voltage flag the chip is reset and set to 24 h
  mode.
- **Link**: TIME goes to the head every second. SET_TIME from the head (GPS time) sets
  the clock.
