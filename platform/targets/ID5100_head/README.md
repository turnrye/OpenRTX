<!--
SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors

SPDX-License-Identifier: GPL-3.0-or-later
-->

# ID-5100 controller head

OpenRTX for the controller head of the Icom ID-5100: an ST STM32F101VFT6
(Cortex-M3, 768 KB flash, 80 KB RAM, no FPU) driving a 320x128 1bpp STN LCD over
the FSMC, two dials, four pots, a resistive touch panel, and a serial link to
the main unit. The head runs the OpenRTX UI on a copy of the state; the radio,
the state itself and the codeplug are on the main unit, reached through the UI
end of `core/peer` (`openrtx/src/core/peer`), which keeps the copy in step with
the main's and runs the rtx and storage stand-ins. The head's own settings go
through OpenRTX's `settings.c` and `vfo.c` on an NVM device that is a 512-byte
area in the main unit's EEPROM: read at boot (defaults after 2 s if the main unit
does not answer), saved 3 s after they last change and on shutdown (power-off
from the main unit); channels, contacts and banks are read on demand.

Not tested on hardware yet. In QEMU (`netduino2`) it boots to the main screen
from a stand-in loader, runs the link against `scripts/id5100_peer.py play-main`, and
hands over to the Icom loader on the loader frame.

## Build

```sh
meson setup --cross-file cross_cm3.txt build_cm3
meson compile -C build_cm3 openrtx_id5100_head openrtx_id5100_head_bin
```

Outputs in `build_cm3/`: `openrtx_id5100_head` (ELF), `openrtx_id5100_head_bin`
and `openrtx_id5100_head.map`. Flash the ELF: the raw image spans
0x08004000-0x080BF7FF with the gap filled.

## Flash layout

The image runs under Icom's resident loader, which stays in place:

| Address | Content |
|---|---|
| 0x08000000-0x08003FFF | Icom vector page and loader: never written |
| 0x08004000 | OpenRTX vector table, then code and data |
| 0x080BF7FC | application entry address, read by the loader at every boot |
| 0x080BF800-0x080BFFFF | per-unit touch calibration (stock): never written |

The loader sets up the clocks and GPIOs, then calls the address at 0x080BF7FC
(stays in update mode if it reads 0xFFFFFFFF). The entry (`icom_loader.c`)
checks the recovery key, then runs `Reset_Handler`, which points VTOR at
0x08004000 and reloads the stack pointer. `icomLoader_enter()` hands over to the
loader in update mode, as the stock firmware does; the link's
loader frame (`ID5100_PORT_LOADER`, `scripts/id5100_peer.py enter-loader PORT`)
calls it, so a running head
can be reflashed over its cable. The recovery key gate is compiled only once
`LOADER_KEY` is defined in `pinmap.h`: the key's GPIO is not identified yet.

## Hardware map

See `pinmap.h` (pins, with LQFP100 numbers and service-manual signal names) and
`hwconfig.h`. In short:

| Function | Pins / peripheral |
|---|---|
| Clock | 9.8304 MHz crystal, PLL x2 = 19.6608 MHz, AHB/APB1/APB2 /1, flash 2 WS + prefetch (stock) |
| LCD | FSMC bank 1 NE1, 8-bit, RS = A16; PD0/1/4/5/7/11/14/15, PE7-10; reset PA7 |
| Backlight | DAC channel 1 on PA4 (DIM_DA), 8-bit |
| Dials | Band A: PB13 (A), PB12 (B); Band B: PB15 (A), PB14 (B); pull-ups |
| Pots | ADC1: R_VOL PC0 (IN10), R_SQL PC1 (IN11), L_VOL PC2 (IN12), L_SQL PC3 (IN13), LCD temp PC4 (IN14) |
| Touch | ADS7843-style, bit-banged: DIN PC13, CS PC8, BUSY PC9, PENIRQ PC10, CLK PC11, DOUT PC12 |
| Main link | USART3, PB10 TX / PB11 RX, 38400 8N1 |
| Recovery key | S7 (MAN_RES), GPIO not identified: PC15, PD9 or PD12 |
| GPS | USART2 9600, PA2 TX / PA3 RX; reset PA5, power PA6 (low = on) |
| Straps | PC14, PC15, PD9, PD12 (read once at boot by the stock firmware) |

Controls: the Band B dial is the knob, the Band A dial is up/down, the touch
panel is read by the UI, the Band A [VOL] pot is the volume.

