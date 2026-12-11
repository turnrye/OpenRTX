# D-STAR

OpenRTX receives D-STAR digital voice (DV): the header, the slow data (text
message, header resend, fast data flag) and, on the Linux emulator and the
CS7000-PLUS, the voice. It transmits a header and frames carrying the text
message and, on the same two targets, the voice of the microphone; on the
others the voice it sends is silence.

Voice receive is tested on the host (unit tests and the emulator check
below) and on a CS7000-PLUS. On 2026-12-10, on image v0.5.0-917, the
radio decoded and played all 700 speech frames of a 14 s signal from a
signal generator at about -103 dBm, and the speaker sound measured as
speech. A signal cut without its end pattern then played a burst of loud
noise about 1.3 s later. Image v0.5.0-920 added the voice gate below and
still played a burst in about 1 cut in 10 to 1 in 4, depending on where
the cut fell (2 in 24 cuts at varied points, none in 30 at the same
point), 40 to 60 ms of the last speech at full level 1.8 to 2.7 s after
the cut. The noise raised the fast data flag at once, and the frames so
flagged were muted without going through the gate, so its hold stood
still in the playing state; when the flag cleared, the gate concealed
the next noise frames and the decoder repeated its last frame, speech
from before the cut. The fixes since, tested on the host only: every
frame goes through the gate, noise no longer raises the flag (see below),
and the decoder is reset on each new stream.

## Voice receive

The voice field of each DV frame is read by `DStar::VoiceFrame`
(`openrtx/src/protocols/DSTAR/VoiceFrame.cpp`): the two Golay words are
corrected and the pitch field b0 tells the frame apart. The operating mode
queues the frames to the codec thread (`core/vocoder.h`), which runs the
D-STAR vocoder provider (`openrtx/src/core/vocoder_dstar.c`):

| Frame | b0 | Played |
|---|---|---|
| Speech | 0 to 123 | decoded |
| Silence (JARL 6.6) | 124 | decoded, muted |
| Tone | 126 | decoded, muted |
| Past correction: C0 beyond three errors, or b0 125 or 127 | | concealed by the decoder: the frame before is repeated, and after three of them the output is muted |
| Fast data | | stopped by the voice gate below: its voice field fails the FEC as noise does |

A signal that goes without its end pattern, faded or cut, leaves the
demodulator locked for up to three seconds, cutting noise into frames. The
Golay words correct more than half of the noise words, which would play as
loud random speech, so `DStar::VoiceGate`
(`openrtx/src/protocols/DSTAR/VoiceGate.cpp`) passes the voice of a signal
only, by the bits each frame's FEC corrected. Noise words lie at the code's
covering radius, three errors or more; a signal, even a weak one, has few.

- A frame with at most 2 bits corrected is played.
- A frame with more is concealed: the decoder gets a lost frame instead and
  repeats the frame before, muting after three.
- Within the hold, 10 frames (200 ms), one frame with at most 1 bit
  corrected plays again; after it the voice stops and the speaker path is
  released, to start again on two such frames in a row. A transmission also
  starts that way.

At a bit error rate of 1 % 98.7 % of the frames are played and the rest
concealed; at 2 %, 91 %; the voice is not stopped below 3 %. Of the noise
frames of 200,000 cut signals, 3 s each, 22 were played.

The same noise makes slow data blocks of every type, which have no FEC:
before the rule below, all of 20,000 cut signals raised the fast data flag
and 4 % completed a garbage text message. The frame decoder
(`openrtx/src/protocols/DSTAR/FrameDecoder.cpp`) takes a block only from
frames whose voice field has at most 2 bits corrected, which noise gives in
one frame in about 14,000. Fast data (JARL chapter 7, mini-headers 0x80 to
0x9C) puts its data in the voice field instead, so its blocks are taken
whatever that field holds; a superframe counts as fast data only when the
data sync or the end pattern that ends it is received, which noise does
not give, with at least 3 fast data blocks after its last voice frame. Real
fast data has a mini-header in 9 of its 10 blocks. The flag stays set for
the next superframe too. Out of 200,000 draws of each, a cut raised fast
data 17 times, a fade of 1 to 9 frames 20 times and completed a wrong
message 4 times; a fade ending on a data sync raised fast data 274 times.
The flag no longer mutes anything, only `ZZXC` and `ZZXM` show it.

Every frame received goes through the gate, fast data and noise too, so
its hold counts frames on the air. The decoder state is reset each time
the voice starts after a stop (`vocoder_ops.reset`), and a header within a
lock starts the voice afresh as a new lock does: a lost frame never repeats
speech of an earlier stream. Fast data stops the voice only for as long as
it lasts; two frames of clean voice after it start it again.

The speaker path opens with the first voice frame played and is released
once the queued voice has played after the lock went, after the hold, at the
PTT, and when the mode is left. The decoder state, about 2.7 KB, is allocated
when D-STAR is entered and freed when it is left; the codec thread's stack
is the 16 KB one every codec runs on.

