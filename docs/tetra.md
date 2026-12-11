# TETRA

OpenRTX receives TETRA voice and short data, in trunked mode (TMO, the
downlink of a cell) and in direct mode (DMO), on the Linux emulator, on
the CS7000-PLUS and, built with `-DC62_TETRA=ON`, on the Retevis C62
([TETRA on the C62](#tetra-on-the-c62)). The Linux emulator also
transmits: in direct mode by the rules of the channel, and in trunked
mode as a mobile that registers, attaches its group, calls, talks and
sends short data. No radio transmits TETRA: the reasons are in
[Transmitting](#transmitting).

Everything below was proven on the host only, with synthetic signals taken
through a model of the CS7000-PLUS receive path, against other emulators
and against a scripted base station. **No radio has received TETRA with
this code yet, and it has never met a real network or a real TETRA
radio**; the first bench session is described in
[tetra_calibration.md](tetra_calibration.md). This is not the whole
standard: [What is done, and how far](#what-is-done-and-how-far) lists
each feature with its state.

The protocol stack is [libtetra](https://github.com/sp5wwp/libtetra)
and the speech codec is [OpenACELP](https://github.com/sp5wwp/OpenACELP),
both by Wojciech Kaczmarski SP5WWP, GPL-3.0-or-later, pulled in as meson wrap
subprojects at a pinned commit. The encryption sources of libtetra are not
built.

## Layout

| Piece | Where |
|---|---|
| pi/4-DQPSK demodulator behind an FM detector | `openrtx/src/protocols/modem/DqpskDemodulator.cpp`, `MlseDetector.cpp`, `DiffPhaseFrontEnd.cpp` |
| Calibration of a receive path | `openrtx/include/calibration/calibInfo_DQPSK.h`, `platform/drivers/baseband/dqpsk_cal_AK2365A.c` (measured on a CS7000-PLUS), `dqpsk_cal_AK2365A_model.c` (emulator and tests), `dqpsk_cal_BK4819.c` and `dqpsk_cal_BK4819_model.c` (C62, both a model) |
| Receiver: demodulator and libtetra | `openrtx/src/protocols/TETRA/Receiver.cpp` |
| Speech: OpenACELP and the audio streams | `openrtx/src/protocols/TETRA/Speech.cpp` |
| Messages for the inbox | `openrtx/src/protocols/TETRA/MessageSource.c` |
| Operating mode | `openrtx/src/rtx/OpMode_TETRA.cpp` |
| pi/4-DQPSK modulator | `openrtx/src/protocols/modem/DqpskModulator.cpp` |
| Direct mode station: who may send in which slot | `openrtx/src/protocols/TETRA/DirectStation.cpp` |
| Trunked mobile: messages, procedures, bursts in time with the downlink | `openrtx/src/protocols/TETRA/MobileUplink.cpp`, `Mobile.cpp`, `MobileTransmitter.cpp` |
| Settings page | `openrtx/src/ui/views/TetraView.cpp` |
| Signal and channel model for the tests | `tests/platform/TetraSignal.cpp`, `DqpskChannel.cpp` |
| Scripted base station, and a channel between emulators | `tests/platform/tetra_swmi.cpp`, `tetra_air.cpp` |

A target gets the mode with `CONFIG_TETRA`, a calibration for its receive
path, and a radio driver that hands the FM detector's output to the
baseband stream at 48 kHz through its widest IF filter. `CONFIG_TETRA_TX`
adds transmission, for a target whose driver can modulate the signal.

## Receiving

The radio has no I/Q receiver, so the pi/4-DQPSK signal is taken from the FM
discriminator: its output is the phase change of the carrier, which is what
a differential modulation carries. The IF filter of the AK2365A (+-7.5 kHz at
its widest) is narrower than the 18 kHz signal and smears each symbol over
its neighbours; the demodulator undoes this with a table of what the path
does to each run of five symbols, and a sequence detector over it.
That table is the calibration. The radio's is measured on a CS7000-PLUS
([tetra_calibration.md](tetra_calibration.md)); the emulator and the tests
have one made from a model of it. While a signal is followed the table
adapts to it; what it learnt is dropped when the signal is lost, and when
nothing decodes for a second and a half, since noise and a signal followed
at a wrong timing teach it wrong. In direct mode what it learnt carries
from burst to burst, across the pauses of the channel: a transmitter
that differs from the calibration, such as one keyed on and off without
following the amplitude of the signal, takes many bursts to learn, and
the first bursts after a pause, which set up a call or carry a message,
cannot wait for it. It goes back to the calibration after 36 bursts in a
row that did not decode. Without a signal the demodulator gives
bits of no value, so that the time of the layers above goes on: a cell that
went away is declared lost after some three seconds.

A carrier offset shows as a constant at the detector's output, next to the
detector's own bias. The demodulator measures both together and follows up
to +-500 Hz of offset, using tables made for the centre and for both ends
of that range. The PLL is not trimmed.

What the mode does with the signal:

- **Trunked mode**: it synchronises to the main carrier, shows the cell
  (country code, network code, colour code), and follows a group or
  individual call set up for one of its identities to the traffic channel
  and back. Its groups are the talkgroup of the settings, the four of the
  scan list, and the one the cell assigns to it (DGNA) while it is
  assigned. With *All Calls* set it follows every call, and plays the
  traffic of a call whose set-up it did not hear.
- **Cell reselection**: the main carriers of the cells the network
  broadcast names are kept. When the cell is not heard for five seconds
  the next of them is tuned, and the cell left takes its place in the
  list. There is no ranking by level: a neighbour is only tried once the
  cell is gone.
- **Direct mode**: it hears the calls and messages on the channel.
- **Speech** in the clear is decoded and played. An encrypted call is shown
  and stays silent, as does a data call. A call of emergency priority is
  tagged on the tuner.
- **Status and text messages** for the radio or its group go to the inbox,
  with their sender. User defined data of 16, 32 or 64 bits (types 1 to 3)
  goes there as hexadecimal. A text that is longer than one message
  (concatenated SDS-TL) is not put together: libtetra does not read the
  header that says so.
- **Positions** put their sender in the station list: LIP short location
  reports, and the NMEA sentences of the location system (RMC, GGA, GLL).

Settings, under Menu > Settings > TETRA: *Radio ID* (the ISSI), *Talkgroup*
or the unit to call, *Call Type*, *Direct Mode* (off: trunked), *All Calls*,
*MCC* and *MNC* of the radio's own network, and *Scan 1* to *Scan 4*, the
groups heard besides the talkgroup (0: not used). The destination picker
offers the talkgroup, the scan groups and the stations heard. A memory
channel keeps the mode and the frequencies, as for DMR and P25; the TETRA
parameters are those of the settings, not of the channel. On the tuner, MONI+5 steps the
mode to TETRA.

Over CAT, `ZM06;` selects TETRA and `ZA` carries the settings in one
record: identity (8 digits), destination (8), country code (4), network
code (5), then one digit each for direct mode, individual calls and all
calls. `ZJ<n>;` reads entry n (1 to 4) of the scan list and
`ZJ<n><group, 8 digits>;` sets it. In a firmware built with
`-Dcat_debug=true`:

| Command | Answer |
|---|---|
| `ZZTS;` | flags (synchronised, cell known, call heard, group, encrypted, traffic: a traffic carrier followed or traffic heard on the one of the cell, emergency), country code, network code, colour code, talker, called party, carrier offset in Hz; all but the flags in hexadecimal |
| `ZZFQ;` | receive and transmit carriers the radio is tuned to, in Hz, hexadecimal: the traffic carrier while a call is followed, where `FA` still reads the control carrier |
| `ZZTC;` | blocks with a good checksum, acquisitions, residual of the detector, mean of the baseband in Hz, less the one of the calibration |
| `ZZTA;` | traffic slots, speech frames with bad parity, frames played, frames concealed, messages, changes of carrier |
| `ZZTL;` | blocks good then bad of each logical channel of a downlink: synchronisation block, half slot signalling, full slot signalling, access assignment; in direct mode the same of the channel, the access assignment staying at zero |
| `ZZTD;` | layer 3 messages received, protocol and type of the last, call events, the last one plus one, and three flags: speech thread runs, speaker path held, speech decoder did not start |
| `ZZBB n;` | start a recording of n samples (hexadecimal) of the baseband, the same in every soft modem mode; `ZZBB;` tells how far it is and the sample rate; `ZZBB offset count;` reads samples back |
| `ZZTM;` | the station that transmits: four digits (state, what became of the last text, group attached, talking), the call identifier, bursts sent, speech frames sent, texts reported as delivered, and the group the cell assigned; in direct mode the state and delivery are those of `TETRA::DirectStation` and the requests for the channel take the place of the call identifier |
| `ZZTH;` | leave the call on a cell, or refuse the one that rings |
| `ZZTP n;` | priority of the calls made in direct mode, 0 normal to 3 emergency |

## Transmitting

Transmission is written for both modes and runs on the Linux emulator. No
radio transmits TETRA: on the CS7000-PLUS the PTT gives the reject tone in
this mode and the radio driver never keys the PA
(`platform/drivers/baseband/radio_CS7000.cpp`, `radio_enableTx()`). The
mode transmits where the build sets `CONFIG_TETRA_TX`, which only the
emulator does.

### What the transmit side is made of

| Piece | Where | State |
|---|---|---|
| pi/4-DQPSK modulator: root raised cosine pulses at 144, 72 or 48 kHz, as I/Q or as the frequency and amplitude of the signal | `openrtx/src/protocols/modem/DqpskModulator.cpp` | proven on the host |
| Direct mode station: the slots a station may use and what it sends in them (EN 300 396-3) | `openrtx/src/protocols/TETRA/DirectStation.cpp`, over the slot builders of libtetra | proven on the host and between emulators |
| ACELP encoder on the microphone | `openrtx/src/protocols/TETRA/Speech.cpp` | proven on the emulator |
| Messages of a trunked mobile on the uplink | `openrtx/src/protocols/TETRA/MobileUplink.cpp` | proven on the host |
| Procedures of a trunked mobile, its acknowledged link and random access | `openrtx/src/protocols/TETRA/Mobile.cpp` | proven on the host and against a scripted base station |
| Uplink bursts in the slots of the downlink | `openrtx/src/protocols/TETRA/MobileTransmitter.cpp` | proven against a scripted base station |
| Both in the operating mode: PTT, speech, status and text from the composer | `openrtx/src/rtx/OpMode_TETRA.cpp` | proven on the emulator |

The mode never stops receiving. A burst is decided three slots ahead of
the samples received and handed to the modulator with the sample it
starts at, so what is sent keeps the slot timing of what is heard. The
emulator writes each burst with that sample count to
`/tmp/tetra_uplink.raw`, between records that tell how far its receiver
is. Its microphone is `/tmp/mic.raw`, 16 bit samples at 8 kHz.

### Direct mode

`TETRA::DirectStation` follows the channel through the messages libtetra
reports and is one of: idle on a free channel, master of a call, listener
of one, or waiting through the reservation after an over.

- **A call on a free channel**: the PTT sets the call up, sends the
  microphone as ACELP speech, and ends the over at the release. The
  channel then stays reserved for the group, and whoever of the call
  presses the PTT next asks the last master for the changeover, in the
  slots meant for requests, and talks once it is given.
- **A call in progress**: the slot and frame numbering come from the
  master heard, so a station that joins late answers in time with it.
- **Pre-emption**: a station whose priority is higher than that of the
  call asks the master to give way, and takes the channel when it does.
  The priority of the calls made is set over CAT (`ZZTP`); there is no
  setting for it on the screen.
- **Presence signals** of a repeater or gateway keep the PTT refused
  while they report the channel as busy.
- **Short data**: a status or a text to a unit is acknowledged by it and
  repeated if it is not; to a group it is sent without. The inbox of the
  sender shows the delivery.

`scripts/tetra_emu_check.py` runs two emulators on one channel
(`tetra_air` renders to each what the others send, in step with their
sample counts): they alternate overs in a call, one pre-empts the other
with an emergency call, and a text is delivered with its acknowledgement.
In the last run: 124 and 140 bursts, none off the slot grid, none
colliding, no speech frame lost. A single emulator is also heard through
the model of the CS7000-PLUS receive path, with a transmitter whose
amplitude follows the signal and with one only keyed on and off around
each burst.

What direct mode does not do, and a real radio may mind:

- No linearisation frames, and the map of the frames open to requests is
  not read: requests go in the frames the standard gives by default.
- A request to change the timing is refused and never made.
- A changeover is not asked for while another station talks; the PTT is
  refused then, unless the priority allows pre-emption.
- Short data is only sent on a free channel, and a request to pre-empt is
  not answered while it goes out.
- No random wait before a set-up after the channel frees.
- An individual call is set up without first checking that the unit is
  there, and incomplete short data is not negatively acknowledged.
- No repeater or gateway operation of its own.

### Why the CS7000-PLUS cannot transmit TETRA

TETRA is a linear modulation: the carrier's amplitude changes with the
data, and the adjacent channel limits of the standard assume it. The test
above shows that a keyed, constant-envelope transmitter is still decoded
by this receiver, and the study below that libtetra's own coherent
demodulator takes it too. So the amplitude is not what stops this radio.
Its frequency modulator is.

The path a soft modem uses on this radio, which M17 and P25 transmit
through:

1. The MCU's DAC, channel 2, is the `SINK_RTX` audio device
   (`platform/drivers/audio/audio_CS7000.cpp`, the output device table).
2. It feeds the LineIn1 input of the HR_C6000, selected with
   `C6000.startAnalogTx(TxAudioSource::LINE_IN, FmConfig::BW_25kHz)`
   (`platform/drivers/baseband/radio_CS7000.cpp`, `radio_enableTx()`).
3. Inside the HR_C6000 the signal goes through the FM transmit chain of
   its datasheet (section 6.1, "FM send", pages 52 to 54): the codec's
   ADC, compression and emphasis when enabled, the limiter of register
   0x3F, a channel low-pass filter of 2.55 kHz or 3 kHz selected by
   register 0x34, then the FM modulator, whose two outputs drive the two
   modulation points of the VCO with the magnitudes of registers 0x45 and
   0x46 (`platform/drivers/baseband/HR_Cx000.h`, from the calibration).
4. The other DAC channel sets the PA power (`APC_TV` in the pin map).
   Nothing the MCU drives reaches the VCO except through the HR_C6000.

Three things in that chain each stop a TETRA signal:

| Limit | Value | TETRA needs | Source |
|---|---|---|---|
| Channel low-pass filter of the FM transmit chain | 2.55 or 3 kHz | flat to about 12 kHz | datasheet section 6.1; no register found that bypasses it |
| Sampling of the chain: the codec runs at 8 kHz | 4 kHz at most | 12 kHz | datasheet, I2S and codec sections ("LRCK must be 8 kHz") |
| Deviation after the limiter | 2.24 kHz with 0x04, 4.26 kHz with 0x08 in register 0x3F, measured on a CS7000-PLUS | 13.4 kHz peak | `platform/drivers/baseband/HR_C6000_CS7000.cpp`, `FM_LIMIT_12P5` and `FM_LIMIT_25` |

The deviation alone might be raised: register 0x3F is eight bits wide,
its two measured points are about in proportion, and the deviation
coefficient of register 0x35 and the two-point magnitudes scale it as
well. Nobody measured values above 0x08, and it would not help: the
bandwidth cannot be changed, and a pi/4-DQPSK phase trajectory through a
3 kHz low pass is not decoded at all (table below). The datasheet is the
translated one in OpenRTX-external-docs, linked from
`HR_C6000_CS7000.cpp`.

The study behind those needs, on the host, with libtetra's coherent
demodulator and 722 blocks in the test signal:

| Signal | Error vector | Blocks decoded | Notes |
|---|---|---|---|
| Linear pi/4-DQPSK, the reference | 0.5 % | 722 / 722 | |
| Its phase alone, at constant amplitude | 19 % | 722 / 722 | peak deviation 54 kHz |
| Frequency pulse one symbol long | 31.5 % | 722 / 722 | deviation 6.2 kHz rms, 13.4 kHz peak; -14.7 dB of the power outside +-12.5 kHz, -19.5 dB in the next channel |
| Frequency pulse two symbols long | | 0 / 722 | |
| The one symbol pulse from a 48 kHz DAC through a 12 kHz low pass | | 551 / 722 | |
| The same through a 6 kHz or 3 kHz low pass | | 0 / 722 | |
| The same with the deviation held to 4.26 kHz | | 0 / 722 | |

The same signals were not tried against osmo-tetra: it is not installed
here, and installing libosmocore was out of scope.

A constant-envelope TETRA signal also splatters: about 1 % of its power
lands in the next channel, where TETRA allows a millionth (-60 dBc). A
radio that transmits TETRA properly needs an I/Q modulator, or a
frequency modulator flat to 12 kHz with 14 kHz of deviation together with
a PA whose power follows the amplitude. For such a radio the work left is
a driver: the mode already produces the frequency and the amplitude.

## Trunked mode, the mobile's side

Receiving a cell needs nothing sent. Taking part in it does: a mobile
registers, attaches its groups, and asks for every call. With an identity
set and direct mode off, the emulator is such a mobile. It was proven
against a base station scripted for the test (`tests/platform/tetra_swmi`:
the test's downlink builder, and libtetra's uplink decoder on the bursts
the emulator sends), never against a real network.

`TETRA::MobileUplink` builds the messages: U-LOCATION UPDATE DEMAND,
U-ATTACH/DETACH GROUP IDENTITY and its acknowledgement, U-SETUP,
U-CONNECT, U-TX DEMAND, U-TX CEASED, U-DISCONNECT, U-STATUS and U-SDS-DATA
with a text or a report in SDS-TL, in the MAC-ACCESS of the control
uplink burst, or in a MAC-ACCESS, MAC-FRAG and MAC-END when they are
longer. libtetra has no mobile side; its uplink decoder, the base
station's view, reads every one of them in the test.

`TETRA::Mobile` runs the procedures over the events of the receiver:
registration when a cell is found and again when it is found after a
loss, group attachment, a call set-up from the PTT, the request to talk
in a call that goes on, the end of a talk, answering or refusing an
individual call, leaving a call, status and text with the delivery report
of SDS-TL, the report of the receipt of a text that asks for one, and the
acknowledgement of a group the cell assigns. Its messages go over the
acknowledged basic link (BL-DATA, answered by BL-ACK and repeated
otherwise), sent by random access with the IMM, WT and Nu the cell
broadcasts in ACCESS-DEFINE, or in the slot the cell grants.

`TETRA::MobileTransmitter` puts them on the air: control uplink bursts
and normal uplink bursts in the slots of the downlink, two slots later,
on the uplink frequency of the cell's system information, and the
microphone as ACELP speech on the traffic channel of a call once the
talk is granted.

The emulator check camps on the scripted cell, registers and attaches its
group, hears a group call, asks for the talk and gets it, talks, sends a
text and gets its delivery report, receives texts and reports the receipt
of the one that asks, hears the calls of a scan group and of a group the
cell assigns and not those of another, shows an emergency call, takes and
makes an individual call, and follows the cell to a neighbour carrier. In
the last run the base station heard 103 bursts, none outside its slot or
off the uplink frequency, and 116 speech frames, none bad.

What a real cell may not accept, or what is missing:

- **The access field of the downlink (AACH)** is not read. Every frame
  is taken as open to random access with the parameters of ACCESS-DEFINE;
  a cell that reserves slots would see accesses where it did not invite
  them.
- **Nothing is sent in frame 18** of a call, and the mobile sends one
  block a frame after a grant.
- **Authentication.** A cell that sends D-AUTHENTICATION DEMAND stops the
  mobile (`Mobile::State::AUTHENTICATION`): the answer needs the TAA1
  algorithms, which are not public. Networks that authenticate their
  mobiles are out of reach until that changes.
- **The grant in D-CONNECT.** libtetra does not report it; a set-up that
  is connected is taken as permission to talk.
- **No linearisation burst.** The emulator has nothing to linearise; a
  radio with a linear PA would need the common linearisation channel.
- **The burst timing** was only calibrated against the channel model of
  the tests, to a sample; nothing says what a real receiver chain adds.
- **Cell selection** has no ranking: one cell, and its neighbours once it
  is lost. No energy saving, no call restoration after a cell change.
- **The assigned group** is followed and shown over CAT only; to talk to
  it the talkgroup has to be set to it.
- **Duplex calls**, and the session of an individual call on the screen:
  an individual call is answered with the PTT and left over CAT
  (`ZZTH`). The hooks for a session are `Mobile::State::RINGING`,
  `answer()` and `hangUp()`, and `OpMode_TETRA::onCall` on the receive
  side; the session code itself is on another branch.
- **Speed.** The emulator takes its baseband at about half of real time
  in these tests; nothing here shows the timing held in real time.

## Processor load

Nothing was measured on a radio. The CS7000-PLUS has an STM32H743 at
400 MHz (`platform/mcu/STM32H7xx/drivers/rcc.cpp`).

The speech codec was counted: built for the Cortex-M7 with the firmware's
flags and run frame by frame in an instruction simulator, over voiced
signals, noise and silence. A frame is 30 ms, 12 million cycles of this
processor; the last column takes one cycle an instruction, which a
Cortex-M7 is near on such code and may miss either way.

| Codec, a frame | Instructions | Of the processor |
|---|---|---|
| ACELP decoder | 0.17 million | 1.4 % |
| ACELP encoder as OpenACELP has it | 3.32 million (worst frame 3.48) | 28 % |
| ACELP encoder with `subprojects/packagefiles/openacelp/encoder_speed.patch` | 2.04 million (worst frame 2.33) | 17 % |

The patch changes nothing of what the encoder produces: 64000 frames of
synthetic signals encode to the same bits with and without it, and
`"TETRA Speech Encoder Test"` holds it to the bits of the unpatched
encoder. It makes the closed-loop pitch search filter each lag from the
lag before it, takes the algebraic codebook search to 32 bits where its
values fit and drops the correlations it never reads, and lets the gain
quantiser leave an entry once it cannot win. The saturating instructions
of the core are not what the encoder spends its time on: its sums are 64
bits wide, which the Cortex-M7 does in one instruction, so the ACLE path
that the compiler of this toolchain (GCC 9.2) lacks was left alone.

Reception was measured on the host and scaled, with a scale from the
instruction count of the sequence detector built for the Cortex-M7,
about 3000 cycles per symbol with its soft output. It is an estimate.
The same scale put the encoder at 70 %, two and a half times what the
count above gives, so these figures are more likely too high than too
low:

| Activity | Host, of real time | Cortex-M7 at 400 MHz, estimate |
|---|---|---|
| Trunked mode, a call received | 0.53 % | 23 % |
| Trunked mode, no signal | 0.44 % | 19 % |
| Direct mode, a call received | 0.91 % | 39 % |
| Direct mode, no signal | 0.34 % | 15 % |

Before the searches were bounded reception did not hold in real time:
with no signal the search for a cell cost ten times what a call costs.
A station that talks while it receives would spend the encoder on top
of a row of this table. Flash: the CS7000-PLUS firmware is 501 KB of
text with the mode in it; the station code that transmits is only linked
where `CONFIG_TETRA_TX` is set.

## TETRA on the C62

The Retevis C62 receives TETRA in a build with `-DC62_TETRA=ON` (off by
default): trunked and direct mode, speech, texts and status, as on the
CS7000-PLUS. It never transmits TETRA: the option builds no modulator, no
station and no speech encoder, and `radio_enableTx()` does nothing in the
mode. **No C62 has run it yet**, and everything about its receive path
below is a model until one is measured.

```bash
west build -b c62 -d build/c62 . -- -DC62_TETRA=ON
```

The C62 build compiles libtetra and OpenACELP from `subprojects/`, as
it does codec2: fetch them with `meson subprojects download libtetra
openacelp` first.

### What exists

| Piece | Where | State |
|---|---|---|
| Wide receive path: BK4819 in 25 kHz mode, both RF filters at 4.5 kHz (`REG_43` = `0x7e28`), RX IF DC filter on, for a mode that asks for more than 12.5 kHz | `radio_C62.cpp`, `bk4819_setRxIfDcFilter()` | as Wojciech Kaczmarski SP5WWP set it on his C62 TETRA receiver (branch `c62/tetra` of `github.com/sp5wwp/OpenRTX`, commits 76b6184 and f0d1b45); untried with this firmware |
| Calibration the radio uses, `dqpskCal_BK4819` | `platform/drivers/baseband/dqpsk_cal_BK4819.c` | **the model's**, until a C62 is measured |
| Model of the receive path | `DqpskChannel::FRONT_BK4819` in `tests/platform/DqpskChannel.cpp` | Butterworth IF of order 6, 6 dB down at +-9 kHz, 4th order low-pass at 20 kHz after the detector, 16 bit codec at 0.4355 Hz per LSB; each value and its source is in the file |
| Its calibration | `dqpsk_cal_BK4819_model.c` | made from the model, as `dqpsk_cal_AK2365A_model.c` is |
| Host tests and tools | `"TETRA C62 Model Test"`, `tetra_baseband -R c62`, `tetra_replay -R c62`, `TETRA_RX_PATH=c62` for the emulator and `scripts/tetra_emu_check.py` | pass |

A mode states the receive path it needs (`OpMode::rxPath()`); TETRA
asks for the 25 kHz channel, and each driver gives it what its chip has
nearest. The AK2365A of the CS7000-PLUS clamps that to its widest filter
and level, as before. The delay of the front end, which places the slots
in time, is part of the calibration (`frontDelay`): 15 samples in the
CS7000-PLUS model, 14 in the C62 model, where 13 to 15 keep the slot
timing of the test to a sample.

### The model against the CS7000-PLUS model

On the host, the same signals through each model, each received with its
own model calibration. The C62 path is wider than the signal, so it
smears the symbols less and the errors are fewer, until the noise it lets
in breaks the FM detector: below about 13 dB Es/N0 it loses the signal
where the narrower CS7000-PLUS path still holds it. Bit errors of a
continuous signal (`tetra_c62_test "[margin]"`, 18000 symbols, one noise
seed; 1.0: not locked):

| Es/N0 | C62 model | CS7000-PLUS model |
|---|---|---|
| 11 dB | 0.93 | 6.6e-2 |
| 12 dB | 0.50 | 5.1e-2 |
| 13 dB | 1.5e-2 | 3.8e-2 |
| 15 dB | 7.3e-3 | 1.9e-2 |
| 17 dB | 3.9e-3 | 8.9e-3 |
| 20 dB | 1.3e-3 | 3.8e-3 |

A trunked call (`tetra_baseband -l -r 3 -n 2`, the end of the call sent
three times) and the direct mode scenario, replayed by
`tetra_replay_model`, one run each:

| | C62 model | CS7000-PLUS model |
|---|---|---|
| Trunked: cell, the set-up and both changes of carrier, every speech frame good | from 12 dB | from 16 dB; the cell and traffic from 10 dB |
| Trunked at 10 dB | nothing | the cell and traffic, not the call's signalling |
| Direct: both calls, all 29 traffic slots | from 13 dB | from 16 dB |

So the model gains about 3 to 4 dB on a signal it can hold, and has the
sharper edge. How much of this a C62 shows depends on the filters of its
BK4819, which nobody has measured: the comparison is of two models.

### Memory

Measured on the build, `-DC62_TETRA=ON` against off: flash 576056 B
against 506744 B, 69312 B more, of which 12288 B are the three tables;
static RAM 104928 B against 104568 B of 256 KB.

While the mode runs it takes from the heap, by the sizes of its
structures for a 32 bit ARM (compiled for a Cortex-M4; the C62's
Cortex-M33 lays them out the same):

| Allocation | Bytes |
|---|---|
| Mode context: receiver, speech queue, baseband input, speech channel decoder, message | 4544 |
| Phase ring of the demodulator | 32768 |
| Table of the sequence detector | 4096 |
| Soft bits | 4246 |
| Trunked receiver of libtetra (direct mode: 7688) | 6976 |
| Burst watch, direct mode only | 6424 |
| Baseband input, two blocks of 1440 samples | 5760 |
| Stack of the speech thread, while a call plays (holds the OpenACELP decoder) | 8192 |
| **Total**, trunked / direct | **66582 / 74742** |

The heap of the C62 is newlib's, the RAM above the static data: about
157 KB with TETRA in (256 KB less 104928 B), less what the rest of the
firmware holds when the mode starts, which was not measured. The mode
needs under half of that; if it does not fit on the radio,
the phase ring is the place to look first, or the PSRAM (`CONFIG_CSK_HEAP`,
300 KB, `csk_malloc()`), which the firmware does not use for this yet.

### On the bench

What a C62 has to show, in order. The C62 has no CAT, so its readouts
are the screen only, and its baseband cannot be recorded by this
firmware: the recordings come from SP5WWP's firmware, whose TETRA mode
uses the same receive path (`REG_43` = `0x7e28`, AF bypass, RX IF DC
filter on) and the same BK4819 and codec gains as this one.

**The signal**, as for the CS7000-PLUS
([tetra_calibration.md](tetra_calibration.md), section 1): a HackRF
through a cable and 60 dB or more of attenuators, never an antenna,

```bash
scripts/tetra_hackrf_signal.py build_linux tmo tmo.cs8 \
    --frequency 433500000 --multiframes 1 --bits tmo.bits
```

**1. A recording.** Build SP5WWP's branch with `-DC62_BASEBAND_DUMP=ON`
(`scripts/c62/README.md` of that branch, section 3), put the radio in its
T mode on the frequency, and record:

```bash
python3 scripts/c62_bbdump.py -p /dev/ttyUSB0 -t 200 -o centre
```

A burst is 10.4 s without gaps at 48 kHz; at 115200 baud it takes about
91 s to send. Check that the `.csv` reads `REG_43` = `7e28` throughout
and that the summary counts no clipped samples. Turn the `.wav` into the
raw samples the tools read:

```bash
python3 -c "import sys,wave; w=wave.open(sys.argv[1]); \
open(sys.argv[2],'wb').write(w.readframes(w.getnframes()))" \
    centre_burst001.wav centre.s16
```

One multiframe played in a loop repeats after 48960 samples; a
recording that does not has lost samples.

**2. Does this receiver take it.** On the host, with the model's
calibration:

```bash
build_linux/tetra_replay -R c62 -a -v centre.s16
```

It should synchronise and show cell 901/9999. If it does not, the
model is far from the radio; go on to the table all the same.

**3. The table**, as in [tetra_calibration.md](tetra_calibration.md),
section 4: `dqpsk_caltable` on `centre.s16` and `tmo.bits`, then the
recordings with the HackRF 500 Hz below and above, against the centre
table. The arrays, `hzPerLsbQ16`, `biasHz`, `burstTaps` and, from the
carrier offset the replay reports against the one played,
`offsetGainQ8`, go into `dqpsk_cal_BK4819.c` in place of the model's;
nothing else changes. `frontDelay` cannot be measured without a
transmitter and stays the model's. Then `tetra_replay -R c62` on each
recording should hold the cell from the first second.

**4. Reception on the radio.** Flash this firmware built with
`-DC62_TETRA=ON` and the new table, select the TETRA mode and set the
identity, group and network in Menu > Settings > TETRA. With the `call` signal of
tetra_calibration.md the tuner should show the cell, the call to 5000
and its end, the speaker play it, and the inbox get the text and the
status. Lower the level until the cell goes, and compare with the
CS7000-PLUS at the same level: by the models the C62 holds a call to a
lower level and then drops it sooner.

## What is done, and how far

| Feature | State | Proven by, or why not |
|---|---|---|
| Trunked: synchronise, show the cell | proven on the host | receiver test, emulator check |
| Trunked: follow a group or individual call to its traffic channel | proven on the host | receiver test, emulator check |
| Direct mode: hear calls | proven on the host | receiver test, emulator check |
| Clear speech played | proven on the host | emulator check |
| Late entry into a call | built | libtetra reports it, the mode takes it; no test of its own |
| End of a call sent again (a base station may repeat what it sends a group: EN 300 392-2 V3.8.1, clause 22.2.1.2, up to N.253 = 5 repeats in annex A; the basic link does not suppress duplicates, clause 22.3.2.4.2) taken as one end | proven on the host | receiver test |
| Status and text received, into the inbox | proven on the host | receiver test, emulator check |
| Positions (LIP short reports) into the station list | proven on the host | receiver test |
| Encrypted and data calls shown, silent | proven on the host | receiver test |
| Emergency call tagged on the tuner | proven on the emulator | emulator check, on a cell and in direct mode |
| Scan list: four more groups, in the settings, over CAT and in the picker | proven on the emulator | emulator check, CAT test, picker test, e2e screen |
| Group assigned by the cell (DGNA) followed and acknowledged | proven on the emulator | mobile test, emulator check; shown over CAT only |
| Cell left for a neighbour when it is lost | proven on the emulator | emulator check; no ranking by level |
| Receipt of a text reported when asked | proven on the emulator | mobile test, emulator check |
| User defined data types 1 to 3 into the inbox, NMEA positions into the station list | built | no test signal of their own |
| Concatenated texts | not done | libtetra does not read the user data header |
| Reception on a CS7000-PLUS | built | never run on a radio |
| Direct mode: PTT, call set-up, speech, status and text | proven on the emulator | emulator check, transmitter test |
| Direct mode: timing from the master heard, reservation and changeover, pre-emption, presence signals, acknowledged short data | proven on the host and between emulators | station test; overs, pre-emption and an acknowledged text also in the emulator check with two emulators, presence signals in the station test only |
| Direct mode: linearisation, timing change, randomised set-up, repeater or gateway | not done | see Transmitting |
| Transmission on a CS7000-PLUS | refused | its modulator cannot make the signal |
| Trunked mobile: messages, acknowledged link, random access by ACCESS-DEFINE | proven on the host | mobile uplink test, mobile test |
| Trunked mobile: registration, attachment, group and individual calls both ways, talk requests, speech both ways, text, delivery report | proven on the emulator | emulator check against the scripted base station; a status sent on a cell in the mobile test only |
| Trunked mobile against a real network | not done | never tried; see what a real cell may not accept |
| Authentication | not done | needs the TAA1 algorithms |
| Encryption, air interface or end to end | not done | out of scope: detected and shown only |
| Individual call session on the screen | not done | hooks named above; session code is on another branch |
| TETRA in the codeplug's channels | built | a channel keeps the mode and its frequencies, as for DMR and P25; the TETRA parameters are radio-wide settings |
| Call priority, hang-up and the assigned group on the screen | not done | over CAT only |
| Circuit data, packet data | not done | |
| Trimming the PLL from the carrier offset | not done | |
| Reception on a C62 (`-DC62_TETRA=ON`) | built | never run on a radio; its calibration is a model, see [TETRA on the C62](#tetra-on-the-c62) |
| Targets other than the emulator, the CS7000-PLUS and the C62 | not done | |

## Tests

| What | Test |
|---|---|
| Demodulator behind the model of the receive path: sensitivity, carrier offsets, bias, bursts | `meson test -C build_linux "DQPSK Demodulator Test"` |
| Modulator: symbols recovered, adjacent channel power, frequency output, burst edges | `"DQPSK Modulator Test"` |
| Receiver: cell, calls, traffic channel changes, speech frames, messages, direct mode; a call of a voice made by `tests/platform/TetraVoice.cpp`, received in real time and played through the speech decoder, is what OpenACELP makes of the frames heard, with nothing missing or repeated; the end of a call sent three times is one end | `"TETRA Receiver Test"` |
| Direct mode slots sent are received, as bits and through the modulator in three forms | `"TETRA Direct Mode Transmitter Test"` |
| Stations of a direct mode channel: overs, late entry, pre-emption, presence, acknowledged data | `"TETRA Direct Mode Station Test"` |
| The speech encoder gives the bits of the unpatched one | `"TETRA Speech Encoder Test"` |
| Messages of a trunked mobile, read by libtetra's uplink decoder | `"TETRA Mobile Uplink Test"` |
| Procedures of a trunked mobile against a scripted base station | `"TETRA Mobile Test"` |
| CAT commands and settings | `"CAT Test"`, `"CAT Debug Test"`, `"Settings Layout Test"` |
| The whole mode in the emulator: reception, audio, inbox, recording, a cell of one carrier, a lone transmitter, two emulators on a direct mode channel (`tetra_air`), a mobile on a scripted cell (`tetra_swmi`), with a call whose release is lost | `scripts/tetra_emu_check.py build_linux <work dir>` (emulator built with `-Dcat_debug=true`; the work dir outside `/tmp`, which the sandbox of each emulator hides) |
| The receiver through the model of the C62: cell, call, speech, slot timing, a weak cell, direct mode, bit errors | `"TETRA C62 Model Test"`; the emulator check with `TETRA_RX_PATH=c62` (reception only) |
| Screens | `tests/e2e/settings_tetra.txt`, `tests/e2e/tuner_dmr_p25.txt` |

The signals are synthetic. Recordings of TETRA networks are not used and
must not be added.
