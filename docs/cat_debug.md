# CAT debug readouts

Firmware built with `-Dcat_debug=true` answers the `ZZ` debug commands
below, for bench and acceptance tests. Every number is hexadecimal, fixed
width, and fields are separated by one space. An answer holds 48 characters
at most, the `;` excluded. A command the image lacks, or a request it
refuses, answers `?;`. A set answers nothing.

Counters are 32-bit in the firmware and print their low digits: a field of
four digits wraps at 65536. `ZZCL;` takes every counter as a baseline; from
then on each readout prints the counts since, and a counter that restarts
(its mode was left and entered again) counts from zero.

This table is the reference for the answers' layout: a field is written
`name:digits`, `flag` is one digit 0 or 1, `call` is a callsign or `-`.

## Every mode

| Command | Answer |
|---|---|
| `ZZ<p>;` | `ZZ<p><names>`: page p (one digit) of the debug commands, 22 two-character names at most; a page past the last has none. `ZZ;` is page 0 |
| `ZZCL;` | nothing: clears the counters |
| `ZZSY;` | `ZZSY uptime_s:8 heap:6 heap_free:6 heap_min_free:6 rtx_stack:5 rtx_stack_min_free:5`; sizes in bytes, 0 where the platform does not measure them |
| `ZZRS;` | `ZZRS mode:1 rtx:1 squelch:flag rssi:4` (RSSI in dBm, 16-bit two's complement) |
| `ZZFQ;` | `ZZFQ rx_hz:8 tx_hz:8`: the carriers the radio is tuned to; a trunked mode (TETRA, P25) tunes off the channel to the traffic it follows, while `FA` still reads the channel |
| `ZZRB;` | `ZZRB unit:1 errors:8 total:8` since the last `ZZCL`: unit 0 bits, 1 blocks. M17: coded bits of the stream frames accepted that differ from the payload encoded again. P25: bits the IMBE FEC corrected, out of 144 per voice frame. D-STAR: bits the header FEC corrected, out of 660 per good header. TETRA: blocks with a bad CRC, out of all blocks. `?` in FM and DMR |
| `ZZSP;` | `ZZSP ptt:1 tx:flag barred:flag timed_out:flag timeout_s:3 left_s:3`: ptt 0 nobody, 1 a remote controller, 2 the radio's PTT; barred is the channel's TX lockout; left is how long the transmission in progress may still last |
| `ZZBB n;` | nothing: starts a recording of n samples (1 to 17700, two seconds at 48 kHz) of the baseband the soft modem is given, freed when the mode changes |
| `ZZBB;` | `ZZBB recorded:6 wanted:6 rate_hz:5` |
| `ZZBB o c;` | `ZZBB <samples>`: up to 10 (c, hexadecimal) samples from offset o, 4 digits each, 16-bit two's complement, run together |
| `ZZKP keys long;` | nothing: presses keys (the bitmask of `interfaces/keyboard.h`), short (0) or long (1) |

## M17

| Command | Answer |
|---|---|
| `ZZRM;` | `ZZRM valid:flag src:call dst:call` |
| `ZZMS;` | `ZZMS valid:flag src:call dst:call can:1 stream:1 data_type:1 encryption:1` of the last link setup |
| `ZZMC;` | `ZZMC` and 8 counters of 4 digits: locks, unlocks, LSFs, LSFs with a bad CRC, stream frames, stream frames rejected as noise, packet frames, EOT frames |

## DMR

| Command | Answer |
|---|---|
| `ZZRV;` | `ZZRV` and 5 counters of 4 digits since the last `ZZCL`: voice frames received in calls, of which refused as playback did not run (no vocoder, or the speaker taken) and dropped as its queue was full, then frames the vocoder decoded and played, and silent slots between two of them. A test signal whose frames are not speech counts all the same |

## P25

| Command | Answer |
|---|---|
| `ZZPA<p>;` | `ZZPA page:1` and up to 8 counters of 4 digits; pages 0 to 2, `ZZPA;` is page 0. Page 0: locks, unlocks, audio stops at a lock, after an unlock, not for us, not clear, at a terminator, LDUs played. Page 1: LDUs erased, codec frames pushed, refused, played, silent, failed syncs, decode threads started, ended by a closed path. Page 2: decode threads ended by a missing buffer |
| `ZZPU;` | `ZZPU units:4 nac_rejected:4 tsdu:4 blocks:4 no_block:4 last_nac:3` |
| `ZZPK;` | `ZZPK valid:flag wacn:5 system:3 nac:3 rfss:2 site:2 idens:2 alternates:2 time`: time YYMMDDhhmmss in decimal, `-` until known |
| `ZZPG;` | `ZZPG blocks:8 grants:8 group:flag encrypted:flag target:6 frequency_hz:8` |
| `ZZPF;` | `ZZPF state:1 follows:4 acquired:4 timeouts:4` |
| `ZZPE;` | `ZZPE terminated:4 lost:4 overs:4 preempted:4 encrypted:4` |

## D-STAR

The D-STAR readouts moved from `ZZR*` to `ZZX*`, beside `ZZXT`.

| Command | Was | Answer |
|---|---|---|
| `ZZXS;` | `ZZRX` | header valid, MY (8), suffix (4), UR (8), space padded |
| `ZZXR;` | `ZZRY` | RPT1 (8), RPT2 (8), the three flag bytes (6 digits) |
| `ZZXM;` | `ZZRT` | fast data flag, the text message as 40 digits of ASCII |
| `ZZXC;` | `ZZRC` | 8 counters of 4 digits: headers good and bad, frames, data syncs, texts, fast data superframes, ends, lost locks |
| `ZZXT;` | | TX level, TX inversion, RX inversion |
| `ZZXV;` | | `ZZXV received:4 speech:4 silence:4 tones:4 bad:4 refused:4 decoded:4` since the last `ZZCL`: voice frames received (fast data excluded), of which speech, silence frames, tone frames and frames past correction, then frames the full codec queue refused and frames the codec decoded. Silence and tone frames are decoded and played muted; a frame past correction is concealed by the decoder. Only an image with the D-STAR vocoder (`CONFIG_DSTAR_VOICE`) has it: one without answers `?;` |
| `ZZXE;` | | `ZZXE sent:4 speech:4 silence:4 encoded:4 overruns:4` since the last `ZZCL`: voice frames transmitted, of which frames encoded from the microphone and silence frames sent because none was ready, then frames the codec encoded and frames it lost because the queue was full. Only an image with D-STAR voice transmit (`CONFIG_DSTAR_VOICE_TX`) has it: one without answers `?;` |

## TETRA

`ZZTC`, `ZZTA` and `ZZTL` keep their layout and count from the last
`ZZCL`. The traffic flag of `ZZTS` is set while a traffic carrier is
followed and while traffic is heard on the carrier of the cell, as on a
cell of one carrier; `ZZFQ` tells the two apart. `ZZTB` is gone: `ZZBB` records the baseband of every soft modem.

## Not debug

| Command | Answer |
|---|---|
| `AG0;` | `AG0` and the volume, 3 decimal digits 000-255, as the FT-991A. Read only: the volume follows the knob |

## Configuration records the suite parses

Answers are the command and the record, digits decimal unless said:

| Command | Record |
|---|---|
| `ZE` | 22 characters: radio ID (8), talkgroup (8), colour code (2), timeslot (1), private call, all calls, talker alias (1 each). A set of 21 characters leaves the talker alias flag as it is |
| `ZF` | 22 characters: source ID (8), destination ID (8), NAC (3, hexadecimal), destination check, unit-to-unit call, modulation (0 C4FM, 1 CQPSK). A set of 21 characters leaves the modulation as it is |
| `ZA` | 28 characters: identity (8), called group or unit (8), country code (4), network code (5), direct mode, calls to a unit, every call (1 each) |
| `ZJ<n>` | `ZJ<n>` and the group (8) of scan list entry n, 1 to 4, 0 when unused |
| `ZM` | 00 FM, 01 FM narrow, 02 M17, 03 DMR, 04 P25, 05 D-STAR, 06 TETRA |

## Messages

The inbox commands (`ZI`, `ZH`, `ZT` and the others in
`core/cat/commands.hpp`) hold the texts of every mode that delivers them:
M17, DMR, P25 and TETRA. D-STAR has no inbox: its 20-character slow data
message belongs to the transmission and reads with `ZZXM`.

## The Linux emulator

The emulator reads the discriminator output from `/tmp/baseband.raw`. The
receive inversion is per mode, as on a radio: the acceptance suite found
that P25 needs the signal inverted
with respect to M17 (`ZZPT` reports the P25 inversions in force, `ZZXT`
those of D-STAR on top of M17's).

The other configuration the acceptance suite asks for already has commands:
M17 callsign `ZC`, destination `ZD`, CAN `ZN`; FM squelch `SQ`, CTCSS `CN`
and `CT`, bandwidth `MD` and `NA`; the P25 modulation is the 22nd character
of `ZF`.