`ZZXV` (see [cat_debug.md](cat_debug.md)) counts the voice frames received
by kind, those refused, and those the codec decoded.

## Voice transmit

With `CONFIG_DSTAR_VOICE_TX` (on top of `CONFIG_DSTAR_VOICE`), keying the
radio in D-STAR opens the microphone path and starts the codec thread
encoding (`vocoder_startEncode()`), with the microphone gain, gate and AGC
every codec gets (`core/mic_frame.h`). For each frame the rtx thread takes
the next voice field encoded without waiting, or the silence frame when
none is ready, and sends it with the slow data, the text message and the
header resend, as before; it never waits on the codec. Releasing the PTT,
the timeout or the transmit lockout stop the codec and send the end
pattern.

`ZZXE` (see [cat_debug.md](cat_debug.md)) counts the voice frames sent,
those encoded and those of silence, and the frames the codec encoded and
lost to a full queue.

On the CS7000-PLUS's Cortex-M7 the encoder takes about 1.14 million
instructions (about 1.2 million cycles) a frame, 15 % of the processor at
400 MHz, measured in an instruction-set emulator on decoded speech; the
decoder does not run while transmitting. Its stack reaches about 12 KB of
the codec thread's 16 KB. In D-STAR the encoder state takes 1.9 KB of
heap next to the decoder's 2.7 KB, and while transmitting the microphone
buffer takes 3.8 KB.

The encoder is mbelib-fx's AMBE 3600x2400 encoder, which follows
TIA-102.BABA's IMBE speech analysis. As its README says, it does not
implement:

- the soft voicing decisions per 500 Hz column of DVSI's encoders: each
  D-STAR 1 kHz voicing bit is the energy-weighted majority of TIA-102.BABA's
  band decisions in its band;
- background noise estimation;
- tone frames: DTMF and single tones are coded as voice, which a DTMF
  decoder at the far end may miss;
- DVSI's frame handling (onset marks, tone crossfades, resume gains).

It has no pulsed-parameter estimation either. No AMBE+2 or half-rate code is
built.

A `subprojects/mbelib_fx` fetched before the encoder was turned on stops
the configuration with an error: run `meson subprojects update --reset
mbelib_fx` (or delete the directory) and build again.

## Provider

The vocoder is [mbelib-fx](https://github.com/AI5US/mbelib-fx) by Lieven
AI5US, GPL-2.0-or-later, a fixed-point vocoder derived from
[mbelib-neo](https://github.com/arancormonk/mbelib-neo), itself derived from
mbelib. It is pulled in as the meson wrap `subprojects/mbelib_fx.wrap` at a
pinned commit. Its build in `subprojects/packagefiles/mbelib_fx` compiles
the AMBE 3600x2400 decoder and encoder; a firmware without
`CONFIG_DSTAR_VOICE_TX` never calls the encoder and the linker drops it
(`decoder_only.patch` can also leave it out of the build). Its IMBE code is
not built (P25 uses `imbe_vocoder`). No AMBE+2 or half-rate code is
built. `golay_core.patch`
has it decode its Golay words with the firmware's `golay23_decode()`, the
same code, in place of its own 4 KB table.

Receive is enabled with `CONFIG_DSTAR_VOICE` and transmit with
`CONFIG_DSTAR_VOICE_TX`, both on the Linux emulator and the CS7000-PLUS. The other targets with D-STAR receive without voice until the
decoder is measured on their processor: on the CS7000-PLUS's Cortex-M7 it
takes about 0.7 million cycles a frame, 9 % of the processor.

## Testing

- `meson test -C build_linux "D-STAR Voice Frame Unit Test" "Vocoder Test"
  "D-STAR Frame Unit Test"`;
  the frame unit test also runs speech through fades and cuts of noise, and
  fast data built from chapter 7.
- `meson compile -C build_linux dstar_signal`, then
  `scripts/dstar_emu_check.py build_linux <work dir> [voice file]` with an
  emulator built with `-Dcat_debug=true`. `dstar_signal` writes the baseband
  of a transmission carrying the frames of a voice file (9-byte AMBE voice
  fields after an optional `AMBE` magic, as ircDDBGateway's announcements),
  or synthetic speech without one: at 48 kHz for a signal generator, at
  24 kHz (`-r 24000`) for the emulator. Voice files are not committed.
  The check then keys an emulator with a voiced sound as its microphone and
  receives what it transmitted on a second one: the header, the text
  message and speech frames must come through.
- Not tested without a second radio, to be checked on the bench: an Icom
  or other D-STAR radio receiving OpenRTX's voice (and the reverse), a
  hotspot or repeater echo of a transmission, and the sound of the encoded
  voice through a real microphone. Fast data from an Icom radio: the test
  builds it from the text of chapter 7, whose layout is in figures only.

## Not done

- Voice transmit on the targets without voice receive.
- Voice on the MD-3x0, MD-UV3x0, Module17, CS7000, DM-1701 and C62.
- Playing DTMF and single tones: tone frames are muted.
