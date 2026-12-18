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
recognises. From protocol 0.2 on (major 0), this module is the target's
`interfaces/m17modem.h`, for the `CONFIG_M17_REMOTE_MODEM` M17 mode; 0.3
adds the polarity parameter and the longer status:

- **Frames** of that firmware may be up to LEN 0xFE (stock's limit of 0xA6
  stays for Icom's firmware). `dsp_proto.h` is its opcode header, copied
  unchanged; `dsp_m17.c` reads and builds the two M17 messages.
- **Start**: parameters M17_POL (0.3) and M17_BANDS = the band of the
  receiver the rtx drives (`dspHost_setRxBand()`, from
  `radioId5100_select()`), then mode 4 (m17). When the selected tuner swaps,
  the poll sends M17_BANDS again; a bring-up under a running M17 mode puts
  it back. One mutex serialises these: the rtx thread starts and stops the
  modem, the housekeeping poll restores it, the console sets the polarity.
- **Polarity**: M17_POL inverts a band's discriminator, or the TX symbols,
  in the DSP. Its sign on this radio is not known yet (the LO side may flip
  it); the console sets it (`dsp m17 pol rx|tx 0|1`).
- **RX**: each `71` message of the wanted band lands in one of four slots
  from the RXI3 interrupt, counted by syncword as it lands; the rtx thread
  takes them, counting sequence gaps. `70` status replies and `7F` NAKs are
  kept and counted for the console.
- **TX**: refused (`-EPERM`): the DV transmit path is not decoded, and
  `radio_enableTx()` keys FM only. The code for later: a `62` frame of 192
  symbols goes out only while DSP_REMP (P47) is high, the DSP's "room for
  another frame"; the drain waits for the symbols sent at 4800 per second,
  plus 15 ms for the DSP's DAC lead.
- **Without it** (Icom's firmware, or no hello), `m17modem_available()`
  is false and the M17 mode stays off; nothing here changes the FM paths
  or the stock bring-up. The stock parameter blocks and the PCM player
  (beeps) speak Icom's opcodes and run only with Icom's firmware.
- **Console**: `dsp` prints the firmware and protocol; `dsp m17 on|off`
  starts or stops the modem by hand; `dsp m17` shows the frames received by
  syncword (L, S, P, B, E, X lost, - missed), sequence gaps, drops, NAKs
  and, in M17 mode, the rtx's callsigns; `dsp m17 st` the DSP's status;
  `dsp m17 pol` the polarity; `dsp m17 selftest [flags]` the firmware's
  M17 self-test (protocol 0.5): its recorded band A capture through a
  demodulator of its own, the report in hex for id5100-dsp's
  `tools/m17selftest.py`; `mode fm|m17` the selected tuner's mode.

`-Did5100_m17=true` builds the M17 mode (`CONFIG_M17`,
`CONFIG_M17_REMOTE_MODEM`), receive only and without voice: no sampled
audio path to the DSP exists yet (`CONFIG_M17_RX_VOICE` 0). Without it the
console is the modem's only user.

## The DSP's boot flash

`dspfw` writes a new id5100-dsp Image B through Icom's Image A, over this
link (dsp_update.md). While a session runs the poll only services DSP_REQ,
and Image A's `02 C1` / `02 CE` replies are latched for it. The hello's two
strings are kept: they tell ours (protocol 0.4 on can return to Image A),
Icom's application and Image A itself (`0.01-000`, no marker) apart.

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
