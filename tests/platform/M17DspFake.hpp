/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef M17DSPFAKE_H
#define M17DSPFAKE_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

#include "interfaces/m17modem.h"
#include "interfaces/symbolmodem.h"

/**
 * Host stand-in for an M17 physical layer outside the MCU, after the DSP
 * firmware of the ID-5100: it receives a 24 kHz baseband through the RRC
 * filter, samples it at the best of the five symbol phases, scales the
 * symbols to M17_MODEM_SOFT_OUTER and frames them on the syncwords, a new
 * lock going out once the next syncword confirms it and ending on the EOT
 * or on five missed syncwords. It serves the frames through struct
 * m17modem_ops, and takes symbols to transmit through struct
 * symbol_sink_ops.
 */
class M17DspFake
{
public:
    /**
     * Constructor: receive a whole baseband, the frames coming once the
     * receive side has started.
     *
     * @param baseband: 24 kHz FM discriminator output.
     */
    explicit M17DspFake(const std::vector<int16_t> &baseband);

    static const struct m17modem_ops RX_OPS;    ///< Receive side
    static const struct symbol_sink_ops TX_OPS; ///< Transmit side

    /**
     * @return the frames not taken yet.
     */
    size_t pending() const
    {
        return frames.size() + air.size();
    }

    /**
     * Put a frame in the receive queue, as held before a start.
     *
     * @param frame: the frame.
     */
    void inject(const struct m17ModemFrame &frame)
    {
        frames.push_back(frame);
    }

    std::vector<uint8_t> txSymbols; ///< Bits of each symbol transmitted
    uint8_t txLevels;               ///< Symbol levels of the transmission
    int writeResult;                ///< What symbol_sink_ops::write returns
    size_t writes;                  ///< Calls to symbol_sink_ops::write
    size_t drains;                  ///< Calls to symbol_sink_ops::drain
    bool running;                   ///< Started, not stopped

private:
    /**
     * Frame the symbols.
     *
     * @param soft: soft symbols, at M17_MODEM_SOFT_OUTER.
     */
    void frame(const std::vector<int8_t> &soft);

    static int rxStart(void *priv);
    static void rxStop(void *priv);
    static int receive(void *priv, struct m17ModemFrame *frame,
                       uint32_t waitMs);
    static int txStart(void *priv, struct symbolFormat *format);
    static int write(void *priv, const uint8_t *bits, size_t count,
                     uint32_t waitMs);
    static void drain(void *priv);
    static void txStop(void *priv);

    std::deque<struct m17ModemFrame> frames; ///< Frames held
    std::deque<struct m17ModemFrame> air;    ///< Frames after the start
    bool onAir;                              ///< The air frames come
};

#endif // M17DSPFAKE_H
