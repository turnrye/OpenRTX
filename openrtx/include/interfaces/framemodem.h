/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef FRAMEMODEM_H
#define FRAMEMODEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * A packet modem outside the MCU, at the frame level: a coprocessor (a DSP,
 * a TNC chip) demodulates, deframes and checks whole frames, and frames,
 * modulates and keys the tones of the ones handed to it. The packet modes
 * (OpMode_APRS) run their link layer on the MCU on these frames, in place of
 * a modem of their own on the baseband: the frame layer stays the same on
 * every radio, as the symbol modem (symbolmodem.h) does for the 4FSK modes.
 *
 * A frame is the link layer's, without the flags, the bit stuffing or the
 * frame check sequence: an AX.25 frame for AFSK1200.
 *
 * The functions are called from the thread running the operating mode.
 */

/**
 * Modulations of a frame modem.
 */
enum frameModulation {
    FRAME_AFSK1200 = 0, ///< Bell 202 AFSK, HDLC, NRZI, the AX.25 FCS
};

/**
 * Bits of frameFormat.receivers.
 */
enum frameReceiver {
    FRAME_RX_RTX = 0x01,   ///< The receiver the rtx drives
    FRAME_RX_OTHER = 0x02, ///< The radio's other receiver (CONFIG_DUAL_RX)
};

/**
 * What a mode asks of the modem.
 */
struct frameFormat {
    uint8_t modulation; ///< enum frameModulation
    uint8_t receivers;  ///< enum frameReceiver bits to demodulate
    uint16_t txDelayMs; ///< Flags before the first frame of a transmission
    uint16_t txTailMs;  ///< Flags after the last one
};

/**
 * A received frame's details.
 */
struct frameInfo {
    uint8_t receiver; ///< enum frameReceiver: the one that heard it
    uint8_t level;    ///< Signal level, 255 full scale, 2 a dB; 0 unknown
};

/**
 * Operations of a frame modem.
 */
struct frame_modem_ops {
    /**
     * Start receiving. Frames the modem held before are dropped. A modem not
     * ready yet starts once it is: frames come later.
     *
     * @param priv: modem private data.
     * @param format: what to receive and how to transmit.
     * @return zero on success, -ENODEV if there is no modem, -ENOTSUP if it
     * cannot run the modulation, or another negative error code.
     */
    int (*start)(void *priv, const struct frameFormat *format);

    /**
     * Stop receiving, and end a transmission under way.
     *
     * @param priv: modem private data.
     */
    void (*stop)(void *priv);

    /**
     * Take the oldest frame received, waiting for one at most waitMs.
     *
     * @param priv: modem private data.
     * @param frame: where the frame goes.
     * @param size: room in bytes.
     * @param info: filled with the frame's details, may be NULL.
     * @param waitMs: longest wait, in ms.
     * @return the frame's length, zero if none came, -EMSGSIZE if it did not
     * fit (it is dropped), or -ENODEV if the modem is not running.
     */
    int (*read)(void *priv, uint8_t *frame, size_t size, struct frameInfo *info,
                uint32_t waitMs);

    /**
     * Whether the channel is busy: a carrier of the modulation on the
     * receivers demodulated, for the channel access of a transmission.
     *
     * @param priv: modem private data.
     * @return true while the channel is busy.
     */
    bool (*busy)(void *priv);

    /**
     * Queue a frame for transmission, the radio keyed. Frames queued while
     * a transmission goes on go out in it, back to back.
     *
     * @param priv: modem private data.
     * @param frame: the frame, copied before returning.
     * @param len: its length.
     * @return zero when queued, -EAGAIN if there was no room, -EINVAL for a
     * bad length, -EPERM if it may not transmit, -ENODEV if the modem is not
     * running, or another negative error code.
     */
    int (*send)(void *priv, const uint8_t *frame, size_t len);

    /**
     * Whether the transmission is over: its last tone has left, the radio
     * may unkey.
     *
     * @param priv: modem private data.
     * @return 1 when it ended with every frame sent, 0 while it goes on, a
     * negative error code if it ended otherwise (-EIO refused, -ECANCELED
     * aborted).
     */
    int (*sent)(void *priv);

    /**
     * End a transmission at once, dropping the frames not sent.
     *
     * @param priv: modem private data.
     */
    void (*abort)(void *priv);
};

/**
 * A radio's frame modem.
 */
struct frameModem {
    const struct frame_modem_ops *ops; ///< Operations
    void *priv;                        ///< Their private data
};

/**
 * Get the radio's frame modem. Provided by the targets defining
 * CONFIG_FRAME_MODEM, whose packet modes then run on it and link no modem
 * of their own.
 *
 * @return the frame modem.
 */
const struct frameModem *frameModem_get(void);

#ifdef __cplusplus
}
#endif

#endif // FRAMEMODEM_H
