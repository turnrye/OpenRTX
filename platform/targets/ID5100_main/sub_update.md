<!--
SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors

SPDX-License-Identifier: GPL-3.0-or-later
-->

# The SUB CPU's flash, through Icom's boot block loader

`sub_update.c`, `sub_link.cpp` and the console's `subfw` write a new
application into the SUB CPU (IC303, Renesas R4F20102, H8S/20103 group) from
the PC, over [DATA], with no programmer and no pads. `sub_relay.cpp` is the
stock main's `34 84 01` relay, for Icom's own updater. Everything below was
read from Icom's SUB boot block (e7 updater, SUB addresses), the stock MAIN
(RX610 addresses) and the H8S/20103 hardware manual (R01UH0185EJ0300, HM);
the study is `radios/id5100/docs/sub-cpu-study.md` in the research repo
(§1.3, §2.1, §6.5).

## The flash and who writes it

| Flash | Holds |
|---|---|
| 0x0000-0x3FFF | Icom's boot block: vectors, reset, the loader, the flash routines. Never erased or written by this path. |
| 0x4000-0x17FFF | the application; its vector table at 0x4000 |
| 0x17FF0 | `Icom Inc\0`: the boot block starts the application only with it (0x110E) |
| 0x17FFC | 0x00004000: the boot block's vectors jump through it |

## Icom's loader, as the main unit drives it

The application jumps to the loader (0x160A) on the frame `FB 02 FE`; the
boot block runs it by itself when the signature is missing. The loader
talks over SCI3_2 a byte at a time:

- **to the SUB** (0x112E): the main pulls SCTRG low, the SUB arms its
  receiver and drops SCACK, the main clocks 8 bits LSB first, SCTRG high;
- **from the SUB** (0x1198): the SUB pulls SCRXD low, the main grants with
  SCTXD low, waits, clocks 8 bits in, SCTXD high. A byte the main sends
  while the SUB asks is received and dropped (0x11B0): the main never sends
  while a reply is due.
- **Each bit is read in the clock's low half** (`sub_bits.hpp`), a port
  read after SCSCK falls. The SCI3 puts a bit on TXD after the falling
  edge and sets TEND as bit 7 starts (HM 21.4.3); the loader then clears
  TE (0x11F0), and TXD is back high a few tenths of a microsecond into
  bit 7. The first build read after the rising edge, at the link's slow
  pace, and got every byte from the loader with bit 7 set (bench
  2026-12-18: `55` as `D5`, `ERROR` as `C5 D2 D2 CF D2`). The stock main
  reads about 0.3 us after the falling edge at its fast pace. The
  application's hello never showed it: it is sent by DTC, byte after byte,
  and its last byte is `FE`. OpenRTX's flasher keeps TE on after TEND
  until the main lets go of the grant.

The handshake (0x127C, 0x13EA):

| Main sends | Loader answers |
|---|---|
| `ICOM3484S` (a sliding 9-byte window) | `55` |
| `00` | `00` |
| a key, here `5A` | its complement |
| the generation code, here `63` ('c': passes the tag and version checks) | `AA`, or `FF ERROR` and a hang |
| 8 version bytes (`0.00-000`) | `AA` after the eighth |
| length high, length low | length high, length low |
| the RAM program, `b ^ (prev + counter)`, prev = key ^ code then the plain byte, counter from `54` | nothing; then it erases 0x4000-0x17FFF (flag-0 blocks of the table at 0x054A) and answers `AA`, or `FF ERROR` |

The program lands at RAM 0xFFE0FC; the loader then copies its erase table to
0xFFE5FC, so the program must stay under 1280 bytes. It starts there with
interrupts masked. A pause of about two seconds inside the handshake makes
the loader answer `ERROR` and hang until SCRES.

## OpenRTX's RAM flasher

