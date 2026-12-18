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
- **TX** (`-Did5100_m17_tx=true` builds only, else `-EPERM`): a `62`
  frame of 192 symbols goes out only while DSP_REMP (P47) is high, the DSP's
  "room for another frame"; the drain waits for the symbols sent at 4800 per
  second, plus 15 ms for the DSP's DAC lead. A NAK of a `62` (no TX rate,
  not in M17 mode, queue full) ends the transmission: the next send returns
  `-EIO` and the modulator gives up. `radio_enableTx()` keys the DV path
  (below).
- **Without it** (Icom's firmware, or no hello), `m17modem_available()`
  is false and the M17 mode stays off; nothing here changes the FM paths
  or the stock bring-up. The stock parameter blocks go to Icom's firmware
  only.
- **Console**: `dsp` prints the firmware and protocol; `dsp m17 on|off`
  starts or stops the modem by hand; `dsp m17` shows the frames received by
  syncword (L, S, P, B, E, X lost, - missed), sequence gaps, drops, NAKs
  and, in M17 mode, the rtx's callsigns; `dsp m17 st` the DSP's status;
  `dsp m17 pol` the polarity; `dsp m17 selftest [flags]` the firmware's
  M17 self-test (protocol 0.5): its recorded band A capture through a
  demodulator of its own, the report in hex for id5100-dsp's
  `tools/m17selftest.py`; `mode fm|m17` the selected tuner's mode. For
  sampled audio: `dsp` also shows the player's band, voice gaps and the
  mic, `dsp m17 st` the DSP's player and mic counters (0.6); `voice <hz>
  [ms]` a sine through the voice FIFO; `clock` ICLK and PCLK; in voice
  builds `c2bench [n]` Codec 2's time per frame on this CPU, `c2play [ms]`
  a Codec 2 tone through the chain M17 receive voice takes (audio
  path at the prompts' priority, decoder thread, speaker stream), and `vp` the voice prompts received.
  `dsp` also shows the flow line's state when frames were due, voice FIFO
  waits, the audio streams' starts and the free heap; `dsp m17` the rtx's
  CAN check and callsign.
- **The speaker during M17 voice**: the DSP's DAC on the call's band
  (`L_DASEL`/`R_DASEL`), that band's analog AF off (`x_RMUTE` = 0), as
  stock's DV receive (`audio-paths.md` (d): DASEL 1 on the DV band, RMUTE
  0). While the player carries voice the other band's analog is held muted
  too (`x_RMUTE` 0, `x_AFMUTE` 1, M61545 127): in dual watch on the call's
  frequency, or opened by a strong carrier, it plays the M17 carrier as FM
  noise louder than the DSP's voice (the bench, 2026-12-18: both squelches
  open, flat noise over the decoded speech) [I]. Beeps leave it playing.
  `dsp` prints the state sent: `af A dasel= rmute= afmute= vol= B ...`.
  `c2ref` decodes 50 Codec 2 frames a little-endian host encoded (hts1a)
  and compares each frame's level with the host's: Codec 2 on this CPU
  decodes another radio's frames to the same speech (`c2ref match 50/50`
  in QEMU).
- **A DSP reset, any cause**: every hello reply (a bring-up's, the restart
  after a `dspfw` update, or the DSP's own) runs `reapply()`, which sends
  again all this main had set: stock's parameter blocks, a PCM stream from
  its arming (the 0x01 flags), the mic, the M17 mode with its polarity,
  level and band. The main sends no 0x14 gain or `PARAM_PCM_START`: the
  DSP's defaults hold. `dsp` shows `setup hellos= reapplied= flags= m17
  enters=`; `dsp m17 hello` (tests) feeds a hello reply through the
  receive parser, as a DSP restarting mid-session sends it. Before this
  (2026-12-18), a hello outside a bring-up left the main believing the DSP
  was still in its M17 mode, and a stream's player unarmed.
- **A received call** (`dsp m17`, the `m17 rtx call` line, kept from a lock
  until the next): `frames` decoded, valid `lsfs`, `streams`, of those the
  `lich` decoded and the payload accepted (`ok`), the last accepted `fn`,
  Codec 2 frames handed to the decoder (`voice`), the voice path (`audio`:
  0 not yet, 1 CAN or destination gated, 2 speaker refused, 3 no decoder,
  4 decoding), the rtx state (`op`: 1 RX) and its reconfigurations (`cfg`).
  `dsp`'s `peak` is the loudest sample the decoder wrote since the speaker
  stream opened: silence or speech. Tests: `dsp m17 fake [off]` takes the
  link as the id5100-dsp's with no DSP behind it (QEMU), `J <hex>` queues
  an `OP_RX_SYMBOLS` payload and `J go` hands the queue to the receiver a
  frame every 40 ms (`tests/integration/data/id5100_m17_call.txt`, from
  id5100-dsp's `make m17-voice-loop`).

`-Did5100_m17=true` builds the M17 mode (`CONFIG_M17`,
`CONFIG_M17_REMOTE_MODEM`); voice needs `-Did5100_voice=true`
(`CONFIG_M17_RX_VOICE`), transmit `-Did5100_m17_tx=true` as well. Without
the mode the console is the modem's only user.

## Sampled audio: the PCM player and the mic (protocol 0.6)

The id5100-dsp firmware takes Icom's 0x17 player frames from its protocol
0.6 (its `docs/protocol.md`), so the stock-shaped player here runs on both
firmwares: `0x01` C9.3 on, C9.0 the channel, CA.4 start; `A5 17 id seq
<80 x s16 LE> FF` every 10 ms of sound. Differences with ours:

- **Flow control** is DSP_DEMP (P46, `dsp-hardware.md`: GP17), which M17
  transmit leaves alone; Icom's firmware and ours outside M17 mode drive
  P47 the same way.
- **The DSP mixes** the player into whatever its mode plays, so beeps and
  voice sound over M17 receive.
- **The speaker** is the rtx receiver's band at the stream's start: C9.0 and
  that band's DASEL (`Id5100Radio.cpp`); the other band's receiver plays on,
  as IC111 sums both into the M61545.

What feeds it, mixed sample by sample with saturation:
- **tones** (beeps), timed as before (`dspHost_toneEvent`);
- **voice**: an 80 ms FIFO the speaker's audio stream writes into
  (`audio_ID5100.cpp`, `dspHost_voiceWrite`, blocking at the stream's pace).
  The stream starts once 40 ms wait; a frame waits for its samples unless
  it is due within 30 ms, then silence fills (counted as voice gaps).

The **mic** is `PARAM_MIC`: the DSP sends the SC-1445 TX ADC, decimated to
8 kHz, as `A6 18 flags id seq <80 x s16 LE> FF`; the RXI3 interrupt puts it
in a 256 ms FIFO the mic's audio stream reads. DSP_REQ now starts a filler
burst from its interrupt when the link is idle: 100 mic frames a second
could not wait for the 10 ms poll.

With `-Did5100_voice=true` the main runs Codec 2 (core/audio_codec.c) on
these streams: M17 voice both ways, and the voice prompts, whose Codec 2
frames the head sends over `ID5100_PORT_VOICE` (`voice_link.h`,
`voice_main.c`; the head's `codec_link.c` stands in for its codec). Codec 2
needs the CPU at 98.304 MHz (`bsp.cpp`): ICLK x8, PCLK and BCLK unchanged;
`fastmath_rx.c` puts its square roots on the FPU.

## M17 transmit: the DV path

`Radio::transmit(hz, dv)` keys as stock keys DV (mode 5): SUB reg 0x18
bit 1 (MAIN_DASEL: the modulator takes the SC-1445 TX DAC), SC-1445 reg 1 =
0x63 and reg 2 = 0x37 (FM: 0x60, 0x36), reg 6 / 7 from the DV calibration
(cal 0x0B8 / 0x0D8, stock FUN_fff663cd / fff6660d's DV branches, the FM
line and trims), no CTCSS, and Low power until deviation and spectrum are
measured. Only in the amateur bands (`txAllowed()`).

**The bits.** The RX610 is OpenRTX's first big-endian CPU. Until
`Datatypes.hpp`'s `bigEndian16()` and the bit fields' big-endian order, the
M17 frame code assumed a little-endian one, so this main sent LSFs with the
wrong CRC, type and callsigns and decoded none (the bench's `lsf=0` with
every frame delivered, 2026-12-18). `m17bits` encodes a fixed transmission
and decodes it back: its CRC-32 equals the little-endian host's
(`tests/unit/id5100_m17_bits.cpp`, checked in QEMU); `m17bits soft` the
same frames as graded soft symbols, as the DSP sends them. A call of the
DSP's own symbols decodes in QEMU (2026-12-18): LSF, 24 stream frames with
LICH and payload, the decoder started.

The deviation is the SC-1445's DV gain times the DSP's TX DAC level of a
+3 symbol (`dsp m17 level`, 16384 from this main). Stock's DV calibration
is for D-STAR's GMSK, about +-1.05 kHz; M17's outer symbols are +-2.4 kHz.
The bench measured 346 Hz outer at level 8192 and reg 6 = 89 (446 MHz), and
the DAC clips above about 22,000 (M17's shaped symbols peak at 1.46 times
the level). So a DV key-up for M17 writes reg 6 = the DV calibration's value
times a scale (`DV_SCALE_M17_Q8`, `dsp m17 dev [q8]` to trim it), clamped
to the register's 255; reg 7, the two-point balance, stays the
calibration's (stock's FM-N set halves reg 6 and keeps reg 7). `txd` shows
the reg 6 / 7 of the last key-up. Each M17 key-up sends the DSP the level
that gives 2400 Hz outer (`radioId5100_m17Level()`), from the outer
deviation at level 16384 and reg 6 = 255 per band: the EEPROM's DV record
(`store_dvCalRead()`, set by `dsp m17 devcal <measured Hz>` after a
`txtest`), or the bench's UHF 1971 Hz; at most 21000. `dsp m17 level <n>`
overrides it until `dsp m17 level 0`. `freq <hz>` tunes the selected
tuner, RX and TX, as the head would. The bench sets the product:
`dsp m17 txtest [ms]` keys the DV path on the tuner's TX frequency with M17
preamble, a 2.4 kHz tone of sqrt(2) times the outer deviation (M17:
2400 Hz outer, a 3394 Hz tone).

## DMR, P25 and D-STAR: the symbol modem of the modem engine

With the multimode firmware (id5100-dsp e1977ec on, and `dsp-next`'s protocol 0.7) the DSP runs
the physical layers of DMR (mode 5), P25 (6) and D-STAR (7): it filters, times and slices the band's
discriminator and sends every symbol as int8 soft values (outer at +-96) in `77` messages, a DMR
slot, 144 P25 symbols or a D-STAR frame each, with the syncword found, a break at a new lock and
an end when it goes. `dsp_phy.c` queues them for the rtx thread and turns them into the
`softSymbol`s of `interfaces/symbolmodem.h`; `symbolModem_get()` hands that source, and a sink of
`67` frames, to the modes of the modem engine (P25, D-STAR) and to DMR's symbol baseband
(`dmr_symbols.cpp`). The frame layers (sync search, NID and unit lengths, slots, FEC) stay on the
main, as on the CS7000-PLUS line.

- The physical layer is picked by the stream the mode states (`dspPhy_modeOf()`): 4800 symbols/s,
  4 levels at 1944 Hz (DMR) or 1800 Hz (P25), 2 Gaussian levels (D-STAR). M17 keeps `71`/`62`.
- It demodulates the rtx's receiver (`dspHost_setRxBand()`), with the polarity found from the
  syncwords (param 20 = 3), and comes back after a DSP reset, as M17 does.
- A DSP without it (the voice firmware's 0.6, stock) NAKs the mode: `phy` shows `refused 1` and
  the mode hears nothing. No DSP: `avail 0`.
- Protocol 0.7's status (130 bytes) keeps 0.6's voice fields at 46-65 and adds sections
  `[id][len]` from byte 66: PHY (2), vocoder (3), FSK (4). `dspM17_parseStatus()` finds each by
  its id and reads only within its length, so a section may grow or move; `dsp m17 st` prints
  them.
- Transmit only with `-Did5100_digital_tx` (the DV path, amateur bands, Low): `67` frames of up
  to 192 symbols, flow on DSP_REMP as `62`; a refused frame ends the transmission. They key with
  reg 6 at its clamp (`DV_SCALE_FULL_Q8`) and set each mode's outer deviation (DMR 1944, P25 1800,
  D-STAR 1200 Hz) with the DSP's TX level at the key-up, from the DV deviation calibration as
  M17's (`radioId5100_dvLevel()`, `dsp m17 devcal`); M17's `dsp m17 dev` scale stays M17's.
- The console's `phy` shows the state, `call` the last call heard as the head gets it.

## Voice of P25 and D-STAR: the DSP's vocoders

`dsp_vocoder.c` makes the DSP's codecs `vocoder_ops` providers: IMBE for P25, AMBE (the owner's
overlay) for D-STAR. The frame layers stay on the main: OpMode_P25 and OpMode_DSTAR take the
voice frames out of the PHY's symbols and put them into the frames they send, as on any radio.
How the speech moves depends on the DSP's protocol:

- **0.7 (`dsp-next`): routed on the DSP** (`vocoder_ops.routeStart()`). Receiving, the main sends
  each frame as `82` and the DSP decodes it into its own speaker player (`VOC_CF_SPEAKER`, on
  the receiving band's speaker, `VOC_CF_CHAN_B` for B); `dspHost_vocSpeaker()` keeps the band's
  speaker switched to the DSP and the beeps from switching the player off. Transmitting, the
  DSP encodes the mic by itself (`VOC_CF_MIC`) and sends each frame as `89`; the main frames it
  (P25 LDUs, D-STAR voice frames with slow data) and sends the symbols as `67`. The main moves
  9 or 11 bytes per 20 ms, no samples.
- **Before 0.7, or a DSP that leaves the flags off:** the main carries the samples: `82` out,
  two `8A` halves back, into the speaker stream (the `17` player), and the mic's `18` frames
  through `81` halves to `89`.

The firmware's `VOC_CF_TX` (it frames D-STAR voice into its own TX queue) is not used: the
main's OpMode_DSTAR builds every frame, slow data included, the same way on every radio.

## The DSP's boot flash

`dspfw` writes a new id5100-dsp Image B through Icom's Image A, over this
link (dsp_update.md). While a session runs the poll only services DSP_REQ,
and Image A's `02 C1` / `02 CE` replies are latched for it. The hello's two
strings are kept: they tell ours (protocol 0.4 on can return to Image A),
Icom's application and Image A itself (`0.01-000`, no marker) apart.

## APRS: the AFSK1200 packet modem (protocol 0.8)

With `-Did5100_aprs=true` the DSP's `MODE_AFSK` (14) is the target's frame modem
(`interfaces/framemodem.h`, `CONFIG_FRAME_MODEM`): the DSP demodulates Bell 202, deframes HDLC
and checks the FCS; OpMode_APRS on the main runs the AX.25 link layer (channel access, the
digipeater's rules), and the head runs the APRS station (core/peer's packet port, port 0x15):
the inbox, the acks and retries, the stations heard, the beacon from the head's GPS.

- **Receive**: `72` messages, `[band][flags][level][len][AX.25 without FCS]`, the parts of a
  long frame put back together per band (`dsp_afsk.c`), three frames held. The mode's band
  follows the rtx's receiver (`PARAM_AFSK_BANDS`); the **data band** adds the other one: the
  other tuner set to APRS is heard in the background while the rtx runs a mode that leaves
  the DSP free (FM), its frames forwarded to the head (`peer_packetForward()`), its speaker
  off for the packets. M17 and the PHY modes take the DSP back.
- **Carrier**: the DCD bits of the `STS_AFSK` status section; the DSP's periodic status
  (`PARAM_STATUS_MS`) runs at 100 ms while the mode does, a DCD older than 400 ms is no
  carrier. The channel access waits on it (p 63/256 per 100 ms, at most 5 s).
- **Transmit** (with `id5100_tx` only): the radio keys first (`radio_enableTx()`: the DV path
  as a data carrier, the mic off, no CTCSS, Low, amateur bands only, reg 6 at its clamp,
  `PARAM_AFSK_LEVEL` for 3 kHz peak of the stronger tone from the DV deviation calibration,
  at most 29500), then the frame as `65` parts, flow on DSP_REMP; `78` (OP_TX_DONE) ends it
  and the radio unkeys; a NAK or no end within the frame's airtime plus a second unkeys too.
- **Console**: `aprs` (state, counters, the packet port's), `aprs tx` (the last frame handed
  to the DSP, hex), `mode aprs`. Tests: `dsp m17 fake 8` (a protocol 0.8 DSP faked),
  `K <hex>` (an `OP_RX_FRAME` payload), `K done [reason]` (an `OP_TX_DONE`).
- The APRS settings live on this unit as an "APRS" record (store.h, `KIND_APRS`).

## What is open

- The announcer **level rides no link message yet** — the head's beep
  volume setting stays on the head; the beep plays at the stock default
  (index 7, 0 dB) until a link field carries the level.
- Deviation and spectrum of M17 transmit, the DV level and polarity
  (`dsp m17 pol tx`), are for the bench; so is Codec 2's real load
  (`c2bench`).
- QEMU has no C5517 model: the suite (51/51, both builds) proves only
  the degrade path — every DSP register read returns nothing and the
  radio boots and receives unaffected.

## Bench checks (the M1 runbook's step 4)

1. `dsp` — present true means the hello was answered after the bring-up.
2. `beep 5` — the clip at mid level; the first audio through the link.
3. `beep 0` .. `beep 9` — the level ladder (-7..+2 dB).
