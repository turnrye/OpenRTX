/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The digital mode physical layers of the id5100-dsp link: DMR, P25 and
 * D-STAR symbols in OP_PHY_RX and OP_PHY_TX, beside M17's OP_RX_SYMBOLS and
 * OP_TX_SYMBOLS. Copied from lib/link/include/link/proto.h of the
 * firmware's multimode branch at e1977ec, its protocol 0.6, the values
 * unchanged. The voice branch's protocol 0.6, which dsp_proto.h follows,
 * is another layout: the firmware stacking both will call itself 0.7 and
 * bring these with dsp_proto.h, and this file goes. A 0.6 DSP without them
 * NAKs the modes.
 */
#ifndef ID5100_DSP_PHY_PROTO_H
#define ID5100_DSP_PHY_PROTO_H

#include "dsp_proto.h"

#ifndef OP_PHY_RX

#define OP_PHY_TX 0x67 /**< (0.6) [mode][seq][flags][count][symbols] */
#define OP_PHY_RX 0x77 /**< (0.6) PHR_* layout below */

#define MODE_DMR 5     /**< (0.6) DMR 4FSK: OP_PHY_RX, OP_PHY_TX */
#define MODE_P25 6     /**< (0.6) P25 Phase 1 C4FM: OP_PHY_RX, OP_PHY_TX */
#define MODE_DSTAR 7   /**< (0.6) D-STAR GMSK: OP_PHY_RX, OP_PHY_TX */
#define MODE_AUTO 8    /**< (0.6) find M17, DMR, P25, D-STAR per band */

/* 12-19 unused; 20-39 the digital modes (0.6) */
#define PARAM_PHY_POL_AUTO \
    20                           /**< bit 0 band A, bit 1 band B: polarity
                                    from the syncwords; POL_* the start */
#define PARAM_PHY_LEVEL_DMR \
    21                           /**< TX level of an outer symbol, Q15; 0 =
                                    M17_LEVEL scaled by 1944 / 2400 */
#define PARAM_PHY_LEVEL_P25 22   /**< the same, 0 = M17_LEVEL * 1800 / 2400 */
#define PARAM_PHY_LEVEL_DSTAR 23 /**< the same, 0 = M17_LEVEL * 1200 / 2400 */
#define PARAM_PHY_AUTO_MODES 24  /**< MODE_AUTO looks for: AUTO_* bits */

#define AUTO_M17 0x01            /**< PARAM_PHY_AUTO_MODES bits */
#define AUTO_DMR 0x02
#define AUTO_P25 0x04
#define AUTO_DSTAR 0x08

/*
 * OP_PHY_RX (0.6): a run of soft symbols of a band, MODE_DMR, MODE_P25,
 * MODE_DSTAR (and MODE_AUTO for those). Symbols fill chunks of the
 * profile's length (DMR 144 = one slot, CACH first; P25 144; D-STAR 96 =
 * one frame; M17 192); a syncword found out of place closes the chunk and
 * the next starts where the frame puts it. A message with PHF_DETECT and
 * no symbols reports a mode heard (MODE_AUTO).
 */
#define PHR_MODE 0    /**< MODE_* of the profile */
#define PHR_BAND 1    /**< 0 band A, 1 band B */
#define PHR_SEQ 2     /**< +1 per OP_PHY_RX message of the band, wraps */
#define PHR_FLAGS 3   /**< PHF_* and the PHK_* syncword in the low nibble */
#define PHR_START 4   /**< chunk index of the first symbol */
#define PHR_SYNC_AT 5 /**< chunk index after the syncword found, 0xFF none */
#define PHR_QUALITY 6 /**< mean distance from the nearest level */
#define PHR_INFO 7    /**< DMR: bit 0 slot parity since the lock */
#define PHR_NSYM 8    /**< symbols */
#define PHR_SYMBOLS 9 /**< int8, outer at +-RX_SOFT_OUTER */
#define PHR_MAX_SYMBOLS 192

#define PHF_KIND 0x0F     /**< syncword found in these symbols, PHK_* */
#define PHF_DETECT 0x10   /**< MODE_AUTO heard this mode, no symbols */
#define PHF_INVERTED 0x20 /**< the band's polarity is inverted */
#define PHF_END 0x40      /**< the lock ended after these symbols */
#define PHF_BREAK 0x80    /**< first message of a lock: the stream broke */

/* PHK_*: syncword kinds, per mode; 0 none. */
#define PHK_NONE 0
#define PHK_DMR_BS_VOICE 1 /**< DMR, ETSI TS 102 361-1 table 9.2 */
#define PHK_DMR_BS_DATA 2
#define PHK_DMR_MS_VOICE 3
#define PHK_DMR_MS_DATA 4
#define PHK_P25_FS 1      /**< P25 frame sync, TIA-102.BAAA */
#define PHK_DSTAR_FRAME 1 /**< D-STAR bit sync and frame sync: a header */
#define PHK_DSTAR_DATA 2  /**< D-STAR data sync, superframe start */
#define PHK_DSTAR_END 3   /**< D-STAR end pattern */

/*
 * OP_PHY_TX (0.6), MAIN to DSP: symbols for the TX shaper of MODE_M17,
 * MODE_DMR, MODE_P25, MODE_DSTAR. Four levels: two bits a symbol, 01 +3,
 * 00 +1, 10 -1, 11 -3; two levels (D-STAR): one bit, 1 the negative level;
 * most significant first. PHT_CARRIER: count symbols of no deviation, no
 * bits. The queue, flow control (DSP_REMP) and refusals are
 * OP_TX_SYMBOLS's.
 */
#define PHT_MODE 0
#define PHT_SEQ 1
#define PHT_FLAGS 2
#define PHT_COUNT 3
#define PHT_BITS 4
#define PHT_CARRIER 0x01

#endif /* OP_PHY_RX */

#endif /* ID5100_DSP_PHY_PROTO_H */
