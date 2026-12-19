/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The ID-5100's C5517 DSP as the OpenRTX main's audio engine, stage 1:
 * the stock bring-up, the unsolicited status frames and the PCM player.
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
 *
 * With the id5100-dsp firmware in place of Icom's (its hello carries the
 * "ORTX-DSP" magic) the same link carries its messages (dsp_proto.h), and
 * this file is the M17 modem of interfaces/m17modem.h: received frames
 * come in as OP_RX_SYMBOLS, symbols to transmit go out as OP_TX_SYMBOLS
 * while the DSP holds DSP_REMP (P47) high. With Icom's firmware M17 is not
 * available and nothing of this runs.
 */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "dsp_host.h"
#include "dsp_m17.h"
#include "dsp_phy.h"
#include "dsp_proto.h"
#include "dsp_update.h"
#include "dsp_vocoder.h"
#ifdef CONFIG_RADIO_PA_KEYING
#include "pa_keyer.h"
#include "radio_ID5100.h"
#endif
#ifdef CONFIG_ID5100_DIGIMODES
#include "dsp_fsk.h"
#endif
#include "interfaces/m17modem.h"
#include "toneSine_ID5100.h"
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
#define P46_FLOW 0x40u    /* PIDR4.6, DSP_DEMP: id5100-dsp's PCM room (0.6) */
#define IRQ3_PRIO 5u      /* as the SCI driver: above the kernel tick */

/* Stock FUN_fff62e9b's waits: 10 ms after the power-down release, then
 * after the reset release 110 ms and about 210 + 90 ms more of other init
 * before the hello (dsp-protocol.md 5.1), which stock never resends. The
 * reply windows are ours, sized so a dead DSP costs under a second. */
#define PD_RELEASE_MS 10
#define DSP_BOOT_MS 410
#define HELLO_REPLY_MS 250

/* The PCM player (dsp-beep-playback.md 5.5, 5.6 B): 0x17 frames of 80
 * samples, 10 ms at 8 kHz, played from a ring the DSP starts on CA.4. */
#define PCM_RATE 8000u
#define PCM_SAMPLES 80u
#define PCM_FRAME_LEN DSPPCM_FRAME_LEN /* A5 17 id seq..FF */
#define PCM_FRAME_MS 10
#define PCM_MIN_FRAMES 5 /* below 50 ms the DSP waits ~100 ms to play */
#define PCM_LEAD_MS 100  /* an open tone is generated this far ahead */
#define PCM_DELAY_MS 30  /* a stream plays this long after its first event */
#define PCM_AHEAD_MS 300 /* a timed tone is generated up to this far ahead */
#define PCM_TAIL_MS 60   /* silence after the last tone, before the stop */
#define PCM_ARM_MS 20    /* the player on this long before its first frame */
#define PCM_DRAIN_MS 100 /* the DSP's output ring, 62 ms, and margin */
#define PCM_EVENTS 16    /* tone changes queued ahead of their time */
/* Frames a poll sends at most: 4 x 166 bytes, well inside the DSP's 1024-byte
 * receive ring (fw/hostlink.c), and still 4 times real time */
#define PCM_BURST 4u
#define PCM_SPMS (PCM_RATE / 1000u) /* samples per ms */
#define PCM_C9_PLAY 0x08u   /* C9.3, channel 0 (C9.0 = 0): band A's speaker */
#define PCM_CA_START 0x10u  /* CA.4 */
#define PCM_C9_CHAN_B 0x01u /* C9.0: channel 1, band B's speaker */
#define PCM_TONE_PEAK 8192  /* -12 dBFS; the band's volume knob sets the rest */
#define TONE_SINE_PEAK 508

/* Frames: the longest LEN stock accepts, and ours (dsp_proto.h's frames go
 * up to the 0xFE the 0xFF filler leaves) */
#define STOCK_MAX_LEN 0xA6u
#define ORTX_MAX_LEN 0xFEu
#define HELLO_REPLY_LEN 0x16u  /* OP, the 20 bytes, FF */
#define HELLO_PROTO (1u + 16u) /* the protocol version in the reply */
#define UPDATE_PROTO_MINOR 4u  /* id5100-dsp answers the stock C1 */
#define UPD_REPLY_LEN 0x02u    /* Image A's 02 C1 FF and 02 CE FF */
#define UPD_CF_POLL_US 20u     /* a CF's reply is polled this often */
#define UPD_CF_POLLS 2500u     /* for 50 ms (stock waits 30 ticks) */

/* M17 (interfaces/m17modem.h): the DSP firmware's protocol 0.2 brought it,
 * 0.3 the polarity parameter and the longer status; a major version other
 * than ours is not understood. Received frames wait in a few slots for the
 * rtx thread; the DSP demodulates the band of the receiver the rtx drives.
 * The DSP keeps its TX DAC 10 ms ahead of the symbols and its shaper's
 * tail is under 2 ms (id5100-dsp docs/protocol.md). */
#define M17_PROTO_MINOR 2u
#define POL_PROTO_MINOR 3u
#define SELFTEST_PROTO_MINOR 5u /* OP_SELFTEST, the M17 self-test */
#define PCM_PROTO_MINOR 6u      /* the 0x17 player, DSP_DEMP, the 0x18 mic */

/* Sampled audio through the player (voice prompts, M17 voice) and from the
 * mic: 8 kHz, one FIFO each way. The voice FIFO holds 80 ms, so a decoder
 * writing into it runs at most that far ahead of the stream; the stream
 * starts once VOICE_PREROLL samples wait, and while voice is on a frame
 * waits for its samples unless it is due within VOICE_MIN_MS. */
#define VOICE_FIFO 640u
#define VOICE_PREROLL 320u
#define VOICE_MIN_MS 30
#define MIC_FIFO 2048u      /* 256 ms of 0x18 frames, from the RXI3 interrupt */
#define MIC_FRAME_LEN 0xA6u /* LEN of an 0x18: OP, 4-byte header, 160, FF */
#define M17_RX_SLOTS 4u
#define M17_RX_PAYLOAD (RXS_SYMBOLS + RX_M17_SYMBOLS)
#define M17_KINDS (RXK_LOST + 1u)
#if (RXK_LOST + 1) != DSP_M17_KINDS
#error "struct dspDiag's m17Kinds does not hold every RXK_* kind"
#endif
#define M17_SYMBOL_RATE 4800u
#ifdef CONFIG_ID5100_M17_TX
#define M17_TX_PATH 1   /* the DV transmit path is built (radio_enableTx()) */
#else
#define M17_TX_PATH 0   /* see m17modem_send() */
#endif
#define M17_DRAIN_MS 15 /* the DAC lead and the shaper's tail, rounded up */

/* The modes of the modem engine (dsp_phy.h): OP_PHY_RX and OP_PHY_TX came
 * with protocol 0.6 of the multimode firmware. A DSP of that protocol
 * without them NAKs the mode, and the modes then hear nothing. They key
 * the DV path only in the builds with its transmit (CONFIG_ID5100_DIGITAL_TX,
 * radio_enableTx()). */
#define PHY_PROTO_MINOR 6u
#define PHY_POLL_MS 2u
#ifdef CONFIG_ID5100_DIGITAL_TX
#define PHY_TX_PATH 1
#else
#define PHY_TX_PATH 0
#endif
#define M17_LEVEL_DEFAULT 8192u /* the firmware's PARAM_M17_LEVEL default */
/* Ours: twice it. The DAC holds 32767, and M17's shaped symbols peak at
 * 1.46 times the +3 level (1.41 for the preamble): 16384 leaves 3.3 dB,
 * the DV deviation scale (Id5100Radio.hpp) does the rest */
#define M17_LEVEL_MAIN 16384u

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

/* The engine state. Everything but the player's variables is written from
 * the RXI3/IRQ3 interrupts; 8-bit volatile accesses are atomic on the RX. */
static volatile uint8_t txFrame[PCM_FRAME_LEN]; /* the frame clocked out */
static volatile uint8_t txLen, txIdx;
static volatile bool linkActive;    /* a burst owns the link, tail included */
static volatile bool dspReqSeen;    /* the DSP pulled DSP_REQ */
static volatile bool ready;         /* the hello reply arrived (0x14159) */
static volatile bool started;       /* the bring-up ran at least once */
static volatile uint8_t statusByte; /* the last 0x02 frame's first payload byte */
static volatile uint8_t lastStatus[4]; /* that frame, LEN..last payload byte */
static uint8_t rxBuf[ORTX_MAX_LEN];    /* ISR only: the frame being received */
static volatile uint8_t rxState, rxLen, rxIdx;
static volatile bool rxSync; /* false: drop until the next 0xFF filler */
static volatile uint16_t txFrames, rxFrames, rxOther, resyncs, statusFrames;
static volatile uint16_t
    resets; /* completed bring-ups, the console waits on it */
static volatile bool resetReq;
static volatile bool helloSeen; /* a hello reply came: reapply() is due */
static uint16_t hellos, reapplies, flagFrames, m17Enters;
static void reapply(void);
static bool initsSent; /* the parameter blocks followed the hello reply */
static void sendInits(void);
static int setParam(uint8_t param, uint16_t value);
static void phyTraceIn(const uint8_t *p, size_t len);
static uint8_t polWanted(void);
static void polUpdate(void);
static bool phyAvailable(void);
static int phyEnter(uint8_t mode);
static volatile uint16_t reqEdges, rxBytes;
static volatile uint8_t rawRx[16]; /* the first wire bytes since a bring-up */
static volatile uint8_t rawRxN;
static uint16_t bootMs = DSP_BOOT_MS;
static volatile bool ortx;             /* the hello came from id5100-dsp */
static volatile uint16_t ortxProto;    /* its protocol, major << 8 | minor */
static volatile uint8_t helloText[16]; /* the hello reply's two strings */

/* The boot-flash update (dsp_update.c): while a session runs, the poll
 * only services DSP_REQ, and Image A's two-byte replies are latched. */
static volatile bool updating;
static volatile uint16_t updAcks; /* 02 C1 / 02 CE replies received */
static volatile uint8_t updAckOp; /* the latest one's opcode */
static uint16_t updMark;          /* updAcks when the last frame went */

/* M17: frames in from the RXI3 interrupt, out to the rtx thread */
struct m17RxSlot {
    uint8_t len;
    uint8_t data[M17_RX_PAYLOAD];
};
static struct m17RxSlot m17Rx[M17_RX_SLOTS];
static volatile uint8_t m17Head, m17Tail; /* ISR writes head, thread tail */
static volatile bool m17On;               /* the DSP was put in its M17 mode */
static volatile bool m17Wanted; /* M17 is started: restore it after a reset */
static volatile uint8_t m17WantBand; /* the rtx's receiver: 0 A, 1 B */
static volatile bool borrowed;       /* another feature holds the DSP's mode */
static volatile uint16_t modeEpoch; /* +1 at each mode change, self-test, reset */
static uint8_t m17Band;             /* the band the DSP was set to */
#if DSP_TX_DAC_INVERTED
static volatile uint8_t m17Pol = POL_TX; /* PARAM_M17_POL wanted */
#else
static volatile uint8_t m17Pol; /* PARAM_M17_POL wanted */
#endif
/* The receivers' frequencies (Radio::poll()), for their discriminators'
 * polarity (hwconfig.h DSP_RX_DISC_*), and PARAM_M17_POL as last sent since
 * the hello, POL_UNSENT none */
