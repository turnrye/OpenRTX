/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The C5517 DSP of the ID-5100 main unit, over SCI3: the stock firmware's
 * bring-up and status, and its PCM player as the speaker's sound card. With
 * the id5100-dsp firmware it is also the M17 modem of interfaces/m17modem.h,
 * implemented in dsp_host.c.
 * Target code, not a portable driver -- the frame format and the port
 * writes come from the stock MAIN image (see dsp_host.md for the sources).
 */
#ifndef ID5100_DSP_HOST_H
#define ID5100_DSP_HOST_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "dsp_m17.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The M17 frame kinds counted: RXK_NONE to RXK_LOST. */
#define DSP_M17_KINDS 7

/** The last accepted frame plus counters, for the console. Torn reads are
 *  possible (the SCI3 interrupt updates it): diagnostics only. */
struct dspDiag {
    uint8_t started;       /* the bring-up ran */
    uint8_t present;       /* alive: the hello was answered */
    uint8_t ready;         /* the hello reply arrived (stock's 0x14159) */
    uint8_t status;        /* the last 0x02 frame's first payload byte */
    uint8_t lastStatus[4]; /* that frame, LEN..payload */
    uint8_t pcmState;      /* the player: 0 idle, 1 playing, 2 draining */
    uint8_t linkActive;    /* a burst owns SCI3 */
    uint8_t dspReq;        /* DSP_REQ seen, not yet serviced */
    uint16_t txFrames;     /* frames staged to the wire */
    uint16_t rxFrames;     /* hello replies and status frames accepted */
    uint16_t rxOther;      /* well-formed frames outside the whitelist */
    uint16_t resyncs;      /* framing anomalies (bad LEN, missing FF) */
    uint16_t pcmFrames;    /* 0x17 frames sent */
    uint16_t pcmUnderruns; /* 0x17 frames lost: the link stayed busy */
    uint16_t voiceGaps;    /* voice samples the stream lacked */
    uint16_t voiceFill;    /* voice samples waiting */
    uint16_t voiceWaits;   /* polls a voice frame waited for its samples */
    uint16_t voicePeak;    /* loudest voice sample since the stream opened */
    uint16_t flowHigh;     /* polls with a frame due and the flow line high */
    uint16_t flowLow;      /* and with it low: the DSP had no room */
    uint16_t micFrames;    /* 0x18 frames received */
    uint16_t micDrops;     /* of those, dropped: mic off or FIFO full */
    uint16_t micGaps;      /* gaps in their sequence numbers */
    uint8_t pcmBand;       /* the stream's speaker: 0 A, 1 B */
    uint8_t voiceOn;       /* a voice stream is open */
    uint8_t micOn;         /* the mic runs */
    uint16_t resets;       /* bring-ups completed (dsp reset waits on it) */
    uint16_t hellos;       /* hello replies: the DSP out of a reset */
    uint16_t reapplies;    /* the main's setup sent again after one */
    uint16_t flagFrames;   /* 0x01 flag frames sent */
    uint16_t m17Enters;    /* the DSP put in its M17 mode */
    uint16_t reqEdges;     /* DSP_REQ edges since the bring-up */
    uint16_t rxBytes;      /* bytes received that were not the 0xFF filler */
    uint16_t bootMs;       /* the reset-to-hello wait of the last bring-up */
    uint8_t ortx;          /* the hello came from the id5100-dsp firmware */
    uint8_t m17On;         /* the DSP is in its M17 mode */
    uint16_t ortxProto;    /* its protocol version, major << 8 | minor */
    uint16_t m17RxFrames;  /* M17 frames taken by the receiver */
    uint16_t m17RxGaps;    /* gaps in their sequence numbers */
    uint16_t m17RxDrops;   /* frames dropped: no slot free */
    uint16_t m17TxFrames;  /* symbol frames sent */
    uint16_t m17TxNaks;    /* symbol frames the DSP refused */
    uint16_t naks;         /* OP_NAK of any opcode */
    uint16_t m17Locks;     /* first frames of a lock received */
    uint8_t m17Quality;    /* the latest frame's quality, 0 clean */
    uint8_t m17Band;       /* the band the DSP demodulates: 0 A, 1 B */
    uint8_t m17WantBand;   /* the rtx's receiver */
    uint8_t m17Pol;        /* PARAM_M17_POL sent */
    uint16_t polSends;     /* PARAM_M17_POL sent for the receivers' bands */
    uint16_t m17Level;     /* PARAM_M17_LEVEL wanted */
    uint8_t m17LevelSet;   /* set by hand (dspHost_setM17Level()) */
    uint8_t nakOp;         /* the latest NAK: opcode refused */
    uint8_t nakReason;     /* and its NAK_* reason */
    /* M17 frames received by RXK_* kind */
    uint16_t m17Kinds[DSP_M17_KINDS];
};

