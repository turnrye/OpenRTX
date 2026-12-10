# TETRA

OpenRTX receives TETRA voice and short data, in trunked mode (TMO, the
downlink of a cell) and in direct mode (DMO), on the Linux emulator and on
the CS7000-PLUS. It does not transmit TETRA on any radio: the reasons are in
[Transmitting](#transmitting).

Everything below was proven on the host only, with synthetic signals taken
through a model of the CS7000-PLUS receive path. **No radio has received
TETRA with this code yet**; the first bench session is described in
[tetra_calibration.md](tetra_calibration.md).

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
| Direct mode transmit side, host only | `openrtx/src/protocols/TETRA/DirectTransmitter.cpp` |
| Settings page | `openrtx/src/ui/views/TetraView.cpp` |
| Signal and channel model for the tests | `tests/platform/TetraSignal.cpp`, `DqpskChannel.cpp` |

A target gets the mode with `CONFIG_TETRA`, a calibration for its receive
path, and a radio driver that hands the FM detector's output to the
baseband stream at 48 kHz through its widest IF filter.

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

Pressing the PTT in TETRA gives the reject tone, and the CS7000 radio driver
never keys the PA in this mode.

### Why the CS7000-PLUS cannot transmit TETRA

TETRA is a linear modulation: the carrier's amplitude changes with the
data, and the standard's adjacent channel limits assume it. The
CS7000-PLUS transmits through the FM modulator of the HR_C6000 into a
saturated PA, so only the phase can be controlled. A study on the host
(signals demodulated with libtetra's own coherent demodulator, 722 blocks
in the test signal) looked for a constant-envelope signal a TETRA receiver
would still take:

| Signal | Error vector | Blocks decoded | Notes |
|---|---|---|---|
| Linear pi/4-DQPSK, the reference | 0.5 % | 722 / 722 | |
| Its phase alone, at constant amplitude | 19 % | 722 / 722 | peak deviation 54 kHz |
| Frequency pulse one symbol long | 31.5 % | 722 / 722 | deviation 6.2 kHz rms, 13.4 kHz peak; -14.7 dB of the power outside +-12.5 kHz, -19.5 dB in the next channel |
| Frequency pulse two symbols long | | 0 / 722 | |
| The one symbol pulse from a 48 kHz DAC through a 12 kHz low pass | | 551 / 722 | |
| The same through a 6 kHz or 3 kHz low pass | | 0 / 722 | |
| The same with the deviation held to 4.26 kHz | | 0 / 722 | |

So the least a transmitter needs is 13 kHz of peak deviation through a
path flat to 12 kHz, and the signal it then sends puts about 1 % of its
power into the next channel, where TETRA allows a millionth (-60 dBc). The
CS7000-PLUS has neither: its modulation path is a voice path, and its
deviation was measured on the bench to stop at 2.24 kHz and 4.26 kHz with
the two limiter settings (`platform/drivers/baseband/HR_C6000_CS7000.cpp`).
A signal that both fails to be decoded and splatters is not worth keying a
PA for.

A radio with an I/Q modulator and a linear PA, or one whose PA can be made
linear enough, is the way to TETRA transmission.

### What exists of the transmit side

`TETRA::DirectTransmitter` builds the slots of the calling station of a
direct mode call: the set-up, the traffic slots with two speech frames
each, the end of the call, a status and a text message. It is built on the
host only, for its test, which sends its slots through the channel model
to the receiver and compares what arrives. `TETRA::Speech` can encode
microphone audio with OpenACELP. Neither is wired to the PTT.

The mobile's side of trunked mode (registration, random access, the
uplink) is not written.

## Not implemented

- Transmission on a radio, in either mode, and all of the trunked mobile
  side: registration, group attachment, call set-up, acknowledgements.
- Encryption, air interface or end to end: detected and shown only.
- A call session for individual calls (ringing, accepting, hanging up),
  and duplex calls: an individual call for the radio is played as it
  comes, and only the downlink of it.
- Scanning talkgroups: one group, or every call with *All Calls*.
- Circuit data and packet data; short data other than status, text and
  positions; delivery reports for the messages received.
- Changing cell: the receiver stays on the channel it is tuned to and
  does not use the neighbour cell broadcasts.
- A TETRA mode for channels in the codeplug: the mode is set on the tuner
  or over CAT.
- Trimming the PLL from the carrier offset measured.
- Targets other than the Linux emulator and the CS7000-PLUS.

## Tests

| What | Test |
|---|---|
| Demodulator behind the model of the receive path: sensitivity, carrier offsets, bias, bursts | `meson test -C build_linux "DQPSK Demodulator Test"` |
| Receiver: cell, calls, traffic channel changes, speech frames, messages, direct mode | `meson test -C build_linux "TETRA Receiver Test"` |
| Direct mode slots sent are received | `meson test -C build_linux "TETRA Direct Mode Transmitter Test"` |
| CAT commands and settings | `"CAT Test"`, `"CAT Debug Test"`, `"Settings Layout Test"` |
| The whole mode in the emulator: reception, audio, inbox, recording | `scripts/tetra_emu_check.py build_linux <work dir>` (emulator built with `-Dcat_debug=true`) |
| Screens | `tests/e2e/settings_tetra.txt`, `tests/e2e/tuner_dmr_p25.txt` |

The signals are synthetic. Recordings of TETRA networks are not used and
must not be added.
