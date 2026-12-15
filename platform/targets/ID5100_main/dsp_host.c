/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The ID-5100's C5517 DSP as the OpenRTX main's audio engine, stage 1:
 * the stock bring-up, the unsolicited status frames and the stock beep.
 * Every register value, delay and byte sequence is transcribed from the
 * stock MAIN firmware (the analysis docs and the functions cited in
 * them); dsp_host.md holds the sources and the offset arithmetic.
 *
 * The wire (analysis/firmware-maps/dsp-protocol.md in the icom-id5100
 * workspace): frames are [LEN][OP][payload][FF], LEN counting OP + payload
 * + FF, every byte bit-reversed (dspBitRev) before SCI3. The MAIN is the
 * clock master: a TDR write clocks one byte both ways, the RXI3 interrupt
 * fires when it completes, and the engine picks the next byte there. The
 * DSP asks for the clock by pulling DSP_REQ (P33/IRQ3) when it has a
 * frame; a filler burst (0xFF bytes) then shifts its frame in.
 *
 * One deliberate simplification against stock: stock re-initialises SCI3
 * at the start of every burst (FUN_fff69172); here the link is owned by
 * the linkActive flag -- a burst starts only from idle, and the RXI3
 * chain ends it by simply not writing TDR. The wire effect is the same.
 */
#include <stdint.h>
#include <stdbool.h>
#include "dsp_host.h"
#include "hwconfig.h"
#include "sci_rx610.h"
#include "interfaces/arch_registers.h"
#include "interfaces/delays.h"

/* Port lines (rx610-radio-control.md section 2, the RX610 HM pin table).
 * P1 holds the DSP link's pins: P10 DSP_RESET, P14 DSP_STB, P15 SCK3,
 * P16 RxD3, P17 TxD3. P62 is DSP_PD, P33 is IRQ3/DSP_REQ and P47 the
 * DSP's flow-control flag stock polls before every announcer frame. */
#define DSP_PD_BIT 0x04u  /* P62: high asks the DSP to power down */
#define DSP_STB_BIT 0x10u /* P14: the per-byte strobe, high between bytes */
#define P47_FLOW 0x80u    /* PIDR4.7: the DSP accepts another frame */
#define IRQ3_PRIO 5u      /* as the SCI driver: above the kernel tick */

/* Stock FUN_fff62e9b's waits: 10 ms after the power-down release, then
 * after the reset release 110 ms and about 210 + 90 ms more of other init
 * before the hello (dsp-protocol.md 5.1), which stock never resends. The
 * reply windows are ours, sized so a dead DSP costs under a second. */
#define PD_RELEASE_MS 10
#define DSP_BOOT_MS 410
#define HELLO_REPLY_MS 250

/* The beep sequencer's bounds, in 10 ms polls. */
#define BEEP_FRAMES 38
#define BEEP_ABORT_POLLS 100

/*
 * The byte bit-reversal for SCI3, transcribed byte for byte from the stock
 * ROM table at 0xFFFC9035 (image offset 0xC9035 = 0xFFFC9035 - 0xFFF00000;
 * verified to be the plain bit-reversal permutation of the index). The
 * C5517 side shifts MSB-first, the SCI is LSB-first on the wire, so every
 * byte crosses this table in both directions.
 */