/** The PHY modes' state, for the console. */
struct dspPhyDiag {
    uint8_t wanted;    /* MODE_* started by a mode of the engine, 0 none */
    uint8_t on;        /* the DSP was put in it */
    uint8_t refused;   /* the DSP NAKed it: no PHY of that mode */
    uint8_t available; /* the DSP speaks protocol 0.6 */
    uint8_t band;      /* the band it demodulates: 0 A, 1 B */
    uint8_t kind;      /* PHK_* of the last syncword received */
    uint8_t quality;   /* the last message's quality, 0 clean */
    uint16_t messages; /* OP_PHY_RX messages read */
    uint16_t locks;    /* locks started */
    uint16_t gaps;     /* messages lost on the link */
    uint16_t drops;    /* messages dropped, the queue full */
    uint16_t txFrames; /* OP_PHY_TX frames sent */
    uint16_t txNaks;   /* of those, refused */
};

/**
 * Read the PHY modes' state.
 *
 * @param out: filled with it.
 */
void dspHost_phyDiag(struct dspPhyDiag *out);

/** One OP_PHY_RX message's header, for dspHost_phyTrace(). */
struct dspPhyTrace {
    uint32_t n;      /* message count since boot */
    uint8_t mode;    /* PHR_MODE */
    uint8_t band;    /* PHR_BAND */
    uint8_t flags;   /* PHR_FLAGS: PHF_* and the PHK_* kind */
    uint8_t start;   /* PHR_START */
    uint8_t syncAt;  /* PHR_SYNC_AT */
    uint8_t quality; /* PHR_QUALITY */
    uint8_t info;    /* PHR_INFO: DMR's slot parity */
    uint8_t nsym;    /* PHR_NSYM */
};

/**
 * The last OP_PHY_RX headers received (whatever mode runs), oldest first,
 * and the messages at which PHF_INVERTED changed: where a polarity flip
 * happened in a call.
 *
 * @param last: the last ones, at most 48.
 * @param nLast: their room; set to how many.
 * @param flips: the flips' messages and the one before each, at most 16.
 * @param nFlips: their room; set to how many.
 */
void dspHost_phyTrace(struct dspPhyTrace *last, size_t *nLast,
                      struct dspPhyTrace *flips, size_t *nFlips);

/** DMR's bursts timed by the DSP (protocol 0.9): the last report. */
struct dspDmrTxDiag {
    uint8_t slotMode;   /* the sink times its bursts on the DSP now */
    int16_t offset;     /* PARAM_DMR_TX_OFFSET it sends, 48 kHz frames */
    uint16_t hold;      /* PARAM_DMR_TX_HOLD, 100 ms */
    uint32_t reports;   /* OP_PHY_TX_BURST received since boot */
    uint8_t flags;      /* the last one's TXB_* */
    uint16_t in, len;   /* its time to the burst and length, 48 kHz */
    uint16_t placed, late, drift, ageMs; /* the DSP's counters */
};

/**
 * Read DMR's TX timing state.
 *
 * @param out: filled with it.
 */
void dspHost_dmrTxDiag(struct dspDmrTxDiag *out);

/**
 * Set DMR's TX schedule parameters, sent with each transmission's start:
 * the offset from a received slot's end to a burst, and how old the slot
 * ends a transmission may start aligned on (the bench's hold test).
 *
 * @param offset: 48 kHz frames.
 * @param hold: 100 ms units, at most 600.
 */
void dspHost_setDmrTxTiming(int16_t offset, uint16_t hold);

/**
 * Let DMR transmit (off at boot until the store's flag says otherwise).
 * Off, the symbol sink offers DMR neither its carrier nor its timed bursts,
 * so DMR's TX readiness is DMR_TX_UNABLE and a PTT in DMR keys nothing, as
 * before DMR TX existed; M17, P25 and D-STAR are not affected.
 *
 * @param on: true to let DMR transmit.
 */
