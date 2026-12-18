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
`sub_flasher/build.sh` into `sub_flasher_blob.h` (1206 bytes). It is not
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
subfw probe                     SUBFW PROBE OK APP|LOADER <ver>/<ver>|NOREPLY
                                | SUBFW PROBE ERR <step> <ver>/<ver>|NOREPLY | SUBFW ERR TX|BUSY
subfw CCCCCCCC                  SUBFW READY 04000 <proto>
                                | SUBFW ERR TX|BUSY|LOADER <step>|<step>|ERASE TIMEOUT
W AAAAA <hex 1-64 bytes> CCCC   OK AAAAA | ERR AAAAA FORMAT|CRC|ADDR | ERR AAAAA SUB, SUBFW ERR SUB <status>
END                             SUBFW DONE <crc8> <pages> <ver>/<ver>|NOREPLY
                                | SUBFW ERR CRC|SIGNATURE|SUB|SUB TIMEOUT|VERIFY <got8> <want8>
ABORT                           SUBFW ABORTED
(60 s without a line)           SUBFW ERR TIMEOUT
subfw relay                     what the last 34 84 01 relay did
```

`subfw probe` sends FB 02 FE and runs the loader's handshake up to the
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

## The 34 84 01 relay

As the stock main (FUN_fff03867): `AA` to the PC, `FB 02 FE` to the SUB,
then bytes both ways over the byte handshake with every interrupt masked; a
byte the SUB asks to send goes first. `EXIT `, `RESET` or `ERROR` from the
SUB, or two minutes without a byte, end it: two seconds later the main
resets, and the SUB with it (stock pulses SCRES on `RESET` and goes on).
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
