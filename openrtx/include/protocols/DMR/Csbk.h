/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_CSBK_H
#define DMR_CSBK_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Control signalling blocks, CSBKs: the single-burst signalling of DMR, ETSI
 * TS 102 361-1 clause 9.1.8, figure 7.8 (page 67). Octet 0 holds the last
 * block flag, the protect flag and the 6-bit opcode, octet 1 the feature set
 * ID, octets 2 to 9 what the opcode carries. The PDUs of the standard feature
 * set are those of ETSI TS 102 361-2 clause 7.1.2 (pages 75 and 76).
 *
 * A block here is the 80 bits a baseband takes and hands over: the CRC that
 * protects it on air, with its data type mask, is the baseband's business.
 */

/**
 * Length of a control signalling block, CSBK, as handed to the chip: the 80-bit
 * block without its CRC, which the chip adds.
 */
#define DMR_CSBK_LENGTH 10

/** Octets of a CSBK an opcode defines: octets 2 to 9. */
#define DMR_CSBK_DATA_LENGTH 8

/**
 * Feature set IDs, ETSI TS 102 361-2 clause 4.2 (page 16). Anything else is a
 * manufacturer's own feature set.
 */
enum dmrFid {
    DMR_FID_STANDARD = 0x00, ///< Standard feature set, SFID.
    DMR_FID_MOTOROLA = 0x10, ///< Motorola's feature set.
};

/**
 * CSBK opcodes of the standard feature set, ETSI TS 102 361-2 annex B, table
 * B.2 (page 87).
 */
enum dmrCsbko {
    DMR_CSBKO_UU_V_REQ = 0x04,   ///< Unit to unit voice service request.
    DMR_CSBKO_UU_ANS_RSP = 0x05, ///< Unit to unit voice answer response.
    DMR_CSBKO_CT_CSBK = 0x07,    ///< TDMA direct mode channel timing.
    DMR_CSBKO_NACK_RSP = 0x26,   ///< Negative acknowledge response.
    DMR_CSBKO_BS_DWN_ACT = 0x38, ///< Repeater outbound activation.
    DMR_CSBKO_PRE_CSBK = 0x3D,   ///< Preamble ahead of a CSBK or data.
};

/**
 * Answer to a unit to unit voice service request, ETSI TS 102 361-2 clause
 * 7.2.2, table 7.12 (page 80).
 */
enum dmrAnswer {
    DMR_ANSWER_PROCEED = 0x20, ///< The call may go ahead.
    DMR_ANSWER_DENY = 0x21,    ///< The call is refused.
};

/**
 * Why a service is refused, ETSI TS 102 361-2 clause 7.2.3, table 7.13 (page
 * 80).
 */
enum dmrReason {
    DMR_REASON_NOT_SUPPORTED = 0x21, ///< The MS does not support it.
};

/**
 * A control signalling block, of any opcode and feature set: the generic form,
 * which every CSBK parses into and builds from.
 */
struct dmrCsbk {
    uint8_t data[DMR_CSBK_DATA_LENGTH]; ///< Octets 2 to 9.
    uint8_t opcode;                     ///< CSBK opcode, CSBKO, 6 bits.
    uint8_t fid;                        ///< Feature set ID.
    bool lastBlock;                     ///< Last block, LB.
    bool protect;                       ///< Protect flag, PF.
};

/**
 * Read a received control signalling block.
 *
 * @param block: the block, DMR_CSBK_LENGTH octets.
 * @param csbk: destination.
 */
void dmrCsbk_parse(const uint8_t *block, struct dmrCsbk *csbk);

/**
 * Write a control signalling block to transmit.
 *
 * @param csbk: the CSBK.
 * @param block: destination, DMR_CSBK_LENGTH octets.
 */
void dmrCsbk_build(const struct dmrCsbk *csbk, uint8_t *block);

/**
 * Get the address a CSBK is sent to. Every standard CSBK carries it in octets
 * 4 to 6, but NACK_Rsp, which has it in octets 7 to 9; a standard opcode not
 * known here is taken to follow the rule. A manufacturer's CSBK has a layout
 * of its own, so its result means nothing.
 *
 * @param csbk: the CSBK.
 * @return the target address, 24 bits: a radio, a group or a repeater.
 */
uint32_t dmrCsbk_target(const struct dmrCsbk *csbk);

/**
 * Get the address of the station that sent a CSBK, with the same layout as
 * dmrCsbk_target().
 *
 * @param csbk: the CSBK.
 * @return the source address, 24 bits.
 */
