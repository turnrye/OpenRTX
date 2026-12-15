<!--
SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors

SPDX-License-Identifier: GPL-3.0-or-later
-->

# OpenRTX on the Icom ID-5100 — port plan (here → flashed FM → M17)

The road from the current state to a flashed firmware that does **FM**, then initial
notes on extending to **M17**. It covers both CPUs that run OpenRTX; the file lives under
the head target for now. Grounded in the reverse engineering in the research repo
(`icom-id5100`): its `analysis/firmware-maps/` (system-interconnect, tune-protocol,
driver-readiness) and `docs/` (feasibility, capability, reversing-setup, qemu-emulation).

## Decisions (2026-12-12)

> [!note] Changed on 2026-12-15: the state now lives on the main unit, and the head
> works on a copy that `core/peer` (`openrtx/src/core/peer`) keeps in step over rtxlink.
> The head's rtx and storage stand-ins are part of `core/peer`; the link of v1
> (`id5100_link`) is gone. The rest of this plan is kept as written.

- **OpenRTX runs on both CPUs, split at its own UI/radio boundary (`rtx.h`).**
  - **Head (STM32F101):** OpenRTX UI, state, settings, display, keys, encoders, pots,
    touchscreen, GPS. Its `rtx` is a proxy that forwards `rtx_configure()` over the link
    and answers `rtx_getStatus()` / `rtx_getRssi()` / `rtx_rxSquelchOpen()` from the
    main's reports.
  - **Main (RX610):** OpenRTX's `rtx` task and op-modes (FM first), the RX610 radio
    driver, PTT, audio, RTC.
  - Why: the touchscreen UI stays local and responsive, and the link carries a few dozen
    bytes of radio state instead of a framebuffer and raw touch events.
- **Settings and the codeplug are stored on the main unit** (its M24M02 EEPROM, first
  192 KB). The head reaches them over the link: settings and the VFO through OpenRTX's
  `settings.c` / `vfo.c` on a 512-byte NVM area mirrored in RAM and written back when they
  settle and on shutdown, channels fetched on demand. The main never formats an EEPROM on its
  own: a blank or stock one runs from RAM until `eeinit`, after a backup (`eedump`).
- **Each half is testable alone.** A PC running `scripts/id5100_peer.py` plays the missing half:
  `play-main` drives a head with no main attached; `play-head` tunes a main (or the QEMU
  RX610 model) with no head attached.
- **Keep Icom's update loader on the main**, so the stock updater can always restore the
  radio. Our main image goes in the application region only.
- **SUB (H8S) and DSP (C5517) stay stock.** D-STAR is unavailable while our main image is
  flashed; restoring stock firmware brings it back.
- **First main builds are receive-only** (TX compiled out) until RX is verified on the
  bench. TX, when enabled, is limited to the 2 m and 70 cm amateur bands.
- **The spare head is flashed first**, over SWD. After that, the head can be reflashed through
  its 6P6C cable via Icom's resident loader, which our image keeps.

## Where we are now (2026-12-12)

- **Base:** this branch (`feat/id5100`) sits on the widget-toolkit UI branch
  `android-ui-toolkit`, which brings touch input (`interfaces/touch.h`, `CONFIG_TOUCH`) and a
  much smaller UI RAM footprint.
- **Head firmware: builds, runs in QEMU, ready for the spare head over SWD.**
  - Flash 229 KB of the 750 KB app region; RAM ~24 KB of 80 KB in use (data+bss 16 KB, heap
    8 KB); stack high-water well under each thread's size.
  - Real drivers: LCD (FSMC), backlight (DAC1), both dials, volume pot, touch (UC6528,
    stock per-unit calibration page), USART3 link with the rtx proxy.
  - Settings/codeplug: proxied to the main unit's EEPROM over the link.
  - Stubbed: audio/beep, LEDs.
  - QEMU: boots through a stand-in loader, renders the UI, completes the link handshake with
    `id5100_link.py play-main`, and on `ENTER_LOADER` hands over to Icom's real loader code
    (which answers `ICOM3484F` with 0x55).