#define POL_UNSENT 0xFFu
static volatile uint32_t rxHz[2];
static uint8_t polSent = POL_UNSENT;
static uint16_t polSends;
static volatile uint16_t m17Level = M17_LEVEL_MAIN; /* PARAM_M17_LEVEL */
static volatile bool m17LevelSet; /* set by hand: key-ups leave it alone */
static uint8_t m17TxSeq, m17RxSeq;
static bool m17RxSeqValid;
static long long m17TxEndAt; /* when the symbols sent are all on air, ms */
static volatile uint16_t m17RxFrames, m17RxGaps, m17RxDrops, m17TxFrames,
    m17TxNaks;
static volatile uint16_t m17Kinds[M17_KINDS]; /* frames by RXK_* kind */
static volatile uint16_t m17Locks;            /* of those, new locks */
static volatile uint8_t m17Quality;           /* the latest with symbols */
/* Starting, stopping and setting the M17 mode up: the rtx thread, the
 * housekeeping poll and the console all do, each a few frames in a row. */
static pthread_mutex_t m17Mutex = PTHREAD_MUTEX_INITIALIZER;

/* The modes of the modem engine: their symbols in from the RXI3 interrupt,
 * out to the rtx thread, through dsp_phy.c's queue; the mode follows the
 * rtx's receiver as M17's does (m17WantBand), set up under m17Mutex */
static struct dspPhyRx phyRx;
static volatile bool phyOn;        /* the DSP was put in a PHY mode */
static volatile uint8_t phyWanted; /* MODE_* started, 0 none: restored */
static uint8_t phyBand;            /* the band the DSP was set to */
/* DMR's bursts timed by the DSP (protocol 0.9, PHT_SLOT): the sink's slot
 * mode, the schedule's parameters, the last OP_PHY_TX_BURST */
#define DMR_TX_PROTO_MINOR 9u
/* An OP_PHY_TX_BURST's time on the link, us: 16 bytes at 768 kbit/s */
#define TXB_LINK_US 200u
static volatile bool phySlotMode;
static int16_t dmrTxOffset = -50;
static uint16_t dmrTxHold = 10;
static volatile uint32_t txbCount;
static volatile uint8_t txbLast[TXB_LEN_ALL];
static volatile bool phyRefused;   /* the DSP NAKed the mode */
static uint8_t phyTxSeq;
static long long phyTxEndAt; /* when the symbols sent are all on air, ms */
static volatile uint16_t phyTxFrames, phyTxNaks;
static uint16_t phyTxLevel;  /* dspHost_keyPhyLevel(), for the sink's start */
#ifdef CONFIG_SYMBOL_MODEM
static bool phyTxEntered;    /* the sink entered the PHY mode for its TX */
static uint8_t phyTxMode, phyTxLevels;
static uint16_t phyTxNakMark;
#endif

/* dspHost_capture(): OP_CAPTURE samples go to capBuf while capWant > capGot */
static int16_t *volatile capBuf;
static volatile uint16_t capWant;
static volatile uint16_t capGot;

/* dspHost_selftest(): the OP_SELFTEST_REPLY payload goes to sltBuf while
 * sltWant is set */
static uint8_t *volatile sltBuf;
static volatile uint8_t sltSize, sltLen;
static volatile bool sltWant;

/* The id5100-dsp firmware's replies, from the RXI3 interrupt */
/* The latest OP_STATUS payload, with room for a later firmware's grown
 * sections (its fields past ours are skipped) */
#define ORTX_STATUS_ROOM (ST_LEN + 32)
static uint8_t ortxStatus[ORTX_STATUS_ROOM];
static volatile uint8_t ortxStatusLen;
static volatile uint16_t ortxStatusCount;
static volatile uint16_t naks; /* OP_NAK of any opcode */
static volatile uint8_t nakOp, nakReason;

/* The PCM player, all of it on the housekeeping thread but the tone's
 * frequency, which any thread sets. */
enum pcmState { PCM_IDLE, PCM_ARMED, PCM_PLAY, PCM_DRAIN };
static uint8_t pcmState;

/* Tone changes, each at its own time: the senders' times mapped onto this
 * clock with the first one of a stream, so a beep lasts what its sender
 * timed, however late its messages arrive (up to PCM_DELAY_MS - LEAD). */
struct toneEvent {
    long long at; /* ms, local */
    uint16_t hz;  /* 0 = silence */
};
static struct toneEvent events[PCM_EVENTS];
static volatile uint8_t evHead, evTail; /* push at head, pop at tail */
static bool anchorValid;                /* a stream's clock mapping holds */
static long long lastAt;                /* the latest event queued, local */
static uint16_t lastHz;                 /* and its tone: 0, the end known */
static uint16_t anchorSender;           /* the sender's time of the first */
static long long anchorLocal;           /* and when it plays here */

static long long streamStart;           /* ms, local: sample 0 of the stream */
static uint32_t genSamples;             /* samples generated so far */
static uint16_t curHz;                  /* the tone at the generation point */
static long long silentFrom; /* the generation time the last tone ended */
static uint32_t tonePhase;
static uint16_t pcmSeq;      /* frames sent since the player started */
static long long pcmEndAt;   /* when the last frame has played */
static long long armedAt;    /* when the player went on */
static long long playStart;  /* when the DSP was first told to start */
static uint16_t pcmFrames, pcmUnderruns;
static uint8_t pcmBand;      /* the stream's speaker: 0 A, 1 B */

/* The vocoder plays on the player by itself (dspHost_vocSpeaker()) */
static volatile bool vocSpeaker;
static int vocBandNow(void);
static volatile uint8_t vocBand; /* on this band's speaker */

/* Voice into the player: the producer (an audio stream's thread) writes
 * at head, the housekeeping poll reads at tail */
static int16_t voiceBuf[VOICE_FIFO];
static volatile uint16_t voiceHead, voiceTail;
static volatile bool voiceWanted; /* a voice stream is open */
static uint16_t voiceGaps;        /* samples the stream lacked, filled silent */
/* Playing streams, per poll: the flow line high or low when the stream had
 * a frame due; and the polls a voice frame waited for its samples */
static uint16_t flowHigh, flowLow, voiceWaits;
static uint16_t voicePeak; /* silence or speech: what the decoder wrote */

/* The mic, from 0x18 frames: the RXI3 interrupt writes, a reader thread
 * takes */
/* On the heap while the mic runs: 4 KB an M17 call's Codec 2 decoder needs
 * more (the static RAM budget, linker_script.ld) */
static int16_t *volatile micBuf;
static volatile uint16_t micHead, micTail;
static volatile bool micOn;
static volatile uint16_t micFrames, micDrops, micGaps;
static uint16_t micSeq;
static bool micSeqValid;

/* NAKs of OP_TX_SYMBOLS when the transmission started */
static uint16_t m17TxNakMark;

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
 * Claim the idle link for a burst. Interrupts masked: the housekeeping
 * poll, the rtx thread (M17) and the console all start bursts.
 *
 * @return false while a burst is in flight.
 */
static bool claimLink(void)
{
    bool claimed = false;

    __asm volatile("clrpsw i" ::: "memory");
    if (!linkActive) {
        linkActive = true;
        claimed = true;
    }
    __asm volatile("setpsw i" ::: "memory");

    return claimed;
}

/**
 * Start the claimed burst: strobe low, first byte out. Interrupts masked
 * so a pending RXI3 cannot interleave; the RXI3 chain owns the link from
 * here until it stops writing TDR.
 */
static void burstStart(uint8_t firstLogical)
{
    __asm volatile("clrpsw i" ::: "memory");
    PORT_DR(1) &= (uint8_t)~DSP_STB_BIT;
    linkInit();
    sci_writeSync(DSP_SCI, wire(firstLogical));
    __asm volatile("setpsw i" ::: "memory");
}

/** burstStart() for interrupt context, where interrupts are already off. */
static void burstStartIsr(uint8_t firstLogical)
{
    PORT_DR(1) &= (uint8_t)~DSP_STB_BIT;
    linkInit();
    sci_writeSync(DSP_SCI, wire(firstLogical));
}

/**
 * Stage a frame and start its burst. Logical bytes, [LEN]..[FF] included.
 *
 * @return false when a burst is in flight; the caller retries.
 */
