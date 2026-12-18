/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <string.h>
#include "dsp_phy.h"

/* Outer deviations of the 4FSK modes, Hz: what tells their streams apart
 * (ETSI TS 102 361-1 10.2.1, TIA-102.BAAA 9.1) */
#define DMR_DEVIATION 1944u
#define P25_DEVIATION 1800u
#define SYMBOL_RATE_4800 4800u

uint8_t dspPhy_modeOf(const struct symbolFormat *format)
{
    if (format->symbolRate != SYMBOL_RATE_4800)
        return 0;

    /* D-STAR: GMSK at 4800 bit/s */
    if ((format->levels == 2) && (format->pulse == SYMBOL_PULSE_GAUSSIAN))
        return MODE_DSTAR;

    if (format->levels != 4)
        return 0;

    if (format->deviation == DMR_DEVIATION)
        return MODE_DMR;
    if (format->deviation == P25_DEVIATION)
        return MODE_P25;

    /* M17 goes through OP_RX_SYMBOLS and interfaces/m17modem.h */
    return 0;
}

void dspPhy_sourceFormat(struct symbolFormat *format)
{
    format->outer = RX_SOFT_OUTER;
    format->idleMs = DSPPHY_LOCK_TIMEOUT_MS;
    format->trackLevels = false;
}

void dspPhy_rxReset(struct dspPhyRx *rx, uint8_t mode, uint8_t band)
{
    /* No mode: the interrupt pushes nothing while the queue is emptied */
    rx->mode = 0;
    rx->head = 0;
    rx->tail = 0;
    rx->offset = 0;
    rx->seqValid = false;
    rx->endPending = false;
    rx->slotValid = false;
    rx->fill = 0;
    rx->slotSeen = false;
    rx->band = band & 1u;
    rx->mode = mode;
}

bool dspPhy_rxPush(struct dspPhyRx *rx, const uint8_t *payload, size_t len)
{
    if ((rx->mode == 0) || (len < PHR_SYMBOLS) || (len > DSPPHY_RX_PAYLOAD))
        return false;
    if ((payload[PHR_MODE] != rx->mode) || (payload[PHR_BAND] != rx->band))
        return false;
    if (len != (size_t)PHR_SYMBOLS + payload[PHR_NSYM])
        return false;

    const uint8_t next = (uint8_t)((rx->head + 1u) % DSPPHY_RX_SLOTS);
    if (next == rx->tail) {
        rx->drops++;
        return false;
    }

    memcpy(rx->data[rx->head], payload, len);
    rx->len[rx->head] = (uint8_t)len;
    rx->head = next;
    return true;
}

/** Reliability of a message's symbols, from its quality. */
static uint8_t reliabilityOf(uint8_t quality)
{
    if (quality >= DSPPHY_QUALITY_NOISE)
        return 0;

    return (uint8_t)((SYMBOL_RELIABLE * (DSPPHY_QUALITY_NOISE - quality))
                     / DSPPHY_QUALITY_NOISE);
}