- **Head flash layout (keeps Icom's loader):** loader `0x08000000–0x08003FFF` untouched; our
  image `0x08004000–0x080BF7FB`; our entry address at `0x080BF7FC`; per-unit calibration page
  `0x080BF800` untouched.
- **Head↔main link v1:** `platform/drivers/id5100_link/`, 38400 8N1 (the stock rate).
- **RE done:** main boot block and update loader (app region `0xFFF00000–0xFFFFBFFF`, boot
  block kept byte-identical), main radio control (SUB register image over a bit-banged port-H
  link, expanders, SC-1445, volume, D/A, TX keying order), head cable pinout and Icom's head
  loader. See the research repo's `analysis/firmware-maps/`.
- **Tooling:** `rx-elf` GCC 16.2 (C/C++, big-endian data) with a layout-checked template;
  QEMU RX610 machine (in progress); Pico SWD bench.

## The path to flashed FM

### Phase 1 — head (done in QEMU; hardware next)
- [x] STM32F101 target, miosix Cortex-M3, clocks (9.8304 MHz × 2), linker for the app region.
- [x] Display, backlight, dials, pots, touch, rtx proxy over the link.
- [ ] Find the GPIO of the head RESET key (S7) for the power-on loader gate (code is written,
  compiled out until `LOADER_KEY` is set in `pinmap.h`).
- [x] Settings/codeplug: stored on the main unit, reached over the link.
- [ ] Hardware checks: pixel polarity, dial direction, touch Y scaling (stock uses 152 rows).

### Phase 2 — main: OpenRTX radio side on the RX610
- [ ] Runtime + startup for the app region with the boot-block hook at `0xFFFFBFE8..F0`
  (decision in progress).
- [x] SUB register image and expander words (`Id5100Sub`, host-tested against the RE spec).
- [ ] HAL: port-H SUB link, shared DATA/CK serial (CD4094, SC-1445, M61545, R2A20169),
  bit-bang I²C (EEPROM cal block, RTC), ADC (RSSI AN13/AN2), SCI1 link, 1 ms tick, PCON.
- [x] Settings and codeplug in the EEPROM, `eedump` / `eerestore` / `eeinit` on [DATA].
- [ ] FM receive: tune, squelch (L_SQL debounce → SUB mute bits), volume, RSSI.
- [ ] Link endpoint: RTX_CONFIG → `rtx_configure()`, RTX_STATUS at 10 Hz.
- [ ] Validate in QEMU with a SUB stub on port H and `play-head` as the head.
- **Milestone:** a QEMU-tested main image (RX-only) packaged for Icom's update loader.

### Phase 3 — hardware campaign
1. **Spare head, bench only.** Pico SWD on J2: read option bytes and back up the whole flash
   first (stop if read protection is on). Program the ELF (never the `.bin` at 0x08000000).
   Power from 8 V on the 6P6C breakout, USB-TTL on pins 4/5, run `play-main`.
   Restore = write back **your own** full dump; the Icom update image also covers the start of
   the calibration page at `0x080BF800`.
2. Spare head on the radio with the stock main: our head can't answer the stock main, so this
   only checks power and the cable. Swap back to stock before step 3.
3. Before our main image boots on the radio, nothing is written to its EEPROM; back it up
   with `scripts/id5100_eeprom.py backup` (this also allows `eeinit`). Our main image via
   the stock update path, stock head attached but showing nothing useful;
   `play-head` from a PC on the head cable instead: tune, RSSI, squelch, speaker audio.
   Recovery = stock updater.
4. Our head + our main together: full FM receive.
5. Enable TX (2 m / 70 cm only), dummy load, check power and deviation.
- **Milestone: a flashed OpenRTX that speaks FM** on the real radio. ★

## Open questions
- Head RESET key GPIO (S7) — read the GPIO input registers over SWD while holding it.
- Recognise the stock main's "enter update" frame in our head firmware, so the stock updater
  can also restore a head running our firmware through the main.
- Whether FM TX audio through the SC-1445 needs the stock DSP running (its I²S clocks).
- R_AFMUTE polarity, MICMUTE level in RX, MIC_PTT active level (bench checks).

## Initial notes: extending to M17 (codec2 + ADC/DAC — the hard part)

M17 = **4FSK (4800 sym/s)** + **Codec2 3200** (open voice) + the M17 link layer (LICH,
convolutional coding, scrambling). The 4FSK fits an FM channel, so the *RF/IF* path is
fine. The problem is the **baseband audio path**, and it's architectural on this radio:

> [!warning] The ADC/DAC crux
> On the ID-5100 the baseband **ADC/DAC is the PCM3008 codec, which is wired to the DSP
> (C5517), NOT to the RX610** (confirmed in the RE: discriminator audio → PCM3008 → DSP →
> PCM3008 → modulator). The RX610 has no path to the discriminator/modulator baseband
> samples. So, unlike OpenRTX's MDxxxx M17 (where the STM32 runs Codec2 and the radio's
> baseband codec carries the 4FSK), on the ID-5100 **the main CPU can't get at the
> baseband** — the DSP sits in the middle.

What that means for M17 (open questions, not a committed plan):
- **Codec2** itself is open and modest — it could run on the **RX610** (100 MHz) or on the
  DSP. That part is tractable; it's *not* the blocker. (AMBE is irrelevant — M17 is Codec2,
  so the stock DSP's vocoder is useless for M17.)
- **The 4FSK modem + baseband I/O is the blocker.** Realistic options:
  1. **Custom C5517 (C55x) firmware** that either (a) runs the whole 4FSK+Codec2 modem on
     the DSP, or (b) acts as a transparent ADC→RX610 / RX610→DAC passthrough so the RX610
     does the modem. Either needs us to **replace the stock DSP image** — a large C55x RE/dev
     effort (no C55x toolchain in hand; forfeits the stock D-STAR/AMBE), booted from the
     EN25Q40 NOR (which is re-imageable).
  2. **A hardware mod** to route the discriminator/modulator baseband to an ADC/DAC the
     RX610 can reach (its own on-chip A/D, or an added codec) — invasive, board-dependent.
  3. Conclude M17 isn't practical on this hardware and stop at FM/analog.
- **Next investigation for M17** (before committing): check whether the RX610's on-chip
  **A/D** is wired to anything usable for RX baseband; characterise the DSP's host-port and
  whether a minimal custom C55x "modem/passthrough" image is feasible with a free C55x
  toolchain; and benchmark Codec2 3200 + a 4FSK modem on the RX610's budget.

**Bottom line:** FM is a clean, bounded port (Phases 1–4). **M17 is a second project gated
on solving the DSP/baseband path** — the DSP owning the ADC/DAC is the defining constraint,
and it's where Codec2 + the 4FSK modem would have to live. Document the C55x/baseband
investigation before promising M17.