`sub_flasher/sub_flasher.c`, GPL, built with an h8300-elf GCC by
`sub_flasher/build.sh` into `sub_flasher_blob.h` (1212 bytes). It is not
Icom's flasher and does not speak its frames: it has no erase, no compare
(`08`) and no way to write below 0x4000. Commands
(`sub_flasher_proto.h`), the same byte handshake:

```
A5 01 <crc16>                           HELLO   5A 01 00 'ORTX' <proto> <rx errors> <crc16>
A5 02 <addr24> <256 bytes> <crc16>      PROGRAM 5A 02 <status> <crc16>
A5 03 <start24> <end24> <crc16>         CRC     5A 03 00 <crc32> <crc16> | 5A 03 <status> <crc16>
```

CRC-16/CCITT-FALSE over op and arguments (status and data). PROGRAM takes a
256-byte page inside 0x4000-0x17FFF that reads erased, programs its 4-byte
words with the HM §7.6 sequence (EW0, word commands: `4141`, the two data
words, FMRDY, FMPRSF/FMEBSF, `5050` on an error; FMCMDEN and FMLBD cleared
and set before each word), leaves erased words alone, and reads the page
back. In the signature page the word at 0x17FF8 (the signature's NUL) goes
last: the boot block sees a signature only once every other byte is in.
Status: 00 OK, 01 CRC (send again), 02 ADDR, 03 BLANK, 04 FLASH, 05 VERIFY,
06 OP.

## What this code allows

The only frames the main unit sends the SUB on this path are `FB 02 FE`,
the hello `FC 1E 02 FE`, the loader's handshake with the flasher whose
length and CRC-32 match `sub_flasher_blob.h`, and the flasher's HELLO, CRC
and PROGRAM; every PROGRAM goes through `sendProgram()` in sub_update.c:

- a page inside 0x4000-0x17EFF, in ascending order, never twice (a PROGRAM
  whose reply came back garbled is settled with the page's CRC, not sent
  again);
- 0x17F00, the signature page, only after the flasher's CRC-32 of
  0x4000-0x17EFF matched what the main received, and only when the image
  has the signature and 0x4000 at 0x17FFC;
- lines below 0x4000, past 0x17FFF or going backwards are refused before
  anything is sent.

## A cut-short update

From the loader's erase to the signature's last word the SUB has no
signature: a reset (SCRES, a power cut) brings it up in Icom's loader, which
waits for the next session. `subfw` finds no hello, resets the SUB and runs
the handshake again. The radio does not tune meanwhile (no PLL words). A
power cut, a lost byte, a PC that went away (60 s without a line) or an
`ABORT` all end there, recoverable through the main unit alone.

What this path cannot recover: a corrupted boot block (never written here)
or a signed application that hangs before it takes `FB 02 FE`. For those
the boot-mode pads remain (study §6.5 path 5).

## The console

```
subfw check                     SUBFW CHECK APP <ver>/<ver> | SUBFW CHECK NOREPLY | SUBFW ERR TX|BUSY
subfw probe [trace] [grant <us>] [gap <us>] [sample <reads>]
                                [the trace,] SUBFW TIMING grant <us>, gap <us>, sample <n>; last byte from the loader <xx>
                                SUBFW PROBE OK APP|LOADER <ver>/<ver>|NOREPLY
                                | SUBFW PROBE ERR <step>|ENTER <ver>/<ver>|NOREPLY | SUBFW ERR TX|BUSY
subfw trace                     the last probe's trace
subfw CCCCCCCC                  SUBFW READY 04000 <proto>
                                | SUBFW ERR TX|BUSY|LOADER <step>|<step>|ERASE TIMEOUT
W AAAAA <hex 1-64 bytes> CCCC   OK AAAAA | ERR AAAAA FORMAT|CRC|ADDR | ERR AAAAA SUB, SUBFW ERR SUB <status>
END                             SUBFW DONE <crc8> <pages> <ver>/<ver>|NOREPLY
                                | SUBFW ERR CRC|SIGNATURE|SUB|SUB TIMEOUT|VERIFY <got8> <want8>
ABORT                           SUBFW ABORTED
(60 s without a line)           SUBFW ERR TIMEOUT
subfw relay                     what the last 34 84 01 relay did
```

`subfw probe` sends FB 02 FE, checks that the application no longer answers
its hello (ENTER if it does), and runs the loader's handshake up to the
length's echo, sends no program and resets the SUB: the loader erases only
after the program's last byte, so nothing is erased and the application
comes back (its version is the second word). It checks the link, the byte
handshake both ways and the loader's steps before a real session.

CCCCCCCC is the CRC-32 (zlib) of the whole area 0x4000-0x17FFF as it will
be, 0xFF where no line writes; lines go up from 0x4000 and may skip bytes
that stay 0xFF. `<step>`: SYNC, ZERO, KEY, CODE, VERSION, LENGTH, UPLOAD
(before the erase: the application is still there), ERASE, HELLO. After a
failure from the erase on, the console says the SUB waits in the loader.
While a session is open the radio sends the SUB nothing and refuses to key.
The flasher CLI's `id5100 flash-sub` speaks this.

## Debugging the loader's handshake on the bench

`subfw probe trace [grant <us>] [gap <us>] [sample <reads>]` prints every event of the probe:

```
    0 ms  frame [3] x02 acked  SCACK=1 SCRXD=1          FB 02 FE taken (SCACK fell)
  220 ms  hello FC 1E 02 FE acked, reply 0 bytes ...    (logged after its 200 ms wait) the application is gone: good
  220 ms  -- step 1                                      SYNC
  220 ms  > 49  ok    SCACK hi after 2 us, lo after 6 us   one byte to the SUB
  ...       (43 4F 4D 33 34 38 34 53)
  221 ms  < 55  SCACK=1 SCRXD=1                          one byte from the SUB
  -- step 2: > 00 < 00; step 3: > 5A < A5; step 4: > 63 < AA;
  -- step 5: > 30 2E 30 30 2D 30 30 30 < AA; step 6: > 04 B6 < 04 < B6
  SCRES 210 ms
SUBFW TIMING grant 100 us, gap 0 us; last byte from the loader B6
SUBFW PROBE OK APP 3.01-E00/1.00-E00
```

Reading a failure:

| Trace | Means | Next |
|---|---|---|
| `frame … NOT ACKED`, twice | the application never dropped SCACK for FB 02 FE | `sub trace`, `sub pins` |
| `hello … reply 31 bytes` (ERR ENTER) | FB 02 FE did not send the application to the loader | capture the frame (below) |
| `> 49 BUSY` / `NOACK` | SCACK never read high / never fell for a byte | the loader is not polling SCTRG: capture SCACK |
| all nine `> … ok`, no `< 55` | the loader did not match `ICOM3484S`, or did not ask | capture: is there an SCRXD fall? |
| `< xx` not 55 | the reply is clocked in wrong (`D5`: bit 7 read after TE dropped) | try `sample 0`, `grant 300`; capture the reply's bits |

`grant` is the wait after SCTXD falls before the first clock (default 100 us;
stock waits 153 counts of a 3.072 MHz timer, 50 us); `gap` a pause before
every byte to the SUB (the stock relay forwards the PC's bytes ~260 us
apart); `sample` the port reads after SCSCK falls before a bit from the SUB
is read (default 1, about 0.1 us). They stay set for later sessions until
the next probe. A byte from the loader with bit 7 wrongly set means the
bit is read too late: try `sample 0`.

`scripts/id5100_sub_relay_probe.py PORT` runs the same handshake from the PC
through the `34 84 01` relay, paced like Icom's updater (a byte every
~0.3 ms), and stops before the program: about two seconds later the loader
gives up with `ERROR` (0x1244, 0x165C), the relay ends, the main and the SUB
restart. Nothing is erased either way.

