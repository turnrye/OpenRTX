/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RTX_SYMBOLMODEM_H
#define RTX_SYMBOLMODEM_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "interfaces/symbolmodem.h"
#include "protocols/modem/Demodulator.hpp"
#include "protocols/modem/SymbolSink.hpp"
#include "hwconfig.h"
#include <memory>

/**
 * What an operating mode of the modem engine needs to run on the radio's
 * symbol modem (symbolModem_get()), on the targets defining
 * CONFIG_SYMBOL_MODEM: its demodulator takes the received symbols and its
 * modulator sends its own through a sink. Elsewhere nothing changes.
 */
class RadioSymbols
{
public:
    /**
     * Point a mode's demodulator and modulator at the radio's symbol modem,
     * if it has one, before their init().
     *
     * @param demod: the demodulator, with setSymbolSource().
     * @param mod: the modulator, with setSymbolSink().
     * @param profile: the mode's profile, which tells the transport the
     * stream to send.
     */
    template <class Demod, class Mod>
    void attach(Demod &demod, Mod &mod,
                const struct Modem::modemProfile &profile)
    {
#ifdef CONFIG_SYMBOL_MODEM
        const struct symbolModem *modem = symbolModem_get();
        if (modem == nullptr)
            return;

        demod.setSymbolSource(*modem->source, modem->sourcePriv);
        sink.reset(
            new Modem::SymbolSink(*modem->sink, modem->sinkPriv,
                                  Modem::Demodulator::streamFormat(profile)));
        mod.setSymbolSink(sink.get());
#else
        (void)demod;
        (void)mod;
        (void)profile;
#endif
    }

    /**
     * Let the modulator go back to the baseband, after its terminate().
     *
     * @param mod: the modulator attached.
     */
    template <class Mod>
    void detach(Mod &mod)
    {
        if (sink == nullptr)
            return;

        mod.setSymbolSink(nullptr);
        sink.reset();
    }

private:
    std::unique_ptr<Modem::SymbolSink> sink; ///< The modulator's, if any
};

#endif // RTX_SYMBOLMODEM_H
