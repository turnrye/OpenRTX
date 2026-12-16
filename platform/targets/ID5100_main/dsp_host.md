<!--
SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors

SPDX-License-Identifier: GPL-3.0-or-later
-->

# The stock-DSP host: what landed, what the bench checks

`dsp_host.c` (2026-12-15, the stage-1 beeps plan): the RX610 side of the
C5517 link — bring-up, framing, the beep — transcribed from the stock
firmware and verified where emulation allows.

## What the module does

- **Bring-up** (`dspHost_start`, from `Radio::init` after the SC-1445
  region, matching stock's power-on order): DSP_PD (P62) released, 10 ms,
  IRQ3 armed, DSP_RESET released by making P10 an input (PDR1 = 0xB8, the
  pull-up takes it high), 110 ms for the C5517 to self-boot from its
  EN25Q40, then the hello frame `03 00 01 FF`. Present = a status frame
  (opcode 0x02) answers within ~200 ms; a dead or stock-reset DSP leaves
  `dspHost_present()` false and the radio otherwise unaffected.
- **Framing**: `[LEN][OP][payload][FF]` over SCI3 in clock-synchronous
  mode (SMR 0x81, BRR 3 at PCLK/4 = the stock 768 kbit/s), LSB-first
  wire order, and **every byte bit-reversed** through the 256-entry table
  transcribed from stock ROM 0xFFFC9035 (image offset 0xFC935) — the
  three tables (bit-reversal, level codes, the clip) were each verified
  byte-identical against `MAIN_0x00f00000.bin`. The C5517 asks for the
  clock by pulling DSP_REQ (P33/IRQ3); a filler burst (0xFF) shifts its
  frame in. The SCI3 engine rides the common driver (channel 3 added to
  `sci_rx610.c`'s ring set).
- **The beep** (`dspHost_beep(level)`, wired to `platform_beepStart`):
  stock has no tone opcode — the beep *is* the announcer clip (ROM
  0xFFFBEF7B, image offset 0xBEF7B: 38 six-byte AMBE frames) at a level
  from the table at 0xFFFC9135 (codes `F9..02`, index 0..9 = -7..+2 dB),
  sent as `04 14 00 LL FF` + 38 × `08 12 <6 bytes> FF` + the level back
  to index 7, paced >= 10 ms apart, waiting on the announce-busy status
  bit with a ~1 s bound so a dead DSP cannot hang the radio.
- **Console**: `dsp` (present flag, last status byte, frame counters) and
  `beep <0-9>`.

## With the id5100-dsp firmware: the M17 modem

The OpenRTX image for the C5517 (Forgejo `turnrye/id5100-dsp`) answers the
same hello with `ORTX-DSP` and its protocol version, which the parser
recognises. From protocol 0.2 on, this module is the target's
`interfaces/m17modem.h`, for the `CONFIG_M17_REMOTE_MODEM` M17 mode:

- **Frames** of that firmware may be up to LEN 0xFE (stock's limit of 0xA6
  stays for Icom's firmware). `dsp_proto.h` is its opcode header, copied
  unchanged; `dsp_m17.c` reads and builds the two M17 messages.
- **Start**: parameter M17_BANDS = band A only, then mode 4 (m17). A
  bring-up under a running M17 mode puts it back.
- **RX**: each `71` message lands in one of four slots from the RXI3
  interrupt; the rtx thread takes them, counting sequence gaps.
- **TX**: a `62` frame of 192 symbols goes out only while DSP_REMP (P47)
  is high, the DSP's "room for another frame". The drain waits for the
  symbols sent at 4800 per second, plus 15 ms for the DSP's DAC lead.
- **Without it** (Icom's firmware, or no hello), `m17modem_available()`
  is false and the M17 mode stays off; nothing here changes the FM paths
  or the stock bring-up. The stock parameter blocks and the PCM player
  (beeps) speak Icom's opcodes and run only with Icom's firmware.
- **Console**: `dsp` prints the firmware and protocol; `dsp m17 on|off`
  starts or stops the modem, and `dsp m17` takes the frames received since
  and counts them by syncword (L, S, P, B, E, X lost, - missed) with the
  sequence gaps, drops and NAKs.

The main does not build the M17 mode yet (no `CONFIG_M17` here: it needs
Codec 2 and the head's UI for voice), so on this unit the console is the
modem's only user.

## What is open

- The announcer **level rides no link message yet** — the head's beep
  volume setting stays on the head; the beep plays at the stock default
  (index 7, 0 dB) until a link field carries the level.
- The **0x17 PCM channel** (voice prompts, codec2) is the next stage per
  the plan: the recorder/player opcodes and the speaker's switch lines
  are decoded in `dsp-beep-playback.md` §2.
- QEMU has no C5517 model: the suite (51/51, both builds) proves only
  the degrade path — every DSP register read returns nothing and the
  radio boots and receives unaffected.

## Bench checks (the M1 runbook's step 4)

1. `dsp` — present true means the hello was answered after the bring-up.
2. `beep 5` — the clip at mid level; the first audio through the link.
3. `beep 0` .. `beep 9` — the level ladder (-7..+2 dB).