**What a logic-analyser capture of `subfw probe` should show** (M0 set B:
SCTRG, SCSCK, SCTXD, SCRXD; trigger on SCTRG falling; ≥ 4 MHz, 2 s):

1. **FB 02 FE:** SCTRG falls; within about 1 ms (the application's main loop)
   the clocks start: 24 clocks on SCSCK, SCTXD sampled at each rising edge,
   LSB first: `FB` = 1 1 0 1 1 1 1 1, `02` = 0 1 0 0 0 0 0 0, `FE` = 0 1 1 1 1 1
   1 1. SCTRG rises after the last clock.
2. **20 ms later, the hello** FC 1E 02 FE: 32 clocks in one SCTRG-low frame.
   **SCRXD must stay high for the next 200 ms.** An SCRXD fall within about
   1 ms is the application answering: it did not go to the loader.
3. **About 220 ms: nine short SCTRG-low pulses**, each with exactly 8 clocks:
   `I C O M 3 4 8 4 S` = 49 43 4F 4D 33 34 38 34 53, LSB first (49 = 1 0 0 1
   0 0 1 0). Between SCTRG falling and the first clock: the SUB arming its
   receiver (SCACK low, not in set B), a few microseconds.
4. **The 55:** after the ninth SCTRG rise, SCRXD falls (the loader asks;
   tens of microseconds). SCTXD falls (the grant); 100 us later 8 clocks;
   SCRXD changes after each falling SCSCK edge: 55 = 1 0 1 0 1 0 1 0; SCTXD
   rises; SCRXD rises a few microseconds later. **Bit 7 is short:** SCRXD
   goes back high a few tenths of a microsecond after the eighth falling
   edge (the loader drops TE), before the eighth rising edge at our pace:
   the main reads each bit just after the falling edge.
5. The same per step: `00`→`00`, `5A`→`A5`, `63`→`AA`, eight version bytes
   then `AA`, `04` `B6` then `04` and `B6` (two asks).
6. Then nothing on these lines for 210 ms (SCRES, not in set B), and the
   application's ping and register frames.

If step 3 shows no SCRXD fall: swap SCTXD for **SCACK** (set A' = SCTRG,
SCSCK, SCACK, SCRXD) and capture again: each of the nine pulses must show
SCACK falling after SCTRG falls and rising after SCTRG rises. No SCACK
pulses means nothing on the SUB polls SCTRG: the loader is not running.

A reference from the stock path: `scripts/id5100_sub_relay_probe.py`
through OpenRTX's relay (non-destructive). Icom's updater through the stock
main also gives one, but it goes on to rewrite the SUB with Icom's flasher.

## The 34 84 01 relay

As the stock main (FUN_fff03867): `AA` to the PC, `FB 02 FE` to the SUB,
then bytes both ways over the byte handshake with every interrupt masked; a
byte the SUB asks to send goes first. `EXIT `, `RESET` or `ERROR` from the
SUB (matched without bit 7), two minutes without a byte, or 30 s of bytes
the SUB does not take (a loader that sent `ERROR` hangs), end it: two
seconds after an end word the main resets, and the SUB with it (stock pulses SCRES on `RESET` and goes on).
The relay passes whatever the PC sends, Icom's RAM flasher and its compare
frames included: that is Icom's updater's own risk, as on a stock radio.
The native `subfw` path is the safe one.

## Tests

- `tests/unit/id5100_sub_update.cpp`: sub_update.c against a model of the
  loader and the flasher: whole writes, gaps, refusals, cuts, garbled
  replies, a page that reads back wrong; nothing below 0x4000, no `08`, no
  byte sent while the SUB asks, the boot block untouched.
- `tests/integration/id5100_sub_flash.py`: the main unit in QEMU with the
  SUB stand-in's loader mode (qemu-id5100 patch 17) and a Python model of
  the loader and the flasher: `subfw check`, a full write, an ABORT and the
  recovery from the loader, `flash-sub --write` through the CLI, and the
  relay both ways.