size_t dspPhy_rxTake(struct dspPhyRx *rx, struct softSymbol *out, size_t max)
{
    size_t n = 0;

    while (n < max) {
        /* A lock ended: an empty symbol that breaks it */
        if (rx->endPending) {
            out[n].value = 0;
            out[n].reliability = 0;
            out[n].flags = SYMBOL_EMPTY | SYMBOL_BREAK;
            n++;
            rx->endPending = false;
            continue;
        }

        if (rx->tail == rx->head)
            break;

        const uint8_t *msg = rx->data[rx->tail];
        const uint8_t nsym = msg[PHR_NSYM];
        const uint8_t flags = msg[PHR_FLAGS];

        /*
         * DMR: the DSP leaves out a slot that carries nothing, the other
         * timeslot of a direct-mode call, and says each message's slot
         * parity. A whole slot that follows one of the same parity had one
         * left out before it: its symbols go back in, blank, so that the
         * demodulator finds the bursts 60 ms apart, as on the air, and the
         * voice bursts without a sync where they are. A slot realigned on
         * a sync (not starting at 0) goes on from the one before.
         */
        if ((rx->offset == 0) && !rx->slotSeen && (rx->mode == MODE_DMR)
            && (nsym > 0)) {
            const uint8_t slot = msg[PHR_INFO] & 1u;
            rx->slotSeen = true;
            if ((flags & PHF_BREAK) != 0)
                rx->slotValid = false;
            if (rx->slotValid && (slot == rx->slot) && (msg[PHR_START] == 0)) {
                rx->fill = DSPPHY_DMR_SLOT;
                rx->slotsFilled++;
            }
            rx->slot = slot;
            rx->slotValid = true;
        }
        if (rx->fill > 0) {
            out[n].value = 0;
            out[n].reliability = 0;
            out[n].flags = 0;
            n++;
            rx->fill--;
            continue;
        }

        /* First look at a message: its sequence and its kind */
        if (rx->offset == 0) {
            const uint8_t seq = msg[PHR_SEQ];
            if (rx->seqValid && (seq != (uint8_t)(rx->seq + 1u)))
                rx->gaps++;
            rx->seq = seq;
            rx->seqValid = true;
            rx->messages++;
            rx->lastQuality = msg[PHR_QUALITY];
            if ((flags & PHF_KIND) != PHK_NONE)
                rx->lastKind = flags & PHF_KIND;
            if ((flags & PHF_BREAK) != 0)
                rx->locks++;
        }

        const uint8_t rel = reliabilityOf(msg[PHR_QUALITY]);
        while ((rx->offset < nsym) && (n < max)) {
            const int8_t v = (int8_t)msg[PHR_SYMBOLS + rx->offset];
            out[n].value = v;
            out[n].reliability = rel;
            out[n].flags = 0;
            if ((rx->offset == 0) && ((flags & PHF_BREAK) != 0))
                out[n].flags = SYMBOL_BREAK;
            n++;
            rx->offset++;
        }

        if (rx->offset < nsym)
            break;

        /* The message is read: its end of lock comes after its symbols */
        if ((flags & PHF_END) != 0) {
            rx->endPending = true;
            rx->slotValid = false;
        }
        rx->offset = 0;
        rx->slotSeen = false;
        rx->tail = (uint8_t)((rx->tail + 1u) % DSPPHY_RX_SLOTS);
    }

    return n;
}

size_t dspPhy_buildTx(uint8_t *out, uint8_t mode, uint8_t seq,
                      const uint8_t *bits, size_t count, uint8_t levels)
{
    if ((count == 0) || (count > DSPPHY_TX_CHUNK))
        return 0;
    if ((levels != 2) && (levels != 4))
        return 0;

    const size_t perByte = (levels == 4) ? 4u : 8u;
    const size_t nbytes = (count + perByte - 1u) / perByte;
    const size_t payload = PHT_BITS + nbytes;

    out[0] = (uint8_t)(payload + 2u); /* LEN: OP, payload, terminator */
    out[1] = OP_PHY_TX;
    out[2 + PHT_MODE] = mode;
    out[2 + PHT_SEQ] = seq;
    out[2 + PHT_FLAGS] = 0;
    out[2 + PHT_COUNT] = (uint8_t)count;
    memcpy(&out[2 + PHT_BITS], bits, nbytes);
    out[2 + payload] = 0xFF;

    return payload + 3u;
}

size_t dspPhy_buildSlot(uint8_t *out, uint8_t mode, uint8_t seq,
                        const uint8_t *bits, size_t count)
{
    const size_t n = dspPhy_buildTx(out, mode, seq, bits, count, 4);

    if (n != 0)
        out[2 + PHT_FLAGS] = PHT_SLOT;
    return n;
}

size_t dspPhy_buildCarrier(uint8_t *out, uint8_t mode, uint8_t seq,
                           size_t count)
{
    if ((count == 0) || (count > DSPPHY_TX_CHUNK))
        return 0;

    out[0] = (uint8_t)(PHT_BITS + 2u); /* LEN: OP, payload, terminator */
    out[1] = OP_PHY_TX;
    out[2 + PHT_MODE] = mode;
    out[2 + PHT_SEQ] = seq;
    out[2 + PHT_FLAGS] = PHT_CARRIER;
    out[2 + PHT_COUNT] = (uint8_t)count;
    out[2 + PHT_BITS] = 0xFF;

    return PHT_BITS + 3u;
}