static const uint8_t dspBitRev[256] = {
    0x00, 0x80, 0x40, 0xC0, 0x20, 0xA0, 0x60, 0xE0, 0x10, 0x90, 0x50, 0xD0,
    0x30, 0xB0, 0x70, 0xF0, 0x08, 0x88, 0x48, 0xC8, 0x28, 0xA8, 0x68, 0xE8,
    0x18, 0x98, 0x58, 0xD8, 0x38, 0xB8, 0x78, 0xF8, 0x04, 0x84, 0x44, 0xC4,
    0x24, 0xA4, 0x64, 0xE4, 0x14, 0x94, 0x54, 0xD4, 0x34, 0xB4, 0x74, 0xF4,
    0x0C, 0x8C, 0x4C, 0xCC, 0x2C, 0xAC, 0x6C, 0xEC, 0x1C, 0x9C, 0x5C, 0xDC,
    0x3C, 0xBC, 0x7C, 0xFC, 0x02, 0x82, 0x42, 0xC2, 0x22, 0xA2, 0x62, 0xE2,
    0x12, 0x92, 0x52, 0xD2, 0x32, 0xB2, 0x72, 0xF2, 0x0A, 0x8A, 0x4A, 0xCA,
    0x2A, 0xAA, 0x6A, 0xEA, 0x1A, 0x9A, 0x5A, 0xDA, 0x3A, 0xBA, 0x7A, 0xFA,
    0x06, 0x86, 0x46, 0xC6, 0x26, 0xA6, 0x66, 0xE6, 0x16, 0x96, 0x56, 0xD6,
    0x36, 0xB6, 0x76, 0xF6, 0x0E, 0x8E, 0x4E, 0xCE, 0x2E, 0xAE, 0x6E, 0xEE,
    0x1E, 0x9E, 0x5E, 0xDE, 0x3E, 0xBE, 0x7E, 0xFE, 0x01, 0x81, 0x41, 0xC1,
    0x21, 0xA1, 0x61, 0xE1, 0x11, 0x91, 0x51, 0xD1, 0x31, 0xB1, 0x71, 0xF1,
    0x09, 0x89, 0x49, 0xC9, 0x29, 0xA9, 0x69, 0xE9, 0x19, 0x99, 0x59, 0xD9,
    0x39, 0xB9, 0x79, 0xF9, 0x05, 0x85, 0x45, 0xC5, 0x25, 0xA5, 0x65, 0xE5,
    0x15, 0x95, 0x55, 0xD5, 0x35, 0xB5, 0x75, 0xF5, 0x0D, 0x8D, 0x4D, 0xCD,
    0x2D, 0xAD, 0x6D, 0xED, 0x1D, 0x9D, 0x5D, 0xDD, 0x3D, 0xBD, 0x7D, 0xFD,
    0x03, 0x83, 0x43, 0xC3, 0x23, 0xA3, 0x63, 0xE3, 0x13, 0x93, 0x53, 0xD3,
    0x33, 0xB3, 0x73, 0xF3, 0x0B, 0x8B, 0x4B, 0xCB, 0x2B, 0xAB, 0x6B, 0xEB,
    0x1B, 0x9B, 0x5B, 0xDB, 0x3B, 0xBB, 0x7B, 0xFB, 0x07, 0x87, 0x47, 0xC7,
    0x27, 0xA7, 0x67, 0xE7, 0x17, 0x97, 0x57, 0xD7, 0x37, 0xB7, 0x77, 0xF7,
    0x0F, 0x8F, 0x4F, 0xCF, 0x2F, 0xAF, 0x6F, 0xEF, 0x1F, 0x9F, 0x5F, 0xDF,
    0x3F, 0xBF, 0x7F, 0xFF,
};

/*
 * The announcer level codes, stock ROM table at 0xFFFC9135 (image offset
 * 0xC9135): index 0..9 = -7..+2 dB. Index 7 (code 0x00) is the value
 * stock writes at boot and restores after every announcement.
 */
static const uint8_t dspLevelTable[10] = {
    0xF9, 0xFA, 0xFB, 0xFC, 0xFD, 0xFE, 0xFF, 0x00, 0x01, 0x02,
};

/*
 * The beep: 38 six-byte AMBE frames, stock ROM clip 0x10 at 0xFFFBEF7B
 * (image offset 0xBEF7B, 228 bytes). Stock has no tone opcode -- what the
 * user hears as a beep is this announcer clip.
 */
