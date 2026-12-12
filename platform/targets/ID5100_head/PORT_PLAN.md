# OpenRTX on the Icom ID-5100 — port plan (here → flashed FM → M17)

The road from the current state to a flashed firmware that does **FM**, then initial
notes on extending to **M17**. Grounded in the reverse engineering in the research repo
(`icom-id5100`): see its `analysis/firmware-maps/` (system-interconnect,
tune-protocol, driver-readiness) and `docs/` (feasibility, capability, reversing-setup,
qemu-emulation).

## Where we are now

- **RE complete**: four CPUs mapped (RX610 main / STM32F101 head / H8S sub / C5517 DSP);
  the **MAIN↔SUB tune protocol** recovered both ends (freq = BE32 Hz over SCI3, the SUB
  programs the PLL); the **FM control surface** identified (PTT/band/mode GPIO); the
  **DSP is self-booting + DV-only** (FM never touches it).
- **Display driver**: extracted from the head firmware and **validated headless**
  (QEMU, init byte-exact, test pattern pixel-perfect).
- **Tooling**: Ghidra RX + H8S disassembly; QEMU `qemu-system-rx` (RX Phase-0 scoped);
  a Pico bench (logic capture / SWD-flash / blueTag); a DB9→2.5 mm RS-232 programming
  cable; `flash_firmware.py`.
- **Decisions**: FM first; keep the **SUB and DSP stock**; two firmware homes — the STM32
  head and the RX610 main.

## The path to flashed FM

### Phase 0 — foundations (partly done)
- [x] Head display driver (validated).
- [ ] **QEMU RX610 model** — the `target/rx` MDE=big patch + an RX610 SoC (RAM/flash map,
  SCI/GPIO/ICU/CMT stubs). The dev/CI platform for the main, and the thing that confirms
  the SCI3 tune framing. (Scoped in the research repo's QEMU emulation methods doc.)
- [ ] **rx-elf GCC** toolchain; **SUB tune-protocol stub** (host process for QEMU).

### Phase 1 — head UI PoC (STM32F101) — low risk, parallel, startable now
- [ ] OpenRTX **STM32F101 target**: platform/hwconfig, clocks (confirm F101 36 MHz),
  SysTick, a miosix **F1 board** config (or bare-metal), linker/startup.
- [ ] Wire the extracted `display_t` driver → **pixels on the panel**.
- [ ] Keyboard (GPIO pin→key map), backlight (TIM2 PWM), optional touch (UC6528).
- [ ] Standalone UI on the real head (mocked radio), flashed via **Pico/SWD** (J2).
- **Milestone:** OpenRTX UI boots on the detached head. (Zero risk to the radio.)

### Phase 2 — RX610 runtime (the crux)
- [ ] Replace **miosix** (Cortex-M only) with an **RX runtime** (FreeRTOS-RX or bare-metal):
  startup, linker, INTB vector table, context switch, tick.
- [ ] Bring up the OpenRTX **core** headless in QEMU-RX610, then on hardware.
- **Milestone:** OpenRTX core runs on the RX610 (QEMU → hardware via serial-boot flash).
  *This is the long pole; everything in Phase 3 waits on it.*

### Phase 3 — RX610 HAL + FM radio
- [ ] **HAL drivers**: SCI (incl. the **SUB link SCI3**), GPIO, timers, IRQ/ICU, SD-SPI,
  bit-bang I²C (EEPROM + RTC).
- [ ] **`radio.h` for FM**: tune = send the SUB a BE32-Hz frame; PTT = `PODR 0x8c02c.4`;
  band = `0x8c030.4-7` + the CD4094 expander (`0x8c030.0`+`0x8c027`); mode = `MAIN_DASEL`
  low (analog FM path); squelch/mute. **Audio is analog — no DSP, no codec.**
- [ ] **nvmem/cps_io** (channels; stock stores CSV on SD + M24M02), **rtc** (S-35390A).
- [ ] Validate: QEMU with the SUB stubbed → **hardware** (flash the custom MAIN image via
  the `[DATA]` RS-232 serial protocol / the research repo's `flash_firmware.py`, or RX serial-boot; recovery =
  serial boot mode). Mind the plaintext acceptance gates (model/version/ESN/region).
- **Milestone: a flashed OpenRTX that speaks FM** (tune + RX + TX FM on the real radio). ★

### Phase 4 — the two-chip system (head + main together)
- [ ] Decide where OpenRTX "lives": **Option A** (head keeps the UI, RX610 subordinate) vs
  **Option B** (RX610 runs OpenRTX, head is a remote display). The display driver is
  reusable either way.
- [ ] Implement the **head↔main link** (the `0xFE/0xFD` UART, 38400, the ~68-byte delta
  state model — needs the field dictionary RE'd) so the real UI drives the real radio.
- **Milestone:** full FM radio — UI on the head, FM on the main, as one OpenRTX system.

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
