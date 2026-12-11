# TETRA on the bench: first reception and calibration

The TETRA receiver ([tetra.md](tetra.md)) undoes what the radio's IF filter
and detector do to a pi/4-DQPSK signal with a table, the calibration of the
receive path. The centre table in
`platform/drivers/baseband/dqpsk_cal_AK2365A.c` was measured this way on one
CS7000-PLUS; the emulator and the host tests keep the model of the radio
they were made with, `dqpsk_cal_AK2365A_model.c`. This page is how to see
whether a radio receives, and how to measure its table.

Measured so far, on one radio at 433.5 MHz: the detector's narrow output
level, which the other modes use, is 2.32 Hz per LSB of the 12 bit ADC and
clips at +/-4.75 kHz, a third of the samples of a TETRA signal. TETRA
selects the wide level (`AK2365A_BAND_WIDE`): 4.64 to 4.69 Hz per LSB with
FM tones, 5 % of a TETRA signal still on the rails. With the measured
centre table the radio holds a cell down to about -112 dBm. The table for
a carrier 500 Hz above is measured too; the one below is its mirror, since
the recording made for it lost a block of samples. The carrier offset the
radio reports has the right sign and, read between the tables, 0.42 to
0.48 of the right size: the calibration's `offsetGainQ8` scales it up.

Check a recording before using it: one multiframe played in a loop repeats
after 48960 samples, and a recording that does not has lost samples on the
way.

A recording read back from the radio can be given to the firmware's
receiver on the host, with the firmware's table or another:

```bash
meson compile -C build_linux tetra_replay
build_linux/tetra_replay -a -v centre.s16
```

`-o speech.raw` writes the speech it heard, decoded, 16 bit mono at 8 kHz.
`tetra_replay_model` is the same tool with the model of the receive path
that the emulator runs, for the basebands of `tetra_baseband`: with
`tetra_baseband -I bits.bin out.raw` the bits of a bench signal (`-B`, or
what `tetra_hackrf_signal.py` used) become such a baseband, and the speech
a radio should have played can be read back from it.

**The signal goes from the HackRF to the radio through a cable and
attenuators, never to an antenna.** Use a frequency you may use, in a band
the radio covers; the examples take 433.500 MHz.

## What is needed

- A CS7000-PLUS with a firmware built with the debug commands:
  ```bash
  meson setup --cross-file cross_cm7.txt -Dcat_debug=true build_cm7
  meson compile -C build_cm7 openrtx_cs7000p_dfu
  ```
- The Linux build, for the tools: `meson setup build_linux` and
  `meson compile -C build_linux dqpsk_caltable tetra_tmo_gen tetra_dmo_gen`.
- A HackRF, a cable to the radio's antenna socket and 60 dB or more of
  attenuators: the HackRF gives up to about +10 dBm, the receiver wants
  about -80 dBm.
- Python with `numpy` and `pyserial` (`requirements.txt`).

## 1. A signal

```bash
scripts/tetra_hackrf_signal.py build_linux tmo tmo.cs8 \
    --frequency 433500000 --multiframes 1 --bits tmo.bits
```

writes one multiframe (1.02 s) of a trunked cell, network 901/9999, with
speech on timeslot 2, made to loop without a jump, and the bits it carries.
It prints the `hackrf_transfer` command that plays it, at the lowest gains;
it does not run it. The signal sits 250 kHz above the HackRF's centre
frequency, away from its carrier leak.

`... dmo dmo.cs8 --multiframes 16` writes a direct mode channel with two
radios calling in turn instead.

That cell sends speech and never a call set-up: the radio plays it only
with *All Calls* set. A cell that sets a call up is

```bash
scripts/tetra_hackrf_signal.py build_linux call call.cs8 \
    --frequency 433500000 --multiframes 10 --late --repeat-end 3
```