static const uint8_t dspBeepClip[228] = {
    0x8C, 0x19, 0x12, 0xC5, 0x1C, 0x0F, 0x8C, 0x5F, 0xFB, 0xBA, 0x2C, 0x17,
    0x90, 0xB7, 0xD9, 0x11, 0xEC, 0x18, 0x77, 0x66, 0x50, 0x3B, 0xE4, 0x23,
    0x73, 0x7C, 0x74, 0xB2, 0xEF, 0xC7, 0x73, 0x6E, 0xE8, 0xB3, 0x57, 0xFE,
    0x6F, 0x6E, 0xD1, 0x8E, 0x17, 0xC2, 0x6B, 0x74, 0xE8, 0xB3, 0xCF, 0xC5,
    0x67, 0x99, 0x64, 0xB3, 0xAF, 0x9C, 0x63, 0xCB, 0x87, 0x73, 0xA7, 0xCC,
    0x63, 0xCA, 0x9F, 0x9D, 0x67, 0xF3, 0x67, 0xDF, 0x4D, 0xA4, 0x2F, 0xE0,
    0x63, 0xD7, 0xD1, 0x2B, 0x67, 0xF9, 0x67, 0xCE, 0xA9, 0x23, 0xAF, 0xF2,
    0x6B, 0xD6, 0xB1, 0x3B, 0xAF, 0xC6, 0x6F, 0xCF, 0x3D, 0x1A, 0xEF, 0xB8,
    0x77, 0x9E, 0x34, 0xEA, 0x4F, 0xDE, 0x87, 0x36, 0xFD, 0x8A, 0x07, 0xA1,
    0x92, 0x3D, 0xEA, 0x09, 0xEE, 0x4B, 0x45, 0xEE, 0xCC, 0xD7, 0x68, 0x5E,
    0x99, 0x97, 0x6C, 0xF4, 0x20, 0x38, 0x45, 0xA6, 0x28, 0x55, 0xF8, 0x36,
    0xB1, 0x87, 0x54, 0x6F, 0x10, 0x1E, 0x81, 0x55, 0x37, 0x32, 0xB0, 0x7F,
    0xA8, 0x80, 0x8E, 0xC4, 0x28, 0x4E, 0x44, 0x49, 0xA3, 0x94, 0x10, 0x36,
    0x44, 0x5A, 0xD0, 0xEF, 0x60, 0x16, 0x44, 0x52, 0xB7, 0x95, 0xB0, 0x26,
    0x44, 0x15, 0x2F, 0x15, 0x60, 0x74, 0x44, 0x15, 0x02, 0x92, 0x90, 0x6E,
    0xCD, 0xC3, 0xB2, 0x6B, 0xE8, 0x22, 0x47, 0x76, 0xB4, 0x13, 0xA0, 0x2C,
    0x9B, 0x52, 0x08, 0x4F, 0x28, 0x34, 0x47, 0x03, 0x01, 0x3D, 0x70, 0x76,
    0xC2, 0x8D, 0xAC, 0x79, 0xA0, 0x7D, 0x46, 0x1B, 0x10, 0xD1, 0x60, 0x7C,
    0x8D, 0x88, 0xA4, 0x19, 0x90, 0x5C, 0x45, 0x4C, 0x9B, 0x3E, 0xE0, 0x5E,
};

/* The engine state. Everything but the beep sequencer's variables is
 * written from the RXI3/IRQ3 interrupts; 8-bit volatile accesses are
 * atomic on the RX. */
static volatile uint8_t txFrame[20]; /* the frame being clocked out */
static volatile uint8_t txLen, txIdx;
static volatile bool linkActive;     /* a burst owns the link, tail included */
static volatile bool dspReqSeen;     /* the DSP pulled DSP_REQ */
static volatile bool ready;          /* the hello reply arrived (0x14159) */
static volatile bool started;        /* the bring-up ran at least once */
static volatile uint8_t statusByte; /* the last 0x02 frame's first payload byte */
static volatile uint8_t lastStatus[4]; /* that frame, LEN..last payload byte */
static uint8_t rxBuf[0xA6];            /* ISR only: the frame being received */
static volatile uint8_t rxState, rxLen, rxIdx;
static volatile bool rxSync; /* false: drop until the next 0xFF filler */
static volatile uint16_t txFrames, rxFrames, rxOther, resyncs, statusFrames;
static volatile uint16_t
    resets;            /* completed bring-ups, the console waits on it */
static volatile bool resetReq;
static bool initsSent; /* the parameter blocks followed the hello reply */
static void sendInits(void);
static volatile uint16_t reqEdges, rxBytes;
static volatile uint8_t rawRx[16]; /* the first wire bytes since a bring-up */
static volatile uint8_t rawRxN;
static uint16_t bootMs = DSP_BOOT_MS;