static bool sendFrame(const uint8_t *f, uint8_t n)
{
    if (!claimLink())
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
static bool sendWait(const uint8_t *f, uint8_t n)
{
    long long end = getTick() + 100;
    bool sent;
    while (!(sent = sendFrame(f, n)) && (getTick() < end))
        sleepFor(0, 1);

    return sent;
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

    if ((dspReqSeen || reqHigh) && claimLink()) {
        dspReqSeen = false;
        txLen = 0;
        txIdx = 0;
        burstStart(0xFF);
    }
}

/**
 * Keep an OP_RX_SYMBOLS payload for the rtx thread, if M17 runs and a slot
 * is free. RXI3 interrupt context.
 */
static void m17RxIn(const uint8_t *payload, uint8_t len)
{
    const uint8_t next = (uint8_t)((m17Head + 1u) % M17_RX_SLOTS);

    if (!m17On || (len < RXS_SYMBOLS) || (len > M17_RX_PAYLOAD)
        || (payload[RXS_BAND] != m17WantBand))
        return;

    /* Counted here, whoever takes the frames: the console's tally */
    const uint8_t kind = payload[RXS_KIND] & RXK_MASK;
    if (kind < M17_KINDS)
        m17Kinds[kind]++;
    if ((payload[RXS_KIND] & RXK_NEW_LOCK) != 0)
        m17Locks++;
    if (len > RXS_SYMBOLS)
        m17Quality = payload[RXS_QUALITY];

    if (next == m17Tail) {
        m17RxDrops++;
        return;
    }

    m17Rx[m17Head].len = len;
    memcpy(m17Rx[m17Head].data, payload, len);
    m17Head = next;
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
            if ((b < 1) || (b > (ortx ? ORTX_MAX_LEN : STOCK_MAX_LEN))) {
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

    /* A complete frame: the two opcodes this stage consumes, and with the
     * id5100-dsp firmware its M17 messages. */
    if ((rxLen == HELLO_REPLY_LEN) && (rxBuf[0] == OP_HELLO)) {
        /* the hello reply: 20 bytes, stock's DSP-ready flag 0x14159; ours
         * starts with its magic */
        ortx = (memcmp(&rxBuf[1], HELLO_MAGIC, 8) == 0);
        ortxProto = ortx ? (uint16_t)((rxBuf[HELLO_PROTO] << 8)
                                      | rxBuf[HELLO_PROTO + 1]) :
                           0;
        for (unsigned i = 0; i < sizeof(helloText); i++)
            helloText[i] = rxBuf[1 + i];
        ready = true;
        helloSeen = true;
        hellos++;
        rxFrames++;
    } else if ((rxLen == UPD_REPLY_LEN)
               && ((rxBuf[0] == DSPUPD_ACK_ENTER)
                   || (rxBuf[0] == DSPUPD_ACK_CF))) {
        /* Image A's update replies (dsp_update.h) */
        updAckOp = rxBuf[0];
        updAcks++;
        rxFrames++;
    } else if (ortx && (rxBuf[0] == OP_RX_SYMBOLS)) {
        m17RxIn(&rxBuf[1], (uint8_t)(rxLen - 2));
        rxFrames++;
    } else if (ortx && (rxBuf[0] == OP_PHY_RX)) {
        phyTraceIn(&rxBuf[1], (size_t)(rxLen - 2));
        if (phyOn)
            dspPhy_rxPush(&phyRx, &rxBuf[1], (size_t)(rxLen - 2));
        rxFrames++;
    } else if (ortx && (rxBuf[0] == OP_PHY_TX_BURST)
               && (rxLen - 2 >= TXB_LEN_ALL)) {
        /* Where a DMR burst goes out: key the PA around it, now that the
         * message is in (its time on the link taken off) */
        const uint32_t in = (uint32_t)(rxBuf[1 + TXB_IN]
                                       | (rxBuf[2 + TXB_IN] << 8));
        const uint32_t len = (uint32_t)(rxBuf[1 + TXB_LEN]
                                        | (rxBuf[2 + TXB_LEN] << 8));
        uint32_t inUs = (in * 125u) / 6u; /* 48 kHz frames */
        inUs = (inUs > TXB_LINK_US) ? inUs - TXB_LINK_US : 0;
#ifdef CONFIG_RADIO_PA_KEYING
        if (phySlotMode)
            paKeyer_burst(inUs, (len * 125u) / 6u);
#else
        (void)inUs;
        (void)len;
#endif
        for (unsigned i = 0; i < TXB_LEN_ALL; i++)
            txbLast[i] = rxBuf[1 + i];
        txbCount++;
        rxFrames++;
    } else if (ortx && (rxBuf[0] == OP_STATUS)) {
        /* A later protocol's longer status: the fields we know lead it
         * (0.5's main dropped 0.6's whole status, and with it dspfw's check
         * of the flash CRC). Kept up to its last whole section that fits,
         * so a grown section does not make the rest unreadable */
        const uint8_t n = (uint8_t)dspM17_fitStatus(
            &rxBuf[1], (size_t)(rxLen - 2), sizeof(ortxStatus));
        memcpy(ortxStatus, &rxBuf[1], n);
        ortxStatusLen = n;
        ortxStatusCount++;
        rxFrames++;
    } else if (ortx && (rxBuf[0] == OP_CAPTURE) && (rxLen >= 7)) {
        /* [seq le16][src][nch][samples le16...] */
        const uint8_t *s = &rxBuf[5];
        uint8_t n = (uint8_t)((rxLen - 6) / 2);
        for (uint8_t i = 0; (i < n) && (capGot < capWant); i++)
            capBuf[capGot++] = (int16_t)(s[2 * i] | (s[2 * i + 1] << 8));
        rxFrames++;
    } else if (ortx && (rxBuf[0] == OP_SELFTEST_REPLY) && sltWant) {
        uint8_t n = (uint8_t)(rxLen - 2);
        if (n > sltSize)
            n = sltSize;
        memcpy(sltBuf, &rxBuf[1], n);
        sltLen = n;
        sltWant = false;
        rxFrames++;
    } else if ((rxLen == MIC_FRAME_LEN) && (rxBuf[0] == OP_PCM_OUT)) {
        /* [flags][id][seq be16][80 x s16 le]: the mic, while it is on */
        int16_t pcm[PCM_SAMPLES];
        uint16_t seq = 0;
        (void)dspPcm_parseMic(&rxBuf[1], (uint8_t)(rxLen - 2), pcm, &seq);
        if (micSeqValid && (seq != (uint16_t)(micSeq + 1u)))
            micGaps++;
        micSeq = seq;
        micSeqValid = true;
        micFrames++;
        rxFrames++;
        const uint16_t used = dspPcm_ringUsed(micHead, micTail, MIC_FIFO);
        if (!micOn || (micBuf == NULL)
            || (MIC_FIFO - 1u - used < PCM_SAMPLES)) {
            micDrops++;
        } else {
            uint16_t h = micHead;
            for (unsigned i = 0; i < PCM_SAMPLES; i++) {
                micBuf[h] = pcm[i];
                h = (uint16_t)((h + 1u) % MIC_FIFO);
            }
            micHead = h;
        }
    } else if (ortx && (rxBuf[0] >= OP_VOC_STATUS) && (rxBuf[0] <= 0x8F)) {
        /* the vocoder's replies (dsp_vocoder.c) */
        dspVoc_rxIsr(rxBuf[0], &rxBuf[1], (uint8_t)(rxLen - 2));
        rxFrames++;
    } else if (ortx && (rxLen == 0x04) && (rxBuf[0] == OP_NAK)) {
        naks++;
        nakOp = rxBuf[1];
        nakReason = rxBuf[2];
        if (rxBuf[1] == OP_TX_SYMBOLS)
            m17TxNaks++;
        if (rxBuf[1] == OP_PHY_TX)
            phyTxNaks++;
        if ((rxBuf[1] == OP_SET_MODE) && phyOn)
            phyRefused = true;
        if ((rxBuf[1] >= OP_VOC_CFG) && (rxBuf[1] < OP_VOC_STATUS))
            dspVoc_nakIsr(rxBuf[1], rxBuf[2]);
#ifdef CONFIG_ID5100_DIGIMODES
        dspFsk_rxIsr(OP_NAK, &rxBuf[1], 2);
#endif
        rxFrames++;
#ifdef CONFIG_ID5100_DIGIMODES
    } else if (ortx && (rxBuf[0] >= OP_FSK_FIRST)
               && (rxBuf[0] <= OP_FSK_LAST)) {
        dspFsk_rxIsr(rxBuf[0], &rxBuf[1], (uint8_t)(rxLen - 2));
        rxFrames++;
#endif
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

/**
 * DSP_REQ (IRQ3, vector 67). Stock FUN_fff68875 only latches it for its
 * scheduler; here an idle link starts the filler burst at once, as the
 * mic's 0x18 frames (100 a second) and the M17 symbols could not wait for
 * the 10 ms poll. A busy link takes the frame in its own burst's tail.
 */
__attribute__((interrupt)) void isr_vector_67(void)
{
    ICU_IR(VECT_IRQ(3)) = (uint8_t)~1u;
    reqEdges++;
    if (!linkActive) {
        linkActive = true;
        dspReqSeen = false;
        txLen = 0;
        txIdx = 0;
        burstStartIsr(0xFF);
    } else {
        dspReqSeen = true;
    }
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
    ortx = false;
    ortxProto = 0;
    m17On = false; /* a reset leaves the DSP idle: the poll restores M17 */
    statusByte = 0;
    lastStatus[0] = lastStatus[1] = lastStatus[2] = lastStatus[3] = 0;
    rxState = 0;
    rxSync = true;
    dspReqSeen = false;
    linkActive = false;
    txLen = 0;
    pcmState = PCM_IDLE; /* a reset supersedes any sound in flight */
    micOn = false;       /* and the DSP forgot its mic */
    evTail = evHead;
    anchorValid = false;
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

    /* The hello's setup here rather than at the next poll: stock sends its
     * parameter blocks right after the reply */
    helloSeen = false;
    reapply();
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
     * sends them before a beep. The id5100-dsp firmware has no use for
     * them. */
    static const uint8_t init30[] = {
        0x12, 0x30, 0x60, 0x00, 0x00, 0x00, 0x2A, 0xF8, 0x00, 0x0A,
        0x00, 0x50, 0x00, 0x50, 0x00, 0x00, 0x00, 0x01, 0xFF,
    };
    static const uint8_t init31[] = {
        0x0C, 0x31, 0x02, 0x78, 0x00, 0x01, 0x00,
        0x03, 0x00, 0x05, 0x00, 0x02, 0xFF,
    };
    if (!ortx) {
        sendWait(init30, sizeof(init30));
        sendWait(init31, sizeof(init31));
    }
    initsSent = true;
}

/**
 * A flag frame, opcode 0x01: the five bytes C8..CC (dsp-beep-playback.md
 * 5.2). C9.3 plays the PCM ring, CA.4 starts it now.
 */
static void sendFlags(uint8_t c9, uint8_t ca)
{
    const uint8_t f[] = { 0x07, 0x01, 0x00, c9, ca, 0x00, 0x00, 0xFF };
    if (sendWait(f, sizeof(f)))
        flagFrames++;
}

/** Mask interrupts around the tone queue: the console, the peer thread
 *  and the housekeeping poll all touch it */
static uint32_t lockEvents(void)
{
    uint32_t psw;
    __asm volatile("mvfc psw, %0\n\tclrpsw i" : "=r"(psw)::"memory");
    return psw;
}

static void unlockEvents(uint32_t psw)
{
    if ((psw & 0x00010000u) != 0) /* PSW.I */
        __asm volatile("setpsw i" ::: "memory");
}

void dspHost_toneEvent(uint16_t hz, uint16_t senderMs)
{
    const long long now = getTick();
    const uint32_t psw = lockEvents();

    if (!anchorValid) {
        anchorSender = senderMs;
        anchorLocal = now + PCM_DELAY_MS;
        anchorValid = true;
    }

    const uint8_t next = (uint8_t)((evHead + 1u) % PCM_EVENTS);
    if (next != evTail) {
        events[evHead].at = anchorLocal + (int16_t)(senderMs - anchorSender);
        events[evHead].hz = hz;
        lastAt = events[evHead].at;
        lastHz = hz;
        evHead = next;
    }

    unlockEvents(psw);
}

/** The first queued event, if any, without taking it. */
static bool peekEvent(struct toneEvent *ev)
{
    const uint32_t psw = lockEvents();
    const bool any = (evTail != evHead);
    if (any)
        *ev = events[evTail];
    unlockEvents(psw);
    return any;
}

static void popEvent(void)
{
    const uint32_t psw = lockEvents();
    if (evTail != evHead)
        evTail = (uint8_t)((evTail + 1u) % PCM_EVENTS);
    unlockEvents(psw);
}

/** Voice samples waiting in the FIFO. */
static uint16_t voiceFill(void)
{
    return dspPcm_ringUsed(voiceHead, voiceTail, VOICE_FIFO);
}

/** The DSP takes another 0x17 frame: stock's P47, or id5100-dsp's
 *  DSP_DEMP (P46), which M17 transmit leaves alone. */
static bool fakeDsp; /* tests: dspHost_fakeOrtx(), a player always with room */

static bool pcmRoom(void)
{
    if (fakeDsp)
        return true;
    return (PORT_PORT(4) & (ortx ? P46_FLOW : P47_FLOW)) != 0;
}

/**
 * One 0x17 frame of the stream: 80 samples of 8 kHz little-endian s16
 * (dsp-beep-playback.md 5.5), each the tone of the events due by its time,
 * a sine from the phase accumulator, plus the voice FIFO's next sample.
 *
 * @return false if the link stayed busy and the frame was lost.
 */
static bool sendPcm(void)
{
    uint8_t f[PCM_FRAME_LEN];
    int16_t pcm[PCM_SAMPLES];
    struct toneEvent ev;

    for (unsigned i = 0; i < PCM_SAMPLES; i++) {
        const long long t = streamStart + (long long)(genSamples / PCM_SPMS);
        while (peekEvent(&ev) && (ev.at <= t)) {
            if ((curHz != 0) && (ev.hz == 0))
                silentFrom = t;
            curHz = ev.hz;
            popEvent();
        }

        const uint32_t step = (uint32_t)(((uint64_t)curHz << 32) / PCM_RATE);
        tonePhase = (curHz != 0) ? (tonePhase + step) : 0;
        int32_t v = ((int32_t)toneSine[tonePhase >> 26] * PCM_TONE_PEAK)
                  / TONE_SINE_PEAK;

        /* Voice over the tone, saturating; the tail of silence follows the
         * voice as it follows a tone */
        if (voiceTail != voiceHead) {
            v += voiceBuf[voiceTail];
            voiceTail = (uint16_t)((voiceTail + 1u) % VOICE_FIFO);
            silentFrom = t;
        } else if (voiceWanted) {
            voiceGaps++;
        }
        if (v > INT16_MAX)
            v = INT16_MAX;
        else if (v < INT16_MIN)
            v = INT16_MIN;

        pcm[i] = (int16_t)v;
        genSamples++;
    }
    dspPcm_build(f, pcmSeq, pcm);

    const bool sent = sendWait(f, sizeof(f));
    if (!sent)
        pcmUnderruns++; /* a frame lost: the link stayed busy */
    pcmSeq++;
    pcmFrames++;
    return sent;
}

/** The player's flag frame: on, on the stream's band, and maybe start. */
static void sendPlay(bool start)
{
    sendFlags((uint8_t)(PCM_C9_PLAY | (pcmBand ? PCM_C9_CHAN_B : 0u)),
              start ? PCM_CA_START : 0x00);
}

/**
 * One poll step of the player: from a stream's start time, generate its
 * samples a little ahead of the time they play, renew the start with every
 * refill (the DSP stops whenever its ring runs empty), and after the last
 * tone or voice some silence, then let it drain before handing the speaker
 * back (dsp-beep-playback.md 5.6 B).
 */
static void pcmStep(void)
{
    const long long now = getTick();
    struct toneEvent ev;

    if (pcmState == PCM_IDLE) {
        const bool tone = peekEvent(&ev);
        const bool voice = voiceWanted && (voiceFill() >= VOICE_PREROLL);
        if (!ready || (!tone && !voice))
            return;

        /* The ring clears when C9.3 rises: the player goes on a little
         * before the first frame, so none is cleared with it */
        long long at = tone ? ev.at : (now + PCM_ARM_MS);
        if (voice && (at > now + PCM_ARM_MS))
            at = now + PCM_ARM_MS;
        if (now < (at - PCM_ARM_MS))
            return;

        /* The speaker of the receiver the rtx drives (stock: the main
         * band's side, FUN_fff0f3df), for the whole stream */
        pcmBand = m17WantBand;
        streamStart = at;
        silentFrom = at;
        genSamples = 0;
        curHz = 0;
        tonePhase = 0;
        pcmSeq = 0;
        if (vocBandNow() < 0) /* else the vocoder switched it on */
            sendPlay(false);
        armedAt = now;
        pcmState = PCM_ARMED;
        return;
    }

    if (pcmState == PCM_ARMED) {
        if (now < (armedAt + PCM_ARM_MS))
            return;
        pcmState = PCM_PLAY;
    }

    if ((pcmState == PCM_DRAIN) && (peekEvent(&ev) || (voiceFill() != 0)))
        pcmState = PCM_PLAY; /* another tone or voice: the stream goes on */

    if (pcmState == PCM_PLAY) {
        /* How far ahead the stream is known: an open tone a little ahead of
         * now; a tone whose end is queued up to that end, so the DSP holds
         * all of it and never runs dry, wherever the link's delays fall */
        long long horizon = now + PCM_LEAD_MS;
        const uint32_t psw = lockEvents();
        if ((lastHz == 0) && (lastAt + PCM_TAIL_MS > horizon))
            horizon = lastAt + PCM_TAIL_MS;
        unlockEvents(psw);
        if (horizon > now + PCM_AHEAD_MS)
            horizon = now + PCM_AHEAD_MS;

        const long long target = (horizon - streamStart) * (long long)PCM_SPMS;
        if ((long long)genSamples + PCM_SAMPLES <= target) {
            if (pcmRoom())
                flowHigh++;
            else
                flowLow++;
        }
        unsigned burst = 0;
        bool stalled = false;
        while (((long long)genSamples + PCM_SAMPLES <= target) && pcmRoom()
               && (burst < PCM_BURST)) {
            /* Voice: a frame waits for its samples, unless it is due soon
             * and the DSP would otherwise run dry */
            const long long genAt = streamStart + genSamples / PCM_SPMS;
            if (voiceWanted && (voiceFill() < PCM_SAMPLES)
                && (genAt >= now + VOICE_MIN_MS)) {
                voiceWaits++;
                break;
            }
            if (!sendPcm()) {
                stalled = true;
                break;
            }
            burst++;
        }

        /* A link that stayed busy (a DSP resetting, none at all) holds
         * this poll to one wait: the rest waits for the next poll, which
         * sees a hello first */
        if (!stalled && (pcmSeq >= PCM_MIN_FRAMES)) {
            if (playStart < armedAt)
                playStart = now;
            sendPlay(true);
        }

        /* Silent, nothing queued, the tail and the shortest stream sent */
        const long long genAt = streamStart + genSamples / PCM_SPMS;
        if ((curHz == 0) && !peekEvent(&ev) && !voiceWanted
            && (voiceFill() == 0) && (pcmSeq >= PCM_MIN_FRAMES)
            && (genAt >= (silentFrom + PCM_TAIL_MS))) {
            const long long played = playStart + genSamples / PCM_SPMS;
            pcmEndAt = ((played > now) ? played : now) + PCM_DRAIN_MS;
            pcmState = PCM_DRAIN;
        }
        return;
    }

    if ((pcmState == PCM_DRAIN) && (now >= pcmEndAt)) {
        if (vocBandNow() < 0) /* the vocoder's speech plays on */
            sendFlags(0x00, 0x00);
        const uint32_t psw = lockEvents();
        if (evTail == evHead)
            anchorValid = false; /* the next event starts a new stream */
        unlockEvents(psw);
        pcmState = PCM_IDLE;
    }
}

/** The player runs on Icom's firmware, and on ours from protocol 0.6. */
static bool pcmAvailable(void)
{
    return ready
        && (!ortx
            || (((ortxProto >> 8) == PROTO_MAJOR)
                && ((ortxProto & 0xFFu) >= PCM_PROTO_MINOR)));
}

bool dspHost_voiceAvailable(void)
{
    return pcmAvailable();
}

void dspHost_voiceOpen(void)
{
    voicePeak = 0;
    voiceWanted = true;
}

void dspHost_voiceClose(void)
{
    voiceWanted = false;
}

int dspHost_voiceWrite(const int16_t *samples, size_t n)
{
    size_t done = 0;

    while (done < n) {
        if (!voiceWanted)
            return -EPIPE;

        /* No player: keep the writer at the sample rate, the samples lost */
        if (!pcmAvailable()) {
            sleepFor(0, (unsigned)((n - done) / PCM_SPMS));
            return (int)n;
        }

        const uint16_t room = (uint16_t)(VOICE_FIFO - 1u - voiceFill());
        if (room == 0) {
            sleepFor(0, 2);
            continue;
        }

        uint16_t h = voiceHead;
        for (uint16_t i = 0; (i < room) && (done < n); i++) {
            const int16_t s = samples[done];
            const uint16_t mag = (s < 0) ? (uint16_t)(-(int32_t)s) :
                                           (uint16_t)s;
            if (mag > voicePeak)
                voicePeak = mag;
            voiceBuf[h] = samples[done++];
            h = (uint16_t)((h + 1u) % VOICE_FIFO);
        }
        voiceHead = h;
    }

    return (int)n;
}

int dspHost_micStart(void)
{
    if (!ready || !ortx || ((ortxProto >> 8) != PROTO_MAJOR)
        || ((ortxProto & 0xFFu) < PCM_PROTO_MINOR))
        return -ENODEV;

    if (micBuf == NULL)
        micBuf = (int16_t *)malloc(MIC_FIFO * sizeof(int16_t));
    if (micBuf == NULL)
        return -ENOMEM;

    micTail = micHead;
    micSeqValid = false;
    micOn = true;
    if (setParam(PARAM_MIC, MIC_ON) != 0) {
        micOn = false;
        return -EIO;
    }

    return 0;
}

void dspHost_micStop(void)
{
    if (!micOn)
        return;

    micOn = false;
    if (ready && ortx)
        (void)setParam(PARAM_MIC, 0);

    /* The ring back to the heap; the interrupt checks it under micOn, and
     * the reader is the stream that stops it */
    __asm volatile("clrpsw i" ::: "memory");
    int16_t *buf = micBuf;
    micBuf = NULL;
    __asm volatile("setpsw i" ::: "memory");
    free(buf);
}

int dspHost_micRead(int16_t *samples, size_t n, unsigned timeoutMs)
{
    const long long end = getTick() + timeoutMs;

    while ((dspPcm_ringUsed(micHead, micTail, MIC_FIFO) < n) && micOn) {
        if (getTick() >= end)
            return -ETIMEDOUT;
        sleepFor(0, 2);
    }
    if (!micOn || (micBuf == NULL))
        return -EPIPE;

    uint16_t t = micTail;
    for (size_t i = 0; i < n; i++) {
        samples[i] = micBuf[t];
        t = (uint16_t)((t + 1u) % MIC_FIFO);
    }
    micTail = t;
    return (int)n;
}

void dspHost_toneStart(uint16_t hz)
{
    dspHost_toneEvent(hz, (uint16_t)getTick());
}

void dspHost_toneStop(void)
{
    dspHost_toneEvent(0, (uint16_t)getTick());
}

void dspHost_tonePlay(uint16_t hz, uint16_t ms)
{
    const uint16_t t = (uint16_t)getTick();
    dspHost_toneEvent(hz, t);
    dspHost_toneEvent(0, (uint16_t)(t + ms));
}

/** The vocoder's speech playing on the DSP: the console's test flag, or a
 *  route with VOC_CF_SPEAKER in force (the route's own state, the one the
 *  bench saw set while the flag read clear). -1 none, else its band. */
static int vocBandNow(void)
{
    const int routed = dspVoc_routedSpeaker();
    if (routed >= 0)
        return routed;
    return vocSpeaker ? (int)vocBand : -1;
}

bool dspHost_speakerWanted(void)
{
    /* From the stream's first frame, not its first event */
    return (pcmState != PCM_IDLE) || (vocBandNow() >= 0);
}

bool dspHost_speakerVoice(void)
{
    return ((pcmState != PCM_IDLE) && voiceWanted) || (vocBandNow() >= 0);
}

bool dspHost_speakerPlaying(void)
{
    if (vocBandNow() >= 0)
        return true;
    return ((pcmState == PCM_PLAY) || (pcmState == PCM_DRAIN))
        && (playStart >= armedAt);
}

uint8_t dspHost_speakerBand(void)
{
    const int voc = vocBandNow();
    return (voc >= 0) ? (uint8_t)voc : pcmBand;
}

void dspHost_vocSpeaker(bool on, uint8_t band)
{
    vocBand = band & 1u;
    vocSpeaker = on;
}

uint8_t dspHost_rxBand(void)
{
    return m17WantBand;
}

/** The DSP's protocol, major and minor. */
static uint8_t protoMajor(void)
{
    return (uint8_t)(ortxProto >> 8);
}

static uint8_t protoMinor(void)
{
    return (uint8_t)(ortxProto & 0xFFu);
}

uint8_t dspHost_ortxMinor(void)
{
    return protoMinor();
}

/**
 * Set an id5100-dsp parameter. In M17 mode it restarts the mode.
 *
 * @return zero on success, -EIO if the link stayed busy.
 */
static int setParam(uint8_t param, uint16_t value)
{
    const uint8_t f[] = {
        0x05,
        OP_SET_PARAM,
        param,
        (uint8_t)(value & 0xFFu),
        (uint8_t)(value >> 8),
        0xFF,
    };

    return sendWait(f, sizeof(f)) ? 0 : -EIO;
}

/**
 * Point the DSP's M17 demodulation at the rtx's receiver, with the
 * polarity wanted. m17Mutex held.
 *
 * @return zero on success, -EIO if the link stayed busy.
 */
static int m17Configure(void)
{
    const uint8_t band = m17WantBand;
    int ret = 0;

    if (protoMinor() >= POL_PROTO_MINOR) {
        const uint8_t pol = polWanted();
        ret = setParam(PARAM_M17_POL, pol);
        if (ret == 0)
            polSent = pol;
    }
    if ((ret == 0) && (m17Level != M17_LEVEL_DEFAULT))
        ret = setParam(PARAM_M17_LEVEL, m17Level);
    if (ret == 0)
        ret = setParam(PARAM_M17_BANDS, (uint16_t)(1u << band));
    if (ret != 0)
        return ret;

    /* The sequence numbers are the band's own */
    m17Band = band;
    m17RxSeqValid = false;
    return 0;
}

/**
 * Put the DSP in its M17 mode on the rtx's receiver: the parameters first,
 * as setting one restarts the mode. m17Mutex held.
 *
 * @return zero on success, -EIO if the link stayed busy.
 */
static int m17Enter(void)
{
    modeEpoch++;
    static const uint8_t mode[] = { 0x03, OP_SET_MODE, MODE_M17, 0xFF };

    m17Tail = m17Head;
    m17TxSeq = 0;
    m17TxEndAt = 0;
    int ret = m17Configure();
    if ((ret == 0) && !sendWait(mode, sizeof(mode)))
        ret = -EIO;
    if (ret == 0) {
        m17On = true;
        m17Enters++;
    }

    return ret;
}

int dspHost_capture(uint8_t src, int16_t *buf, uint16_t n)
{
    static const uint8_t capture[] = { 0x03, OP_SET_MODE, MODE_CAPTURE, 0xFF };
    static const uint8_t m17[] = { 0x03, OP_SET_MODE, MODE_M17, 0xFF };
    static const uint8_t idle[] = { 0x03, OP_SET_MODE, MODE_IDLE, 0xFF };

    if (!ortx)
        return -ENODEV;

    pthread_mutex_lock(&m17Mutex);
    capWant = 0;
    capGot = 0;
    capBuf = buf;
    int ret = setParam(PARAM_CAP_SRC, src);
    if (ret == 0)
        ret = setParam(PARAM_CAP_RATE, CAP_RATE_24K);
    if (ret == 0)
        ret = setParam(PARAM_CAP_DEST, 0);
    capWant = n;
    if ((ret == 0) && !sendWait(capture, sizeof(capture)))
        ret = -EIO;

    /* The frames need the MAIN's clocks: pump the requests meanwhile */
    long long end = getTick() + 2000;
    while ((ret == 0) && (capGot < n) && (getTick() < end)) {
        pumpReq();
        sleepFor(0, 1);
    }
    capWant = 0;

    /* Back to what ran before: M17 and the PHY modes keep their bands */
    const uint8_t phy[] = { 0x03, OP_SET_MODE, phyRx.mode, 0xFF };
    bool restored;
    if (phyOn)
        restored = sendWait(phy, sizeof(phy));
    else
        restored = sendWait(m17On ? m17 : idle,
                            m17On ? sizeof(m17) : sizeof(idle));
    if (!restored && (ret == 0))
        ret = -EIO;
    pthread_mutex_unlock(&m17Mutex);

    return (ret == 0) ? capGot : ret;
}

void dspHost_vocLock(void)
{
    pthread_mutex_lock(&m17Mutex);
}

void dspHost_vocUnlock(void)
{
    pthread_mutex_unlock(&m17Mutex);
}

bool dspHost_ortxReady(void)
{
    return ready && ortx && (protoMajor() == PROTO_MAJOR) && !updating;
}

bool dspHost_vocSend(const uint8_t *f, uint8_t n)
{
    return (n <= sizeof(txFrame)) && sendWait(f, n);
}

void dspHost_vocPump(void)
{
    pumpReq();
}

int dspHost_selftest(uint8_t flags, uint8_t *buf, uint8_t size)
{
    modeEpoch++;
    const uint8_t f[] = { 0x03, OP_SELFTEST, flags, 0xFF };

    if (!ready || !ortx)
        return -ENODEV;
    if ((protoMajor() != PROTO_MAJOR) || (protoMinor() < SELFTEST_PROTO_MINOR))
        return -ENOTSUP;

    pthread_mutex_lock(&m17Mutex);
    const uint16_t nakMark = naks;
    sltBuf = buf;
    sltSize = size;
    sltLen = 0;
    sltWant = true;
    int ret = sendWait(f, sizeof(f)) ? 0 : -EIO;

    /* The run takes the DSP's main loop for tens of ms; the reply needs
     * the MAIN's clocks: pump the requests meanwhile */
    long long end = getTick() + 3000;
    while ((ret == 0) && sltWant && (getTick() < end)) {
        if ((naks != nakMark) && (nakOp == OP_SELFTEST))
            ret = -EINVAL;
        pumpReq();
        sleepFor(0, 1);
    }
    if ((ret == 0) && sltWant)
        ret = -ETIMEDOUT;
    sltWant = false;
    pthread_mutex_unlock(&m17Mutex);

    return (ret == 0) ? sltLen : ret;
}

int dspHost_ortxSend(const uint8_t *frame, uint8_t len)
{
    if (!dspHost_ortxReady())
        return -ENODEV;

    return sendWait(frame, len) ? 0 : -EIO;
}

int dspHost_ortxParam(uint8_t param, uint16_t value)
{
    if (!dspHost_ortxReady())
        return -ENODEV;

    return setParam(param, value);
}

int dspHost_borrow(uint8_t mode)
{
    modeEpoch++;
    const uint8_t f[] = { 0x03, OP_SET_MODE, mode, 0xFF };

    if (!dspHost_ortxReady())
        return -ENODEV;

    /* M17 and the PHY modes stop receiving until dspHost_giveBack(); the
     * poll leaves the mode alone meanwhile */
    pthread_mutex_lock(&m17Mutex);
    borrowed = true;
    m17On = false;
    phyOn = false;
    const int ret = sendWait(f, sizeof(f)) ? 0 : -EIO;
    pthread_mutex_unlock(&m17Mutex);

    return ret;
}

void dspHost_giveBack(void)
{
    modeEpoch++;
    static const uint8_t idle[] = { 0x03, OP_SET_MODE, MODE_IDLE, 0xFF };

    pthread_mutex_lock(&m17Mutex);
    if (borrowed) {
        borrowed = false;
        if (m17Wanted && m17modem_available())
            (void)m17Enter();
        else if ((phyWanted != 0) && phyAvailable())
            (void)phyEnter(phyWanted);
        else if (ready && ortx)
            (void)sendWait(idle, sizeof(idle));
    }
    pthread_mutex_unlock(&m17Mutex);
}

bool dspHost_borrowed(void)
{
    return borrowed;
}

uint16_t dspHost_modeEpoch(void)
{
    return modeEpoch;
}

void dspHost_pump(void)
{
    pumpReq();
}

void dspHost_poll(void)
{
    if (resetReq) {
        resetReq = false;
        dspHost_start();
        return;
    }

    pumpReq();
    /* A boot-flash update owns the link: nothing else of ours goes out */
    if (updating)
        return;

    /* The DSP came out of a reset, ours or its own: all of ours again */
    if (helloSeen) {
        helloSeen = false;
        reapply();
    }

    if (ready && !initsSent && !linkActive)
        sendInits();
    /* The discriminators' polarity, before a mode is entered again */
    polUpdate();
    /* The player speaks Icom's PCM frames, which ours takes from 0.6 */
    if (initsSent && pcmAvailable())
        pcmStep();

    /* A bring-up left the DSP idle under a running M17 mode, or the rtx
     * moved to the other receiver */
    const bool restore = !borrowed && m17Wanted && !m17On
                      && m17modem_available();
    const bool moved = m17On && (m17Band != m17WantBand);
    if (restore || moved) {
        pthread_mutex_lock(&m17Mutex);
        if (!borrowed && m17Wanted && !m17On && m17modem_available())
            m17Enter();
        else if (m17On && (m17Band != m17WantBand))
            m17Configure();
        pthread_mutex_unlock(&m17Mutex);
    }

    /* The same for the PHY modes */
    const bool phyRestore = !borrowed && (phyWanted != 0) && !phyOn
                         && phyAvailable();
    const bool phyMoved = phyOn && (phyBand != m17WantBand);
    if (phyRestore || phyMoved) {
        pthread_mutex_lock(&m17Mutex);
        if (!borrowed && (phyWanted != 0)
            && (!phyOn || (phyBand != m17WantBand)) && phyAvailable())
            phyEnter(phyWanted);
        pthread_mutex_unlock(&m17Mutex);
    }
}

/**
 * The DSP answered a hello: it came out of a reset (a bring-up's, a boot
 * flash update's restart of Image B, or its own) and holds nothing this
 * main had set. Everything goes again, from this one place:
 * - stock's parameter blocks (Icom's firmware; sendInits() at the poll);
 * - a PCM stream under way, from its arming: the player's flags (C9.3 and
 *   C9.0, then CA.4 with the frames), so the 0x01 frame is sent again;
 * - the mic (PARAM_MIC) while it runs;
 * - the M17 mode with its polarity, level and band (m17Enter() at the
 *   poll, while the rtx runs M17).
 * The player's gain (0x14) and PARAM_PCM_START are not sent by this main:
 * the DSP's defaults hold. Poll context; not while an update owns the link.
 */
static void reapply(void)
{
    modeEpoch++;
    reapplies++;
    initsSent = false;
    polSent = POL_UNSENT; /* the DSP starts on its default */

    if (pcmState != PCM_IDLE) {
        pcmState = PCM_IDLE; /* the next poll arms the stream again */
        anchorValid = false;
    }

    if (micOn) {
        micSeqValid = false;
        if (!ortx || (protoMinor() < PCM_PROTO_MINOR)
            || (setParam(PARAM_MIC, MIC_ON) != 0))
            micOn = false;
    }

    pthread_mutex_lock(&m17Mutex);
    m17On = false; /* the poll enters it again while it is wanted */
    phyOn = false; /* and the digital modes' PHY */
    pthread_mutex_unlock(&m17Mutex);
}

void dspHost_injectHello(void)
{
    uint8_t f[1 + HELLO_REPLY_LEN];
    f[0] = HELLO_REPLY_LEN;
    f[1] = OP_HELLO;
    memcpy(&f[2], HELLO_MAGIC, 8);
    memcpy(&f[10], "inject  ", 8);
    f[18] = PROTO_MAJOR;
    f[19] = PROTO_MINOR;
    f[20] = 0;
    f[21] = 0;
    f[22] = 0xFF;

    __asm volatile("clrpsw i" ::: "memory");
    rxSync = true;
    rxState = 0;
    for (unsigned i = 0; i < sizeof(f); i++)
        rxParse(f[i]);
    __asm volatile("setpsw i" ::: "memory");
}

void dspHost_fakeOrtx(bool on, uint8_t minor)
{
    ortx = on;
    ortxProto = on ? (uint16_t)((PROTO_MAJOR << 8) | minor) : 0;
    ready = on;
    fakeDsp = on;
    polSent = POL_UNSENT;    /* as after a hello */
    if (!on)
        pcmState = PCM_IDLE; /* no player: a stream in flight ends */
}

int dspHost_injectRx(const uint8_t *payload, uint8_t len)
{
    const long long end = getTick() + 500;

    if (!m17On)
        return -ENODEV;

    /* Wait for a slot as the DSP's real 40 ms pace would leave one */
    while ((uint8_t)((m17Head + 1u) % M17_RX_SLOTS) == m17Tail) {
        if (getTick() >= end)
            return -EAGAIN;
        sleepFor(0, 5);
    }

    __asm volatile("clrpsw i" ::: "memory");
    m17RxIn(payload, len);
    __asm volatile("setpsw i" ::: "memory");
    return 0;
}

void dspHost_setRxBand(uint8_t band)
{
    m17WantBand = band & 1u;
}

void dspHost_setRxFreq(uint8_t band, uint32_t hz)
{
    rxHz[band & 1u] = hz;
}

/**
 * A receiver's discriminator polarity on its band (hwconfig.h).
 *
 * @return 1 inverted, 0 normal, -1 not known (off, or not measured).
 */
static int discInverted(uint8_t band, uint32_t hz)
{
    if (hz == 0)
        return -1;

    const bool uhf = hz >= DSP_RX_DISC_UHF_HZ;
    if (band == 0)
        return uhf ? DSP_RX_DISC_A_UHF : DSP_RX_DISC_A_VHF;
    return uhf ? DSP_RX_DISC_B_UHF : DSP_RX_DISC_B_VHF;
}

/**
 * PARAM_M17_POL for the receivers' bands: the measured polarity of each,
 * the rest as set (dspHost_setM17Polarity(), default normal) for the DSP to
 * find from the syncwords.
 */
static uint8_t polWanted(void)
{
    uint8_t pol = m17Pol;

    for (uint8_t b = 0; b < 2; b++) {
        const int inv = discInverted(b, rxHz[b]);
        const uint8_t bit = (uint8_t)(POL_RX_A << b);
        if (inv > 0)
            pol |= bit;
        else if (inv == 0)
            pol &= (uint8_t)~bit;
    }

    return pol;
}

/**
 * Send PARAM_M17_POL if the receivers' bands want another than the DSP
 * has since its hello. Setting it restarts the DSP's mode, which then
 * starts from it (id5100-dsp forgets the polarity it had found on a band
 * whose bit changes). Poll context.
 */
static void polUpdate(void)
{
    if (!ready || !ortx || (protoMinor() < POL_PROTO_MINOR))
        return;

    const uint8_t pol = polWanted();
    if (pol == polSent)
        return;

    pthread_mutex_lock(&m17Mutex);
    if (setParam(PARAM_M17_POL, pol) == 0) {
        polSent = pol;
        polSends++;
    }
    pthread_mutex_unlock(&m17Mutex);
}

int dspHost_setM17Polarity(uint8_t pol)
{
    if (!m17modem_available())
        return -ENODEV;
    if (protoMinor() < POL_PROTO_MINOR)
        return -ENOTSUP;

    int ret = 0;
    pthread_mutex_lock(&m17Mutex);
    m17Pol = pol & (POL_RX_A | POL_RX_B | POL_TX);
    if (m17On || phyOn) { /* the PHY profiles take its TX bit too */
        const uint8_t sent = polWanted();
        ret = setParam(PARAM_M17_POL, sent);
        if (ret == 0)
            polSent = sent;
    }
    pthread_mutex_unlock(&m17Mutex);

    return ret;
}

int dspHost_setM17Level(uint16_t level)
{
    if (!m17modem_available())
        return -ENODEV;

    int ret = 0;
    pthread_mutex_lock(&m17Mutex);
    m17LevelSet = (level != 0);
    if (level != 0) {
        m17Level = (level > 32767u) ? 32767u : level;
        if (m17On)
            ret = setParam(PARAM_M17_LEVEL, m17Level);
    }
    pthread_mutex_unlock(&m17Mutex);

    return ret;
}

int dspHost_keyM17Level(uint16_t level)
{
    if (!m17modem_available())
        return -ENODEV;

    int ret = 0;
    pthread_mutex_lock(&m17Mutex);
    if (!m17LevelSet && (level != 0) && (level != m17Level)) {
        m17Level = (level > 32767u) ? 32767u : level;
        if (m17On)
            ret = setParam(PARAM_M17_LEVEL, m17Level);
    }
    pthread_mutex_unlock(&m17Mutex);

    return ret;
}

/** The TX level parameter of a PHY mode, 0 for none. */
static uint8_t phyLevelParam(uint8_t mode)
{
    switch (mode) {
        case MODE_DMR:
            return PARAM_PHY_LEVEL_DMR;
        case MODE_P25:
            return PARAM_PHY_LEVEL_P25;
        case MODE_DSTAR:
            return PARAM_PHY_LEVEL_DSTAR;
        default:
            return 0;
    }
}

int dspHost_keyPhyLevel(uint16_t level)
{
    pthread_mutex_lock(&m17Mutex);
    /* Kept for the sink's start: the mode's receiver may have stopped for
     * the key-up, the DSP left its PHY mode, and the sink enters it again */
    phyTxLevel = (level > 32767u) ? 32767u : level;
    const uint8_t param = phyLevelParam(phyOn ? phyRx.mode : 0);
    const int ret = (param != 0) ? setParam(param, phyTxLevel) : 0;
    pthread_mutex_unlock(&m17Mutex);
    return ret;
}

int dspHost_requestStatus(void)
{
    static const uint8_t get[] = { 0x02, OP_GET_STATUS, 0xFF };

    if (!ready || !ortx)
        return -ENODEV;

    return sendWait(get, sizeof(get)) ? 0 : -EIO;
}

int dspHost_ortxStatus(struct dspStatus *st, uint16_t *count)
{
    uint8_t buf[ORTX_STATUS_ROOM];
    uint8_t len;

    /* One copy, not torn by the RXI3 interrupt */
    __asm volatile("clrpsw i" ::: "memory");
    len = ortxStatusLen;
    memcpy(buf, ortxStatus, len);
    *count = ortxStatusCount;
    __asm volatile("setpsw i" ::: "memory");

    return dspM17_parseStatus(buf, len, st);
}

bool m17modem_available(void)
{
    /* A major version change is a protocol we do not speak */
    return ready && ortx && (protoMajor() == PROTO_MAJOR)
        && (protoMinor() >= M17_PROTO_MINOR);
}

int m17modem_start(void)
{
    if (!m17modem_available())
        return -ENODEV;

    int ret = 0;
    pthread_mutex_lock(&m17Mutex);
    m17Wanted = true;
    /* Borrowed (dspHost_borrow()): M17 starts when it is given back */
    if (!m17On && !borrowed)
        ret = m17Enter();
    pthread_mutex_unlock(&m17Mutex);

    return ret;
}

void m17modem_stop(void)
{
    static const uint8_t idle[] = { 0x03, OP_SET_MODE, MODE_IDLE, 0xFF };

    pthread_mutex_lock(&m17Mutex);
    m17Wanted = false;
    if (m17On) {
        m17On = false;
        sendWait(idle, sizeof(idle));
    }
    pthread_mutex_unlock(&m17Mutex);
}

int m17modem_receive(struct m17ModemFrame *frame)
{
    if (!m17On)
        return -ENODEV;

    while (m17Tail != m17Head) {
        const struct m17RxSlot *slot = &m17Rx[m17Tail];
        uint8_t band, seq;
        int ret = dspM17_parseRx(slot->data, slot->len, frame, &band, &seq);
        m17Tail = (uint8_t)((m17Tail + 1u) % M17_RX_SLOTS);
        if ((ret != 0) || (band != m17Band))
            continue;

        /* A gap in the numbers is a message lost on the link or dropped */
        if (m17RxSeqValid && (seq != (uint8_t)(m17RxSeq + 1u)))
            m17RxGaps++;
        m17RxSeq = seq;
        m17RxSeqValid = true;
        m17RxFrames++;
        return 0;
    }

    return -EAGAIN;
}

int m17modem_send(const uint8_t *dibits, size_t nsym)
{
    uint8_t f[DSPM17_TX_FRAME_MAX];

    if (!m17On)
        return -ENODEV;

    /* Only builds with the DV transmit path (CONFIG_ID5100_M17_TX:
     * radio_enableTx() keys MAIN_DASEL and the DV deviation) give the DSP
     * symbols to modulate */
    if (!M17_TX_PATH)
        return -EPERM;

    /* A transmission starts once the last one's symbols are on air: the
     * DSP's refusals count from here */
    const long long start = getTick();
    if (start > m17TxEndAt + M17_DRAIN_MS)
        m17TxNakMark = m17TxNaks;

    /* The DSP refused symbols of this transmission (no TX rate, not in
     * M17 mode, queue full): it has a hole, end it */
    if (m17TxNaks != m17TxNakMark)
        return -EIO;

    /* DSP_REMP low: the DSP holds two frames already */
    if ((PORT_PORT(4) & P47_FLOW) == 0)
        return -EAGAIN;

    const size_t n = dspM17_buildTx(f, m17TxSeq, dibits, nsym);
    if (n == 0)
        return -EINVAL;
    if (!sendFrame(f, (uint8_t)n))
        return -EAGAIN;

    /* The DSP shapes symbols as they come, at the symbol rate */
    const long long now = getTick();
    if (m17TxEndAt < now)
        m17TxEndAt = now;
    m17TxEndAt += (long long)((nsym * 1000u) / M17_SYMBOL_RATE);
    m17TxSeq++;
    m17TxFrames++;
    return 0;
}

void m17modem_drain(void)
{
    const long long end = m17TxEndAt + M17_DRAIN_MS;

    while (getTick() < end)
        sleepFor(0, 5);
}

/** The DSP speaks the protocol of the PHY modes. */
static bool phyAvailable(void)
{
    return ready && ortx && (protoMajor() == PROTO_MAJOR)
        && (protoMinor() >= PHY_PROTO_MINOR);
}

/**
 * Put the DSP in a PHY mode on the rtx's receiver, the polarity found from
 * the syncwords: the parameters first, as setting one restarts the mode.
 * m17Mutex held.
 *
 * @return zero on success, -EIO if the link stayed busy.
 */
static int phyEnter(uint8_t mode)
{
    modeEpoch++;
    const uint8_t f[] = { 0x03, OP_SET_MODE, mode, 0xFF };
    const uint8_t band = m17WantBand;

    phyOn = false;
    phyRefused = false;
    /* The TX polarity (POL_TX) applies to every profile, the receive bits
     * are where the syncwords' polarity search starts */
    const uint8_t pol = polWanted();
    int ret = setParam(PARAM_M17_POL, pol);
    if (ret == 0) {
        polSent = pol;
        ret = setParam(PARAM_PHY_POL_AUTO, 0x03u);
    }
    if (ret == 0)
        ret = setParam(PARAM_M17_BANDS, (uint16_t)(1u << band));
    if (ret != 0)
        return ret;

    /* The sequence numbers are the band's own */
    dspPhy_rxReset(&phyRx, mode, band);
    phyBand = band;
    phyTxSeq = 0;
    phyTxEndAt = 0;
    if (!sendWait(f, sizeof(f)))
        return -EIO;

    phyOn = true;
    return 0;
}

#ifdef CONFIG_SYMBOL_MODEM
/**
 * The symbol source of interfaces/symbolmodem.h: start a PHY mode. A DSP
 * not ready yet gets it once it is (dspHost_poll()).
 */
static int phySourceStart(void *priv, struct symbolFormat *format)
{
    (void)priv;

    const uint8_t mode = dspPhy_modeOf(format);
    if (mode == 0)
        return -ENOTSUP;

    dspPhy_sourceFormat(format);
    pthread_mutex_lock(&m17Mutex);
    phyWanted = mode;
    int ret = 0;
    if (phyAvailable() && !borrowed)
        ret = phyEnter(mode);
    else
        dspPhy_rxReset(&phyRx, mode, m17WantBand);
    pthread_mutex_unlock(&m17Mutex);

    /* A link busy now is retried by the poll */
    return (ret == -EIO) ? 0 : ret;
}

static void phySourceStop(void *priv)
{
    static const uint8_t idle[] = { 0x03, OP_SET_MODE, MODE_IDLE, 0xFF };

    (void)priv;
    pthread_mutex_lock(&m17Mutex);
    phyWanted = 0;
    dspPhy_rxReset(&phyRx, 0, 0);
    if (phyOn) {
        phyOn = false;
        sendWait(idle, sizeof(idle));
    }
    pthread_mutex_unlock(&m17Mutex);
}

static int phySourceRead(void *priv, struct softSymbol *symbols, size_t max,
                         uint32_t waitMs)
{
    (void)priv;

    if (phyWanted == 0)
        return -ENODEV;

    long long end = getTick() + waitMs;
    for (;;) {
        const size_t n = dspPhy_rxTake(&phyRx, symbols, max);
        if (n > 0)
            return (int)n;
        if (getTick() >= end)
            return 0;
        sleepFor(0, PHY_POLL_MS);
    }
}

static const struct symbol_source_ops phySource = {
    .start = phySourceStart,
    .stop = phySourceStop,
    .read = phySourceRead,
};

/**
 * The symbol sink: symbols for the DSP's TX shaper, in the PHY mode the
 * receiver runs. Only the builds with the DV transmit path send them.
 */
static int phySinkStart(void *priv, struct symbolFormat *format)
{
    (void)priv;

    if (!PHY_TX_PATH)
        return -EPERM;

    const uint8_t mode = dspPhy_modeOf(format);
    if (mode == 0)
        return -ENOTSUP;
    /* The receiver stops for a key-up (its source's stop leaves the PHY
     * mode, MODE_IDLE): the transmission enters the mode itself, with the
     * level the key-up asked for, and leaves it again at its stop */
    pthread_mutex_lock(&m17Mutex);
    if ((!phyOn || (phyRx.mode != mode)) && phyAvailable() && !borrowed) {
        if (phyEnter(mode) == 0) {
            phyTxEntered = true;
            if ((phyTxLevel != 0) && (phyLevelParam(mode) != 0))
                (void)setParam(phyLevelParam(mode), phyTxLevel);
        }
    }
    const bool ready = phyOn && (phyRx.mode == mode) && !phyRefused;
    pthread_mutex_unlock(&m17Mutex);
    if (!ready)
        return -ENODEV;

    phyTxMode = mode;
    phyTxLevels = format->levels;
    format->chunk = DSPPHY_TX_CHUNK;

    /* The DSP's refusals count from this transmission on */
    phyTxNakMark = phyTxNaks;
    return 0;
}

/* What a sink write sends: symbols, carrier, or a DMR burst at its slot */
enum phyTxKind { PHY_TX_SYMBOLS, PHY_TX_CARRIER, PHY_TX_SLOT };

static int phySinkSend(enum phyTxKind kind, const uint8_t *bits, size_t count,
                       uint32_t waitMs)
{
    uint8_t f[DSPPHY_TX_FRAME_MAX];

    if (!phyOn)
        return -ENODEV;

    /* The DSP refused symbols of this transmission: it has a hole */
    if (phyTxNaks != phyTxNakMark)
        return -EPERM;

    size_t n = 0;
    if (kind == PHY_TX_SYMBOLS)
        n = dspPhy_buildTx(f, phyTxMode, phyTxSeq, bits, count, phyTxLevels);
    else if (kind == PHY_TX_CARRIER)
        n = dspPhy_buildCarrier(f, phyTxMode, phyTxSeq, count);
    else
        n = dspPhy_buildSlot(f, phyTxMode, phyTxSeq, bits, count);
    if (n == 0)
        return -EINVAL;

    /* DSP_REMP low: the DSP's queue is full */
    long long end = getTick() + waitMs;
    while (((PORT_PORT(4) & P47_FLOW) == 0) || !sendFrame(f, (uint8_t)n)) {
        if (getTick() >= end)
            return -EAGAIN;
        sleepFor(0, 1);
    }

    /* The DSP shapes symbols as they come, at the symbol rate; a DMR burst
     * takes its 60 ms frame */
    const long long now = getTick();
    if (phyTxEndAt < now)
        phyTxEndAt = now;
    phyTxEndAt += (kind == PHY_TX_SLOT) ?
                      60 :
                      (long long)((count * 1000u) / M17_SYMBOL_RATE);
    phyTxSeq++;
    phyTxFrames++;
    return 0;
}

static int phySinkWrite(void *priv, const uint8_t *bits, size_t count,
                        uint32_t waitMs)
{
    (void)priv;
    return phySinkSend(PHY_TX_SYMBOLS, bits, count, waitMs);
}

/* Carrier: an OP_PHY_TX of PHT_CARRIER, as write() sends symbols */
static int phySinkCarrier(void *priv, size_t count, uint32_t waitMs)
{
    (void)priv;
    return phySinkSend(PHY_TX_CARRIER, NULL, count, waitMs);
}

/*
 * DMR's bursts timed by the DSP (protocol 0.9): its schedule on our own
 * timing or on the band's received timeslot, and the PA keyed around each
 * burst at the times it gives (pa_keyer.h). The TX builds with PA keying
 * only.
 */
static int phySinkSlotTiming(void *priv, uint8_t timeslot)
{
    (void)priv;
#ifdef CONFIG_RADIO_PA_KEYING
    if (!phyOn || (phyTxMode != MODE_DMR)
        || (protoMinor() < DMR_TX_PROTO_MINOR) || (timeslot > 2))
        return -ENOTSUP;

    const uint16_t slot = (timeslot == 0) ?
                              0 :
                              (uint16_t)(0x10u | (phyBand << 1)
                                         | (timeslot - 1u));
    pthread_mutex_lock(&m17Mutex);
    int ret = setParam(PARAM_DMR_TX_SLOT, slot);
    if (ret == 0)
        ret = setParam(PARAM_DMR_TX_OFFSET, (uint16_t)dmrTxOffset);
    if (ret == 0)
        ret = setParam(PARAM_DMR_TX_HOLD, dmrTxHold);
    pthread_mutex_unlock(&m17Mutex);
    if (ret != 0)
        return -EIO;

    uint8_t steps = 4;
    uint16_t us = 600;
    radioId5100_paRamp(&steps, &us);
    if (!paKeyer_arm(steps, us))
        return -ENOMEM;
    phySlotMode = true;
    return 0;
#else
    (void)timeslot;
    return -ENOTSUP;
#endif
}

static int phySinkBurst(void *priv, const uint8_t *bits, size_t count,
                        uint32_t waitMs)
{
    (void)priv;
    if (!phySlotMode)
        return -EINVAL;
    return phySinkSend(PHY_TX_SLOT, bits, count, waitMs);
}

static void phySinkDrain(void *priv)
{
    (void)priv;
    const long long end = phyTxEndAt + M17_DRAIN_MS;

    while (getTick() < end)
        sleepFor(0, 5);
}

static void phySinkStop(void *priv)
{
    static const uint8_t idle[] = { 0x03, OP_SET_MODE, MODE_IDLE, 0xFF };

    (void)priv;
#ifdef CONFIG_RADIO_PA_KEYING
    if (phySlotMode) {
        /* The last burst's ramp down, at most 100 ms on */
        struct paKeyerStats st;
        for (int i = 0; i < 20; i++) {
            paKeyer_stats(&st);
            if (st.pending == 0)
                break;
            sleepFor(0, 5);
        }
        paKeyer_disarm();
    }
#endif
    phySlotMode = false;
    /* Entered for the transmission alone: idle again, as the receiver's
     * stop had left it, unless the receiver wants the mode back already */
    pthread_mutex_lock(&m17Mutex);
    if (phyTxEntered && (phyWanted == 0) && phyOn) {
        phyOn = false;
        dspPhy_rxReset(&phyRx, 0, 0);
        sendWait(idle, sizeof(idle));
    }
    phyTxEntered = false;
    pthread_mutex_unlock(&m17Mutex);
}

static const struct symbol_sink_ops phySink = {
    .start = phySinkStart,
    .write = phySinkWrite,
    .drain = phySinkDrain,
    .stop = phySinkStop,
    .carrier = phySinkCarrier,
    .slotTiming = phySinkSlotTiming,
    .burst = phySinkBurst,
};

/* The sink while DMR may not transmit: the same without DMR's carrier and
 * timed bursts (dspHost_setDmrTx()) */
static const struct symbol_sink_ops phySinkNoDmr = {
    .start = phySinkStart,
    .write = phySinkWrite,
    .drain = phySinkDrain,
    .stop = phySinkStop,
};

/* Its sink is switched by dspHost_setDmrTx(); dmr_symbols reads it at each
 * use (one pointer: no torn read) */
static struct symbolModem phyModem = {
    .source = &phySource,
    .sourcePriv = NULL,
    .sink = &phySinkNoDmr,
    .sinkPriv = NULL,
};

const struct symbolModem *symbolModem_get(void)
{
    return &phyModem;
}
#endif

static bool dmrTxOn;

void dspHost_setDmrTx(bool on)
{
    dmrTxOn = on;
#ifdef CONFIG_SYMBOL_MODEM
    phyModem.sink = on ? &phySink : &phySinkNoDmr;
#endif
}

bool dspHost_dmrTxOn(void)
{
    return dmrTxOn;
}

/* The last OP_PHY_RX headers and the polarity flips (dspHost_phyTrace()):
 * the receive interrupt writes them, the console copies them out */
#define PHY_TRACE_LAST 48u
#define PHY_TRACE_FLIPS 16u
static struct dspPhyTrace phyTraceLast[PHY_TRACE_LAST];
static struct dspPhyTrace phyTraceFlips[PHY_TRACE_FLIPS];
static struct dspPhyTrace phyTracePrev;
static uint32_t phyTraceN, phyTraceFlipN;

/** Note an OP_PHY_RX's header. Receive interrupt context. */
static void phyTraceIn(const uint8_t *p, size_t len)
{
    if (len < PHR_SYMBOLS)
        return;

    struct dspPhyTrace t;
    t.n = phyTraceN;
    t.mode = p[PHR_MODE];
    t.band = p[PHR_BAND];
    t.flags = p[PHR_FLAGS];
    t.start = p[PHR_START];
    t.syncAt = p[PHR_SYNC_AT];
    t.quality = p[PHR_QUALITY];
    t.info = p[PHR_INFO];
    t.nsym = p[PHR_NSYM];
    if ((phyTraceN > 0) && (t.band == phyTracePrev.band)
        && (((t.flags ^ phyTracePrev.flags) & PHF_INVERTED) != 0)) {
        phyTraceFlips[phyTraceFlipN % PHY_TRACE_FLIPS] = phyTracePrev;
        phyTraceFlipN++;
        phyTraceFlips[phyTraceFlipN % PHY_TRACE_FLIPS] = t;
        phyTraceFlipN++;
    }
    phyTraceLast[phyTraceN % PHY_TRACE_LAST] = t;
    phyTracePrev = t;
    phyTraceN++;
}

void dspHost_phyTrace(struct dspPhyTrace *last, size_t *nLast,
                      struct dspPhyTrace *flips, size_t *nFlips)
{
    __asm volatile("clrpsw i" ::: "memory");
    const uint32_t n = phyTraceN, f = phyTraceFlipN;
    size_t k = (n < PHY_TRACE_LAST) ? n : PHY_TRACE_LAST;
    if (k > *nLast)
        k = *nLast;
    for (size_t i = 0; i < k; i++)
        last[i] = phyTraceLast[(n - k + i) % PHY_TRACE_LAST];
    *nLast = k;
    k = (f < PHY_TRACE_FLIPS) ? f : PHY_TRACE_FLIPS;
    if (k > *nFlips)
        k = *nFlips;
    for (size_t i = 0; i < k; i++)
        flips[i] = phyTraceFlips[(f - k + i) % PHY_TRACE_FLIPS];
    *nFlips = k;
    __asm volatile("setpsw i" ::: "memory");
}

void dspHost_phyDiag(struct dspPhyDiag *out)
{
    out->wanted = phyWanted;
    out->on = phyOn;
    out->refused = phyRefused;
    out->band = phyBand;
    out->messages = phyRx.messages;
    out->locks = phyRx.locks;
    out->gaps = phyRx.gaps;
    out->drops = phyRx.drops;
    out->kind = phyRx.lastKind;
    out->quality = phyRx.lastQuality;
    out->txFrames = phyTxFrames;
    out->txNaks = phyTxNaks;
    out->available = phyAvailable();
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
    out->pcmState = pcmState;
    out->linkActive = linkActive;
    out->dspReq = dspReqSeen;
    out->txFrames = txFrames;
    out->rxFrames = rxFrames;
    out->rxOther = rxOther;
    out->resyncs = resyncs;
    out->pcmFrames = pcmFrames;
    out->pcmUnderruns = pcmUnderruns;
    out->voiceGaps = voiceGaps;
    out->voiceFill = voiceFill();
    out->voiceWaits = voiceWaits;
    out->voicePeak = voicePeak;
    out->flowHigh = flowHigh;
    out->flowLow = flowLow;
    out->micFrames = micFrames;
    out->micDrops = micDrops;
    out->micGaps = micGaps;
    out->pcmBand = pcmBand;
    out->voiceOn = voiceWanted;
    out->micOn = micOn;
    out->resets = resets;
    out->hellos = hellos;
    out->reapplies = reapplies;
    out->flagFrames = flagFrames;
    out->m17Enters = m17Enters;
    out->reqEdges = reqEdges;
    out->rxBytes = rxBytes;
    out->bootMs = bootMs;
    out->ortx = ortx;
    out->m17On = m17On;
    out->ortxProto = ortxProto;
    out->m17RxFrames = m17RxFrames;
    out->m17RxGaps = m17RxGaps;
    out->m17RxDrops = m17RxDrops;
    out->m17TxFrames = m17TxFrames;
    out->m17TxNaks = m17TxNaks;
    for (unsigned i = 0; i < M17_KINDS; i++)
        out->m17Kinds[i] = m17Kinds[i];
    out->m17Locks = m17Locks;
    out->m17Quality = m17Quality;
    out->m17Band = m17Band;
    out->m17WantBand = m17WantBand;
    out->m17Pol = (polSent != POL_UNSENT) ? polSent : polWanted();
    out->polSends = polSends;
    out->m17Level = m17Level;
    out->m17LevelSet = m17LevelSet;
    out->naks = naks;
    out->nakOp = nakOp;
    out->nakReason = nakReason;
}

enum dspFirmware dspHost_firmware(char *version, size_t size)
{
    char text[17];
    enum dspFirmware fw;
    unsigned from = 0;

    if (!ready) {
        fw = DSP_FW_NONE;
    } else if (ortx) {
        from = 8; /* after the magic */
        fw = ((protoMajor() == PROTO_MAJOR)
              && (protoMinor() >= UPDATE_PROTO_MINOR)) ?
                 DSP_FW_ORTX :
                 DSP_FW_ORTX_OLD;
    } else if ((helloText[0] == '0') && (helloText[1] == '.')) {
        /* Image A's own hello is "0.01-000" (words 0x79B8, 1.11 and
         * 1.14); Icom's applications are 1.xx */
        fw = DSP_FW_LOADER;
    } else {
        fw = DSP_FW_ICOM;
    }

    /* The 8-character version, printable and without trailing blanks */
    unsigned n = 0;
    for (unsigned i = 0; (fw != DSP_FW_NONE) && (i < 8); i++) {
        const char c = (char)helloText[from + i];
        text[n++] = ((c > 0x20) && (c < 0x7F)) ? c : '_';
    }
    while ((n > 0) && (text[n - 1] == '_'))
        n--;
    text[n] = '\0';
    if ((version != NULL) && (size > 0)) {
        strncpy(version, (n > 0) ? text : "-", size - 1);
        version[size - 1] = '\0';
    }

    return fw;
}

int dspHost_setUpdating(bool on)
{
    if (on && (m17Wanted || m17On))
        return -EBUSY;

    updating = on;
    return 0;
}

int dspHost_updateSend(const uint8_t *frame, size_t len)
{
    if (!updating || (len > sizeof(txFrame)))
        return -EPERM;

    updMark = updAcks;
    return sendWait(frame, (uint8_t)len) ? 0 : -EIO;
}

bool dspHost_updateAcked(uint8_t op)
{
    pumpReq();
    return (updAcks != updMark) && (updAckOp == op);
}

int dspHost_updateCf(void *ctx, const uint8_t *frame, size_t len)
{
    (void)ctx;
    int ret = dspHost_updateSend(frame, len);
    if (ret != 0)
        return ret;

    /* Image A answers once the frame is parsed, after a page program
     * when the frame completed one: a millisecond or so */
    for (unsigned i = 0; i < UPD_CF_POLLS; i++) {
        if (dspHost_updateAcked(DSPUPD_ACK_CF))
            return 0;
        delayUs(UPD_CF_POLL_US);
    }

    return -ETIMEDOUT;
}

void dspHost_dmrTxDiag(struct dspDmrTxDiag *out)
{
    uint8_t b[TXB_LEN_ALL];

    __asm volatile("clrpsw i" ::: "memory");
    for (unsigned i = 0; i < TXB_LEN_ALL; i++)
        b[i] = txbLast[i];
    out->reports = txbCount;
    __asm volatile("setpsw i" ::: "memory");

    out->slotMode = phySlotMode ? 1u : 0u;
    out->offset = dmrTxOffset;
    out->hold = dmrTxHold;
    out->flags = b[TXB_FLAGS];
    out->in = (uint16_t)(b[TXB_IN] | (b[TXB_IN + 1] << 8));
    out->len = (uint16_t)(b[TXB_LEN] | (b[TXB_LEN + 1] << 8));
    out->placed = (uint16_t)(b[TXB_PLACED] | (b[TXB_PLACED + 1] << 8));
    out->late = (uint16_t)(b[TXB_LATE_N] | (b[TXB_LATE_N + 1] << 8));
    out->drift = (uint16_t)(b[TXB_DRIFT] | (b[TXB_DRIFT + 1] << 8));
    out->ageMs = (uint16_t)(b[TXB_AGE] | (b[TXB_AGE + 1] << 8));
}

void dspHost_setDmrTxTiming(int16_t offset, uint16_t hold)
{
    dmrTxOffset = offset;
    dmrTxHold = (hold > 600u) ? 600u : hold;
}
