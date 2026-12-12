# OpenRTX on the Icom ID-5100 — port plan (here → flashed FM → M17)

The road from the current state to a flashed firmware that does **FM**, then initial
notes on extending to **M17**. It covers both CPUs that run OpenRTX; the file lives under
the head target for now. Grounded in the reverse engineering in the research repo
(`icom-id5100`): its `analysis/firmware-maps/` (system-interconnect, tune-protocol,
driver-readiness) and `docs/` (feasibility, capability, reversing-setup, qemu-emulation).

## Decisions (2026-12-12)

- **OpenRTX runs on both CPUs, split at its own UI/radio boundary (`rtx.h`).**
  - **Head (STM32F101):** OpenRTX UI, state, settings, display, keys, encoders, pots,
    touchscreen, GPS. Its `rtx` is a proxy that forwards `rtx_configure()` over the link
    and answers `rtx_getStatus()` / `rtx_getRssi()` / `rtx_rxSquelchOpen()` from the
    main's reports.
  - **Main (RX610):** OpenRTX's `rtx` task and op-modes (FM first), the RX610 radio
    driver, PTT, audio, RTC.
  - Why: the touchscreen UI stays local and responsive, and the link carries a few dozen
    bytes of radio state instead of a framebuffer and raw touch events.
- **Each half is testable alone.** A PC running `id5100_link.py` plays the missing half:
  `play-main` drives a head with no main attached; `play-head` tunes a main (or the QEMU
  RX610 model) with no head attached.
- **Keep Icom's update loader on the main**, so the stock updater can always restore the
  radio. Our main image goes in the application region only.
- **SUB (H8S) and DSP (C5517) stay stock.** D-STAR is unavailable while our main image is
  flashed; restoring stock firmware brings it back.
- **First main builds are receive-only** (TX compiled out) until RX is verified on the
  bench. TX, when enabled, is limited to the 2 m and 70 cm amateur bands.
- **The spare head is flashed first**, over SWD. Flashing the head through its cable,
  without opening the case, is being investigated (see open questions).

## Where we are now

- **RE**: four CPUs mapped; the **MAIN↔SUB tune protocol** recovered from both ends
  (freq = BE32 Hz over SCI3, the SUB programs the PLLs); the **FM control surface**
  identified (PTT/band/mode GPIO); the **DSP is self-booting and DV-only** (FM never
  touches it).
- **Display driver**: extracted from the head firmware and validated headless (QEMU,
  init byte-exact, test pattern pixel-perfect).
- **Head↔main link v1**: `platform/drivers/id5100_link/` — spec, portable C library
  (COBS + CRC-16 framing, byte-wise little-endian packing so the big-endian RX610 and the
  STM32 agree), host tests, and the `id5100_link.py` bench tool. C and Python decode each
  other's frames.
- **Tooling**: Ghidra RX + H8S disassembly; QEMU `qemu-system-rx`; a Pico bench (logic
  capture / SWD flash / blueTag); a DB9 → 2.5 mm RS-232 programming cable;
  `flash_firmware.py` in the research repo.

## The path to flashed FM

### Phase 0 — foundations (in progress)
- [x] Head display driver (validated).
- [x] Head↔main link protocol and library.
- [ ] **rx-elf GCC** (big-endian data, RXv1), C and C++.
- [ ] **QEMU RX610 model**: `target/rx` big-endian patch + an RX610 SoC (RAM/flash map,
  SCI/GPIO/ICU/CMT/TPU). Dev/CI platform for the main.
- [ ] **RE of the main's boot and update loader**: where the application region starts,
  how the loader hands over, the power-hold line, so our image coexists with the loader.
- [ ] **RE of the radio control surface**: squelch, RSSI, mutes, band and T/R switching.

### Phase 1 — head: OpenRTX UI on the STM32F101 (startable now, no risk to the radio)
- [ ] STM32F101 target: clocks, SysTick, miosix Cortex-M3 board config, linker/startup.
- [ ] Display, keyboard and encoders, pots, backlight, touchscreen (UC6528 bit-bang).
- [ ] Settings storage in a reserved head flash region.
- [ ] `rtx` proxy over the link (USART3); radio state shown from the main's reports.
- [ ] Fit check: OpenRTX's UI in the F101's 80 KB RAM (the main risk on this side).
- **Milestone:** the spare head boots OpenRTX, flashed over SWD, driven by `play-main`
  from a PC over a USB-TTL adapter: tuning on the touchscreen shows up as RTX_CONFIG
  frames, fake RSSI shows on the S-meter.

### Phase 2 — main: OpenRTX radio side on the RX610
- [ ] RX runtime for the `rtx` subset (FreeRTOS-RX or a cooperative loop; decision in
  progress): startup, linker for the application region, INTB vectors, tick.
- [ ] HAL: SCI (head link SCI1, SUB link SCI3), GPIO, timers, ICU, bit-bang I²C (RTC).
- [ ] FM radio driver: tune = BE32-Hz frame to the SUB; band = `0x8c030.4-7` + CD4094
  expander; mode = `MAIN_DASEL` low (analog path); squelch/mute; PTT input.
  **Audio is analog — no DSP, no codec.**
- [ ] Link endpoint: RTX_CONFIG → `rtx_configure()`; RTX_STATUS at 10 Hz; no TX before
  the first valid config; TX gated by the main's own PTT input.
- [ ] Validate in QEMU with the SUB stubbed and `play-head` as the head.
- **Milestone:** a QEMU-tested main image (RX-only) packaged for Icom's update loader.

### Phase 3 — hardware campaign
1. Spare head over SWD → `play-main` bench test (Phase 1 milestone).
2. Stock head + stock main: confirm the stock updater still restores everything (baseline).
3. Our main image via the stock update path, `play-head` from a PC on the head port:
   tune, RSSI, squelch, audio from the speaker. Recovery = stock updater.
4. Our head + our main together: full FM receive.
5. Enable TX (2 m / 70 cm only), dummy load, check power and deviation.
- **Milestone: a flashed OpenRTX that speaks FM** on the real radio. ★

## Open questions
- Can the head be flashed and tested through its cable alone (power, UART and Icom's
  resident updater stub on USART3), so the case never needs opening?
- Exact clocks on both sides (STM32 APB1, RX610 PCLK); the link runs at the stock 38400 baud.
- Where codeplug/settings live long-term: head flash only, or mirrored to the main's
  M24M02 EEPROM.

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