/* The beep sequencer, all of it on the housekeeping thread. */
enum beepState { BEEP_IDLE, BEEP_LEVEL, BEEP_CLIPS, BEEP_BUSY, BEEP_RESTORE };
static uint8_t beepState;
static uint8_t beepLevel;
static uint8_t clipIdx;
static uint16_t noProgress; /* consecutive polls without a frame sent */
static bool busyRose;       /* the status announce-busy bit was seen set */
static long long lastFrame; /* ms tick of the last 0x12 sent */
static long long busyDeadline;
static uint16_t beepsDone, beepsAbort;

/**
 * Stock FUN_fff67ae6's register set, run at the start of every burst as
 * stock does (FUN_fff69172): clock-synchronous, PCLK/4 with BRR 3
 * (768 kbit/s), LSB-first wire order, RXI3/ERI3 enabled, the RxD3 input
 * buffer (P16, ICR bit 6) with it.
 */
static void linkInit(void)
{
    PORT_ICR(1) |= 0x40u;
    sci_initSync(DSP_SCI, 0x81, 0x03, 0xF2, 0x00);
}

/** The wire form of a logical byte: stock's bit reversal. */
static uint8_t wire(uint8_t b)
{
    return dspBitRev[b];
}

/**
 * Start a burst from idle: strobe low, first byte out. Interrupts masked
 * so an IRQ3 or a pending RXI3 cannot interleave a second start; the
 * RXI3 chain owns the link from here until it stops writing TDR.
 */
static void burstStart(uint8_t firstLogical)
{
    __asm volatile("clrpsw i" ::: "memory");
    if (!linkActive) {
        linkActive = true;
        PORT_DR(1) &= (uint8_t)~DSP_STB_BIT;
        linkInit();
        sci_writeSync(DSP_SCI, wire(firstLogical));
    }
    __asm volatile("setpsw i" ::: "memory");
}

/**
 * Stage a frame and start its burst. Logical bytes, [LEN]..[FF] included.
 *
 * @return false when a burst is in flight; the caller retries.
 */
static bool sendFrame(const uint8_t *f, uint8_t n)
{
    if (linkActive)
        return false;

    for (uint8_t i = 0; i < n; i++)
        txFrame[i] = f[i];
    txLen = n;
    txIdx = 1; /* byte 0 goes out below */
    txFrames++;
    burstStart(f[0]);
    return true;
}

/**
 * sendFrame with a bounded retry: a burst drains in about 100 us, so one
 * millisecond of waiting virtually always succeeds.
 */
static void sendWait(const uint8_t *f, uint8_t n)
{
    long long end = getTick() + 100;
    while ((!sendFrame(f, n)) && (getTick() < end))
        sleepFor(0, 1);
}

/**
 * A filler burst: the DSP pulled DSP_REQ and has a frame for us. The line
 * is read as well as its edge: the DSP raises it while the hello's burst
 * still runs, a filler goes before its frame is loaded, and it then holds
 * the line high with nothing left to see (bench, 2026-12-15).
 */
static void pumpReq(void)
{
    const bool reqHigh = (PORT_PORT(3) & 0x08u) != 0; /* P33, DSP_REQ */

    if ((dspReqSeen || reqHigh) && (!linkActive)) {
        dspReqSeen = false;
        txLen = 0;
        txIdx = 0;
        burstStart(0xFF);
    }
}

/**
 * One received byte, already bit-reversed back to logical order: the
 * frame parser. The frame is [LEN][OP][payload][FF] with LEN counting
 * OP + payload + FF; a bad LEN or a missing terminator drops the frame
 * and waits for the next 0xFF filler, as stock's parser does.
 */