void dspHost_setDmrTx(bool on);

/**
 * @return true if DMR may transmit (dspHost_setDmrTx()).
 */
bool dspHost_dmrTxOn(void);

/**
 * Power-on bring-up, stock FUN_fff62e9b's sequence: DSP_PD release, DSP
 * reset assert, IRQ3 enable, reset release, 410 ms of C5517 self-boot,
 * then the hello frame; SCI3 is set up at the start of each burst, as
 * stock does. A reply later than the first window still counts: the poll
 * keeps serving the DSP and sends stock's two parameter blocks when it
 * lands. With no DSP it costs under a second and the radio runs on. One
 * thread at a time: Radio::init at boot, and the housekeeping poll for a
 * requested re-run.
 *
 * @return true when the DSP answered the hello within the first window.
 */
bool dspHost_start(void);

/**
 * Change the tone on band A's speaker, through the DSP's PCM player, at a
 * time the sender gives: a stream plays PCM_DELAY_MS after its first
 * change, and every later change keeps its distance from that first one,
 * so a tone lasts what its sender timed whatever the link's delays. Any
 * thread may call; the poll streams it.
 *
 * @param hz: the tone in Hz, 0 for silence.
 * @param senderMs: the sender's clock in ms, wrapping at 16 bits.
 */
void dspHost_toneEvent(uint16_t hz, uint16_t senderMs);

/** Start a tone now, on this unit's clock (dspHost_toneEvent()). */
void dspHost_toneStart(uint16_t hz);

/** Stop the tone now, on this unit's clock. */
void dspHost_toneStop(void);

/**
 * Play a tone of a known length.
 *
 * @param hz: the tone in Hz.
 * @param ms: its length.
 */
void dspHost_tonePlay(uint16_t hz, uint16_t ms);

/**
 * @return true while the player, or the vocoder playing on it, needs a
 * band's speaker on the DSP's DAC.
 */
bool dspHost_speakerWanted(void);

/**
 * @return true while the player's stream carries voice (M17 receive, voice
 * prompts), or the vocoder plays on it (P25, D-STAR), not only beeps: the
 * other band's analog audio is muted.
 */
bool dspHost_speakerVoice(void);

/**
 * @return true once the player plays what it was sent (the stream's start
 * sent, its first frames in), or the vocoder plays on it: the speaker may
 * open. Before, from dspHost_speakerWanted(), only the DAC is selected.
 */
bool dspHost_speakerPlaying(void);

/**
 * @return the band whose speaker the player's stream, or the vocoder, is
 * on: 0 A, 1 B.
 */
uint8_t dspHost_speakerBand(void);

/**
 * @return true when the DSP plays sampled audio: Icom's firmware, or the
 * id5100-dsp firmware from its protocol 0.6.
 */
bool dspHost_voiceAvailable(void);

/**
 * Open a voice stream into the player (voice prompts, M17 voice): 8 kHz
 * samples, mixed with the tones, on the speaker of the rtx's receiver. Any
 * thread; the poll streams it.
 */
void dspHost_voiceOpen(void);

/**
 * Close the voice stream: what was written still plays.
 */
void dspHost_voiceClose(void);

/**
 * Write voice samples, blocking while the FIFO (80 ms) is full: the writer
 * runs at the stream's pace. Without a player it sleeps for the samples'
 * length and drops them.
 *
 * @param samples: 8 kHz samples.
 * @param n: how many.
 * @return n, or -EPIPE once the stream is closed.
 */
int dspHost_voiceWrite(const int16_t *samples, size_t n);

/**
 * Start the mic: the id5100-dsp firmware sends the SC-1445 TX ADC as 0x18
 * frames of 8 kHz samples (PARAM_MIC, protocol 0.6).
 *
 * @return zero, -ENODEV without that firmware, -EIO if the link stayed busy.
 */
int dspHost_micStart(void);

/** Stop the mic. */
void dspHost_micStop(void);

/**
 * Read mic samples, blocking until n are in.
 *
 * @param samples: filled with 8 kHz samples.
 * @param n: how many, at most 2047.
 * @param timeoutMs: the longest wait.
 * @return n, -ETIMEDOUT, or -EPIPE once the mic is stopped.
 */
int dspHost_micRead(int16_t *samples, size_t n, unsigned timeoutMs);

