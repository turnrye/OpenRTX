# D-STAR

OpenRTX receives D-STAR digital voice (DV): the header, the slow data (text
message, header resend, fast data flag) and, on the Linux emulator and the
CS7000-PLUS, the voice. It transmits a header and frames of silence carrying
the text message: **voice transmit is not done**, and no AMBE encoder is
built.

Voice receive was proven on the host only: unit tests and the emulator
check below, with synthetic frames. **No radio has played D-STAR voice with
this code yet.**

## Voice receive

The voice field of each DV frame is read by `DStar::VoiceFrame`
(`openrtx/src/protocols/DSTAR/VoiceFrame.cpp`): the two Golay words are
corrected and the pitch field b0 tells the frame apart. The operating mode
queues every frame to the codec thread (`core/vocoder.h`), which runs the
D-STAR vocoder provider (`openrtx/src/core/vocoder_dstar.c`):

| Frame | b0 | Played |
|---|---|---|
| Speech | 0 to 123 | decoded |
| Silence (JARL 6.6) | 124 | decoded, muted |
| Tone | 126 | decoded, muted |
| Past correction: C0 beyond three errors, or b0 125 or 127 | | concealed by the decoder: the frame before is repeated, and after three of them the output is muted |
| Fast data | | not queued: the codec plays silence |

The speaker path opens with the first voice frame of a transmission and is
released once the queued voice has played after the lock went, at the PTT,
and when the mode is left. The decoder state, about 2.7 KB, is allocated
when D-STAR is entered and freed when it is left; the codec thread's stack
is the 16 KB one every codec runs on.

`ZZXV` (see [cat_debug.md](cat_debug.md)) counts the voice frames received
by kind, those refused, and those the codec decoded.

## Provider

The decoder is [mbelib-fx](https://github.com/AI5US/mbelib-fx) by Lieven
AI5US, GPL-2.0-or-later, a fixed-point decoder derived from
[mbelib-neo](https://github.com/arancormonk/mbelib-neo), itself derived from
mbelib. It is pulled in as the meson wrap `subprojects/mbelib_fx.wrap` at a
pinned commit. Its build in `subprojects/packagefiles/mbelib_fx` compiles
the AMBE 3600x2400 decoder only: the encoder and the speech analysis are
left out by `decoder_only.patch`, and its IMBE code is not built (P25 uses
`imbe_vocoder`). No AMBE+2 or half-rate code is built. `golay_core.patch`
has it decode its Golay words with the firmware's `golay23_decode()`, the
same code, in place of its own 4 KB table.

It is enabled with `CONFIG_DSTAR_VOICE` on the Linux emulator and the
CS7000-PLUS. The other targets with D-STAR receive without voice until the
decoder is measured on their processor: on the CS7000-PLUS's Cortex-M7 it
takes about 0.7 million cycles a frame, 9 % of the processor.

## Testing

- `meson test -C build_linux "D-STAR Voice Frame Unit Test" "Vocoder Test"`
- `meson compile -C build_linux dstar_signal`, then
  `scripts/dstar_emu_check.py build_linux <work dir> [voice file]` with an
  emulator built with `-Dcat_debug=true`. `dstar_signal` writes the baseband
  of a transmission carrying the frames of a voice file (9-byte AMBE voice
  fields after an optional `AMBE` magic, as ircDDBGateway's announcements),
  or synthetic speech without one: at 48 kHz for a signal generator, at
  24 kHz (`-r 24000`) for the emulator. Voice files are not committed.

## Not done

- Voice transmit: no encoder.
- Voice on the MD-3x0, MD-UV3x0, Module17, CS7000, DM-1701 and C62.
- Playing DTMF and single tones: tone frames are muted.