static void rxParse(uint8_t b)
{
    if (!rxSync) {
        if (b == 0xFF)
            rxSync = true; /* the filler ends the resync */
        return;
    }

    switch (rxState) {
        case 0:         /* expecting LEN */
            if (b == 0xFF)
                return; /* idle filler */
            if ((b < 1) || (b > 0xA6)) {
                resyncs++;
                rxSync = false;
                return;
            }
            rxLen = b;
            rxIdx = 0;
            rxState = 1;
            return;

        case 1: /* OP and payload, rxLen bytes, the last one the terminator */
            rxBuf[rxIdx++] = b;
            if (rxIdx < rxLen)
                return;
            rxState = 0;
            if (rxBuf[rxLen - 1] != 0xFF) {
                resyncs++;
                rxSync = false;
                return;
            }
            break;

        default:
            return;
    }

    /* A complete frame: the two opcodes this stage consumes. */
    if ((rxLen == 0x16) && (rxBuf[0] == 0x00)) {
        /* the hello reply: 20 bytes, stock's DSP-ready flag 0x14159 */
        ready = true;
        rxFrames++;
    } else if ((rxLen == 0x04) && (rxBuf[0] == 0x02)) {
        /* unsolicited status: bit 7 playback busy, bit 6 announce busy */
        statusByte = rxBuf[1];
        lastStatus[0] = 0x04;
        lastStatus[1] = 0x02;
        lastStatus[2] = rxBuf[1];
        lastStatus[3] = rxBuf[2];
        statusFrames++;
        rxFrames++;
    } else {
        rxOther++;
    }
}

void dspHost_rxIsr(uint8_t c)
{
    /* One byte was exchanged both ways: strobe high, take what the DSP
     * sent, then decide whether another byte follows. */
    PORT_DR(1) |= DSP_STB_BIT;
    if (c != 0xFF)
        rxBytes++;
    if (rawRxN < sizeof(rawRx))
        rawRx[rawRxN++] = c;
    rxParse(wire(c));

    uint8_t next;
    if (txIdx < txLen) {
        next = txFrame[txIdx++];
    } else if ((dspReqSeen) || (rxState != 0)) {
        dspReqSeen = false; /* being serviced: keep the clocks coming */
        next = 0xFF;
    } else {
        linkActive = false; /* the burst ends, the link goes idle */
        return;
    }

    PORT_DR(1) &= (uint8_t)~DSP_STB_BIT;
    sci_writeSync(DSP_SCI, wire(next));
}

/** DSP_REQ (IRQ3, vector 67): stock FUN_fff68875 is exactly this. */
__attribute__((interrupt)) void isr_vector_67(void)
{
    ICU_IR(VECT_IRQ(3)) = (uint8_t)~1u;
    dspReqSeen = true;
    reqEdges++;
}

/**
 * IRQ3 enable, stock FUN_fff640af's sequence: detection off, priority,
 * rising edge, the P33 input buffer, then detection and the vector on.
 * The priority is 5 where stock wrote 3: Smalight armed every vector at
 * boot, miosix does not, and the SCI driver's channels all run at 5.
 */
static void irq3Enable(void)
{
    ICU_IER(VECT_IRQ(3)) &= (uint8_t)~ICU_IER_BIT(VECT_IRQ(3));
    ICU_IRQER(3) &= (uint8_t)~0x01u;
    ICU_IPR_IRQ(3) = IRQ3_PRIO;
    ICU_IRQCR(3) = (uint8_t)((ICU_IRQCR(3) & 0xF3u) | IRQCR_RISING);
    PORT_ICR(3) |= 0x08u;
    /* The input buffer needs a moment before the pin reads back; stock
     * spins on it unconditionally, this is bounded for an emulator that
     * does not model the register. */
    for (volatile uint32_t i = 0; i < 10000u; i++) {
        if ((PORT_ICR(3) & 0x08u) != 0)
            break;
    }
    ICU_IR(VECT_IRQ(3)) = (uint8_t)~1u;
    ICU_IRQER(3) |= 0x01u;
    ICU_IER(VECT_IRQ(3)) |= ICU_IER_BIT(VECT_IRQ(3));
}

/**
 * Bounded wait for a flag, servicing the DSP's requests meanwhile: its
 * reply frames need our filler clocks to arrive at all.
 */
static bool waitFor(volatile bool *flag, long long ms)
{
    long long end = getTick() + ms;
    while (getTick() < end) {
        pumpReq();
        if (*flag)
            return true;
        sleepFor(0, 5);
    }

    return *flag;
}

