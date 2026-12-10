# TETRA

OpenRTX receives TETRA voice and short data, in trunked mode (TMO, the
downlink of a cell) and in direct mode (DMO), on the Linux emulator and on
the CS7000-PLUS. The Linux emulator also transmits in direct mode. No radio
transmits TETRA: the reasons are in [Transmitting](#transmitting). The
mobile's side of trunked mode is written as far as its messages and
procedures and is not in the operating mode yet.

Everything below was proven on the host only, with synthetic signals taken
through a model of the CS7000-PLUS receive path. **No radio has received
TETRA with this code yet**; the first bench session is described in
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
| Calibration of a receive path | `openrtx/include/calibration/calibInfo_DQPSK.h`, `platform/drivers/baseband/dqpsk_cal_AK2365A.c` |
| Receiver: demodulator and libtetra | `openrtx/src/protocols/TETRA/Receiver.cpp` |
| Speech: OpenACELP and the audio streams | `openrtx/src/protocols/TETRA/Speech.cpp` |
| Messages for the inbox | `openrtx/src/protocols/TETRA/MessageSource.c` |
| Operating mode | `openrtx/src/rtx/OpMode_TETRA.cpp` |
| pi/4-DQPSK modulator | `openrtx/src/protocols/modem/DqpskModulator.cpp` |
| Direct mode transmit side | `openrtx/src/protocols/TETRA/DirectTransmitter.cpp` |
| Trunked mobile: messages and procedures | `openrtx/src/protocols/TETRA/MobileUplink.cpp`, `Mobile.cpp` |
| Settings page | `openrtx/src/ui/views/TetraView.cpp` |
| Signal and channel model for the tests | `tests/platform/TetraSignal.cpp`, `DqpskChannel.cpp` |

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
That table is the calibration. The one in the tree is made from a model of
the CS7000-PLUS, not from a radio.

A carrier offset shows as a constant at the detector's output, next to the
detector's own bias. The demodulator measures both together and follows up
to +-500 Hz of offset, using tables made for the centre and for both ends
of that range. The PLL is not trimmed.

What the mode does with the signal:

- **Trunked mode**: it synchronises to the main carrier, shows the cell
  (country code, network code, colour code), and follows a group or
  individual call set up for one of its identities to the traffic channel
  and back. With *All Calls* set it follows every call.
- **Direct mode**: it hears the calls and messages on the channel.
- **Speech** in the clear is decoded and played. An encrypted call is shown
  and stays silent, as does a data call.
- **Status and text messages** for the radio or its group go to the inbox,
  with their sender. Other short data types are dropped.
- **Positions** (LIP short location reports) put their sender in the
  station list with its position.

Settings, under Menu > Settings > TETRA: *Radio ID* (the ISSI), *Talkgroup*
or the unit to call, *Call Type*, *Direct Mode* (off: trunked), *All Calls*,
*MCC* and *MNC* of the radio's own network. On the tuner, MONI+5 steps the
mode to TETRA.

Over CAT, `ZM06;` selects TETRA and `ZA` carries the settings in one
record: identity (8 digits), destination (8), country code (4), network
code (5), then one digit each for direct mode, individual calls and all
calls. In a firmware built with `-Dcat_debug=true`:

| Command | Answer |
|---|---|
| `ZZTS;` | flags (synchronised, cell known, call heard, group, encrypted, on a traffic channel), country code, network code, colour code, talker, called party, carrier offset in Hz; all but the flags in hexadecimal |
| `ZZTC;` | blocks with a good checksum, acquisitions, residual of the detector, mean of the baseband in Hz |
| `ZZTA;` | traffic slots, speech frames with bad parity, frames played, frames concealed, messages, changes of carrier |
| `ZZTB n;` | start a recording of n samples (hexadecimal) of the baseband; `ZZTB;` tells how far it is; `ZZTB offset count;` reads samples back |

## Transmitting

Direct mode transmission is written and runs on the Linux emulator. No
radio transmits TETRA: on the CS7000-PLUS the PTT gives the reject tone in
this mode and the radio driver never keys the PA
(`platform/drivers/baseband/radio_CS7000.cpp`, `radio_enableTx()`). The
mode transmits where the build sets `CONFIG_TETRA_TX`, which only the
emulator does.

### What the transmit side is made of

| Piece | Where | State |
|---|---|---|
| pi/4-DQPSK modulator: root raised cosine pulses at 144, 72 or 48 kHz, as I/Q or as the frequency and amplitude of the signal | `openrtx/src/protocols/modem/DqpskModulator.cpp` | proven on the host |
| Direct mode slots of the calling station: set-up, traffic, end of call, status, text | `openrtx/src/protocols/TETRA/DirectTransmitter.cpp`, over the slot builders of libtetra | proven on the host |
| ACELP encoder on the microphone | `openrtx/src/protocols/TETRA/Speech.cpp` | proven on the emulator |
| PTT, call set-up, speech, status and text from the composer, in direct mode | `openrtx/src/rtx/OpMode_TETRA.cpp` | proven on the emulator |
| Messages of a trunked mobile on the uplink | `openrtx/src/protocols/TETRA/MobileUplink.cpp` | proven on the host |
| Procedures of a trunked mobile | `openrtx/src/protocols/TETRA/Mobile.cpp` | proven on the host, not wired to the mode |

In direct mode the PTT is taken when the channel is free: no call is being
received, and the radio has an identity. It sets up a call to the
talkgroup or the unit of the settings, sends the microphone as ACELP
speech, two frames a slot, and ends the call at the release. A status or a
text from the message composer goes out as short data when the channel is
free. The emulator writes what a transmitter would be given to
`/tmp/tetra_output.raw`, two 16 bit values per sample at 48 kHz: the
frequency in Hz and the amplitude. Its microphone is `/tmp/mic.raw`,
16 bit samples at 8 kHz.

`scripts/tetra_emu_check.py` keys one emulator, sends a text from it,
takes that file through the model of the CS7000-PLUS receive path and
plays it to a second emulator, which must hear the call, play its speech
and get the text. It does this twice: with a transmitter whose amplitude
follows the signal, and with one that is only keyed on and off around a
burst. Both are heard without a speech frame lost.

What the transmit side does not do:

- **Timing from a received signal.** The slots are paced by the speech
  encoder and the output stream. A station that answers in a call, or
  transmits on a channel others use, has to take its slot timing from what
  it receives; only the calling station of a call on a free channel is
  written.
- **The rules of the direct mode channel** beyond "free or not": no
  reservation after a call, no pre-emption, no changeover request, no
  presence or occupation signal, no repeater or gateway.
- **Acknowledged short data.** Status and text are sent unacknowledged.
- **Short steps in the rtx thread.** A text is sent in one go from the
  rtx thread, as P25 does with its packets.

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
registers, attaches its groups, and asks for every call. That side is
written as two classes and proven against a base station on the host. It
is **not wired to the operating mode**: in trunked mode the radio and the
emulator only receive, and the PTT is refused.

`TETRA::MobileUplink` builds the messages: U-LOCATION UPDATE DEMAND,
U-ATTACH/DETACH GROUP IDENTITY, U-SETUP, U-CONNECT, U-TX DEMAND, U-TX
CEASED, U-DISCONNECT, U-STATUS and U-SDS-DATA with a text in SDS-TL, in
the MAC-ACCESS of the control uplink burst, or in a MAC-ACCESS, MAC-FRAG
and MAC-END when they are longer. libtetra has no mobile side; its uplink
decoder, the base station's view, reads every one of them in the test.

`TETRA::Mobile` runs the procedures over the events of the receiver:
registration when a cell is found and again when it is found after a
loss, group attachment, a call set-up from the PTT, the request to talk
in a call that goes on, the end of a talk, answering or refusing an
individual call, leaving a call, status and text with the delivery report
of SDS-TL, and the repetition of what the cell did not answer. Its test
joins it to a base station made of the test's downlink builder and of
libtetra's uplink decoder, at the level of the bits of the downlink and
of the blocks of the uplink.

What is missing before a radio could use a cell:

- **The uplink on the air.** The blocks are not coded into bursts and
  timed against the downlink; only the control uplink burst has its coding
  (`MobileUplink::controlBurst`). No traffic on the uplink.
- **Random access as the cell broadcasts it.** The wait before an access
  is drawn from a fixed spread, not from the ACCESS-DEFINE and
  ACCESS-ASSIGN of the cell, which libtetra does not report.
- **The acknowledged link.** The messages go in BL-UDATA and are repeated
  until layer 3 answers. A real cell may want BL-DATA and its
  acknowledgements.
- **Authentication.** A cell that sends D-AUTHENTICATION DEMAND stops the
  mobile (`Mobile::State::AUTHENTICATION`): the answer needs the TAA1
  algorithms, which are not public. Networks that authenticate their
  mobiles are out of reach until that changes.
- **The grant in D-CONNECT.** libtetra does not report it; a set-up that
  is connected is taken as granted.
- **Cell selection.** One cell, the one tuned to: no ranking, no
  reselection from the neighbour cell broadcast, no energy saving.
- **DGNA**, the call restoration after a cell change, duplex calls, and
  the session of an individual call on the screen. For the last one the
  hooks are `Mobile::State::RINGING`, `answer()` and `hangUp()`, and
  `OpMode_TETRA::onCall` on the receive side; the session code itself is
  on another branch.

## Processor load

Measured on the host and scaled to the CS7000-PLUS, whose STM32H743 runs
at 400 MHz (`platform/mcu/STM32H7xx/drivers/rcc.cpp`). The scale comes
from the instruction count of the sequence detector built for the
Cortex-M7 with the firmware's flags, about 3000 cycles per symbol with
its soft output, and is applied to the codec as it is. It is an estimate,
good to a factor of one and a half; nothing was measured on a radio.

| Activity | Host, of real time | Cortex-M7 at 400 MHz, estimate |
|---|---|---|
| Trunked mode, a call received | 0.53 % | 23 % |
| Trunked mode, no signal | 0.44 % | 19 % |
| Direct mode, a call received | 0.91 % | 39 % |
| Direct mode, no signal | 0.34 % | 15 % |
| ACELP decoder | 0.16 % | 7 % |
| ACELP encoder | 1.64 % | 70 % |

Reception holds in real time with margin in both modes, decoder
included: about 30 % in a trunked call and 46 % in a direct mode call.
Before the searches were bounded it did not: with no signal the search
for a cell cost ten times what a call costs, over 200 % of this
processor, and a direct mode call about 105 %.

The encoder is the heavy part. A radio that transmits would spend most of
this processor on it, and a trunked mobile, which receives while it
talks, would not fit without making the codebook search of OpenACELP
cheaper. Flash: the mode adds about 66 KB to the CS7000-PLUS firmware.

## What is done, and how far

| Feature | State | Proven by, or why not |
|---|---|---|
| Trunked: synchronise, show the cell | proven on the host | receiver test, emulator check |
| Trunked: follow a group or individual call to its traffic channel | proven on the host | receiver test, emulator check |
| Direct mode: hear calls | proven on the host | receiver test, emulator check |
| Clear speech played | proven on the host | emulator check |
| Late entry into a call | built | libtetra reports it, the mode takes it; no test of its own |
| Status and text received, into the inbox | proven on the host | receiver test, emulator check |
| Positions (LIP short reports) into the station list | proven on the host | receiver test |
| Encrypted and data calls shown, silent | proven on the host | receiver test |
| Emergency call tagged on the tuner | built | no test signal with that priority |
| Reception on a CS7000-PLUS | built | never run on a radio |
| Direct mode: PTT, call set-up, speech | proven on the emulator | emulator check, transmitter test |
| Direct mode: status and text sent | proven on the emulator | emulator check, transmitter test |
| Direct mode: channel rules, timing from a received signal, acknowledged data | not done | see Transmitting |
| Transmission on a CS7000-PLUS | refused | its modulator cannot make the signal |
| Trunked mobile: messages of the uplink | proven on the host | mobile uplink test |
| Trunked mobile: registration, attachment, calls, status, text, delivery report | proven on the host | mobile test, against a scripted base station |
| Trunked mobile in the mode and on the emulator, uplink bursts and timing | not done | needs a transmit time base tied to the downlink |
| Authentication | not done | needs the TAA1 algorithms |
| Encryption, air interface or end to end | not done | out of scope: detected and shown only |
| Scanning several talkgroups | not done | one group, or every call with *All Calls* |
| Delivery reports for texts received, other short data types | not done | |
| Cell reselection, neighbour cells | not done | |
| DGNA | not done | |
| Individual call session on the screen | not done | hooks named above; session code is on another branch |
| TETRA in the codeplug's channels | not done | the mode is set on the tuner or over CAT |
| Circuit data, packet data | not done | |
| Trimming the PLL from the carrier offset | not done | |
| Targets other than the emulator and the CS7000-PLUS | not done | |

## Tests

| What | Test |
|---|---|
| Demodulator behind the model of the receive path: sensitivity, carrier offsets, bias, bursts | `meson test -C build_linux "DQPSK Demodulator Test"` |
| Modulator: symbols recovered, adjacent channel power, frequency output, burst edges | `"DQPSK Modulator Test"` |
| Receiver: cell, calls, traffic channel changes, speech frames, messages, direct mode | `"TETRA Receiver Test"` |
| Direct mode slots sent are received, as bits and through the modulator in three forms | `"TETRA Direct Mode Transmitter Test"` |
| Messages of a trunked mobile, read by libtetra's uplink decoder | `"TETRA Mobile Uplink Test"` |
| Procedures of a trunked mobile against a scripted base station | `"TETRA Mobile Test"` |
| CAT commands and settings | `"CAT Test"`, `"CAT Debug Test"`, `"Settings Layout Test"` |
| The whole mode in the emulator: reception, audio, inbox, recording, then a call and a text from one emulator to another | `scripts/tetra_emu_check.py build_linux <work dir>` (emulator built with `-Dcat_debug=true`) |
| Screens | `tests/e2e/settings_tetra.txt`, `tests/e2e/tuner_dmr_p25.txt` |

The signals are synthetic. Recordings of TETRA networks are not used and
must not be added.
