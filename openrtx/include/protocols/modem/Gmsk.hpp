/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_GMSK_H
#define MODEM_GMSK_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstdint>

namespace Modem
{

/*
 * GMSK on an FM transmitter is a train of bits, +1 and -1, through a
 * Gaussian pulse filter into the modulation input: an FskModulator given the
 * taps below. The filters are BT = 0.5, the bandwidth of D-STAR's "0.5GMSK"
 * (JARL D-STAR standard 6.0a, 3.1.2(3); BT from the ARRL QEX article of
 * September/October 2003). MMDVM transmits D-STAR with BT 0.35 and receives
 * with BT 0.5 (DStarTX.cpp, IO.cpp); both interoperate.
 *
 * The tables are generated, not tuned, by the Python lines below each one,
 * so no target depends on its C library's erf and exp.
 */

/**
 * GMSK frequency pulse at 48 kHz for 4800 bit/s: a one-bit rectangle through
 * a Gaussian filter of BT 0.5, 10 samples a bit over 3 bits. Its taps add up
 * to the samples per bit, so a run of equal bits settles at +1 or -1 times
 * the modulator's gain.
 *
 *   s = sqrt(log(2)) / (2 * pi * 0.5)
 *   g = [0.5 * (erf((t + 0.5) / (s * sqrt(2)))
 *               - erf((t - 0.5) / (s * sqrt(2))))
 *        for t in [(i - 15) / 10 for i in range(31)]]
 *   taps = [x * 10 / sum(g) for x in g]
 */
static constexpr std::array<float, 31> GMSK_TX_TAPS_48K = {
    8.050716124e-05f, 3.417762722e-04f, 1.269105081e-03f, 4.128150584e-03f,
    1.178518508e-02f, 2.959919904e-02f, 6.560169733e-02f, 1.288107099e-01f,
    2.252161931e-01f, 3.529439381e-01f, 4.999215009e-01f, 6.467017346e-01f,
    7.735157425e-01f, 8.670646895e-01f, 9.226170693e-01f, 9.408056029e-01f,
    9.226170693e-01f, 8.670646895e-01f, 7.735157425e-01f, 6.467017346e-01f,
    4.999215009e-01f, 3.529439381e-01f, 2.252161931e-01f, 1.288107099e-01f,
    6.560169733e-02f, 2.959919904e-02f, 1.178518508e-02f, 4.128150584e-03f,
    1.269105081e-03f, 3.417762722e-04f, 8.050716124e-05f,
};

/**
 * Gaussian receive filter of BT 0.5 at 24 kHz for 4800 bit/s, 5 samples a
 * bit over 2.8 bits, as MMDVM's gaussfir(0.5, 4, 5) without its taps below
 * 1e-6. Unity gain at DC.
 *
 *   h = [exp(-((i - 7) / 5) ** 2 / (2 * s * s)) for i in range(15)]
 *   taps = [x / sum(h) for x in h]
 */
static constexpr std::array<float, 15> GMSK_RX_TAPS_24K = {
    2.621253977e-07f, 1.062450740e-05f, 2.436434298e-04f, 3.161162384e-03f,
    2.320518879e-02f, 9.637615737e-02f, 2.264645907e-01f, 3.010767413e-01f,
    2.264645907e-01f, 9.637615737e-02f, 2.320518879e-02f, 3.161162384e-03f,
    2.436434298e-04f, 1.062450740e-05f, 2.621253977e-07f,
};

/**
 * Encode a byte in eight GMSK symbols, least significant bit first, as
 * D-STAR sends its bytes (JARL D-STAR standard 6.0a, appendix 1.4). A 1 is
 * +1, a deviation above the carrier (appendix 1.5); turning the baseband
 * over for a radio's hardware is the modulator's job.
 *
 * @param value: byte to encode.
 * @return the eight symbols, in the order they go out.
 */
inline std::array<int8_t, 8> byteToBitsLsbFirst(uint8_t value)
{
    std::array<int8_t, 8> symbols;

    for (auto &symbol : symbols) {
        symbol = ((value & 0x01) != 0) ? +1 : -1;
        value >>= 1;
    }

    return symbols;
}

} /* Modem */

#endif /* MODEM_GMSK_H */
