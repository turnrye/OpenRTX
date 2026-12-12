# ID-5100 controller head (WIP)

**Status: work in progress — scaffold only, does not build a flashable firmware yet.**

This target is the OpenRTX home for Icom ID-5100 *controller head* support. The
head is a separate board from the radio body: an **ST STM32F101VF** (Cortex-M3,
no FPU) driving a 320x128 8-bit 8080-bus grayscale STN LCD over the STM32 FSMC,
and talking to the body ("MAIN" unit) over a serial link.

The reverse-engineering, the stock LCD init extraction, and the bring-up specs
this code is built from live in the separate **`icom-id5100`** research repo
(internal). That repo stays research-only; this branch is where building
support lives.

## What is here

```
platform/targets/ID5100_head/
├── hwconfig.h      FSMC LCD window (cmd @0x6000FFFF / data @0x60010000, RS=A16),
│                   PA7 reset, 320x128, BW pixel format, contrast, bus-powered
├── pinmap.h        documented head wiring (PA7 reset, FSMC A16=RS, USART3 MAIN,
│                   USART2 GPS) — fleshed out when the F1 GPIO layer lands
├── README.md       this file
└── test/           the pixel-perfect validation harness (travels with the code)

platform/drivers/display/
├── id5100_lcd.{c,h}   portable, board-abstracted LCD core. The init sequence is
│                      the verbatim reverse-engineered stock bring-up; the core
│                      uses no STM32 headers and calls five board primitives.
└── display_ID5100.c   OpenRTX display_t glue: implements display.h backed by
                       id5100_lcd, supplies the F101 FSMC/GPIO primitives, and
                       repacks OpenRTX's row-major 1bpp framebuffer into the
                       panel's page-mode layout.
```

## What compiles today

The **display module compiles** for the F101 (Cortex-M3). It is wired into meson
behind an opt-in build option so default builds are untouched:

```sh
meson setup build_cm3 --cross-file cross_cm3.txt -Did5100_head=true
ninja -C build_cm3 libid5100_display.a
```

(`cross_cm3.txt` is in the repo root; it is a Cortex-M3 / soft-float variant of
the existing cross files.)

## Validation harness (`test/`)

`test/build.sh` cross-compiles the `id5100_lcd` core against a logging stub of
the five board primitives, runs it under QEMU (`lm3s6965evb`, Cortex-M3,
semihosting), and `decode.py` asserts (a) the emitted command/data stream equals
the reverse-engineered init sequence exactly, and (b) a rendered test pattern
round-trips pixel-perfect. Run it with:

```sh
sh platform/targets/ID5100_head/test/build.sh
```

This is the validation that justifies landing the driver; it is kept under the
target so it travels with the code. Generated files (`test.elf`, `stream.txt`,
`*.png`) are gitignored.

## What remains (not done on this branch)

- **STM32F1xx MCU support** — the big one. OpenRTX has no F1 MCU layer: miosix F1
  board config, clock tree, startup, linker script, USART drivers, delays. A
  full firmware target (`openrtx_id5100_head`) cannot link until this exists.
  The meson block for this target documents the intended full source-set shape.
- **FSMC/GPIO bring-up** — `display_fsmc_init()` in `display_ID5100.c` is a
  documented stub: RCC FSMC+GPIO clocks, alt-function mux, and
  `FSMC_NORSRAMInit` (8-bit NOR window at 0x60000000) still to be written
  against the F1 MCU layer.
- **Backlight** — pin not yet mapped; `display_setBacklightLevel()` is a stub and
  `CONFIG_SCREEN_BRIGHTNESS` is intentionally left undefined.
- **Keyboard** — head key matrix / rotary encoders not yet driven.
- **MAIN-link protocol** — the USART3 link to the body is not implemented.
- **Pixel polarity** — the repack shim maps OpenRTX BLACK (fb bit = 1) to a set
  panel bit; confirm on real hardware and flip if needed.
- **House-style pass before any PR** — the lifted `id5100_lcd` core still carries
  a research-repo `typedef struct` and in-`.c` docs; bring it to OpenRTX style
  (no struct typedefs, header-side Doxygen) and run `scripts/clang_format.sh`.