/**
 * The 10 ms pacer, from the radio housekeeping thread: services a pending
 * DSP_REQ with a filler burst and keeps the PCM player's ring filled. It
 * blocks only while its own frames go out, about 2 ms each.
 */
void dspHost_poll(void);

/**
 * Set the wait between the DSP's reset release and the hello, for the
 * bench: the next bring-up uses it.
 *
 * @param ms: the wait in milliseconds.
 */
void dspHost_setBootMs(uint16_t ms);

/**
 * Clock n filler bytes to the DSP in one burst, for the bench.
 *
 * @param n: bytes, at most 20.
 * @return false while a burst is in flight.
 */
bool dspHost_clock(uint8_t n);

/**
 * The first wire bytes received since the last call or bring-up, as they
 * came (not bit-reversed), for the bench.
 *
 * @param out: filled with the bytes.
 * @param max: room in out.
 * @return how many.
 */
uint8_t dspHost_rawRx(uint8_t *out, uint8_t max);

/**
 * Hold the DSP in reset, or release it to boot again, for the bench: held,
 * its SPI pins let go of the boot flash, which a programmer can then reach
 * with the radio on. The release is a dspHost_requestReset().
 *
 * @param hold: true to hold it in reset.
 */
void dspHost_holdReset(bool hold);

/**
 * Ask the housekeeping thread to re-run the bring-up (the console's
 * "dsp reset": it must not race the beep sequencer).
 */
void dspHost_requestReset(void);

/** True once the DSP answered the hello, as stock tests it. */
bool dspHost_present(void);

/**
 * The last 0x02 status byte: bit 7 playback busy, bit 6 announce busy.
 */
uint8_t dspHost_status(void);

/**
 * One RXI3 byte, the raw wire byte: bit-reverse it, feed the frame parser,
 * pick the next byte to clock (the burst engine). Called from the SCI
 * driver's receive hook, interrupt context.
 *
 * @param c: the byte SCI3 received.
 */
void dspHost_rxIsr(uint8_t c);

/**
 * Tests: take the link as the id5100-dsp firmware's, with no DSP behind it
 * (QEMU), so the M17 mode runs and dspHost_injectRx() can feed it. Frames
 * sent go nowhere.
 *
 * @param on: true to fake the DSP, false for none again.
 * @param minor: its protocol's minor version (0.6 has the PCM player).
 */
void dspHost_fakeOrtx(bool on, uint8_t minor);

/**
 * Tests: a hello reply from the id5100-dsp firmware (protocol 0.6), as the
 * DSP sends after a reset of its own, through the link's receive parser.
 */
void dspHost_injectHello(void);

/**
 * Tests: hand an OP_RX_SYMBOLS payload to the M17 receiver as if the DSP had
 * sent it, waiting up to 500 ms for a free slot.
 *
 * @param payload: the payload, after the opcode.
 * @param len: its length.
 * @return zero, -ENODEV outside the M17 mode, -EAGAIN with no slot free.
 */
int dspHost_injectRx(const uint8_t *payload, uint8_t len);

/**
 * Set the receiver M17 runs on: the one the rtx drives. A running M17 mode
 * follows at the next poll. Any thread.
 *
 * @param band: 0 for receiver A, 1 for B.
 */
void dspHost_setRxBand(uint8_t band);

/**
 * A receiver's frequency, for the discriminator polarity the DSP starts
 * from (hwconfig.h DSP_RX_DISC_*): a move between VHF and UHF sends the new
 * one at the next poll. Any thread.
 *
 * @param band: 0 for receiver A, 1 for B.
 * @param hz: its frequency, 0 when off.
 */
void dspHost_setRxFreq(uint8_t band, uint32_t hz);

/**
 * Set the id5100-dsp firmware's M17 polarity (PARAM_M17_POL): POL_RX_A,
 * POL_RX_B and POL_TX bits. Kept for the next start; sent now, restarting
 * the demodulators, while M17 runs.
 *
 * @param pol: the bits.
 * @return zero on success, -ENODEV without that firmware, -ENOTSUP before
 * its protocol 0.3, -EIO if the link stayed busy.
 */
int dspHost_setM17Polarity(uint8_t pol);

