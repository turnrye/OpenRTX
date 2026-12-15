/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Power key and power hold of the ID-5100 main unit, see power.h. Stock
 * references: power task FUN_fff63276, key FUN_fff44100, power-off
 * FUN_fff43a9b, standby ports FUN_fff43c27(0, 0).
 */
#include <cstdint>
#include "power.h"
#include "store.h"
#include "interfaces/arch_registers.h"
#include "interfaces/delays.h"
#include "interfaces/portability.h"

static constexpr uint8_t PWRSW = 0x01; // P30, low while pressed
static constexpr uint8_t PDV = 0x02;   // P11, low while the supply fails
static constexpr uint8_t PCON = 0x20;  // P55, high holds the supply on
static constexpr unsigned IRQ_PWRSW = 0;
static constexpr unsigned IRQ_PDV = 1;
static constexpr uint8_t IRQ_PRIO = 3;

static constexpr unsigned ON_HOLD_MS = 300;  // from off
static constexpr unsigned OFF_HOLD_MS = 400; // while on
static constexpr unsigned DEBOUNCE_MS = 20;
static constexpr unsigned POLL_MS = 10;
static constexpr unsigned RAIL_SETTLE_MS = 20;    // before the radio is set up

static constexpr uint32_t OFF_MAGIC = 0x4F464621; // "OFF!"
static constexpr uint16_t SBYCR_STANDBY = 0x8E00; // SSBY, as stock
static constexpr uint32_t MSTP_ALL = 0xFFFFFFFF;
static constexpr uint32_t MSTPCRC_RAM_ON = 0xFFFF0000;

/** Stock standby pin functions, PF0..PF9: IRQ1/IRQ2 on their B pins. */
static constexpr uint8_t STANDBY_PF[10] = { 0, 0, 0, 0, 0, 0, 0, 0, 0x20, 0x06 };

/**
 * Stock standby ports, DR and DDR for P0..PH: the boot values with PCON
 * low, PH7 low (SUB in reset) and DSP_PD (P62) released.
 */
static constexpr uint8_t STANDBY_PORTS[18][2] = {
    { 0x00, 0x00 }, /* P0 */
    { 0x00, 0x01 }, /* P1 */
    { 0x00, 0x00 }, /* P2 */
    { 0x00, 0x04 }, /* P3 */
    { 0x00, 0x00 }, /* P4 */
    { 0x00, 0x37 }, /* P5 */
    { 0x02, 0x3B }, /* P6 */
    { 0x00, 0x71 }, /* P7 */
    { 0x00, 0x23 }, /* P8 */
    { 0x00, 0x00 }, /* P9 */
    { 0x00, 0xFF }, /* PA */
    { 0x00, 0xFF }, /* PB */
    { 0x00, 0x1F }, /* PC */
    { 0x00, 0x00 }, /* PD */
    { 0x00, 0x00 }, /* PE */
    { 0x00, 0x07 }, /* PF */
    { 0x00, 0xFB }, /* PG */
    { 0x25, 0xAD }, /* PH */
};

// Survives the reset that ends standby: set when the key switched off
static uint32_t offMarker __attribute__((section(".noinit")));

static bool rawDown;       // last key sample
static long long rawSince; // when the sample last changed
static bool keyDown;       // debounced
static long long downSince;
static bool armed;         // released once since power-on

/**
 * @return true while the supply is good.
 */
static bool supplyOk()
{
    return (PORT_PORT(1) & PDV) != 0;
}

/**
 * Restart the key debounce.
 *
 * @param down: the state to start from.
 */
static void keyReset(bool down)
{
    rawDown = down;
    keyDown = down;
    rawSince = getTick();
    downSince = rawSince;
}

/**
 * Sample the key.
 *
 * @return true if the debounced state changed.
 */
static bool keySample()
{
    long long now = getTick();
    bool raw = (PORT_PORT(3) & PWRSW) == 0;
    if (raw != rawDown) {
        rawDown = raw;
        rawSince = now;
        return false;
    }

    if ((raw == keyDown) || (now - rawSince < DEBOUNCE_MS))
        return false;

    keyDown = raw;
    downSince = rawSince;
    return true;
}