It sends a text and a status to the station 1001, then sets up a group
call to 5000 from 2002 on the carrier 125 kHz above, with ten multiframes
of speech there, and releases it; `--late` repeats the set-up in every
multiframe of the call, for a radio that comes to the cell while it runs,
and `--repeat-end 3` sends the end of the call, D-TX CEASED then
D-RELEASE, three times, a few frames apart, as a base station may repeat
its signalling to a group. A block of signalling sent once is lost about
one time in five at about -109 dBm, where the speech still comes through,
so a bench test that counts the set-up and the release uses both; the
radio takes the repeats as one end of the call.
Both carriers are in the file and carry the same bits, as the tests of
the emulator have them, the call's only from the set-up to the release: a
radio that misses the release loses the carrier and goes back to the main
one, rather than hear the next set-up there when the file loops. With `--distance 0` the call is on the main
carrier instead, a cell of one carrier sent 6 dB above each of two: the
whole call, set-up, speech and release, reaches a radio through the
attenuators of a bench without an amplifier. The speech of the call is a voice made by
`tetra_baseband`, vowels on a falling pitch, 3 s long and repeated;
`--speech file` puts other audio there, 16 bit mono at 8 kHz, raw or WAV,
and `--decoded out.raw` writes what a radio that hears every frame plays,
as OpenACELP decodes the frames sent, to compare a recording of the
speaker with. It does not loop without a jump: played with `-R`
the cell starts again every time, and the radio finds it again within two
or three seconds. The radio takes the status sent again as a new one and
beeps for it every time; `--status-once` writes the call a second time
without the status, as `call_repeat.cs8`, and prints the two commands:
`call.cs8` once, then `call_repeat.cs8` with `-R`. The text sent again is
the same text, and the radio shows it once.

## 2. Does the radio hear it

Play the file. Over CAT, tune the radio to the frequency, then:

```
ZM06;                               TETRA
ZA0000100100005000090109999001;     identity 1001, group 5000, 901/9999,
                                    trunked, group calls, all calls
ZZTS;
ZZTC;
ZZTA;
```

`ZZTS` starts with six flags: synchronised, cell known, call heard, group,
encrypted, on a traffic channel. With the trunked signal the first two
should be set within a second or two, the cell should read `385 270F` (901
and 9999 in hexadecimal), and its last field is the carrier offset in Hz.
`ZZTC` counts the blocks with a good checksum first: it should climb
steadily. `ZZTA` counts traffic slots and speech frames; the
speech of the `tmo` signal is a test pattern, not a voice, while the `call`
signal carries a voice.

For direct mode, set the third digit from the end of the `ZA` record to 1
(`...09999101;`) and play the direct mode file.

If nothing synchronises, the third number of `ZZTC` tells how badly the
symbols fit the table and the fourth the mean of the baseband in Hz. Check
the level first (the S-meter should be well up), then go on to the
recording: it shows what the receiver is given.

## 3. A recording

```bash
scripts/tetra_capture.py --seconds 2 /dev/ttyACM0 centre.s16
```

asks the radio to record two seconds of the baseband its TETRA receiver is
given (48 kHz, 16 bit) and reads them back, which takes a few minutes. The
radio must be in TETRA with the signal playing.

## 4. The table

```bash
build_linux/dqpsk_caltable -o centre.i16 -c tableCentre \
    centre.s16 tmo.bits > centre.inc
```

finds the known bits in the recording and writes the table, as a file and
as an array. It prints the gain of the path (Hz per LSB, and as the Q16
value `hzPerLsbQ16` takes), the mean of the baseband, how well the table
fits, and the taps for direct mode bursts. "The capture does not hold the
known signal" means the recording is of something else, or of noise.

The receiver follows a carrier offset with two more tables, for a carrier
500 Hz below and above. Play the file again with the HackRF 500 Hz lower,
then 500 Hz higher (the `-f` value), record each, and make their tables
against the centre one, with the gain it printed:

```bash
build_linux/dqpsk_caltable -G -g <gain> -r centre.i16 -c tableBelow \
    below.s16 tmo.bits > below.inc
build_linux/dqpsk_caltable -G -g <gain> -r centre.i16 -c tableAbove \
    above.s16 tmo.bits > above.inc
```

Neither the HackRF nor the radio is on frequency to 500 Hz without a
reference: read the offset the radio reports in `ZZTS` for the centre
recording first, and move the HackRF until it is near zero.

## 5. Into the firmware

The three arrays, `hzPerLsbQ16`, `biasHz` and `burstTaps` replace the ones
in `platform/drivers/baseband/dqpsk_cal_AK2365A.c`. The emulator and the
host tests run the model of the radio against the model's own table,
`dqpsk_cal_AK2365A_model.c`, which stays as it is.

A table belongs to a receive path, not to one radio, as far as is known:
whether radios of the same model differ enough to need their own is one of
the things the first recordings will tell.
