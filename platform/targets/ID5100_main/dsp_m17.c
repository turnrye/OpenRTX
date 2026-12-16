/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <errno.h>
#include <string.h>
#include "dsp_m17.h"
#include "dsp_proto.h"

/* The DSP's symbols are the modem interface's, value for value */
#if (RX_M17_SYMBOLS != M17_MODEM_SYMBOLS) \
    || (RX_SOFT_OUTER != M17_MODEM_SOFT_OUTER)
#error "The DSP M17 symbols do not match interfaces/m17modem.h"
#endif

/* Longest symbol count, as the 0xFF terminator ends LEN's range */
#define TX_MAX_SYMBOLS 255

int dspM17_parseRx(const uint8_t *payload, size_t len,
                   struct m17ModemFrame *frame, uint8_t *band, uint8_t *seq)
{
    static const uint8_t syncOf[] = {
        [RXK_NONE] = M17_MODEM_SYNC_NONE,
        [RXK_LSF] = M17_MODEM_SYNC_LSF,
        [RXK_STREAM] = M17_MODEM_SYNC_STREAM,
        [RXK_PACKET] = M17_MODEM_SYNC_PACKET,
        [RXK_BERT] = M17_MODEM_SYNC_BERT,
        [RXK_EOT] = M17_MODEM_SYNC_EOT,
        [RXK_LOST] = M17_MODEM_SYNC_LOST,
    };

    if (len < RXS_SYMBOLS)
        return -EINVAL;

    const uint8_t kind = payload[RXS_KIND] & RXK_MASK;
    if (kind >= sizeof(syncOf))
        return -EINVAL;

    const bool ends = (kind == RXK_EOT) || (kind == RXK_LOST);
    const size_t nsym = ends ? 0 : RX_M17_SYMBOLS;
    if (len != RXS_SYMBOLS + nsym)
        return -EINVAL;

    *band = payload[RXS_BAND];
    *seq = payload[RXS_SEQ];
    frame->sync = syncOf[kind];
    frame->newLock = (payload[RXS_KIND] & RXK_NEW_LOCK) != 0;
    frame->quality = payload[RXS_QUALITY];
    frame->nsym = (uint8_t)nsym;
    memcpy(frame->symbols, &payload[RXS_SYMBOLS], nsym);

    return 0;
}

size_t dspM17_buildTx(uint8_t *out, uint8_t seq, const uint8_t *dibits,
                      size_t nsym)
{
    if ((nsym == 0) || (nsym > TX_MAX_SYMBOLS))
        return 0;

    const size_t nbytes = (nsym + 3) / 4;
    const size_t payload = TXS_DIBITS + nbytes;

    out[0] = (uint8_t)(payload + 2); /* LEN: OP, payload, terminator */
    out[1] = OP_TX_SYMBOLS;
    out[2 + TXS_SEQ] = seq;
    out[2 + TXS_COUNT] = (uint8_t)nsym;
    memcpy(&out[2 + TXS_DIBITS], dibits, nbytes);
    out[2 + payload] = 0xFF;

    return payload + 3;
}