/**
 * @return true if the key stays down for ON_HOLD_MS.
 */
static bool keyHeld()
{
    keyReset(true);
    long long end = getTick() + ON_HOLD_MS;
    while (getTick() < end) {
        keySample();
        if (keyDown == false)
            return false;
        sleepFor(0, POLL_MS);
    }

    return true;
}

/**
 * Enable an IRQ pin interrupt.
 *
 * @param irq: IRQ number.
 * @param edge: IRQCR_FALLING or IRQCR_RISING.
 */
static void irqOn(unsigned irq, uint8_t edge)
{
    unsigned vect = VECT_IRQ(irq);
    ICU_IER(vect) &= static_cast<uint8_t>(~ICU_IER_BIT(vect));
    ICU_IRQER(irq) = 0;
    ICU_IRQCR(irq) = edge;
    ICU_IR(vect) = 0;
    ICU_IRQER(irq) = 1;
    ICU_IPR_IRQ(irq) = IRQ_PRIO;
    ICU_SSIER |= static_cast<uint16_t>(1u << irq);
    ICU_IER(vect) |= ICU_IER_BIT(vect);
}

/**
 * Drop PCON and wait in software standby until the key (or, after a supply
 * failure, the supply coming back) resets the CPU.
 *
 * @param byKey: the next boot needs the key held.
 */
[[noreturn]] static void standby(bool byKey)
{
    offMarker = byKey ? OFF_MAGIC : 0;
    asm volatile("clrpsw i" ::: "memory");
    for (unsigned v = 0; v < 256; v += 8)
        ICU_IER(v) = 0;

    for (unsigned i = 0; i < sizeof(STANDBY_PF); i++)
        PORT_PF(i) = STANDBY_PF[i];
    for (unsigned i = 0; i < 18; i++) {
        PORT_DR(i) = STANDBY_PORTS[i][0];
        PORT_DDR(i) = STANDBY_PORTS[i][1];
    }

    irqOn(IRQ_PWRSW, IRQCR_FALLING);
    irqOn(IRQ_PDV, IRQCR_RISING);
    if ((byKey == false) && supplyOk())
        miosix_private::IRQsystemReboot();

    SYSTEM_MSTPCRA = MSTP_ALL;
    SYSTEM_MSTPCRB = MSTP_ALL;
    SYSTEM_MSTPCRC = MSTPCRC_RAM_ON;
    SYSTEM_SBYCR = SBYCR_STANDBY;
    for (;;)
        asm volatile("wait" ::: "memory");
}

void power_reset()
{
    offMarker = 0;
    asm volatile("clrpsw i" ::: "memory");
    for (unsigned v = 0; v < 256; v += 8)
        ICU_IER(v) = 0;

    miosix_private::IRQsystemReboot();
    for (;;)
        ;
}

void power_init()
{
    bool woke = (offMarker == OFF_MAGIC);
    offMarker = 0;

    if (supplyOk() == false)
        standby(false);

    bool on = ((woke == false) && store_powerOn()) || keyHeld();
    if (on == false)
        standby(true);

    store_setPowerOn(true);
    PORT_DR(5) |= PCON;
    irqOn(IRQ_PDV, IRQCR_FALLING);
    keyReset((PORT_PORT(3) & PWRSW) == 0);
    armed = (keyDown == false);
    sleepFor(0, RAIL_SETTLE_MS);
}

bool power_keyOff()
{
    if (keySample() && (keyDown == false))
        armed = true;

    return armed && keyDown && (getTick() - downSince >= OFF_HOLD_MS);
}

void power_off()
{
    store_setPowerOn(false);
    standby(true);
}

/** The key woke the CPU from standby: boot again. */
extern "C" __attribute__((interrupt)) void isr_vector_64()
{
    miosix_private::IRQsystemReboot();
}

/** The supply failed (or came back in standby): boot again, as stock. */
extern "C" __attribute__((interrupt)) void isr_vector_65()
{
    miosix_private::IRQsystemReboot();
}
