# ID-5100 controller head

OpenRTX for the controller head of the Icom ID-5100: an ST STM32F101VFT6
(Cortex-M3, 768 KB flash, 80 KB RAM, no FPU) driving a 320x128 1bpp STN LCD over
the FSMC, two dials, four pots, a resistive touch panel, and a serial link to
the main unit. The head runs the OpenRTX UI, state and settings; the radio is on
the main unit, reached through the rtx proxy (`platform/drivers/id5100_link`).

Not tested on hardware yet. It boots to the main screen in QEMU (`netduino2`).

## Build

```sh
meson setup --cross-file cross_cm3.txt build_cm3
meson compile -C build_cm3 openrtx_id5100_head openrtx_id5100_head_bin
```

Outputs in `build_cm3/`: `openrtx_id5100_head` (ELF), `openrtx_id5100_head_bin`
(raw image for 0x08000000) and `openrtx_id5100_head.map`. The image replaces the
whole stock image, Icom bootloader included.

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
| GPS | USART2, PA2 TX / PA3 RX; reset PA5, power PA6 (low = on); kept off for now |
| Straps | PC14, PC15, PD9, PD12 (read once at boot by the stock firmware) |

Controls: the Band B dial is the knob, the Band A dial is up/down, the touch
panel is read by the UI, the Band A [VOL] pot is the volume. The touch
calibration in `hwconfig.h` is a placeholder.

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

```sh
openocd -f id5100_head.cfg \
  -c "program build_cm3/openrtx_id5100_head_bin 0x08000000 verify reset exit"
```

### 3. Restore stock

From the dump taken in step 1 (preferred, restores everything):

```sh
openocd -f id5100_head.cfg \
  -c "program head_stock_full.bin 0x08000000 verify reset exit"
```

Or from the update image (`CONTROLLER_0x08000000.bin`, 784416 bytes, from the
Icom updater):

```sh
openocd -f id5100_head.cfg -c "init; reset halt; \
  stm32f1x mass_erase 0; stm32f1x mass_erase 1; \
  program CONTROLLER_0x08000000.bin 0x08000000 verify reset exit"
```

The stock bootloader at 0x08000000 starts the application only if the word at
0x080BF7FC is programmed, so the update image must go in whole.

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

## Open points

- Pixel polarity, dial direction and transitions per detent, touch calibration.
- Backlight level range: the stock DAC codes come from the main unit.
- GPS (USART2) is not driven; the module is kept powered off.
- Settings and codeplug use the nvmem stubs: nothing is saved yet. The image
  fits in flash bank 1 (below 0x08080000); the proposed home for settings and
  codeplug is the end of bank 2, e.g. 0x080B0000-0x080BFFFF (32 pages of 2 KB),
  which can be erased and written while code runs from bank 1.
