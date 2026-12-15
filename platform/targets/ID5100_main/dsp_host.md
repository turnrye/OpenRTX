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