/**
 * Set the id5100-dsp firmware's M17 TX level (PARAM_M17_LEVEL) by hand: the
 * TX DAC level of a +3 symbol, Q15, which with the SC-1445's DV deviation
 * sets the transmitted deviation. Kept for the next start, and over the
 * key-ups' own levels; sent now, restarting the mode, while M17 runs.
 *
 * @param level: 1 to 32767, 0 to hand it back to the key-ups.
 * @return zero on success, -ENODEV without that firmware, -EIO if the link
 * stayed busy.
 */
int dspHost_setM17Level(uint16_t level);

/**
 * The M17 TX level a DV key-up wants (radioId5100_m17Level()): sent, unless
 * one was set by hand, before the first symbol (a parameter restarts the
 * DSP's M17 mode, which empties its symbol queue).
 *
 * @param level: 1 to 32767.
 * @return zero on success, -ENODEV without the firmware, -EIO if the link
 * stayed busy.
 */
int dspHost_keyM17Level(uint16_t level);

/**
 * The TX level of the PHY mode the DSP runs (PARAM_PHY_LEVEL_DMR, _P25 or
 * _DSTAR), for a DV key-up: sent before the first symbol (a parameter
 * restarts the mode, which empties its symbol queue).
 *
 * @param level: 1 to 32767.
 * @return zero on success, -ENODEV without a PHY mode running, -EIO if the
 * link stayed busy.
 */
int dspHost_keyPhyLevel(uint16_t level);

/**
 * Ask the id5100-dsp firmware for its status (OP_GET_STATUS); the reply
 * lands in dspHost_ortxStatus() a few milliseconds later.
 *
 * @return zero on success, -ENODEV without that firmware, -EIO if the link
 * stayed busy.
 */
int dspHost_requestStatus(void);

/**
 * The latest OP_STATUS of the id5100-dsp firmware.
 *
 * @param st: filled with it.
 * @param count: set to the replies received so far.
 * @return zero on success, -EINVAL if none came yet.
 */
int dspHost_ortxStatus(struct dspStatus *st, uint16_t *count);

/** What answered the last hello (dspHost_firmware()). */
enum dspFirmware {
    DSP_FW_NONE = 0, ///< Nothing: no hello reply since the last bring-up
    DSP_FW_ORTX,     ///< id5100-dsp, protocol 0.4 on: takes the update C1
    DSP_FW_ORTX_OLD, ///< id5100-dsp before 0.4: no way back to Image A
    DSP_FW_ICOM,     ///< Icom's application: takes the update C1
    DSP_FW_LOADER,   ///< Icom's Image A, no marker: waiting for an update
};

/**
 * Which firmware answered the last hello, and its version text.
 *
 * @param version: filled with the 8-character version (trailing blanks
 * dropped, unprintable characters as '_', "-" if none), or NULL.
 * @param size: room in version.
 * @return the firmware.
 */
enum dspFirmware dspHost_firmware(char *version, size_t size);

/**
 * Start or end a boot-flash update session (dsp_update.h): while it runs,
 * the poll sends nothing of its own (it still runs a requested bring-up)
 * and only services DSP_REQ, so the update's frames have the link.
 *
 * @param on: true to start.
 * @return zero, or -EBUSY while the M17 modem is started.
 */
int dspHost_setUpdating(bool on);

/**
 * Send one update frame (a session must be on) and arm the reply latch.
 *
 * @param frame: [LEN]..[FF].
 * @param len: its length.
 * @return zero, -EPERM without a session, -EIO if the link stayed busy.
 */
int dspHost_updateSend(const uint8_t *frame, size_t len);

/**
 * Service DSP_REQ, then tell whether Image A's reply with this opcode came
 * since the last dspHost_updateSend().
 *
 * @param op: DSPUPD_ACK_ENTER or DSPUPD_ACK_CF.
 * @return true once it came.
 */
bool dspHost_updateAcked(uint8_t op);

/**
 * dspUpdIo's cf on this link: send a CF frame, wait up to 50 ms for 02 CE.
 *
 * @param ctx: unused.
 * @param frame: the frame.
 * @param len: its length.
 * @return zero, or negative on a timeout or a busy link.
 */
int dspHost_updateCf(void *ctx, const uint8_t *frame, size_t len);

/**
 * A snapshot for the console.
 *
 * @param out: filled with the current counters and state.
 */
void dspHost_diag(struct dspDiag *out);

/**
 * Send a frame to the id5100-dsp firmware, for a feature outside this
 * file (dsp_fsk.c): [LEN][OP][payload][0xFF].
 *
 * @return 0, -ENODEV without the firmware, -EIO if the link stayed busy.
 */