## Flashing over SWD

With a Raspberry Pi Pico running debugprobe (CMSIS-DAP) wired to the head's SWD
pads (SWCLK, SWDIO, GND, and NRST if available) and the head powered at 3.3 V.
The F101VF has two flash banks (512 KB at 0x08000000, 256 KB at 0x08080000);
OpenOCD needs the second one declared to write past 512 KB. Save this as
`id5100_head.cfg`:

```tcl
source [find interface/cmsis-dap.cfg]
transport select swd
adapter speed 1000
source [find target/stm32f1x.cfg]
flash bank stm32f1x.flash1 stm32f1x 0x08080000 0 0 0 stm32f1x.cpu
```

### 1. Check protection and back up the stock flash (before writing anything)

```sh
openocd -f id5100_head.cfg -c "init; reset halt; stm32f1x options_read 0; \
  flash info 0; flash info 1; \
  dump_image head_stock_full.bin 0x08000000 0xC0000; \
  dump_image head_stock_optbytes.bin 0x1FFFF800 16; shutdown"
```

`options_read` must report read protection off. If it is on, stop: removing it
mass-erases the chip and the stock image could then only come from the update
file. Check the dump against the stock image from the Icom updater:

```sh
head -c 784416 head_stock_full.bin | shasum -a 256
# expected: 09c058f242767035771422c4fa0dc918052dec99455818dd928352f1d565a8e6
```

A mismatch means the head runs another firmware version; keep the dump as the
reference. The bytes past 0x080BF820 (end of the update image) may hold data of
this unit, which is why the full 768 KB is saved.

### 2. Flash OpenRTX

Program the ELF, which writes only 0x08004000 onward and the entry word; the
Icom loader page and the calibration page are left alone:

```sh
openocd -f id5100_head.cfg \
  -c "program build_cm3/openrtx_id5100_head verify reset exit"
```

### 3. Restore stock

From the dump taken in step 1 (preferred, restores everything):

```sh
openocd -f id5100_head.cfg \
  -c "program head_stock_full.bin 0x08000000 verify reset exit"
```

Or from the update image (`CONTROLLER_0x08000000.bin`, 784416 bytes, from the
Icom updater), which leaves the calibration page alone:

```sh
openocd -f id5100_head.cfg \
  -c "program CONTROLLER_0x08000000.bin 0x08000000 verify reset exit"
```

The update image holds the stock application entry at 0x080BF7FC, so it must
go in whole. Over the cable, the Icom updater does the same once the head is in
the loader (ENTER_LOADER).

If the probe cannot halt the core, wire NRST and add `reset_config srst_only
connect_assert_srst` to the config. Both the stock firmware and OpenRTX
leave the SWD pins enabled.

## Display test harness (`test/`)

`test/build.sh` runs the `id5100_lcd` core in QEMU (`lm3s6965evb`) against a
logging stub of its board primitives and checks that the init stream matches
the stock one byte for byte and that a test pattern round-trips.

```sh
sh platform/targets/ID5100_head/test/build.sh
```

## APRS

The head runs the APRS station on the main's APRS mode (a main built with
`-Did5100_aprs=true`): the message inbox with its acks and retries, the
stations heard, the traffic log and the beacon from this head's GPS or a
fixed position. Frames cross the link on core/peer's packet port (0x15): the
main sends each frame its mode or the data band hears, the head the frames to
send, and the main answers how each went. The settings are an "APRS" record
on the main (`KIND_APRS`), read once the link is up and written back three
seconds after a change. Menu > APRS: Stations, Messages, Beacon Now,
Settings (also Settings > APRS). The other tuner set to APRS is the data
band: its packets are heard while this tuner carries voice.

RAM: the tables are sized for this part (24 messages in 2 KB, 32 stations,
12 lines of traffic); the static RAM is 27 KB, and the heap had 20 KB free
with the inbox open in QEMU.

## Open points

- Pixel polarity, dial direction and transitions per detent.
- The recovery key GPIO (see above).
- Backlight level range: the stock DAC codes come from the main unit.
- GPS: powered and configured with the stock PMTK sequence when enabled in
  Settings > GPS (`gps_ID5100.cpp`); only tested against synthetic NMEA in
  QEMU. A GPS time sync goes to the main unit as a time value.
- Settings and codeplug live on the main unit (above); the head's flash keeps
  none.