bool dspHost_start(void)
{
    started = true;
    ready = false;
    statusByte = 0;
    lastStatus[0] = lastStatus[1] = lastStatus[2] = lastStatus[3] = 0;
    rxState = 0;
    rxSync = true;
    dspReqSeen = false;
    linkActive = false;
    txLen = 0;
    beepState = BEEP_IDLE; /* a reset supersedes any beep in flight */
    txFrames = rxFrames = rxOther = resyncs = 0;
    statusFrames = 0;
    reqEdges = rxBytes = 0;
    rawRxN = 0;

    /* Stock's power-on, FUN_fff62e9b: leave power-down, wait, hold the
     * DSP in reset while the link's pins take their idle levels. */
    PORT_DR(6) &= (uint8_t)~DSP_PD_BIT; /* P62 already low: as stock writes */
    sleepFor(0, PD_RELEASE_MS);
    PORT_DR(1) = 0xF8;                  /* FUN_fff67b8a: P10 low = reset, */
    PORT_DDR(1) = 0xB9;                 /* STB/SCK/TxD latched high */

    irq3Enable();

    /* Stock FUN_fff68863: P10 becomes an input, the pull-up on DSP_RESET
     * releases it, and the C5517 self-boots from its NOR. */
    PORT_DDR(1) = 0xB8;
    sleepFor(0, bootMs);

    /* The hello; nothing else goes out until the answer (section 3.1).
     * Stock sends it at R+412 ms or later (dsp-poweron.md). */
    static const uint8_t hello[] = { 0x03, 0x00, 0x01, 0xFF };
    sendWait(hello, sizeof(hello));
    initsSent = false;
    resets++;

    /* Stock waits for the reply without a bound; the poll keeps serving
     * DSP_REQ and sends the parameter blocks whenever the reply lands */
    if (!waitFor(&ready, HELLO_REPLY_MS))
        return false;

    sendInits();
    return true;
}

/**
 * The two parameter blocks stock marks dirty at reset and sends right
 * after the hello reply (section 3.2).
 */
static void sendInits(void)
{
    /* Whether the DSP needs them before audio is open, but stock always
     * sends them before a beep. */
    static const uint8_t init30[] = {
        0x12, 0x30, 0x60, 0x00, 0x00, 0x00, 0x2A, 0xF8, 0x00, 0x0A,
        0x00, 0x50, 0x00, 0x50, 0x00, 0x00, 0x00, 0x01, 0xFF,
    };
    static const uint8_t init31[] = {
        0x0C, 0x31, 0x02, 0x78, 0x00, 0x01, 0x00,
        0x03, 0x00, 0x05, 0x00, 0x02, 0xFF,
    };
    sendWait(init30, sizeof(init30));
    sendWait(init31, sizeof(init31));
    initsSent = true;
}

bool dspHost_beep(uint8_t level)
{
    if ((!ready) || (beepState != BEEP_IDLE) || (level > 9))
        return false;

    beepLevel = level;
    busyRose = false;
    noProgress = 0;
    clipIdx = 0;
    beepState = BEEP_LEVEL;
    return true;
}

/** Give the sequencer up, from any state: a wedged link, a dead DSP or a
 *  stalled flow-control line must not block the next beep forever. */
static void beepAbort(void)
{
    beepState = BEEP_IDLE;
    beepsAbort++;
}

/** The level frame: [04][14][00][code][FF], stock FUN_fff68f64's builder. */
static bool sendLevelFrame(uint8_t level)
{
    uint8_t f[5] = { 0x04, 0x14, 0x00, dspLevelTable[level], 0xFF };
    return sendFrame(f, sizeof(f));
}

/**
 * One poll step of the beep sequencer. The 10 ms housekeeping period is
 * the pacing: one clip frame per pass, as stock streams one per main-loop
 * pass, gated by P47; the level goes back to stock's default at the end,
 * with the announce-busy handshake bounded so a dead DSP cannot hold it.
 */
