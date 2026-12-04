/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25CQPSKSIGNAL_H
#define P25CQPSKSIGNAL_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "protocols/P25/modem/Constants.hpp"

/**
 * P25 Phase 1 CQPSK test signals, the simulcast (LSM) modulation, and the
 * discriminator baseband an FM receiver makes of them: the 24 kHz input of
 * P25::Demodulator. Everything is synthetic, so the frames carry test
 * content only.
 *
 * The modulator follows TIA-102.BAAA-A section 9: the dibits step the
 * carrier phase by the angles of Table 9-1 (page 41), and the I and Q
 * impulses are shaped by the Nyquist raised cosine filter of 9.3 (page 41),
 * as in Figure 9-2 (page 42).
 */
namespace P25CqpskSignal
{

/**
 * Complex baseband sample rate of the modulator, in Hz.
 */
static constexpr uint32_t IQ_RATE = 48000;

/**
 * Sample rate of the discriminator baseband, in Hz.
 */
static constexpr uint32_t RX_RATE = 24000;

/**
 * Channel between the transmitters and the receiver. The default is one
 * ray, no offset and no noise.
 */
struct Channel {
    float echoDelay = 0.0f;     ///< Second ray delay, seconds; 0 for none.
    float echoGain = 0.0f;      ///< Second ray amplitude, first ray = 1.
    float echoOffset = 0.0f;    ///< Second ray frequency offset, Hz.
    float carrierOffset = 0.0f; ///< Receiver tuning error, Hz.
    float noiseRms = 0.0f;      ///< Complex noise rms, carrier = 1.
    float clockPpm = 0.0f;      ///< Transmitter symbol clock error, ppm.
    uint32_t seed = 1;          ///< Noise generator seed.
};

/**
 * FM receiver making the discriminator baseband. The default is an ideal
 * discriminator with a flat audio path.
 */
struct Receiver {
    float scale = 2.0f;        ///< Output units per Hz of deviation.
    bool audioLowPass = false; ///< 3.5 kHz audio low pass, as in a radio.
    float clip = 0.0f;         ///< Discriminator clip level, Hz; 0 for none.
};

/**
 * Data units of a voice transmission with test content: a NAC, alternating
 * LDU1 and LDU2 NIDs and pseudo-random bits elsewhere. The demodulator
 * frames them on the DUID and delivers them byte for byte.
 *
 * @param count: number of units.
 * @param seed: content generator seed.
 * @param nac: network access code.
 * @return the units.
 */
std::vector<P25::frame_t> lduFrames(const size_t count, const uint32_t seed,
                                    const uint16_t nac = 0x293);

/**
 * Symbols of a transmission: a preamble, then the units back to back, then
 * a tail that drains the filters.
 *
 * @param frames: data units.
 * @param preamble: number of preamble symbols.
 * @return the symbols, +-1 and +-3.
 */
std::vector<int8_t> symbols(const std::vector<P25::frame_t> &frames,
                            const size_t preamble = 4 * P25::FRAME_SYMBOLS);

/**
 * CQPSK complex baseband at IQ_RATE, carrier amplitude 1.
 *
 * @param symbols: symbols to send.
 * @param clockPpm: symbol clock error, ppm.
 * @return the samples.
 */
std::vector<std::complex<float>> modulate(const std::vector<int8_t> &symbols,
                                          const float clockPpm = 0.0f);

/**
 * Pass a complex baseband through a channel.
 *
 * @param iq: samples at IQ_RATE.
 * @param channel: channel impairments.
 * @return the samples reaching the receiver.
 */
std::vector<std::complex<float>>
transmit(const std::vector<std::complex<float>> &iq, const Channel &channel);

/**
 * Receive a complex baseband with an FM receiver: per-sample discriminator,
 * audio path, then decimation to RX_RATE keeping the area of each sample.
 *
 * @param iq: samples at IQ_RATE.
 * @param receiver: receiver model.
 * @return the discriminator baseband at RX_RATE.
 */
std::vector<int16_t> discriminate(const std::vector<std::complex<float>> &iq,
                                  const Receiver &receiver);

/**
 * Symbols recovered by differential detection at the symbol centres of an
 * ideal baseband, as modulate() made it: the phase change from one centre
 * to the next, quantized to the nearest symbol.
 *
 * @param iq: samples at IQ_RATE, from modulate().
 * @param count: number of symbols to recover.
 * @return the symbols.
 */
std::vector<int8_t>
differentialDetect(const std::vector<std::complex<float>> &iq,
                   const size_t count);

/**
 * Sample index of the centre of the first symbol in modulate()'s output.
 *
 * @return the index.
 */
size_t firstCentre();

} // namespace P25CqpskSignal

#endif // P25CQPSKSIGNAL_H
