<!--
SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors

SPDX-License-Identifier: GPL-3.0-or-later
-->

# Linux emulator

The emulator runs the firmware on a Linux PC or a Mac, with the screen in an
SDL window and a shell on the terminal (type `help` for its commands). It needs
the SDL2 and codec2 development packages (on macOS, `brew install sdl2
codec2`). Each variant models the screen and keypad of a group of
radios:

| Target                      | Screen                       | Keys                    |
|-----------------------------|------------------------------|-------------------------|
| `openrtx_linux`             | 160x128 colour               | arrows, 0-9             |
| `openrtx_linux_smallscreen` | 128x64 mono                  | arrows, 0-9             |
| `openrtx_linux_mduv3x0`     | 160x128 colour               | UP/DOWN, 0-9            |
| `openrtx_linux_mod17`       | 128x64 mono                  | arrows                  |
| `openrtx_linux_rt950pro`    | 240x320 colour, three tuners | arrows, 0-9, F2, F3     |

All but the Module17 one have GPS and an RTC. The RT-950 Pro variant draws the
screen in bands of 8 rows, as the radio does.

Build and run a variant from the repository root, for example the RT-950 Pro
one:

```bash
meson setup build_linux
meson compile -C build_linux openrtx_linux_rt950pro
./build_linux/openrtx_linux_rt950pro
```

On the PC keyboard, the arrows, digits, `*`, `#`, Enter and Esc are the radio
keys, `n` is F1, F2 and F3 are F2 and F3, `m` is MONI and Page Up/Down turn the
knob. On the RT-950 Pro variant, F2 selects the next tuner.

The golden-image UI tests run on these variants: see `scripts/run_e2e.py`.

## M17 reflector

The emulator can link to an M17 reflector (mrefd, URF) over UDP and use it in
place of a radio. When a reflector is configured, M17 mode links to it with
the callsign of the M17 settings: what the reflector module carries is received
as from the air, and PTT sends the microphone to the module. Without one, M17
mode works on the baseband files as before. Frequency, squelch and RSSI mean
nothing to the link.

PTT transmits only while the link is up. A transmission ends on its own after
three minutes, or when the link is lost, and the next one starts once PTT has
been released. Received voice is delayed by 160 ms, the time the frames wait to
be put back in order when the network delivers them unevenly.

Text messages go over the link too, each as one M17 packet that the reflector
passes on to the stations linked to the module. A message is received when it
is for the callsign of this station or for everybody, as on the air.

The reflector and its module are two of the radio's settings, kept with the
others. The reflector is a host name or an IP address, followed by `:` and the
UDP port when it is not 17000: `refl.example.org`, `192.0.2.10:17001` or
`[2001:db8::10]:17001`. The module is a letter from `A` to `Z`. With no
reflector set the link is off. A change of either takes effect at once, without
leaving M17 mode.

On Android the application asks for the microphone the first time PTT is
pressed.

Set your own callsign before linking: reflectors refuse the ones that do not
look like a callsign and everything you transmit goes to every station on the
module.