static void beepStep(void)
{
    if (beepState == BEEP_IDLE)
        return;

    /* The busy handshake starts with the first frame (stock's 0x13EEF):
     * busy counts once the status bit has been seen set. */
    if ((statusByte & 0x40u) != 0)
        busyRose = true;

    switch (beepState) {
        case BEEP_LEVEL:
            if (sendLevelFrame(beepLevel)) {
                beepState = BEEP_CLIPS;
                lastFrame = getTick();
                noProgress = 0;
            } else if (++noProgress > BEEP_ABORT_POLLS) {
                beepAbort();
            }
            return;

        case BEEP_CLIPS: {
            long long now = getTick();
            if (now - lastFrame < DSP_BEEP_FRAME_GAP_MS)
                return;

            /* P47: the DSP's flow control; stock would wait here forever. */
            if ((PORT_PORT(4) & P47_FLOW) == 0) {
                if (++noProgress > BEEP_ABORT_POLLS)
                    beepAbort();
                return;
            }

            uint8_t f[9] = { 0x08, 0x12, 0, 0, 0, 0, 0, 0, 0xFF };
            for (uint8_t i = 0; i < 6; i++)
                f[2 + i] = dspBeepClip[clipIdx * 6 + i];
            if (sendFrame(f, sizeof(f))) {
                lastFrame = now;
                noProgress = 0;
                if (++clipIdx == BEEP_FRAMES) {
                    beepState = BEEP_BUSY;
                    busyDeadline = now + DSP_BEEP_BUSY_TIMEOUT_MS;
                }
            } else if (++noProgress > BEEP_ABORT_POLLS) {
                beepAbort();
            }
            return;
        }

        case BEEP_BUSY:
            /* Done once the announce-busy bit rose and cleared again; the
         * bound ends it even if the DSP never pushes status. */
            if (((busyRose) && ((statusByte & 0x40u) == 0))
                || (getTick() >= busyDeadline))
                beepState = BEEP_RESTORE;
            return;

        default: /* BEEP_RESTORE */
            if (sendLevelFrame(DSP_BEEP_LEVEL_DEFAULT)) {
                beepState = BEEP_IDLE;
                beepsDone++;
            } else if (++noProgress > BEEP_ABORT_POLLS) {
                beepAbort();
            }
            return;
    }
}

void dspHost_poll(void)
{
    if (resetReq) {
        resetReq = false;
        dspHost_start();
        return;
    }

    pumpReq();
    if (ready && !initsSent && !linkActive)
        sendInits();
    beepStep();
}

bool dspHost_clock(uint8_t n)
{
    uint8_t f[sizeof(txFrame)];
    if (n > sizeof(f))
        n = sizeof(f);
    for (uint8_t i = 0; i < n; i++)
        f[i] = 0xFF;
    return sendFrame(f, n);
}

uint8_t dspHost_rawRx(uint8_t *out, uint8_t max)
{
    uint8_t n = (rawRxN < max) ? rawRxN : max;
    for (uint8_t i = 0; i < n; i++)
        out[i] = rawRx[i];
    rawRxN = 0;
    return n;
}

void dspHost_setBootMs(uint16_t ms)
{
    bootMs = ms;
}

void dspHost_holdReset(bool hold)
{
    if (!hold) {
        resetReq = true;
        return;
    }

    /* P10 driven low, as stock's FUN_fff67b8a does before a release */
    ready = false;
    PORT_DR(1) &= (uint8_t)~0x01u;
    PORT_DDR(1) |= 0x01u;
}

void dspHost_requestReset(void)
{
    resetReq = true;
}

bool dspHost_present(void)
{
    return ready;
}

uint8_t dspHost_status(void)
{
    return statusByte;
}

void dspHost_diag(struct dspDiag *out)
{
    out->started = started;
    out->present = ready;
    out->ready = ready;
    out->status = statusByte;
    for (unsigned i = 0; i < 4; i++)
        out->lastStatus[i] = lastStatus[i];
    out->beepState = beepState;
    out->beepLevel = beepLevel;
    out->linkActive = linkActive;
    out->dspReq = dspReqSeen;
    out->txFrames = txFrames;
    out->rxFrames = rxFrames;
    out->rxOther = rxOther;
    out->resyncs = resyncs;
    out->beepsDone = beepsDone;
    out->beepsAbort = beepsAbort;
    out->resets = resets;
    out->reqEdges = reqEdges;
    out->rxBytes = rxBytes;
    out->bootMs = bootMs;
}