uint32_t dmrCsbk_source(const struct dmrCsbk *csbk);

/** Repeater address of a BS_Dwn_Act that wakes any repeater. */
#define DMR_BS_ID_ALL 0xFFFFFF

/**
 * Repeater outbound activation, BS_Dwn_Act, ETSI TS 102 361-2 clause 7.1.2.1,
 * table 7.5a (page 75).
 */
struct dmrBsDwnAct {
    uint32_t bsId;  ///< Repeater woken, DMR_BS_ID_ALL for any.
    uint32_t srcId; ///< Station waking it.
};

/**
 * Read a BS_Dwn_Act.
 *
 * @param csbk: the CSBK.
 * @param act: destination.
 * @return 0 on success, -EINVAL if the CSBK is not a standard BS_Dwn_Act; the
 * destination is untouched on failure.
 */
int dmrCsbk_parseBsDwnAct(const struct dmrCsbk *csbk, struct dmrBsDwnAct *act);

/**
 * Make a BS_Dwn_Act: the last block, unprotected.
 *
 * @param csbk: destination.
 * @param act: what it carries.
 */
void dmrCsbk_buildBsDwnAct(struct dmrCsbk *csbk, const struct dmrBsDwnAct *act);

/**
 * Unit to unit voice service request, UU_V_Req, and its answer, UU_Ans_Rsp:
 * ETSI TS 102 361-2 clauses 7.1.2.2 and 7.1.2.3, tables 7.5b and 7.5c (pages
 * 75 and 76). The request is the presence check of an individual call set up
 * off air.
 */
struct dmrUuVoice {
    uint32_t dstId;         ///< Called station.
    uint32_t srcId;         ///< Calling station.
    uint8_t serviceOptions; ///< Service options of the call.
    uint8_t answer;         ///< Answer only: an enum dmrAnswer.
};

/**
 * Read a UU_V_Req.
 *
 * @param csbk: the CSBK.
 * @param req: destination; its answer is left 0.
 * @return 0 on success, -EINVAL if the CSBK is not a standard UU_V_Req; the
 * destination is untouched on failure.
 */
int dmrCsbk_parseUuVReq(const struct dmrCsbk *csbk, struct dmrUuVoice *req);

/**
 * Make a UU_V_Req: the last block, unprotected. The answer is not sent.
 *
 * @param csbk: destination.
 * @param req: what it carries.
 */
void dmrCsbk_buildUuVReq(struct dmrCsbk *csbk, const struct dmrUuVoice *req);

/**
 * Read a UU_Ans_Rsp.
 *
 * @param csbk: the CSBK.
 * @param rsp: destination.
 * @return 0 on success, -EINVAL if the CSBK is not a standard UU_Ans_Rsp; the
 * destination is untouched on failure.
 */
int dmrCsbk_parseUuAnsRsp(const struct dmrCsbk *csbk, struct dmrUuVoice *rsp);

/**
 * Make a UU_Ans_Rsp: the last block, unprotected.
 *
 * @param csbk: destination.
 * @param rsp: what it carries; dstId is the station that asked.
 */
void dmrCsbk_buildUuAnsRsp(struct dmrCsbk *csbk, const struct dmrUuVoice *rsp);

/**
 * Negative acknowledge response, NACK_Rsp, ETSI TS 102 361-2 clause 7.1.2.4,
 * table 7.6 (page 76): the refusal of a service, and the Feature Not
 * Supported signalling of clause 5.1.2.
 */
struct dmrNackRsp {
    uint32_t dstId;      ///< Station whose request is refused.
    uint32_t srcId;      ///< Station refusing it.
    uint8_t serviceType; ///< Opcode of the refused service, 6 bits.
    uint8_t reason;      ///< Reason code: an enum dmrReason.
    bool msSourced;      ///< Sent by a radio, not by a repeater.
};

/**
 * Read a NACK_Rsp.
 *
 * @param csbk: the CSBK.
 * @param nack: destination.
 * @return 0 on success, -EINVAL if the CSBK is not a standard NACK_Rsp; the
 * destination is untouched on failure.
 */
int dmrCsbk_parseNackRsp(const struct dmrCsbk *csbk, struct dmrNackRsp *nack);

/**
 * Make a NACK_Rsp: the last block, unprotected, with its additional
 * information field, the source address, marked valid.
 *
 * @param csbk: destination.
 * @param nack: what it carries.
 */
void dmrCsbk_buildNackRsp(struct dmrCsbk *csbk, const struct dmrNackRsp *nack);

