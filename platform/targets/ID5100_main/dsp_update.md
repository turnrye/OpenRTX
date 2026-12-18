<!--
SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors

SPDX-License-Identifier: GPL-3.0-or-later
-->

# The DSP's boot flash, through Icom's Image A

`dsp_update.c` and the console's `dspfw` write a new Image B (the
id5100-dsp firmware) into the C5517's EN25Q40 from the PC, over [DATA],
the way the stock MAIN relays Icom's updater: no programmer on the board.
Everything below was read from Icom's Image A 1.11 and Image B 1.11 (C55x
byte addresses) and the stock MAIN (RX610 addresses); the analysis and its
sources are in the icom-id5100 research workspace
(`analysis/firmware-maps/dsp-c5517.md`, `dsp-protocol.md` §6).

## The flash and who writes it

| Flash | Holds |
|---|---|
| 0x00000-0x0FFFF | Icom's Image A: second-stage loader and update loop. Never erased or written by this path. |
| 0x10000-0x3FFFB | Image B, then 0xFF |
| 0x3FFFC-0x3FFFF | `ICOM`: Image A boots Image B only on a cold reset that finds it (0xE3CE) |
| 0x40000-0x7FFFF | the factory's; never erased or written by this path |

## Image A's update loop

- **Entering.** On a cold reset (IVPD and IVPH both 0xFFFF, 0xF0C5) with the
  marker, Image A boots Image B; without it, it waits in its command loop.
  Icom's Image B answers the stock `04 C1 34 84 FF` by calling Image A's
  reset vector (0x1296D); Image A then sees IVPD/IVPH changed (a warm start)
  and erases at once (0xE550). The id5100-dsp firmware does the same from
  protocol 0.4. Image A in its loop takes the same C1 after a hello.
- **C1** (0xE4DE): block erases (`D8`) of 0x30000, 0x20000 and 0x10000, in
  that order, from the sector table at word 0x7990 (entry 0 skipped), a
  blank check, then `02 C1 FF`. Its chip erase (`60`, 0xE8F0) has no caller.
- **CF** (0xE36F): `0A CF <8 bytes> FF`, no address: 128-byte pages are
  programmed in order from 0x10000 as they fill, `02 CE FF` after each frame.
  No upper limit, no read-back; the record type is forced to 0 (0xE3B1),
  so its sum-and-marker branch (0xE2E5) never runs: the marker is data,
  the last four bytes of the stream.
- **Timing.** Stock waits 10000 ticks for the C1's reply and 30 for each
  CF's (FUN_fff69853's counts, at 0xFFF69979 and 0xFFF699B7). Here: 15 s
  and 50 ms.

## What this code allows

The only update frames the main can build are C1 and CF
(`dspUpd_enterFrame`, and `sendCf` in dsp_update.c, which every CF goes
through). So:

- erases are Image A's three, 0x10000/0x20000/0x30000; never block 0, never
  a chip erase, never above 0x3FFFF;
- a CF goes out only if Image A would write it inside 0x10000-0x3FFFF, in
  sequence, and the one carrying the marker only once the image's length
  and CRC-32 matched what the PC announced: the marker is the last write;
- the PC's lines must come in order, inside the image announced, each with
  its CRC-16; anything else ends the session before the marker.

## A cut-short update

Image A erases the marker's block first and the marker is the last thing
written. From the C1 to the final CF a cold start finds no marker: Image A
stays in its loop and answers the hello with its own `0.01-000`, which the
bring-up recognises (`DSP_FW_LOADER`). `dspfw` then sends the C1 again and
starts over. A power cut, a lost frame, a PC that went away (60 s without a
line) or an `ABORT` all end there, recoverable through the main unit alone.

The case it cannot recover: bytes corrupted on the SCI3 link without
breaking a frame (LEN, OP and the 0xFF trailer are checked by Image A) end
up in a marked image. The CRC check below reports it; if that image then
hangs, only a programmer on the flash reaches Image A.

## Checking the result

After the marker, the DSP restarts and the new image's status (protocol
0.4) carries the CRC-32 of flash 0x10000-0x3FFFB, read back by the DSP
itself. The main compares it with the CRC-32 of what it sent (the image
then 0xFF, `dspUpd_areaCrc`).

## The console

```
dspfw check                     DSPFW CHECK <NONE|ORTX|ORTX-OLD|ICOM|LOADER> <ver> <proto>
dspfw LLLLL CCCCCCCC            DSPFW READY 10000 | DSPFW ERR LEN|BUSY|NODSP|NORETURN|ENTER
W AAAAA <hex 1-64 bytes> CCCC   OK AAAAA | ERR AAAAA FORMAT|CRC|ADDR|DSP
END                             DSPFW DONE <ver> <crc8>|UNCHECKED
                                | DSPFW ERR SIZE|CRC|DSP|BOOT|VERIFY <got8> <want8>
ABORT                           DSPFW ABORTED
(60 s without a line)           DSPFW ERR TIMEOUT
```

LLLLL is the image length (1-2FFFC), CCCCCCCC its CRC-32 (zlib), AAAAA the
flash address of the line (from 10000), CCCC the CRC-16/CCITT-FALSE of the
line's bytes, as `eerestore`. FORMAT and CRC: send the line again; ADDR,
DSP, SIZE, CRC (END), ENTER and TIMEOUT end the session without the marker.
BOOT and VERIFY come after the marker. UNCHECKED: an image that reports no
flash CRC (Icom's, or id5100-dsp before 0.4) booted. ORTX-OLD (id5100-dsp
before 0.4) has no way back to Image A: its first replacement needs the
SPI programmer. `BUSY`: the M17 modem is started; switch to FM first. The
flasher's `id5100 flash-dsp` speaks this.