int dspHost_ortxSend(const uint8_t *frame, uint8_t len);

/**
 * Set one of the id5100-dsp firmware's parameters (OP_SET_PARAM).
 *
 * @return 0, -ENODEV, -EIO.
 */
int dspHost_ortxParam(uint8_t param, uint16_t value);

/**
 * Take the DSP from M17 (or idle) into another mode for a while: M17
 * stops receiving, and starts again at dspHost_giveBack().
 *
 * @param mode: the mode to set.
 * @return 0, -ENODEV, -EIO.
 */
int dspHost_borrow(uint8_t mode);

/**
 * End dspHost_borrow(): the DSP back in M17 if M17 is started, else idle.
 */
void dspHost_giveBack(void);

/**
 * @return true between dspHost_borrow() and dspHost_giveBack().
 */
bool dspHost_borrowed(void);

/**
 * @return a count that moves whenever the DSP's state may have been
 * cleared: a mode set or left, a self-test, a DSP restart. What a feature
 * loaded into the DSP (the FSK table) holds only while it stays the same.
 */
uint16_t dspHost_modeEpoch(void);

/**
 * Clock in a frame the DSP has waiting, if any (DSP_REQ), for a thread
 * that waits on a reply.
 */
void dspHost_pump(void);

/**
 * Capture raw samples from the id5100-dsp firmware (MODE_CAPTURE at 24 kHz),
 * then put the DSP back in the mode it ran (M17 or idle). For the console.
 *
 * @param src: CAP_SRC_* bits (dsp_proto.h), one source.
 * @param buf: where the samples go.
 * @param n: how many to take.
 * @return the samples taken (fewer after a 2 s timeout), -ENODEV without
 * the id5100-dsp firmware, -EIO if the link stayed busy.
 */
int dspHost_capture(uint8_t src, int16_t *buf, uint16_t n);

/**
 * Run the id5100-dsp firmware's M17 self-test (OP_SELFTEST, protocol 0.5):
 * its recorded capture through a demodulator of its own. The mode keeps
 * running. For the console.
 *
 * @param flags: bit 0 inverted polarity, bit 1 the flat filter.
 * @param buf: where the report (SLT_* layout, dsp_proto.h) goes.
 * @param size: room in buf, SLT_LEN for all of it.
 * @return the report's length; -ENODEV without the id5100-dsp firmware,
 * -ENOTSUP before protocol 0.5, -EIO if the link stayed busy, -EINVAL on a
 * NAK, -ETIMEDOUT with no reply in 3 s.
 */
int dspHost_selftest(uint8_t flags, uint8_t *buf, uint8_t size);

/*
 * The link for dsp_vocoder.c: a vocoder exchange holds the lock the M17
 * modem and the console's requests share, sends its frames and clocks the
 * replies in itself.
 */

/** Take the link for an exchange of several frames. */
void dspHost_vocLock(void);

/** Release it. */
void dspHost_vocUnlock(void);

/** @return true when the id5100-dsp firmware answered the hello, in a
 *  protocol of the major version this driver speaks, and no boot-flash
 *  update owns the link. */
bool dspHost_ortxReady(void);

/**
 * Send one frame, retrying for up to 100 ms while a burst is in flight.
 *
 * @param f: [LEN]..[FF].
 * @param n: its length, at most 166 bytes.
 * @return false if it could not go.
 */
bool dspHost_vocSend(const uint8_t *f, uint8_t n);

/** Clock in a frame the DSP has waiting (DSP_REQ), if any. */
void dspHost_vocPump(void);

/** @return the minor version of the id5100-dsp protocol it answered
 *  with, 0 before it answered. */
uint8_t dspHost_ortxMinor(void);

/** @return the band of the rtx's receiver: 0 A, 1 B. */
uint8_t dspHost_rxBand(void);

/**
 * Tell the speaker switches that the vocoder plays on the DSP's player by
 * itself (VOC_CF_SPEAKER), on a band's speaker: dspHost_speakerWanted()
 * holds while it does, and the beeps leave the player on.
 *
 * @param on: true while it plays.
 * @param band: its band, 0 A, 1 B.
 */
void dspHost_vocSpeaker(bool on, uint8_t band);

#ifdef __cplusplus
}
#endif

#endif /* ID5100_DSP_HOST_H */