/**
 * Preamble CSBK, Pre_CSBK, ETSI TS 102 361-2 clause 7.1.2.5, table 7.7 (page
 * 76): sent ahead of a CSBK or data so that a scanning or sleeping radio
 * catches what follows.
 */
struct dmrPreCsbk {
    uint32_t dstId;         ///< Station or group the content is for.
    uint32_t srcId;         ///< Station sending it.
    uint8_t blocksToFollow; ///< Blocks still to come, this one left out.
    bool dataFollows;       ///< Data follows, not a CSBK.
    bool groupTarget;       ///< The target is a group.
};

/**
 * Read a Pre_CSBK.
 *
 * @param csbk: the CSBK.
 * @param pre: destination.
 * @return 0 on success, -EINVAL if the CSBK is not a standard Pre_CSBK; the
 * destination is untouched on failure.
 */
int dmrCsbk_parsePreCsbk(const struct dmrCsbk *csbk, struct dmrPreCsbk *pre);

/**
 * Make a Pre_CSBK: the last block, unprotected.
 *
 * @param csbk: destination.
 * @param pre: what it carries.
 */
void dmrCsbk_buildPreCsbk(struct dmrCsbk *csbk, const struct dmrPreCsbk *pre);

/**
 * Opcodes of the signalling services Tier II radios offer one another beyond
 * ETSI TS 102 361-2, which defines neither them nor their PDUs: the call
 * alert, the radio check and the emergency alarm. They come from Motorola's
 * feature set, FID 0x10; other makers send them with the standard feature set
 * too, and the stock CS7000-PLUS firmware takes them under either.
 *
 * The layouts are those of RadioFoundry's docs/spec/dmr-data.md section 4
 * and dmr-emergency.md section 2, the radio check's checked against a
 * commercial portable on air there; MMDVMHost's DMRCSBK.cpp reads the same
 * addresses:
 * https://github.com/RadioFoundry/RadioFoundry/blob/main/docs/spec/dmr-data.md
 * https://github.com/g4klx/MMDVMHost/blob/master/DMRCSBK.cpp
 */
enum dmrSignalCsbko {
    DMR_CSBKO_CALL_ALERT = 0x1F,      ///< Call alert.
    DMR_CSBKO_CALL_ALERT_ACK = 0x20,  ///< Call alert acknowledgement.
    DMR_CSBKO_EXT_FUNCTION = 0x24,    ///< Extended function: radio check.
    DMR_CSBKO_EMERGENCY_ALARM = 0x27, ///< Emergency alarm.
};

/**
 * Signalling service PDUs, of the opcodes of enum dmrSignalCsbko.
 */
enum dmrSignalKind {
    DMR_SIGNAL_CALL_ALERT,      ///< Call alert, to a radio.
    DMR_SIGNAL_CALL_ALERT_ACK,  ///< Its acknowledgement.
    DMR_SIGNAL_RADIO_CHECK,     ///< Radio check, of a radio.
    DMR_SIGNAL_RADIO_CHECK_ACK, ///< Its answer.
    DMR_SIGNAL_EMERGENCY_ALARM, ///< Emergency alarm, to a group or a radio.
};

/**
 * A signalling service PDU. The addresses are who it is for and who sent it,
 * whichever octets the PDU puts them in.
 */
struct dmrSignal {
    uint32_t dstId;          ///< Station or group it is for.
    uint32_t srcId;          ///< Station sending it.
    enum dmrSignalKind kind; ///< Which PDU.
    uint8_t fid;             ///< Feature set: standard or Motorola's.
    bool groupTarget;        ///< Emergency alarm only: dstId is a group.
};

/**
 * Read a signalling service PDU, under either feature set.
 *
 * @param csbk: the CSBK.
 * @param sig: destination.
 * @return 0 on success, -EINVAL if the CSBK is not a signalling service PDU,
 * -ENOTSUP if it is an extended function other than the radio check; the
 * destination is untouched on failure.
 */
int dmrCsbk_parseSignal(const struct dmrCsbk *csbk, struct dmrSignal *sig);

/**
 * Make a signalling service PDU: the last block, unprotected, under the
 * feature set the PDU names.
 *
 * @param csbk: destination.
 * @param sig: what it carries.
 */
void dmrCsbk_buildSignal(struct dmrCsbk *csbk, const struct dmrSignal *sig);

#ifdef __cplusplus
}
#endif

#endif /* DMR_CSBK_H */
