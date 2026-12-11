/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * CAT debug commands reporting what the RTX receives, for bench tests that
 * check reception without listening to it:
 *
 * - ZZRS: operating mode, RTX state, squelch open, RSSI;
 * - ZZFQ: the carriers the radio is tuned to, which a trunked mode moves
 *   off the channel's;
 * - ZZRM: M17 link setup frame valid, source and destination;
 * - ZZMS: the same, then the channel access number, stream (1) or packet
 *   (0), data type and encryption type of the last link setup;
 * - ZZMC: M17 counters since the last ZZCL, 16 bits each: locks acquired and
 *   lost, link setup frames and those with a bad CRC, stream frames and
 *   those whose payload was noise, packet frames, end of transmission
 *   frames;
 * - ZZRB: the errors of the mode receiving since the last ZZCL: 0 for bits
 *   or 1 for blocks, then errors and total, 8 digits each; refused in FM and
 *   DMR;
 * - ZZRD: DMR link control valid, colour code, group call, source and
 *   destination IDs;
 * - ZZRA<n>: chunk n of the DMR talker alias, below;
 * - ZZRG: DMR position valid, latitude, longitude, position error;
 * - ZZRV: DMR voice frames since the last ZZCL, 16 bits each: received in
 *   calls, of which refused as playback did not run and dropped as its
 *   queue was full, then decoded by the vocoder, and silent slots between
 *   two of them;
 * - ZZRP: P25 call valid, source and destination IDs, NAC, group call,
 *   ALGID and emergency;
 * - ZZPK, ZZPG, ZZPO: what the P25 control channel tells, below.
 *
 * For every mode:
 *
 * - ZZCL: clears the counters: from then on every counter a readout prints
 *   counts from zero, as do the error counts of ZZRB;
 * - ZZBB: records the baseband of the soft modem receiving, for the
 *   calibration of a radio: ZZBB <n> starts a recording of n samples, kept
 *   until the next one or a change of mode; ZZBB reads how many are
 *   recorded, the length asked for and the sample rate; ZZBB <offset>
 *   <count> reads up to 10 samples from an offset, 16-bit two's complement;
 * - ZZSP: the transmitter: who holds the PTT (0 nobody, 1 a remote
 *   controller, 2 the radio), transmitting, the channel barred from
 *   transmitting, the transmission cut by the timeout, then the timeout
 *   and how long the transmission may still last, in seconds;
 * - ZZSY: the health of the system: uptime in seconds, the heap's size,
 *   free space and least free space since boot, the RTX thread's stack size
 *   and least free space since it started, in bytes.
 *
 * DMR packet data, read and sent:
 *
 * - ZZDH: the last text received: how many came, source, destination, group,
 *   format, confirmed, length;
 * - ZZDT<n>: chunk n of that text, as ZZRA<n>;
 * - ZZDG: the last position reported in packet data: valid, source,
 *   latitude, longitude;
 * - ZZDA: empties the text to send; ZZDA<bytes> appends hexadecimal UTF-8 to
 *   it, 14 bytes at most a command;
 * - ZZDS <destination> <group> <confirmed> <format> <rate>: sends the text,
 *   the format an enum dmrTextFormat and the rate an enum dmrDataRate;
 * - ZZDQ: how the last text sent went: an enum pktStatus and the result, a
 *   32-bit two's complement value, negative for an error.
 *
 * And the DMR signalling services, sent and heard:
 *
 * - ZZSC<id>: sends a radio check of a radio;
 * - ZZSA<id>: sends a call alert to a radio;
 * - ZZSE: sends an emergency alarm to the channel's talkgroup or contact;
 * - ZZSR: the last service sent: an enum dmrService, an enum
 *   dmrServiceResult and its target;
 * - ZZSH: the last call alert or emergency alarm heard: its sequence
 *   number, 0 for none, an enum dmrService, its source and target.
 *
 * And one that replaces the P25 modem tuning, to find a target's values on
 * the bench:
 *
 * - ZZPT: TX preamble, TX level, TX inversion, RX inversion; with the four
 *   values, sets them.
 *
 * And D-STAR, received and tuned:
 *
 * - ZZXS: header valid, then MY, its suffix and UR, space padded to 8, 4
 *   and 8 characters;
 * - ZZXR: RPT1 and RPT2, space padded to 8 characters, and the three flag
 *   bytes of the header;
 * - ZZXM: fast data received, then the text message as 20 bytes of
 *   hexadecimal ASCII, padded with 00;
 * - ZZXC: reception counters since the last ZZCL, 16 bits each: headers valid and
 *   bad, frames, data syncs, text messages, fast data blocks, ends and
 *   lost locks;
 * - ZZXT: TX level, TX inversion, RX inversion, the inversions on top of
 *   M17's; with the three values, sets them;
 * - ZZXE: voice transmit counters since the last ZZCL, 16 bits each: voice
 *   frames sent, of which encoded speech and silence, frames the codec
 *   encoded and frames it lost to a full queue.
 *
 * And those of TETRA:
 *
 * - ZZTS: what is heard: synchronised, cell known, call heard, group call,
 *   encrypted, traffic (followed on its carrier or heard on the cell's),
 *   emergency call; then the cell's
 *   country code, network
 *   code and colour code, the talker and the called party of the call, and
 *   the carrier offset in Hz as a 16-bit two's complement value.
 * - ZZTC: the receiver's counters: blocks with a good checksum, signals
 *   found, how badly the symbols fit, and the mean of the baseband less the
 *   one of the calibration, in Hz as a 16-bit two's complement value.
 * - ZZTA: the speech counters: traffic slots, speech frames with bad
 *   parity, played and concealed, messages received, changes of carrier.
 * - ZZTL: the logical channels of a downlink, blocks good then bad of
 *   each, four hexadecimal digits that wrap: synchronisation block, half
 *   slot signalling, full slot signalling, access assignment. In direct
 *   mode the same of the channel, with no access assignment.
 * - ZZTD: signalling and speech: layer 3 messages received, protocol and
 *   type of the last, call events, the last one (a tetra_call_event plus
 *   one, zero for none), and three flags: the speech thread runs, the path
 *   to the speaker is ours, the speech decoder did not start.
 * - ZZTM: the station that transmits. On a trunked cell: its state with
 *   the cell (a TETRA::Mobile::State), what became of the last text (a
 *   TETRA::Mobile::Delivery), group attached, talking; then the call
 *   identifier, and the counters of bursts sent, speech frames sent and
 *   texts reported as delivered, and the group the cell assigned by
 *   DGNA, or zero. In direct mode the state is a
 *   TETRA::DirectStation::State, the delivery a
 *   TETRA::DirectStation::Delivery, and the requests for the channel sent
 *   take the place of the call identifier.
 * - ZZTH: leave the call on a trunked cell, or refuse the one that rings.
 * - ZZTP <n>: priority of the calls made in direct mode, 0 normal to 3
 *   emergency.
 *
 * The TETRA counters are six digits wide and wrap, and count from the last
 * ZZCL.
 *
 * Numbers are hexadecimal, as in every debug answer; the RSSI is a 16-bit
 * two's complement value in dBm.
 *
 * The DMR talker alias goes out as hexadecimal UTF-8, as it may hold a ';',
 * 16 bytes a chunk: ZZRA<n> <complete> <length> <bytes>, with n the chunk,
 * complete 1 once the whole alias came, length its size in bytes and '-' for
 * a chunk past its end. The DMR position is ZZRG <valid> <latitude>
 * <longitude> <error>: the coordinates in millionths of a degree, as 32-bit
 * two's complement values, and the error an enum dmrPositionError.
 *
 * The P25 control channel is read with five commands, the CAT answers
 * being short:
 *
 * - ZZPK <valid> <WACN> <system> <NAC> <RFSS> <site> <identifiers>
 *   <alternates> <time>: the site identity, valid once both status
 *   broadcasts came, the channel identifiers and secondary control
 *   channels known, and the network time as YYMMDDhhmmss in decimal, '-'
 *   until known;
 * - ZZPG <blocks> <grants> <group> <encrypted> <target> <frequency>: the
 *   signalling blocks and voice grants received, then the last grant: group
 *   call, encrypted, talkgroup or unit, frequency in Hz;
 * - ZZPO <offset>: the receive frequency offset, in Hz, as a 32-bit two's
 *   complement value;
 * - ZZPF <state> <follows> <acquired> <timeouts>: the following of the
 *   voice grants, 0 on the control channel, 1 waiting for a voice channel
 *   to come up and 2 receiving it, then the voice channels tuned to, those
 *   that came up and those that never did;
 * - ZZPE <terminated> <lost> <overs> <preempted> <encrypted>: how the
 *   calls followed ended: call termination, silence, between the overs of
 *   another talkgroup, pre-empted by the selected one, or found encrypted.
 */

#include "core/baseband_capture.h"
#include "core/cat/debug.hpp"
#include "core/memory_profiling.h"
#include "interfaces/platform.h"
#include "interfaces/delays.h"
#include "core/utils.h"
#include "rtx/rtx.h"
#ifdef CONFIG_M17
#include "rtx/OpMode_M17.hpp"
#endif
#ifdef CONFIG_DMR
#include "core/dmr_audio.h"
#include "rtx/OpMode_DMR.hpp"
#endif
#ifdef CONFIG_P25
#include "core/vocoder.h"
#include "rtx/OpMode_P25.hpp"
#endif
#ifdef CONFIG_DSTAR
#include "rtx/OpMode_DSTAR.hpp"
#endif
#ifdef CONFIG_DSTAR_VOICE
#include "core/vocoder.h"
#endif
#ifdef CONFIG_TETRA
#include "rtx/OpMode_TETRA.hpp"
#endif
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>

// Hexadecimal digits of a DMR or P25 ID, 24 bits wide
static constexpr size_t ID_DIGITS = 6;

// Hexadecimal digits of a P25 NAC, 12 bits wide
static constexpr size_t NAC_DIGITS = 3;

// Hexadecimal digits of a P25 ALGID
static constexpr size_t ALGID_DIGITS = 2;

// Hexadecimal digits of the RSSI, a 16-bit two's complement value
static constexpr size_t RSSI_DIGITS = 4;

// Hexadecimal digits of a frequency in Hz
static constexpr size_t FREQ_DIGITS = 8;

// RSSI bits sent
static constexpr uint32_t RSSI_MASK = 0xFFFF;

// Characters of an M17 callsign, as kept in the RTX status
static constexpr size_t CALLSIGN_CHARS = sizeof(rtxStatus_t::M17_src) - 1;

/**
 * A copy of the RTX status and RSSI, taken on the RTX thread.
 */
struct RtxSnapshot {
    rtxStatus_t status; ///< RTX status.
    rssi_t rssi;        ///< RSSI, in dBm.
    bool squelchOpen;   ///< Squelch open.
};

/**
 * Copy the RTX status on the RTX thread, so that no field is caught while
 * the RTX updates it.
 *
 * @param snap: copy taken.
 * @return 0 on success, a negative error code if the RTX did not answer.
 */
static int snapshot(RtxSnapshot &snap)
{
    return cat_debugOnRtx([&snap]() {
        snap.status = *rtx_getStatus();
        snap.rssi = rtx_getRssi();
        snap.squelchOpen = rtx_rxSquelchOpen();
        return 0;
    });
}

/**
 * Append a callsign, or '-' for an empty one.
 *
 * @param answer: answer to append to.
 * @param call: callsign, null-terminated within CALLSIGN_CHARS + 1 bytes.
 */
static void appendCallsign(CatAnswer &answer, const char *call)
{
    answer.append(' ');
    if (call[0] == '\0')
        answer.append('-');
    else
        answer.append(call, strnlen(call, CALLSIGN_CHARS));
}

/**
 * Append a flag, '0' or '1', after a space.
 *
 * @param answer: answer to append to.
 * @param flag: flag.
 */
static void appendFlag(CatAnswer &answer, const bool flag)
{
    answer.append(' ');
    answer.append(flag ? '1' : '0');
}

/**
 * Append a DMR or P25 ID after a space.
 *
 * @param answer: answer to append to.
 * @param id: ID.
 */
static void appendId(CatAnswer &answer, const uint32_t id)
{
    answer.append(' ');
    answer.appendNumber(id, ID_DIGITS, 16);
}

/**
 * Append a hexadecimal field after a space.
 *
 * @param answer: answer to append to.
 * @param value: value.
 * @param digits: number of digits.
 */
static void appendHex(CatAnswer &answer, const uint32_t value,
                      const size_t digits)
{
    answer.append(' ');
    answer.appendNumber(value, digits, 16);
}

/**
 * Counter sets the debug readouts print. ZZCL takes their values as a
 * baseline and the readouts print the counts since: a counter found below
 * its baseline started again, with its mode, and counts from zero.
 */
enum CounterSet : uint8_t {
    COUNTERS_P25_AUDIO = 0, ///< ZZPA
    COUNTERS_P25_UNITS,     ///< ZZPU
    COUNTERS_P25_TRUNK,     ///< ZZPG, ZZPF and ZZPE
    COUNTERS_DSTAR,         ///< ZZRC
    COUNTERS_TETRA,         ///< ZZTC, ZZTA and ZZTL
    COUNTERS_M17,           ///< ZZMC
    COUNTERS_DMR_VOICE,     ///< ZZRV
    COUNTERS_DSTAR_VOICE,   ///< ZZXV
    COUNTERS_DSTAR_TX,      ///< ZZXE
    COUNTER_SETS,           ///< Number of sets
};

// Counters in the largest set, the P25 receive audio
static constexpr size_t SET_COUNTERS = 17;

using Counters = std::array<uint32_t, SET_COUNTERS>;

// Values of each set at the last ZZCL
static std::array<Counters, COUNTER_SETS> baselines;

// Hexadecimal digits of a 32-bit count
static constexpr size_t WORD_HEX_DIGITS = 8;

#ifdef CONFIG_P25
/**
 * Read the P25 receive audio counters, ZZPA's.
 *
 * @param c: counters, filled in.
 */
static void readP25Audio(Counters &c)
{
    OpMode_P25::RxAudioStats rx;
    OpMode_P25::getRxAudioStats(rx);
    struct vocoderStats codec;
    vocoder_getStats(&codec);

    c = { rx.locks,        rx.unlocks,     rx.stopLock,    rx.stopUnlock,
          rx.stopNotUs,    rx.stopNotClr,  rx.stopEnd,     rx.lduPlayed,
          rx.lduErased,    codec.pushed,   codec.pushFull, codec.played,
          codec.silence,   codec.syncFail, codec.starts,   codec.exitPath,
          codec.exitBuffer };
}

/**
 * Read the P25 data unit counters, ZZPU's.
 *
 * @param c: counters, filled in.
 */
static void readP25Units(Counters &c)
{
    OpMode_P25::RxUnitStats rx;
    OpMode_P25::getRxUnitStats(rx);

    c = { rx.units,   rx.nacRejected, rx.tsdu,     rx.blocks,
          rx.noBlock, rx.voiceErrors, rx.voiceBits };
}

/**
 * Read the P25 trunking counters: blocks and grants, ZZPG's; calls followed,
 * acquired and timed out, ZZPF's; then how they ended, ZZPE's.
 *
 * @param c: counters, filled in.
 */
static void readP25Trunk(Counters &c)
{
    const auto &t = rtx_getStatus()->p25Trunk;

    c = { t.blocks,     t.grants, t.follows, t.acquired,  t.timeouts,
          t.terminated, t.lost,   t.overs,   t.preempted, t.encrypted };
}
#endif

#ifdef CONFIG_DSTAR
/**
 * Read the D-STAR reception counters, ZZRC's.
 *
 * @param c: counters, filled in.
 */
static void readDstar(Counters &c)
{
    OpMode_DSTAR::Stats s;
    OpMode_DSTAR::getStats(s);

    c = { s.headers,  s.badHeaders, s.frames, s.syncs,     s.texts,
          s.fastData, s.ends,       s.losses, s.bitErrors, s.bits };
}
#endif

#ifdef CONFIG_DSTAR_VOICE
/**
 * Read the D-STAR voice counters, ZZXV's.
 *
 * @param c: counters, filled in.
 */
static void readDstarVoice(Counters &c)
{
    OpMode_DSTAR::VoiceStats s;
    OpMode_DSTAR::getVoiceStats(s);
    struct vocoderStats codec;
    vocoder_getStats(&codec);

    c = {
        s.frames, s.speech, s.silence, s.tones, s.bad, s.refused, codec.played
    };
}
#endif

#ifdef CONFIG_DSTAR_VOICE_TX
/**
 * Read the D-STAR voice transmit counters, ZZXE's.
 *
 * @param c: counters, filled in.
 */
static void readDstarTx(Counters &c)
{
    OpMode_DSTAR::TxVoiceStats s;
    OpMode_DSTAR::getTxVoiceStats(s);
    struct vocoderStats codec;
    vocoder_getStats(&codec);

    c = { s.frames, s.speech, s.silence, codec.encoded, codec.overruns };
}
#endif

#ifdef CONFIG_TETRA
/**
 * Read the TETRA counters: the receiver's, ZZTC's; the speech and message
 * ones, ZZTA's; then the good and bad blocks of each logical channel, ZZTL's.
 *
 * @param c: counters, filled in.
 */
static void readTetra(Counters &c)
{
    static_assert((8 + (2 * OpMode_TETRA::CHANNELS)) <= SET_COUNTERS,
                  "the TETRA counters fit in a set");

    OpMode_TETRA::Stats s;
    OpMode_TETRA::getStats(s);

    c = { s.blocks, s.acquisitions, s.trafficSlots, s.badFrames,
          s.played, s.concealed,    s.messages,     s.retunes };
    for (size_t i = 0; i < OpMode_TETRA::CHANNELS; i++) {
        c[8 + (2 * i)] = s.channelGood[i];
        c[9 + (2 * i)] = s.channelBad[i];
    }
}
#endif

#ifdef CONFIG_M17
/**
 * Read the M17 reception counters, ZZMC's, then the bit errors of the
 * stream frames and their coded bits.
 *
 * @param c: counters, filled in.
 */
static void readM17(Counters &c)
{
    OpMode_M17::Stats s;
    OpMode_M17::getStats(s);

    c = { s.locks,    s.unlocks, s.lsf,  s.lsfBad,    s.streams,
          s.rejected, s.packets, s.eots, s.bitErrors, s.bits };
}
#endif

#ifdef CONFIG_DMR
/**
 * Read the DMR voice counters, ZZRV's.
 *
 * @param c: counters, filled in.
 */
static void readDmrVoice(Counters &c)
{
    struct dmrAudioStats s;
    dmrAudio_getStats(&s);

    c = { s.received, s.refused, s.dropped, s.decoded, s.gaps };
}
#endif

/**
 * Read a counter set. Called on the RTX thread.
 *
 * @param set: the set.
 * @param c: counters, filled in; zero for a mode not built.
 */
static void readCounters(const CounterSet set, Counters &c)
{
    c.fill(0);

    switch (set) {
#ifdef CONFIG_P25
        case COUNTERS_P25_AUDIO:
            readP25Audio(c);
            break;
        case COUNTERS_P25_UNITS:
            readP25Units(c);
            break;
        case COUNTERS_P25_TRUNK:
            readP25Trunk(c);
            break;
#endif
#ifdef CONFIG_DSTAR
        case COUNTERS_DSTAR:
            readDstar(c);
            break;
#endif
#ifdef CONFIG_DSTAR_VOICE
        case COUNTERS_DSTAR_VOICE:
            readDstarVoice(c);
            break;
#endif
#ifdef CONFIG_DSTAR_VOICE_TX
        case COUNTERS_DSTAR_TX:
            readDstarTx(c);
            break;
#endif
#ifdef CONFIG_TETRA
        case COUNTERS_TETRA:
            readTetra(c);
            break;
#endif
#ifdef CONFIG_M17
        case COUNTERS_M17:
            readM17(c);
            break;
#endif
#ifdef CONFIG_DMR
        case COUNTERS_DMR_VOICE:
            readDmrVoice(c);
            break;
#endif
        default:
            break;
    }
}

/**
 * Read a counter set as the counts since the last ZZCL.
 *
 * @param set: the set.
 * @param c: counts, filled in.
 * @return 0 on success, a negative error code if the RTX did not answer.
 */
static int countersSince(const CounterSet set, Counters &c)
{
    int ret = cat_debugOnRtx([set, &c]() {
        readCounters(set, c);
        return 0;
    });
    if (ret < 0)
        return ret;

    Counters &base = baselines[set];
    for (size_t i = 0; i < c.size(); i++) {
        if (c[i] < base[i])
            base[i] = 0;

        c[i] -= base[i];
    }

    return 0;
}

/**
 * ZZCL: clear the debug counters: from now on the readouts count from zero.
 *
 * @param req: request, without parameters.
 * @param answer: answer, none.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugClear(const CatRequest &req, CatAnswer &answer)
{
    (void)answer;

    if (req.len != 0)
        return -EINVAL;

    return cat_debugOnRtx([]() {
        for (size_t set = 0; set < COUNTER_SETS; set++)
            readCounters(static_cast<CounterSet>(set), baselines[set]);

        return 0;
    });
}

// Hexadecimal digits of the uptime in seconds, of a heap size and of a stack
// size
static constexpr size_t UPTIME_DIGITS = 8;
static constexpr size_t HEAP_DIGITS = 6;
static constexpr size_t STACK_DIGITS = 5;

// Milliseconds in a second
static constexpr uint32_t MS_PER_S = 1000;

/**
 * ZZSY: the health of the system: uptime in seconds; the heap's size, free
 * space and least free space since boot; the RTX thread's stack size and
 * least free space since it started. Sizes are in bytes, 0 where the
 * platform does not measure them.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugSystem(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    uint32_t stack = 0;
    uint32_t stackFree = 0;
    int ret = cat_debugOnRtx([&stack, &stackFree]() {
        stack = getStackSize();
        stackFree = getAbsoluteFreeStack();
        return 0;
    });
    if (ret < 0)
        return ret;

    answer.append("ZZSY", 4);
    appendHex(answer, static_cast<uint32_t>(getTick() / MS_PER_S),
              UPTIME_DIGITS);
    appendHex(answer, getHeapSize(), HEAP_DIGITS);
    appendHex(answer, getCurrentFreeHeap(), HEAP_DIGITS);
    appendHex(answer, getAbsoluteFreeHeap(), HEAP_DIGITS);
    appendHex(answer, stack, STACK_DIGITS);
    appendHex(answer, stackFree, STACK_DIGITS);
    return 0;
}

// Samples ZZBB reads at most in one answer, four hexadecimal digits each
static constexpr size_t BB_CHUNK = 10;

// Hexadecimal digits of a sample count, and of a sample rate
static constexpr size_t BB_COUNT_DIGITS = 6;
static constexpr size_t BB_RATE_DIGITS = 5;

/**
 * ZZBB: record the baseband of the soft modem receiving and read it back.
 * ZZBB <n>; starts a recording of n samples, kept on the heap until the next
 * one or a change of operating mode; ZZBB; answers the samples recorded so
 * far, the length asked for and their sample rate in Hz; ZZBB <offset>
 * <count>; reads up to 10 samples from an offset, 16-bit two's complement.
 *
 * @param req: request: nothing, a length, or an offset and a count.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugBaseband(const CatRequest &req, CatAnswer &answer)
{
    std::array<uint32_t, 2> values;
    std::array<int16_t, BB_CHUNK> samples;
    int count = cat_debugParseHex(req, values.data(), values.size());
    if (count < 0)
        return count;

    if (count == 1) {
        const size_t wanted = values[0];
        return cat_debugOnRtx(
            [wanted]() { return basebandCapture_start(wanted); });
    }

    answer.append("ZZBB", 4);
    if (count == 0) {
        size_t wanted = 0;
        size_t have = 0;
        uint32_t rate = 0;
        int ret = cat_debugOnRtx([&wanted, &have, &rate]() {
            have = basebandCapture_status(&wanted, &rate);
            return 0;
        });
        if (ret < 0)
            return ret;

        appendHex(answer, have, BB_COUNT_DIGITS);
        appendHex(answer, wanted, BB_COUNT_DIGITS);
        appendHex(answer, rate, BB_RATE_DIGITS);
        return 0;
    }

    if (values[1] > BB_CHUNK)
        return -EINVAL;

    size_t len = 0;
    int ret = cat_debugOnRtx([&values, &samples, &len]() {
        len = basebandCapture_read(values[0], samples.data(), values[1]);
        return 0;
    });
    if (ret < 0)
        return ret;

    answer.append(' ');
    for (size_t i = 0; i < len; i++)
        answer.appendNumber(static_cast<uint16_t>(samples[i]), 4, 16);

    return 0;
}

/**
 * ZZRS: operating mode, RTX state, squelch open and RSSI.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugStatus(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZRS ", 5);
    answer.appendNumber(snap.status.opMode, 1, 16);
    answer.append(' ');
    answer.appendNumber(snap.status.opStatus, 1, 16);
    appendFlag(answer, snap.squelchOpen);
    answer.append(' ');
    answer.appendNumber(static_cast<uint32_t>(snap.rssi) & RSSI_MASK,
                        RSSI_DIGITS, 16);
    return 0;
}

/**
 * ZZFQ: the receive and transmit carriers the radio is tuned to, in Hz.
 * A trunked mode tunes off the channel to the traffic it follows, where
 * FA still reads the channel.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugFrequency(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZFQ ", 5);
    answer.appendNumber(snap.status.rxFrequency, FREQ_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(snap.status.txFrequency, FREQ_DIGITS, 16);
    return 0;
}

/**
 * ZZRM: M17 link setup frame valid, source and destination.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugM17(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZRM", 4);
    appendFlag(answer, snap.status.lsfOk);
    appendCallsign(answer, snap.status.M17_src);
    appendCallsign(answer, snap.status.M17_dst);
    return 0;
}

/**
 * ZZRD: DMR link control valid, colour code, group call, source and
 * destination.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDmr(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZRD", 4);
    appendFlag(answer, snap.status.dmrLcValid);
    answer.append(' ');
    answer.appendNumber(snap.status.dmrRxColorCode, 1, 16);
    appendFlag(answer, snap.status.dmrRxGroupCall);
    appendId(answer, snap.status.dmrRxSrcId);
    appendId(answer, snap.status.dmrRxDstId);
    return 0;
}

#ifdef CONFIG_DMR
// Counters ZZRV prints, and their hexadecimal digits
static constexpr size_t DMR_VOICE_COUNTERS = 5;
static constexpr size_t DMR_VOICE_DIGITS = 4;

/**
 * ZZRV: the DMR voice frames since the last ZZCL, modulo 65536: received in
 * calls, of which refused as playback did not run and dropped as its queue
 * was full, then decoded by the vocoder, and the silent slots between two of
 * them. A test signal whose frames are not speech still counts.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDmrVoice(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    Counters c;
    int ret = countersSince(COUNTERS_DMR_VOICE, c);
    if (ret < 0)
        return ret;

    answer.append("ZZRV", 4);
    for (size_t i = 0; i < DMR_VOICE_COUNTERS; i++)
        appendHex(answer, c[i] & 0xFFFF, DMR_VOICE_DIGITS);
    return 0;
}
#endif

#ifdef CONFIG_DMR
// Bytes of the talker alias in each ZZRA chunk
static constexpr size_t ALIAS_CHUNK = 16;

// ZZRA chunks covering the longest talker alias
static constexpr uint32_t ALIAS_CHUNKS =
    (DMR_TA_TEXT_SIZE - 1 + ALIAS_CHUNK - 1) / ALIAS_CHUNK;

// Hexadecimal digits of a coordinate, a 32-bit two's complement value
static constexpr size_t COORD_DIGITS = 8;

/**
 * ZZRA: a chunk of the DMR talker alias, as hexadecimal UTF-8, whether the
 * alias is complete and its length.
 *
 * @param req: request, with the chunk number.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDmrAlias(const CatRequest &req, CatAnswer &answer)
{
    uint32_t chunk;
    if ((cat_debugParseHex(req, &chunk, 1) != 1) || (chunk >= ALIAS_CHUNKS))
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    const char *alias = snap.status.dmrRxAlias;
    size_t len = strnlen(alias, sizeof(snap.status.dmrRxAlias) - 1);
    size_t start = chunk * ALIAS_CHUNK;

    answer.append("ZZRA", 4);
    answer.appendNumber(chunk, 1, 16);
    appendFlag(answer, snap.status.dmrRxAliasDone);
    answer.append(' ');
    answer.appendNumber(len, 2, 16);
    answer.append(' ');

    if (start >= len) {
        answer.append('-');
        return 0;
    }

    size_t end = std::min(start + ALIAS_CHUNK, len);
    for (size_t i = start; i < end; i++)
        answer.appendNumber(static_cast<uint8_t>(alias[i]), 2, 16);

    return 0;
}

/**
 * ZZRG: DMR position valid, latitude, longitude and position error.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDmrGps(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZRG", 4);
    appendFlag(answer, snap.status.dmrRxGpsValid);
    answer.append(' ');
    answer.appendNumber(static_cast<uint32_t>(snap.status.dmrRxLatitude),
                        COORD_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(static_cast<uint32_t>(snap.status.dmrRxLongitude),
                        COORD_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(snap.status.dmrRxPosError, 1, 16);
    return 0;
}
#endif

#ifdef CONFIG_DMR
// Bytes of a received text in each ZZDT chunk
static constexpr size_t TEXT_CHUNK = 16;

// ZZDT chunks covering the longest text
static constexpr uint32_t TEXT_CHUNKS =
    (DMR_TEXT_MAX_OCTETS - 1 + TEXT_CHUNK - 1) / TEXT_CHUNK;

// Bytes of text a ZZDA command appends, within the longest command
static constexpr size_t APPEND_MAX = 14;

/**
 * The last text received, as the DMR mode keeps it. Static: the CAT handlers
 * run on one thread, whose stack is small.
 */
struct LastText {
    struct dmrDataItem item;        ///< Source, destination, format.
    char text[DMR_TEXT_MAX_OCTETS]; ///< The text.
    int count;                      ///< Texts received.
};

static LastText lastText;

/**
 * Copy the last text received on the RTX thread.
 *
 * @return 0 on success, a negative error code if none can be read.
 */
static int readLastText()
{
    int ret = cat_debugOnRtx([]() {
        lastText.count = OpMode_DMR::lastText(&lastText.item, lastText.text,
                                              sizeof(lastText.text));
        return 0;
    });

    return (ret < 0) ? ret : std::min(lastText.count, 0);
}

/**
 * ZZDH: the last text received: how many came, its source, destination,
 * group, format, confirmed and length.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugTextHeader(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    int ret = readLastText();
    if (ret < 0)
        return ret;

    const struct dmrDataItem &item = lastText.item;
    answer.append("ZZDH ", 5);
    answer.appendNumber(lastText.count, 4, 16);
    appendId(answer, item.srcId);
    appendId(answer, item.dstId);
    appendFlag(answer, item.group);
    answer.append(' ');
    answer.appendNumber(item.format, 1, 16);
    appendFlag(answer, item.confirmed);
    answer.append(' ');
    answer.appendNumber(strlen(lastText.text), 3, 16);
    return 0;
}

/**
 * ZZDT: a chunk of the last text received, as hexadecimal UTF-8.
 *
 * @param req: request, with the chunk number.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugTextChunk(const CatRequest &req, CatAnswer &answer)
{
    uint32_t chunk;
    if ((cat_debugParseHex(req, &chunk, 1) != 1) || (chunk >= TEXT_CHUNKS))
        return -EINVAL;

    int ret = readLastText();
    if (ret < 0)
        return ret;

    size_t len = strlen(lastText.text);
    size_t start = chunk * TEXT_CHUNK;

    answer.append("ZZDT", 4);
    answer.appendNumber(chunk, 2, 16);
    answer.append(' ');

    if (start >= len) {
        answer.append('-');
        return 0;
    }

    size_t end = std::min(start + TEXT_CHUNK, len);
    for (size_t i = start; i < end; i++)
        answer.appendNumber(static_cast<uint8_t>(lastText.text[i]), 2, 16);

    return 0;
}

/**
 * ZZDG: the last position reported in packet data: valid, source, latitude
 * and longitude.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDataPosition(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZDG", 4);
    appendFlag(answer, snap.status.dmrDataPosValid);
    appendId(answer, snap.status.dmrDataSrcId);
    answer.append(' ');
    answer.appendNumber(static_cast<uint32_t>(snap.status.dmrDataLatitude),
                        COORD_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(static_cast<uint32_t>(snap.status.dmrDataLongitude),
                        COORD_DIGITS, 16);
    return 0;
}

/**
 * The text to send and its descriptor, which the DMR mode holds until it is
 * sent or fails.
 */
static struct dmrTextPacket sendPacket;
static struct pktDesc sendDesc = { PKT_STATUS_IDLE, &sendPacket, 0, 0 };
static size_t sendLength;

/**
 * Read one hexadecimal digit.
 *
 * @param c: the digit.
 * @return its value, or -1 for another character.
 */
static int hexDigit(const char c)
{
    if ((c >= '0') && (c <= '9'))
        return c - '0';
    if ((c >= 'A') && (c <= 'F'))
        return c - 'A' + 10;
    if ((c >= 'a') && (c <= 'f'))
        return c - 'a' + 10;
    return -1;
}

/**
 * ZZDA: empty the text to send, or append hexadecimal UTF-8 to it.
 *
 * @param req: request, without parameters or with the bytes.
 * @param answer: answer, left empty.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugTextAppend(const CatRequest &req, CatAnswer &answer)
{
    (void)answer;

    if (sendDesc.status == PKT_STATUS_SUBMITTED)
        return -EBUSY;

    if (req.len == 0) {
        sendLength = 0;
        return 0;
    }

    size_t count = req.len / 2;
    if (((req.len % 2) != 0) || (count > APPEND_MAX))
        return -EINVAL;

    if ((sendLength + count) >= sizeof(sendPacket.text))
        return -EMSGSIZE;

    for (size_t i = 0; i < count; i++) {
        int high = hexDigit(req.args[2 * i]);
        int low = hexDigit(req.args[(2 * i) + 1]);
        if ((high < 0) || (low < 0))
            return -EINVAL;

        sendPacket.text[sendLength + i] = static_cast<char>((high << 4) | low);
    }

    sendLength += count;
    return 0;
}

/**
 * ZZDS: send the text, to a destination, a group or not, confirmed or not,
 * in a format and at a rate.
 *
 * @param req: request, with the five values.
 * @param answer: answer, left empty.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugTextSend(const CatRequest &req, CatAnswer &answer)
{
    (void)answer;

    std::array<uint32_t, 5> values;
    if (cat_debugParseHex(req, values.data(), values.size())
        != static_cast<int>(values.size()))
        return -EINVAL;

    if (sendDesc.status == PKT_STATUS_SUBMITTED)
        return -EBUSY;

    if (sendLength == 0)
        return -ENODATA;

    sendPacket.dstId = values[0];
    sendPacket.group = (values[1] != 0);
    sendPacket.confirmed = (values[2] != 0);
    sendPacket.format = values[3];
    sendPacket.rate = values[4];
    sendPacket.text[sendLength] = '\0';
    sendDesc.status = PKT_STATUS_IDLE;
    sendDesc.size = DMR_TEXT_PKT_HEADER + sendLength + 1;
    sendDesc.res = 0;

    return cat_debugOnRtx([]() { return rtx_addPacketTx(&sendDesc); });
}

/**
 * ZZDQ: how the last text sent went: the descriptor's status and result.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugTextStatus(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    answer.append("ZZDQ ", 5);
    answer.appendNumber(sendDesc.status, 1, 16);
    answer.append(' ');
    answer.appendNumber(static_cast<uint32_t>(sendDesc.res), 8, 16);
    return 0;
}
#endif

#ifdef CONFIG_DMR
// Highest 24-bit DMR ID
static constexpr uint32_t MAX_DMR_ID = 0xFFFFFF;

/**
 * Ask the DMR mode for a signalling service to a radio.
 *
 * @param req: request, with the radio's ID.
 * @param service: the service.
 * @return 0 on success, a negative error code otherwise.
 */
static int requestToRadio(const CatRequest &req, const enum dmrService service)
{
    uint32_t id;
    if ((cat_debugParseHex(req, &id, 1) != 1) || (id == 0) || (id > MAX_DMR_ID))
        return -EINVAL;

    return OpMode_DMR::requestService(service, id);
}

/**
 * ZZSC: send a radio check of a radio.
 *
 * @param req: request, with the radio's ID.
 * @param answer: answer, empty.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugRadioCheck(const CatRequest &req, CatAnswer &answer)
{
    (void)answer;
    return requestToRadio(req, DMR_SERVICE_RADIO_CHECK);
}

/**
 * ZZSA: send a call alert to a radio.
 *
 * @param req: request, with the radio's ID.
 * @param answer: answer, empty.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugCallAlert(const CatRequest &req, CatAnswer &answer)
{
    (void)answer;
    return requestToRadio(req, DMR_SERVICE_CALL_ALERT);
}

/**
 * ZZSE: send an emergency alarm to the channel's talkgroup or contact.
 *
 * @param req: request, without parameters.
 * @param answer: answer, empty.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugAlarm(const CatRequest &req, CatAnswer &answer)
{
    (void)answer;
    if (req.len != 0)
        return -EINVAL;

    return OpMode_DMR::requestService(DMR_SERVICE_EMERGENCY_ALARM, 0);
}

/**
 * ZZSR: the last signalling service sent, how it went and its target.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugServiceSent(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZSR ", 5);
    answer.appendNumber(snap.status.dmrSvcTxKind, 1, 16);
    answer.append(' ');
    answer.appendNumber(snap.status.dmrSvcTxResult, 1, 16);
    appendId(answer, snap.status.dmrSvcTxDstId);
    return 0;
}

/**
 * ZZSH: the last call alert or emergency alarm heard: its sequence number,
 * which service, its source and target.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugServiceHeard(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZSH ", 5);
    answer.appendNumber(snap.status.dmrSvcRxSeq, 2, 16);
    answer.append(' ');
    answer.appendNumber(snap.status.dmrSvcRxKind, 1, 16);
    appendId(answer, snap.status.dmrSvcRxSrcId);
    appendId(answer, snap.status.dmrSvcRxDstId);
    return 0;
}
#endif

/**
 * ZZRP: P25 call valid, source and destination, then NAC, group call, ALGID
 * and emergency, appended so that a parser of the first three still works.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugP25(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    // lsfOk is the M17 and P25 "a call is being decoded" flag
    bool p25 = (snap.status.opMode == OPMODE_P25) && snap.status.lsfOk;
    answer.append("ZZRP", 4);
    appendFlag(answer, p25);
    appendId(answer, snap.status.P25_SrcId);
    appendId(answer, snap.status.P25_DstId);
    answer.append(' ');
    answer.appendNumber(snap.status.p25RxNac, NAC_DIGITS, 16);
    appendFlag(answer, snap.status.p25RxGroupCall);
    answer.append(' ');
    answer.appendNumber(snap.status.p25RxAlgId, ALGID_DIGITS, 16);
    appendFlag(answer, snap.status.p25RxEmergency);
    return 0;
}

#ifdef CONFIG_P25
// Hexadecimal digits of a WACN, 20 bits wide
static constexpr size_t WACN_DIGITS = 5;

// Hexadecimal digits of an RFSS or site ID
static constexpr size_t SITE_DIGITS = 2;

// Hexadecimal digits of a 32-bit value
static constexpr size_t WORD_DIGITS = 8;

// Hexadecimal digits of a 16-bit counter
static constexpr size_t COUNT_DIGITS = 4;

// Hexadecimal digits of the channel identifiers and secondary control
// channels known, up to 16 of each
static constexpr size_t KNOWN_DIGITS = 2;

// Counters in a page of ZZPA: ZZPA, the page and 8 of 4 digits fit in an
// answer
static constexpr size_t COUNTERS_PER_PAGE = 8;

// Counters ZZPA prints, the P25 receive audio set, and ZZPU, the data unit
// set
static constexpr size_t P25_AUDIO_COUNTERS = 17;
static constexpr size_t P25_UNIT_COUNTERS = 5;

// Where ZZPG, ZZPF and ZZPE find their counters in the P25 trunking set
static constexpr size_t TRUNK_GRANTS_AT = 0;
static constexpr size_t TRUNK_FOLLOW_AT = 2;
static constexpr size_t TRUNK_ENDS_AT = 5;
static constexpr size_t TRUNK_FOLLOW_COUNTERS = 3;
static constexpr size_t TRUNK_ENDS_COUNTERS = 5;

/**
 * Append a date and time as YYMMDDhhmmss, in decimal.
 *
 * @param answer: answer to append to.
 * @param t: date and time.
 */
static void appendTime(CatAnswer &answer, const datetime_t &t)
{
    const uint32_t fields[] = {
        t.year,
        static_cast<uint32_t>(t.month),
        static_cast<uint32_t>(t.date),
        static_cast<uint32_t>(t.hour),
        static_cast<uint32_t>(t.minute),
        static_cast<uint32_t>(t.second),
    };

    answer.append(' ');
    for (const uint32_t field : fields)
        answer.appendNumber(field, 2);
}

/**
 * Take the RTX status for a P25 control channel command without parameters.
 *
 * @param req: request.
 * @param snap: copy taken.
 * @return 0 on success, a negative error code otherwise.
 */
static int trunkSnapshot(const CatRequest &req, RtxSnapshot &snap)
{
    if (req.len != 0)
        return -EINVAL;

    return snapshot(snap);
}

/**
 * ZZPK: the site of the P25 control channel: identity, channel plan and
 * network time.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugP25Site(const CatRequest &req, CatAnswer &answer)
{
    RtxSnapshot snap;
    int ret = trunkSnapshot(req, snap);
    if (ret < 0)
        return ret;

    const auto &t = snap.status.p25Trunk;
    answer.append("ZZPK", 4);
    appendFlag(answer, t.siteValid);
    appendHex(answer, t.wacn, WACN_DIGITS);
    appendHex(answer, t.sysId, NAC_DIGITS);
    appendHex(answer, t.nac, NAC_DIGITS);
    appendHex(answer, t.rfss, SITE_DIGITS);
    appendHex(answer, t.site, SITE_DIGITS);
    appendHex(answer, t.idens, KNOWN_DIGITS);
    appendHex(answer, t.alternates, KNOWN_DIGITS);
    if (t.timeValid)
        appendTime(answer, t.time);
    else
        answer.append(" -", 2);

    return 0;
}

/**
 * ZZPG: the activity on the P25 control channel: blocks and grants
 * received, and the last grant.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugP25Grants(const CatRequest &req, CatAnswer &answer)
{
    RtxSnapshot snap;
    int ret = trunkSnapshot(req, snap);
    if (ret < 0)
        return ret;

    Counters c;
    ret = countersSince(COUNTERS_P25_TRUNK, c);
    if (ret < 0)
        return ret;

    const auto &t = snap.status.p25Trunk;
    answer.append("ZZPG", 4);
    appendHex(answer, c[TRUNK_GRANTS_AT], WORD_DIGITS);
    appendHex(answer, c[TRUNK_GRANTS_AT + 1], WORD_DIGITS);
    appendFlag(answer, t.grantGroup);
    appendFlag(answer, t.grantCrypt);
    appendId(answer, t.grantTarget);
    appendHex(answer, t.grantFrequency, WORD_DIGITS);
    return 0;
}

/**
 * ZZPO: the receive frequency offset measured on P25.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugP25Offset(const CatRequest &req, CatAnswer &answer)
{
    RtxSnapshot snap;
    int ret = trunkSnapshot(req, snap);
    if (ret < 0)
        return ret;

    answer.append("ZZPO", 4);
    appendHex(answer, static_cast<uint32_t>(snap.status.p25Trunk.freqOffset),
              WORD_DIGITS);
    return 0;
}

/**
 * ZZPF: the following of the P25 voice grants.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugP25Follow(const CatRequest &req, CatAnswer &answer)
{
    RtxSnapshot snap;
    int ret = trunkSnapshot(req, snap);
    if (ret < 0)
        return ret;

    Counters c;
    ret = countersSince(COUNTERS_P25_TRUNK, c);
    if (ret < 0)
        return ret;

    answer.append("ZZPF", 4);
    appendHex(answer, snap.status.p25Trunk.follow, 1);
    for (size_t i = 0; i < TRUNK_FOLLOW_COUNTERS; i++)
        appendHex(answer, c[TRUNK_FOLLOW_AT + i], COUNT_DIGITS);
    return 0;
}

/**
 * ZZPE: how the P25 calls followed ended.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugP25Ends(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    Counters c;
    int ret = countersSince(COUNTERS_P25_TRUNK, c);
    if (ret < 0)
        return ret;

    answer.append("ZZPE", 4);
    for (size_t i = 0; i < TRUNK_ENDS_COUNTERS; i++)
        appendHex(answer, c[TRUNK_ENDS_AT + i], COUNT_DIGITS);
    return 0;
}

// Lowest and highest TX level of the P25 tuning
static constexpr uint32_t TX_LEVEL_MIN = 1;
static constexpr uint32_t TX_LEVEL_MAX = 255;

/**
 * ZZPT: the P25 modem tuning, preamble, TX level, TX inversion and RX
 * inversion; with those four values, replaces it.
 *
 * @param req: request, without parameters or with the four values.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugP25Tuning(const CatRequest &req, CatAnswer &answer)
{
    OpMode_P25::Tuning tuning;

    if (req.len == 0) {
        int ret = cat_debugOnRtx([&tuning]() {
            tuning = OpMode_P25::tuning();
            return 0;
        });
        if (ret < 0)
            return ret;

        answer.append("ZZPT ", 5);
        answer.appendNumber(tuning.preamble, 1, 16);
        answer.append(' ');
        answer.appendNumber(tuning.txLevel, 2, 16);
        appendFlag(answer, tuning.txInvert);
        appendFlag(answer, tuning.rxInvert);
        return 0;
    }

    std::array<uint32_t, 4> values;
    if (cat_debugParseHex(req, values.data(), values.size())
        != static_cast<int>(values.size()))
        return -EINVAL;

    bool valid = (values[0] < OpMode_P25::PREAMBLE_NUM)
              && (values[1] >= TX_LEVEL_MIN) && (values[1] <= TX_LEVEL_MAX)
              && (values[2] <= 1) && (values[3] <= 1);
    if (valid == false)
        return -EINVAL;

    tuning.preamble = static_cast<uint8_t>(values[0]);
    tuning.txLevel = static_cast<uint8_t>(values[1]);
    tuning.txInvert = (values[2] == 1);
    tuning.rxInvert = (values[3] == 1);

    return cat_debugOnRtx([&tuning]() {
        OpMode_P25::setTuning(tuning);
        return 0;
    });
}
#endif

#ifdef CONFIG_P25
/**
 * ZZPA: the P25 receive audio counters since boot, in hexadecimal, modulo
 * 65536, eight to a page: ZZPA <page>; reads page 0 to 2, ZZPA; page 0. The
 * answer is the page, then its counters. Page 0: demodulator locks acquired
 * and lost; audio stops at a lock acquired, after a lock lost, for a call not
 * addressed to us, for a call not known to be clear and at a terminator; LDUs
 * played. Page 1: LDUs erased, then the codec's frames pushed, refused by a
 * full queue, played and silent, failed syncs, decode threads started and
 * ended by a closed path. Page 2: decode threads ended by a missing buffer.
 *
 * @param req: request: nothing, or the page.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugP25Audio(const CatRequest &req, CatAnswer &answer)
{
    uint32_t page = 0;
    if (cat_debugParseHex(req, &page, 1) < 0)
        return -EINVAL;

    const size_t first = page * COUNTERS_PER_PAGE;
    if (first >= P25_AUDIO_COUNTERS)
        return -EINVAL;

    Counters values;
    int ret = countersSince(COUNTERS_P25_AUDIO, values);
    if (ret < 0)
        return ret;

    const size_t last = std::min(first + COUNTERS_PER_PAGE, P25_AUDIO_COUNTERS);
    answer.append("ZZPA", 4);
    appendHex(answer, page, 1);
    for (size_t i = first; i < last; i++)
        appendHex(answer, values[i], COUNT_DIGITS);

    return 0;
}

/**
 * ZZPU: the P25 data units received since boot, in hexadecimal, modulo
 * 65536: units the demodulator framed, those the NAC screening dropped,
 * trunking signalling units passed on, signalling blocks handed to the trunk
 * tracker, signalling units with no readable block, then the NAC of the last
 * unit.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugP25Units(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    OpMode_P25::RxUnitStats rx;
    int ret = cat_debugOnRtx([&rx]() {
        OpMode_P25::getRxUnitStats(rx);
        return 0;
    });
    if (ret < 0)
        return ret;

    Counters values;
    ret = countersSince(COUNTERS_P25_UNITS, values);
    if (ret < 0)
        return ret;

    answer.append("ZZPU", 4);
    for (size_t i = 0; i < P25_UNIT_COUNTERS; i++)
        appendHex(answer, values[i], COUNT_DIGITS);
    answer.append(' ');
    answer.appendNumber(rx.lastNac, NAC_DIGITS, 16);

    return 0;
}
#endif

#ifdef CONFIG_DSTAR
// Characters of a D-STAR callsign field, and of the suffix
static constexpr size_t DSTAR_CALL_CHARS = 8;
static constexpr size_t DSTAR_SUFFIX_CHARS = 4;

// Bytes of the D-STAR text message
static constexpr size_t DSTAR_TEXT_BYTES = 20;

// Hexadecimal digits of a D-STAR counter, and the bits sent
static constexpr size_t DSTAR_COUNT_DIGITS = 4;
static constexpr uint32_t DSTAR_COUNT_MASK = 0xFFFF;

// Counters ZZRC prints
static constexpr size_t DSTAR_COUNTERS = 8;

// Counters ZZXV prints
static constexpr size_t DSTAR_VOICE_COUNTERS = 7;

// Counters ZZXE prints
static constexpr size_t DSTAR_TX_COUNTERS = 5;

// Hexadecimal digits of the D-STAR TX level, and its range
static constexpr size_t DSTAR_LEVEL_DIGITS = 4;
static constexpr uint32_t DSTAR_LEVEL_MIN = 1;
static constexpr uint32_t DSTAR_LEVEL_MAX = INT16_MAX;

/**
 * Append a D-STAR field after a space, padded with spaces to its width.
 *
 * @param answer: answer to append to.
 * @param text: field, null-terminated within width + 1 bytes.
 * @param width: width of the field.
 */
static void appendField(CatAnswer &answer, const char *text, const size_t width)
{
    const size_t len = strnlen(text, width);

    answer.append(' ');
    answer.append(text, len);
    for (size_t i = len; i < width; i++)
        answer.append(' ');
}

/**
 * ZZXS: D-STAR header valid, MY, suffix and UR.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDstarCall(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    const bool valid = (snap.status.opMode == OPMODE_DSTAR)
                    && snap.status.lsfOk;
    answer.append("ZZXS", 4);
    appendFlag(answer, valid);
    appendField(answer, snap.status.dstarRxMy, DSTAR_CALL_CHARS);
    appendField(answer, snap.status.dstarRxSuffix, DSTAR_SUFFIX_CHARS);
    appendField(answer, snap.status.dstarRxUr, DSTAR_CALL_CHARS);
    return 0;
}

/**
 * ZZRY: D-STAR RPT1, RPT2 and header flags.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDstarRoute(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    answer.append("ZZXR", 4);
    appendField(answer, snap.status.dstarRxRpt1, DSTAR_CALL_CHARS);
    appendField(answer, snap.status.dstarRxRpt2, DSTAR_CALL_CHARS);
    answer.append(' ');
    for (const uint8_t flag : snap.status.dstarRxFlags)
        answer.appendNumber(flag, 2, 16);
    return 0;
}

/**
 * ZZRT: D-STAR fast data and text message.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDstarText(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    const char *text = snap.status.dstarRxText;
    const size_t len = strnlen(text, DSTAR_TEXT_BYTES);

    answer.append("ZZXM", 4);
    appendFlag(answer, snap.status.dstarRxFastData != 0);
    answer.append(' ');
    for (size_t i = 0; i < DSTAR_TEXT_BYTES; i++) {
        const uint8_t c = (i < len) ? static_cast<uint8_t>(text[i]) : 0;
        answer.appendNumber(c, 2, 16);
    }
    return 0;
}

/**
 * ZZRC: D-STAR reception counters.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDstarCounters(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    Counters values;
    int ret = countersSince(COUNTERS_DSTAR, values);
    if (ret < 0)
        return ret;

    answer.append("ZZXC", 4);
    for (size_t i = 0; i < DSTAR_COUNTERS; i++)
        appendHex(answer, values[i] & DSTAR_COUNT_MASK, DSTAR_COUNT_DIGITS);
    return 0;
}

#ifdef CONFIG_DSTAR_VOICE
/**
 * ZZXV: D-STAR voice counters.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDstarVoice(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    Counters values;
    int ret = countersSince(COUNTERS_DSTAR_VOICE, values);
    if (ret < 0)
        return ret;

    answer.append("ZZXV", 4);
    for (size_t i = 0; i < DSTAR_VOICE_COUNTERS; i++)
        appendHex(answer, values[i] & DSTAR_COUNT_MASK, DSTAR_COUNT_DIGITS);
    return 0;
}
#endif

#ifdef CONFIG_DSTAR_VOICE_TX
/**
 * ZZXE: D-STAR voice transmit counters.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDstarTx(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    Counters values;
    int ret = countersSince(COUNTERS_DSTAR_TX, values);
    if (ret < 0)
        return ret;

    answer.append("ZZXE", 4);
    for (size_t i = 0; i < DSTAR_TX_COUNTERS; i++)
        appendHex(answer, values[i] & DSTAR_COUNT_MASK, DSTAR_COUNT_DIGITS);
    return 0;
}
#endif

/**
 * ZZXT: the D-STAR modem tuning, TX level, TX inversion and RX inversion;
 * with those three values, replaces it.
 *
 * @param req: request, without parameters or with the three values.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugDstarTuning(const CatRequest &req, CatAnswer &answer)
{
    OpMode_DSTAR::Tuning tuning;

    if (req.len == 0) {
        int ret = cat_debugOnRtx([&tuning]() {
            tuning = OpMode_DSTAR::tuning();
            return 0;
        });
        if (ret < 0)
            return ret;

        answer.append("ZZXT ", 5);
        answer.appendNumber(tuning.txLevel, DSTAR_LEVEL_DIGITS, 16);
        appendFlag(answer, tuning.txInvert);
        appendFlag(answer, tuning.rxInvert);
        return 0;
    }

    std::array<uint32_t, 3> values;
    if (cat_debugParseHex(req, values.data(), values.size())
        != static_cast<int>(values.size()))
        return -EINVAL;

    bool valid = (values[0] >= DSTAR_LEVEL_MIN)
              && (values[0] <= DSTAR_LEVEL_MAX) && (values[1] <= 1)
              && (values[2] <= 1);
    if (valid == false)
        return -EINVAL;

    tuning.txLevel = static_cast<uint16_t>(values[0]);
    tuning.txInvert = (values[1] == 1);
    tuning.rxInvert = (values[2] == 1);

    return cat_debugOnRtx([&tuning]() {
        OpMode_DSTAR::setTuning(tuning);
        return 0;
    });
}
#endif

#ifdef CONFIG_TETRA
static constexpr size_t TETRA_MCC_DIGITS = 3;
static constexpr size_t TETRA_MNC_DIGITS = 4;
static constexpr size_t COUNTER_DIGITS = 6; // counters show their low 24 bits
static constexpr uint32_t WORD_MASK = 0xFFFF;

// Where ZZTC, ZZTA and ZZTL find their counters in the TETRA set
static constexpr size_t TETRA_BLOCKS_AT = 0;
static constexpr size_t TETRA_SPEECH_AT = 2;
static constexpr size_t TETRA_SPEECH_COUNTERS = 6;
static constexpr size_t TETRA_CHANNELS_AT = 8;

/**
 * ZZTS: what the TETRA mode hears.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugTetra(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    const rtxStatus_t &st = snap.status;
    const bool tetra = (st.opMode == OPMODE_TETRA);
    answer.append("ZZTS ", 5);
    answer.append((tetra && st.tetraRxSync) ? '1' : '0');
    answer.append((tetra && st.tetraRxCell) ? '1' : '0');
    answer.append((tetra && st.tetraRxCall) ? '1' : '0');
    answer.append(st.tetraRxGroup ? '1' : '0');
    answer.append(st.tetraRxEncrypted ? '1' : '0');
    answer.append(st.tetraRxTraffic ? '1' : '0');
    answer.append(st.tetraRxEmergency ? '1' : '0');
    answer.append(' ');
    answer.appendNumber(st.tetraRxMcc, TETRA_MCC_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(st.tetraRxMnc, TETRA_MNC_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(st.tetraRxColour, 2, 16);
    appendId(answer, st.tetraRxSrcId);
    appendId(answer, st.tetraRxDstId);
    answer.append(' ');
    answer.appendNumber(static_cast<uint16_t>(st.tetraRxOffset), 4, 16);

    return 0;
}

/**
 * Read the counters of the TETRA mode on the RTX thread.
 *
 * @param req: request, without parameters.
 * @param stats: counters.
 * @return 0 on success, a negative error code otherwise.
 */
static int tetraStats(const CatRequest &req, OpMode_TETRA::Stats &stats)
{
    if (req.len != 0)
        return -EINVAL;

    return cat_debugOnRtx([&stats]() {
        OpMode_TETRA::getStats(stats);
        return 0;
    });
}

/**
 * ZZTC: the counters of the TETRA receiver.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugTetraReceiver(const CatRequest &req, CatAnswer &answer)
{
    OpMode_TETRA::Stats stats;
    int ret = tetraStats(req, stats);
    if (ret < 0)
        return ret;

    Counters c;
    ret = countersSince(COUNTERS_TETRA, c);
    if (ret < 0)
        return ret;

    answer.append("ZZTC ", 5);
    answer.appendNumber(c[TETRA_BLOCKS_AT], COUNTER_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(c[TETRA_BLOCKS_AT + 1], COUNTER_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(stats.residual, COUNTER_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(static_cast<uint32_t>(stats.meanHz) & WORD_MASK, 4, 16);

    return 0;
}

/**
 * ZZTA: the speech and message counters of the TETRA mode.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugTetraAudio(const CatRequest &req, CatAnswer &answer)
{
    OpMode_TETRA::Stats stats;
    int ret = tetraStats(req, stats);
    if (ret < 0)
        return ret;

    Counters c;
    ret = countersSince(COUNTERS_TETRA, c);
    if (ret < 0)
        return ret;

    answer.append("ZZTA", 4);
    for (size_t i = 0; i < TETRA_SPEECH_COUNTERS; i++)
        appendHex(answer, c[TETRA_SPEECH_AT + i], COUNTER_DIGITS);

    return 0;
}

/**
 * ZZTL: the logical channels of the TETRA downlink.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugTetraChannels(const CatRequest &req, CatAnswer &answer)
{
    OpMode_TETRA::Stats stats;
    int ret = tetraStats(req, stats);
    if (ret < 0)
        return ret;

    Counters c;
    ret = countersSince(COUNTERS_TETRA, c);
    if (ret < 0)
        return ret;

    answer.append("ZZTL", 4);
    for (size_t i = 0; i < (2 * OpMode_TETRA::CHANNELS); i++)
        appendHex(answer, c[TETRA_CHANNELS_AT + i] & WORD_MASK, 4);

    return 0;
}

/**
 * ZZTD: the signalling and the speech thread of the TETRA mode.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugTetraSignalling(const CatRequest &req, CatAnswer &answer)
{
    OpMode_TETRA::Stats stats;
    int ret = tetraStats(req, stats);
    if (ret < 0)
        return ret;

    answer.append("ZZTD ", 5);
    answer.appendNumber(stats.pdus, COUNTER_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(stats.lastPduProto, 2, 16);
    answer.append(' ');
    answer.appendNumber(stats.lastPduType, 2, 16);
    answer.append(' ');
    answer.appendNumber(stats.callEvents, COUNTER_DIGITS, 16);
    answer.append(' ');
    answer.appendNumber(stats.lastCall, 2, 16);
    answer.append(' ');
    answer.appendNumber(stats.speechRunning ? 1 : 0, 1);
    answer.appendNumber(stats.speechPath ? 1 : 0, 1);
    answer.appendNumber(stats.speechFailed ? 1 : 0, 1);

    return 0;
}

/**
 * ZZTM: the TETRA station that transmits.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugTetraMobile(const CatRequest &req, CatAnswer &answer)
{
    OpMode_TETRA::Stats stats;
    int ret = tetraStats(req, stats);
    if (ret < 0)
        return ret;

    answer.append("ZZTM ", 5);
    answer.appendNumber(stats.station, 1, 16);
    answer.appendNumber(stats.delivery, 1, 16);
    answer.append(stats.attached ? '1' : '0');
    answer.append(stats.talking ? '1' : '0');
    answer.append(' ');
    answer.appendNumber(stats.callId, 4, 16);

    const uint32_t values[] = { stats.txSlots, stats.txSpeech,
                                stats.delivered };
    for (const uint32_t value : values) {
        answer.append(' ');
        answer.appendNumber(value, COUNTER_DIGITS, 16);
    }
    answer.append(' ');
    answer.appendNumber(stats.dynamicGroup, COUNTER_DIGITS, 16);

    return 0;
}

/**
 * ZZTH: leave the call of the TETRA station on a trunked cell.
 *
 * @param req: request, without parameters.
 * @param answer: answer, empty.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugTetraHangUp(const CatRequest &req, CatAnswer &answer)
{
    (void)answer;

    if (req.len != 0)
        return -EINVAL;

    return cat_debugOnRtx([]() { return OpMode_TETRA::hangUp(); });
}

/**
 * ZZTP: priority of the calls of the TETRA station in direct mode.
 *
 * @param req: request: the priority.
 * @param answer: answer, empty.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugTetraPriority(const CatRequest &req, CatAnswer &answer)
{
    uint32_t priority;

    (void)answer;

    if (cat_debugParseHex(req, &priority, 1) != 1)
        return -EINVAL;

    return cat_debugOnRtx([priority]() {
        return OpMode_TETRA::setPriority(static_cast<uint8_t>(priority));
    });
}

#endif

#ifdef CONFIG_M17
// Counters ZZMC prints, and where the M17 set keeps its bit errors
static constexpr size_t M17_COUNTERS = 8;
static constexpr size_t M17_ERRORS_AT = 8;

// Hexadecimal digits of an M17 counter
static constexpr size_t M17_COUNT_DIGITS = 4;

/**
 * ZZMS: what M17 receives: link setup valid, source, destination, then the
 * channel access number, stream (1) or packet (0), data type and encryption
 * type of the last link setup received.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugM17Heard(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    OpMode_M17::Heard heard;
    int ret = cat_debugOnRtx([&snap, &heard]() {
        snap.status = *rtx_getStatus();
        OpMode_M17::getHeard(heard);
        return 0;
    });
    if (ret < 0)
        return ret;

    answer.append("ZZMS", 4);
    appendFlag(answer, snap.status.lsfOk);
    appendCallsign(answer, snap.status.M17_src);
    appendCallsign(answer, snap.status.M17_dst);
    appendHex(answer, heard.can, 1);
    appendHex(answer, heard.stream, 1);
    appendHex(answer, heard.dataType, 1);
    appendHex(answer, heard.encrypted, 1);
    return 0;
}

/**
 * ZZMC: the M17 reception counters since the last ZZCL, modulo 65536: locks
 * acquired and lost, link setup frames and those with a bad CRC, stream
 * frames and those whose payload was noise, packet frames, end of
 * transmission frames.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugM17Counters(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    Counters c;
    int ret = countersSince(COUNTERS_M17, c);
    if (ret < 0)
        return ret;

    answer.append("ZZMC", 4);
    for (size_t i = 0; i < M17_COUNTERS; i++)
        appendHex(answer, c[i] & 0xFFFF, M17_COUNT_DIGITS);
    return 0;
}
#endif

/**
 * ZZRB: the errors of the mode receiving since the last ZZCL: what is
 * counted (0 bits, 1 blocks), the errors and the total, 8 hexadecimal digits
 * each. M17 counts the coded bits of its stream frames that differ from the
 * payload decoded and encoded again, P25 the bits its voice FEC corrected,
 * D-STAR the bits the FEC of the good headers corrected, TETRA the blocks
 * with a bad checksum. FM, and DMR, which the radio chip decodes, have no
 * count.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, -ENOTSUP in a mode without a count, another
 * negative error code otherwise.
 */
static int catDebugBitErrors(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    int ret = snapshot(snap);
    if (ret < 0)
        return ret;

    Counters c;
    uint32_t unit = 0;
    uint32_t errors = 0;
    uint32_t total = 0;

    switch (snap.status.opMode) {
#ifdef CONFIG_M17
        case OPMODE_M17:
            ret = countersSince(COUNTERS_M17, c);
            errors = c[M17_ERRORS_AT];
            total = c[M17_ERRORS_AT + 1];
            break;
#endif
#ifdef CONFIG_P25
        case OPMODE_P25:
            ret = countersSince(COUNTERS_P25_UNITS, c);
            errors = c[P25_UNIT_COUNTERS];
            total = c[P25_UNIT_COUNTERS + 1];
            break;
#endif
#ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
            ret = countersSince(COUNTERS_DSTAR, c);
            errors = c[DSTAR_COUNTERS];
            total = c[DSTAR_COUNTERS + 1];
            break;
#endif
#ifdef CONFIG_TETRA
        case OPMODE_TETRA:
            ret = countersSince(COUNTERS_TETRA, c);
            unit = 1;
            for (size_t i = 0; i < OpMode_TETRA::CHANNELS; i++) {
                const uint32_t good = c[TETRA_CHANNELS_AT + (2 * i)];
                const uint32_t bad = c[TETRA_CHANNELS_AT + (2 * i) + 1];
                errors += bad;
                total += good + bad;
            }
            break;
#endif
        default:
            return -ENOTSUP;
    }

    if (ret < 0)
        return ret;

    answer.append("ZZRB", 4);
    appendHex(answer, unit, 1);
    appendHex(answer, errors, WORD_HEX_DIGITS);
    appendHex(answer, total, WORD_HEX_DIGITS);
    return 0;
}

// Hexadecimal digits of a time in seconds of the transmitter
static constexpr size_t TX_SECONDS_DIGITS = 3;

/**
 * ZZSP: the transmitter: who holds the PTT (0 nobody, 1 a remote
 * controller, 2 the radio's own PTT), transmitting, the channel barred from
 * transmitting, the transmission cut by the transmit timeout, then the
 * timeout and how long the transmission in progress may still last, in
 * seconds.
 *
 * @param req: request, without parameters.
 * @param answer: answer.
 * @return 0 on success, a negative error code otherwise.
 */
static int catDebugTransmit(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    RtxSnapshot snap;
    uint32_t left = 0;
    bool timedOut = false;
    uint32_t ptt = 0;
    int ret = cat_debugOnRtx([&snap, &left, &timedOut, &ptt]() {
        snap.status = *rtx_getStatus();
        left = rtx_txTimeLeft();
        timedOut = rtx_txTimedOut();
        if (platform_getPttStatus())
            ptt = 2;
        else if (rtx_pttActive())
            ptt = 1;
        return 0;
    });
    if (ret < 0)
        return ret;

    answer.append("ZZSP", 4);
    appendHex(answer, ptt, 1);
    appendFlag(answer, snap.status.opStatus == TX);
    appendFlag(answer, snap.status.txDisable);
    appendFlag(answer, timedOut);
    appendHex(answer, snap.status.txTimeout, TX_SECONDS_DIGITS);
    appendHex(answer, (left + MS_PER_S - 1) / MS_PER_S, TX_SECONDS_DIGITS);
    return 0;
}

static CatDebugCommand rtxCommands[] = {
    { { 'C', 'L' }, catDebugClear, nullptr },
    { { 'S', 'Y' }, catDebugSystem, nullptr },
    { { 'B', 'B' }, catDebugBaseband, nullptr },
    { { 'S', 'P' }, catDebugTransmit, nullptr },
    { { 'R', 'S' }, catDebugStatus, nullptr },
    { { 'F', 'Q' }, catDebugFrequency, nullptr },
    { { 'R', 'B' }, catDebugBitErrors, nullptr },
    { { 'R', 'M' }, catDebugM17, nullptr },
#ifdef CONFIG_M17
    { { 'M', 'S' }, catDebugM17Heard, nullptr },
    { { 'M', 'C' }, catDebugM17Counters, nullptr },
#endif
    { { 'R', 'D' }, catDebugDmr, nullptr },
#ifdef CONFIG_DMR
    { { 'R', 'A' }, catDebugDmrAlias, nullptr },
    { { 'R', 'V' }, catDebugDmrVoice, nullptr },
    { { 'R', 'G' }, catDebugDmrGps, nullptr },
    { { 'D', 'H' }, catDebugTextHeader, nullptr },
    { { 'D', 'T' }, catDebugTextChunk, nullptr },
    { { 'D', 'G' }, catDebugDataPosition, nullptr },
    { { 'D', 'A' }, catDebugTextAppend, nullptr },
    { { 'D', 'S' }, catDebugTextSend, nullptr },
    { { 'D', 'Q' }, catDebugTextStatus, nullptr },
    { { 'S', 'C' }, catDebugRadioCheck, nullptr },
    { { 'S', 'A' }, catDebugCallAlert, nullptr },
    { { 'S', 'E' }, catDebugAlarm, nullptr },
    { { 'S', 'R' }, catDebugServiceSent, nullptr },
    { { 'S', 'H' }, catDebugServiceHeard, nullptr },
#endif
    { { 'R', 'P' }, catDebugP25, nullptr },
#ifdef CONFIG_P25
    { { 'P', 'T' }, catDebugP25Tuning, nullptr },
    { { 'P', 'A' }, catDebugP25Audio, nullptr },
    { { 'P', 'U' }, catDebugP25Units, nullptr },
    { { 'P', 'K' }, catDebugP25Site, nullptr },
    { { 'P', 'G' }, catDebugP25Grants, nullptr },
    { { 'P', 'O' }, catDebugP25Offset, nullptr },
    { { 'P', 'F' }, catDebugP25Follow, nullptr },
    { { 'P', 'E' }, catDebugP25Ends, nullptr },
#endif
#ifdef CONFIG_DSTAR
    { { 'X', 'S' }, catDebugDstarCall, nullptr },
    { { 'X', 'R' }, catDebugDstarRoute, nullptr },
    { { 'X', 'M' }, catDebugDstarText, nullptr },
    { { 'X', 'C' }, catDebugDstarCounters, nullptr },
    { { 'X', 'T' }, catDebugDstarTuning, nullptr },
#endif
#ifdef CONFIG_DSTAR_VOICE
    { { 'X', 'V' }, catDebugDstarVoice, nullptr },
#endif
#ifdef CONFIG_DSTAR_VOICE_TX
    { { 'X', 'E' }, catDebugDstarTx, nullptr },
#endif
#ifdef CONFIG_TETRA
    { { 'T', 'S' }, catDebugTetra, nullptr },
    { { 'T', 'C' }, catDebugTetraReceiver, nullptr },
    { { 'T', 'A' }, catDebugTetraAudio, nullptr },
    { { 'T', 'L' }, catDebugTetraChannels, nullptr },
    { { 'T', 'D' }, catDebugTetraSignalling, nullptr },
    { { 'T', 'M' }, catDebugTetraMobile, nullptr },
    { { 'T', 'H' }, catDebugTetraHangUp, nullptr },
    { { 'T', 'P' }, catDebugTetraPriority, nullptr },
#endif
};

void cat_debugRtxInit()
{
    for (auto &cmd : rtxCommands)
        cat_debugRegister(cmd);
}
