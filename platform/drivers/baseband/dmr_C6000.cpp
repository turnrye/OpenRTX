/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/delays.h"
#include "core/dmr_debug.h"
#include "peripherals/gpio.h"
#include "hwconfig.h"
#include "dmrIrq.h"
#include "interfaces/dmr.h"
#include "core/dmr_audio.h"
#include "interfaces/dmr_codec.h"
#include "dmrPayload.h"
#include "protocols/DMR/Burst.h"
#include "protocols/DMR/LinkControl.h"
#include "protocols/DMR/VoiceFrame.h"
#include "protocols/DMR/VoiceSequence.h"
#include "protocols/DMR/RepeaterSlot.h"
#include "core/threads.h"
#include <errno.h>
#include <pthread.h>
#include <string.h>

#if defined(CONFIG_DMR)

/*
 * DMR runs from a thread of its own, woken by the chip's interrupt lines,
 * receiving and transmitting the way each radio's stock firmware does.
 */

/*
 * The voice payload of a burst: three 9-byte AMBE frames the chip hands over
 * on its second SPI bus, reached through the board's payload bus driver.
 */
#define VP_LENGTH DMR_PAYLOAD_LENGTH

/* Interval between two interrupt activity reports, in milliseconds */
#define IRQ_REPORT_INTERVAL 1000

static const struct dmr_rx_ops *rxOps; // The layer taking the bursts
static const struct dmr_tx_ops *txOps; // The layer giving the superframe LCs
static struct dmrConfig config;        // Channel and radio configuration
static uint8_t configuredCc;           // Colour code of the configuration
static uint32_t reportedTs;
static uint32_t reportedSys;
static uint32_t reportedTx;
static long long reportTick;

/*
 * Payload last handed to playback. The chip keeps a burst's payload until the
 * next burst replaces it and may raise more than one event per burst, so the
 * same payload can be read several times over.
 */
static uint8_t lastPayload[VP_LENGTH];
static bool lastPayloadValid;

/*
 * Chip interrupt flags (register 0x82) and burst status (register 0x51) seen
 * since the last activity report, and which interrupt lines were seen low.
 * They tell a chip that detects nothing apart from interrupts that never
 * reach the processor.
 */
static uint8_t seenFlags;
static uint8_t seenStatus;
static uint8_t seenLinesLow;

static volatile bool txRunning; // A transmission is in progress
#if defined(CONFIG_DMR_DEBUG)
static volatile bool txMarker;  // Test pattern in place of the voice
static uint8_t txMarkerSeq;     // Sequence number of the next pattern
#endif

static void nextVoicePayload(uint8_t *payload);
static void setupChannel();
static void reportAccess();
static volatile uint8_t txSequence;   // Voice frame sequence, 0..5
static volatile bool txStopRequested; // Unkey asked, waiting for a boundary
static long long txStopTick;          // When the unkey was asked
static volatile bool rxRestoreNeeded; // Receiver bring-up owed after a TX
static uint8_t txLc[DMR_LC_LENGTH];   // Link control of the call
static uint8_t chipLc[DMR_LC_LENGTH]; // Link control last written to the chip
static uint32_t txReportedTs;         // Timeslot count at the last tx report
static uint32_t txReportedTx;         // Transmit count at the last tx report
static long long txReportTick;        // Tick of the last transmit report

/* Interval between two transmit progress reports, in milliseconds */
#define TX_REPORT_INTERVAL 500

/**
 * Read back what was written during the initialisation. A mismatch here means
 * the SPI interface towards the baseband is not working at all, which is worth
 * telling apart from a chip which is configured but receiving nothing.
 */
static void checkInitRegisters()
{
    uint8_t timing = C6000.getDmrTiming();
    bool ok = (timing & C6000_TIMING_RX_MASK) == C6000_TIMING_RX_MASK;

    /*
     * Only the receiver bits are checked. The transmit enable does not read
     * back while the transmitter is idle, and the color code register does not
     * read back at all, so neither can be confirmed here.
     */
    dmrDebug_log(DMR_DBG_INFO,
                 "init: timing %02X, receiver bits %s, "
                 "color code set to %u",
                 timing, ok ? "PASS" : "FAIL", configuredCc);

    /* The registers shaping DMR reception, to confirm the mode setup took. */
    dmrDebug_log(DMR_DBG_INFO,
                 "init: regs 01=%02X 06=%02X 10=%02X 11=%02X 26=%02X 34=%02X "
                 "5F=%02X 81=%02X E0=%02X",
                 C6000.readCfgRegister(0x01), C6000.readCfgRegister(0x06),
                 C6000.readCfgRegister(0x10), C6000.readCfgRegister(0x11),
                 C6000.readCfgRegister(0x26), C6000.readCfgRegister(0x34),
                 C6000.readCfgRegister(0x5F), C6000.readCfgRegister(0x81),
                 C6000.readCfgRegister(0xE0));
}

/**
 * Report how often each interrupt line fired since the last report. With the
 * receiver idling in passive timing the lines are expected to be quiet until
 * a signal comes in; system events staying at zero during a transmission on
 * frequency is the failure signature.
 */
static void reportIrqActivity()
{
    long long now = getTick();

    if ((now - reportTick) < IRQ_REPORT_INTERVAL)
        return;

    struct dmrIrqCounters counters;
    dmrIrq_getCounters(&counters);

    if (dmrIrq_stormDetected())
        dmrDebug_log(DMR_DBG_INFO, "irq: lines shut down, firing continuously");

    dmrIrq_feedWatchdog();

    dmrDebug_log(DMR_DBG_IRQ,
                 "irq: timeslot %lu system %lu transmit %lu in "
                 "%lums, flags %02X status %02X lines low %X",
                 (unsigned long)(counters.timeslot - reportedTs),
                 (unsigned long)(counters.system - reportedSys),
                 (unsigned long)(counters.transmit - reportedTx),
                 (unsigned long)(now - reportTick), seenFlags, seenStatus,
                 seenLinesLow);

    seenFlags = 0;
    seenStatus = 0;
    seenLinesLow = 0;

    reportedTs = counters.timeslot;
    reportedSys = counters.system;
    reportedTx = counters.transmit;
    reportTick = now;
}

#if defined(PLATFORM_MDUV3x0)

/*
 * The TYT firmware reads the slot's colour code as soon as the timeslot
 * interrupt comes in, and restarts the receiver after eight slots in a row
 * without the configured colour code. During a call the idle slot reads a
 * random colour code, so one slot in two misses and the count never gets
 * there; once the carrier goes it does within 240ms.
 */
#define SLOT_READ_DELAY 0
#define SLOT_MISS_LIMIT 8

/*
 * The TYT firmware sets the DMR mode up again at the end of every
 * transmission: left as the transmission leaves it, the chip detects no sync
 * until the mode is written again. On the bench the protocol half alone was
 * not enough: the board's front end has to be written again too, as leaving
 * DMR mode and coming back does.
 */
#define MODE_SETUP_AFTER_TX true

/*
 * The TYT firmware leaves the chip's vocoder registers, 0x20 to 0x22, as its
 * initialisation set them for the whole of DMR reception, and reads the clear
 * voice payload whatever colour code the burst carrying it reported: only the
 * slots are judged on the colour code.
 */
#define RX_VOCODER_CONTROL false
#define VOICE_NEEDS_COLOR_CODE false

/*
 * No reception through a repeater yet: the TYT firmware's repeater paths are
 * not decoded. A repeater channel runs direct mode.
 */
#define REPEATER_RX 0

#else

#define MODE_SETUP_AFTER_TX false
#define RX_VOCODER_CONTROL true
#define VOICE_NEEDS_COLOR_CODE true

/* Reception through a repeater, the way the Connect Systems firmware does it. */
#define REPEATER_RX 1

/*
 * Delay between the timeslot interrupt and the read of the slot status, by
 * when the chip has updated it for the slot just gone, in milliseconds. The
 * Connect Systems firmware waits the same.
 */
#define SLOT_READ_DELAY 10

/*
 * Bad slots in a row that drop the lock, and empty slots in a row that restart
 * the search while unlocked. During a call the idle slot reads a random colour
 * code, so a locked receiver sees one bad slot in two and never gets to four;
 * once the carrier goes both are bad and the lock drops within 120ms.
 */
#define LOCKED_MISS_LIMIT 4
#define UNLOCKED_MISS_LIMIT 12

/*
 * Slots in a row without a voice sync after which a call is lost: once a call
 * is accepted the stock firmware judges the slots on the frame A sync alone,
 * which comes once per superframe, every twelve slots. Twenty-five slots, about
 * 750ms, are two superframes without one.
 */
#define CALL_SYNC_MISS_LIMIT 25

#endif

#define RX_THREAD_STKSIZE 4096

static pthread_t rxThread;
static volatile bool rxThreadRun;
static bool rxLocked;          // Receiver locked to a transmission
static uint8_t rxMisses;       // Bad or empty slots in a row
static uint8_t callSyncMisses; // Call slots in a row without a voice sync
static bool following;         // Following a call the layer above took
static struct dmrRptSlot rpt;  // A repeater's downlink, in repeater mode
static bool rptBlocksSwapped;  // Our timeslot is in the other payload block
static volatile bool channelChanged; // Chip set up owed for a new channel

/**
 * Tell whether the channel goes through a repeater, on a radio that can.
 */
static inline bool repeaterMode()
{
    return REPEATER_RX && (config.access == DMR_ACCESS_REPEATER);
}

/*
 * Slot interrupts stop when a repeater's downlink does. An alignment left
 * without them for longer than this, in milliseconds, is stale: the next
 * downlink comes on its own timing.
 */
#define RPT_SILENCE_TIMEOUT 150

static long long lastSlotTick; // When the last slot of the downlink came
static uint32_t lastSlotCount; // Timeslot interrupts at the last slot read

/**
 * Tell whether the repeater downlink the receiver is aligned to has gone
 * silent outside a call; a call's own timeout covers it during one.
 */
static bool repeaterSilent()
{
    return repeaterMode() && rpt.aligned && (following == false)
        && ((getTick() - lastSlotTick) > RPT_SILENCE_TIMEOUT);
}

/**
 * Take the downlink's slot boundaries since the last one taken.
 *
 * @return how many there were, 1 unless some were missed.
 */
static uint32_t takeDownlinkSlots()
{
    struct dmrIrqCounters counters;
    dmrIrq_getCounters(&counters);
    uint32_t slots = counters.timeslot - lastSlotCount;
    lastSlotCount = counters.timeslot;
    lastSlotTick = getTick();

    return slots;
}

/**
 * Restart the receiver's search for a transmission, as the stock firmware does
 * whenever it loses the lock or a call ends: stop reception, reset the slot
 * state machine, ask for the next slot and start reception again.
 */
static void armReceiver()
{
    C6000.dmrArmReceiver();

    rxLocked = false;
    rxMisses = 0;
}

/**
 * End the call being followed, in the order the stock firmware does at a
 * terminator: stop the chip's vocoder decode, restart the search for a
 * transmission, then clear the decode buffer. The layer above is told last.
 *
 * @param reason: what ended the call.
 */
static void endCall(const enum dmrCallEnd reason)
{
    if (RX_VOCODER_CONTROL)
        C6000.setDmrVocoder(C6000_DmrVocoder::OFF);

    /*
     * Through a repeater the alignment outlives the call, so that its hang
     * time is heard: the stock firmware does not restart the receiver here.
     */
    if (repeaterMode() == false)
        armReceiver();

    if (RX_VOCODER_CONTROL) {
        C6000.resetDmrVoiceControl();
        C6000.clearDmrBuffers(C6000_DmrBuffers::DECODE);
    }

    following = false;
    lastPayloadValid = false;

    rxOps->ended(reason);
}

/**
 * Lose a repeater's downlink, as the stock firmware's repeater reset does:
 * restart the receiver and search for the downlink's alignment again. A call
 * being followed has to be ended first.
 *
 * @param reason: what lost it, for the log.
 */
static void restartRepeater(const char *reason)
{
    armReceiver();
    dmrRpt_reset(&rpt, config.timeslot, configuredCc);
    dmrDebug_log(DMR_DBG_INFO, "repeater: downlink lost, %s", reason);
}

/**
 * Read the voice payload of a burst received through a repeater. The chip
 * keeps a block per timeslot of the downlink, and can keep ours in the other
 * one: at each frame A, as the stock firmware does, the block holding the
 * repeater's voice sync tells which.
 *
 * @param payload: destination buffer, VP_LENGTH bytes.
 * @param status: burst status, register 0x51.
 */
static void readRepeaterPayload(uint8_t *payload, const uint8_t status)
{
    uint8_t block = (config.timeslot == 2) ? 1 : 0;
    if (rptBlocksSwapped)
        block ^= 1;

    if (((status & C6000_DMR_SYNC_MASK) == C6000_DMR_CLASS_VOICE_SYNC)
        && (C6000.dmrRepeaterVoiceSync(block) == false)
        && C6000.dmrRepeaterVoiceSync(block ^ 1)) {
        rptBlocksSwapped = !rptBlocksSwapped;
        block ^= 1;
        dmrDebug_log(DMR_DBG_LC, "repeater: payload in block %u", block);
    }

    C6000.readDmrRepeaterPayload(payload, block);
}

/**
 * Read the link control the chip has just decoded into a burst. The chip has
 * already checked it, so it is trusted as it comes. Of the C6000_LC_LENGTH
 * bytes the chip hands over, the parity at the end stays here. It goes on the
 * tap for the bursts of a transmission the receiver locked to.
 *
 * @param burst: the burst the link control came with.
 */
static void readLinkControl(struct dmrBurst *burst)
{
    uint8_t lc[C6000_LC_LENGTH];
    C6000.readDmrLinkControl(lc);
    if (burst->locked && burst->crcOk)
        dmrDebug_record(DMR_DBG_LC, "LC", lc, C6000_LC_LENGTH);

    memcpy(burst->data, lc, DMR_BURST_LC_LENGTH);
    burst->length = DMR_BURST_LC_LENGTH;
}

/**
 * Octets of content the chip hands over for a data or control burst, as seen
 * on the bench (OpenRTX DMR bench session, 2026-12-02): a CSBK without its
 * checksum, as the layer above takes it, and a data header with it, 10 octets
 * and the 2 of its CRC, as the layer above checks it again to tell a header
 * from noise. The rate 3/4 block came decoded but its length was not checked:
 * the 18 octets are ETSI's, as are the 24 of a rate 1 block, which was not
 * seen at all. The other data types are not read.
 *
 * @param dataType: data type of the burst.
 * @return octets to read, 0 for none.
 */
static uint8_t dataLength(const enum dmrDataType dataType)
{
    switch (dataType) {
        case DMR_DATA_CSBK:
            return 10;
        case DMR_DATA_HEADER:
        case DMR_DATA_RATE_HALF:
            return 12;
        case DMR_DATA_RATE_3_4:
            return 18;
        case DMR_DATA_RATE_1:
            return 24;
        default:
            return 0;
    }
}

/**
 * Read what the chip decoded of a data or control burst into it: the link
 * control of a voice header or a terminator, the block of the others.
 *
 * @param burst: the burst.
 */
static void readContent(struct dmrBurst *burst)
{
    if ((burst->dataType == DMR_DATA_VOICE_HEADER)
        || (burst->dataType == DMR_DATA_TERMINATOR)) {
        readLinkControl(burst);
        return;
    }

    uint8_t length = dataLength(burst->dataType);
    if (length == 0)
        return;

    C6000.readDmrData(burst->data, length);
    burst->length = length;
}

/**
 * Get the voice decode ready for a new call the layer above took: clear the
 * chip's decode buffer as the stock firmware does when it accepts one.
 */
static void followCall()
{
    following = true;
    callSyncMisses = 0;

    if (RX_VOCODER_CONTROL)
        C6000.clearDmrBuffers(C6000_DmrBuffers::DECODE);

    lastPayloadValid = false;
}

/**
 * Read the payload of a voice burst of the call being followed and hand its
 * three AMBE frames to the layer above for playback.
 *
 * @param status: burst status the payload was received with, for the tap.
 */
static void takeVoicePayload(const uint8_t status)
{
    /*
     * Received voice is read from the chip's data page on both radios, as
     * their stock firmwares do in clear voice: the payload bus returns zeros
     * on the CS7000 Plus and a stale payload on the MD-UV3x0.
     */
    uint8_t payload[VP_LENGTH];
    if (repeaterMode())
        readRepeaterPayload(payload, status);
    else
        C6000.readDmrVoicePayload(payload);

    if (dmrDebug_channelEnabled(DMR_DBG_VP)) {
        uint8_t record[1 + VP_LENGTH];
        record[0] = status;
        memcpy(&record[1], payload, VP_LENGTH);
        dmrDebug_record(DMR_DBG_VP, "VP", record, sizeof(record));
    }

    bool repeated = lastPayloadValid
                 && (memcmp(payload, lastPayload, VP_LENGTH) == 0);
    memcpy(lastPayload, payload, VP_LENGTH);
    lastPayloadValid = true;

    if (repeated)
        return;

    rxOps->voice(payload);
}

/**
 * Hand a burst to the layer above and do what it asks.
 *
 * @param burst: the burst.
 * @param status: burst status, register 0x51, read at the event.
 */
static void deliverBurst(const struct dmrBurst *burst, const uint8_t status)
{
    switch (rxOps->burst(burst)) {
        case DMR_RX_FOLLOW:
            followCall();
            break;

        case DMR_RX_END:
            endCall(DMR_END_TERMINATOR);
            break;

        case DMR_RX_PLAY:
            takeVoicePayload(status);
            break;

        case DMR_RX_NONE:
            break;
    }
}

/**
 * Tell who sent a burst's sync, from the sync source register 0x5F. Only the
 * repeater's sync is told apart so far.
 *
 * @param source: sync source, register 0x5F.
 * @return the sync source, DMR_SYNC_UNKNOWN unless a repeater's.
 */
static enum dmrSyncSource burstSync(const uint8_t source)
{
    if ((source & C6000_DMR_SOURCE_MASK) == C6000_DMR_SOURCE_BS)
        return DMR_SYNC_BS;

    return DMR_SYNC_UNKNOWN;
}

/**
 * Handle a received and parsed burst: hand it to the layer above with what
 * the chip decoded of it, whether or not the receiver has locked to a
 * transmission. Every burst carrying a colour code has to come with the
 * configured one: the chip decodes both slots in direct mode, and the idle
 * one reads a random colour code. A burst that failed the chip's check goes
 * up as it is.
 *
 * @param status: the chip's status registers, read at the event.
 * @param cc: received colour code, register 0x52, read at the event.
 * @param locked: the receiver is locked to a transmission.
 */
static void handleBurstEvent(const struct C6000_DmrStatus *status,
                             const uint8_t cc, const bool locked)
{
    const uint8_t rxStatus = status->rxStatus;
    if (locked)
        dmrDebug_log(DMR_DBG_LC, "burst: status %02X cc %u", rxStatus, cc);

    struct dmrBurst burst;
    memset(&burst, 0, sizeof(burst));

    switch (rxStatus & C6000_DMR_CLASS_MASK) {
        case C6000_DMR_CLASS_DATA:
            burst.kind = DMR_BURST_DATA;
            burst.dataType = (enum dmrDataType)(rxStatus >> 4);
            break;
        case C6000_DMR_CLASS_VOICE:
            burst.kind = DMR_BURST_VOICE;
            break;
        case C6000_DMR_CLASS_VOICE_SYNC:
            burst.kind = DMR_BURST_VOICE_SYNC;
            break;
        default:
            return;
    }

    /* On the MD-UV3x0 the colour code of a voice burst is not believed. */
    bool ccRead = dmr_burstHasColorCode(burst.kind)
               && ((burst.kind == DMR_BURST_DATA) || VOICE_NEEDS_COLOR_CODE);

    burst.colorCode = ccRead ? cc : DMR_CC_UNKNOWN;
    burst.sync = burstSync(status->syncStatus);
    burst.slot = DMR_SLOT_UNKNOWN;
    burst.crcOk = (rxStatus & C6000_DMR_CHECK_FAILED) == 0;
    burst.locked = locked;

    if (burst.crcOk && ccRead && (cc != configuredCc))
        return;

    if (burst.kind == DMR_BURST_DATA)
        readContent(&burst);

    deliverBurst(&burst, rxStatus);
}

/**
 * Handle a completed embedded link control, whatever it carries: hand it to
 * the layer above with the colour code read with it. It is taken as checked,
 * as it always has been: the check bit in the burst status belongs to the
 * burst.
 *
 * @param status: the chip's status registers, read at the event.
 * @param cc: received colour code, register 0x52, read at the event.
 * @param locked: the receiver is locked to a transmission.
 */
static void handleEmbeddedLc(const struct C6000_DmrStatus *status,
                             const uint8_t cc, const bool locked)
{
    struct dmrBurst burst;
    memset(&burst, 0, sizeof(burst));

    burst.kind = DMR_BURST_EMBEDDED_LC;
    burst.colorCode = cc;
    burst.sync = DMR_SYNC_UNKNOWN;
    burst.slot = DMR_SLOT_UNKNOWN;
    burst.crcOk = true;
    burst.locked = locked;
    readLinkControl(&burst);

    deliverBurst(&burst, status->rxStatus);
}

/**
 * Handle a system interrupt: read the flags and the burst they describe, then
 * handle and acknowledge the flags one at a time. The bursts go up whether or
 * not the receiver has locked to a transmission, marked: before it has, they
 * are mostly noise, but the first burst of a transmission comes then too.
 */
static void handleSystemEvent()
{
    struct C6000_DmrStatus status;
    C6000.readDmrStatus(&status);

    seenFlags |= status.intFlags;
    seenStatus |= status.rxStatus;

    uint8_t cc = (status.cach >> 4) & 0x0F;

    for (uint8_t flag : C6000_DMR_FLAG_ORDER) {
        if ((status.intFlags & flag) == 0)
            continue;

        /* Checked per flag, as handling a terminator ends the call. */
        bool locked = rxLocked || following;

        if (flag == C6000_DMR_FLAG_BURST)
            handleBurstEvent(&status, cc, locked);
        else if (flag == C6000_DMR_FLAG_EMBEDDED_LC)
            handleEmbeddedLc(&status, cc, locked);

        C6000.clearDmrInterrupts(flag);
    }
}

#if defined(PLATFORM_MDUV3x0)

/**
 * Run the TYT firmware's slot handler, once per slot: the receiver counts as
 * aligned from the first slot boundary on, each slot is judged on its colour
 * code alone, and eight misses in a row restart the search for a
 * transmission.
 */
static void handleSlot()
{
    uint8_t cach = C6000.readCfgRegister(0x52);
    uint8_t cc = (cach >> 4) & 0x0F;

    rxLocked = true;

    if (cc == configuredCc) {
        rxMisses = 0;
    } else {
        rxMisses += 1;
        if (rxMisses >= SLOT_MISS_LIMIT) {
            dmrDebug_log(DMR_DBG_LC, "slot: no colour code %u, re-armed",
                         configuredCc);
            if (following)
                endCall(DMR_END_CARRIER_LOST);
            else
                armReceiver();

            return;
        }
    }

    dmrDebug_log(DMR_DBG_LC, "slot: 52=%02X misses %u", cach, rxMisses);
    C6000.setDmrSlotAction(C6000_DmrSlotAction::NEXT);
}

#else

static bool slotParity; // Set after the station's slots

/**
 * Run the Connect Systems firmware's repeater slot handler, once per slot.
 * While searching, align on the downlink's CACH TC bits; once aligned,
 * receive our timeslot and leave the other one out. A call in progress is
 * judged on its own frame A sync, as in direct mode, and keeps the alignment
 * when it ends; losing the call, or the downlink, starts the search over.
 */
static void handleRepeaterSlot()
{
    uint8_t status = C6000.readCfgRegister(0x51);
    uint8_t cach = C6000.readCfgRegister(0x52);
    uint8_t syncSource = C6000.readCfgRegister(0x5F);
    uint32_t slots = takeDownlinkSlots();

    if (following) {
        if ((status & C6000_DMR_SYNC_MASK) == C6000_DMR_CLASS_VOICE_SYNC) {
            callSyncMisses = 0;
        } else {
            callSyncMisses += 1;
            if (callSyncMisses >= CALL_SYNC_MISS_LIMIT) {
                endCall(DMR_END_NO_VOICE_SYNC);
                restartRepeater("no voice sync");
                return;
            }
        }

        bool ours = (dmrRpt_advance(&rpt, slots) == DMR_RPT_TAKE);
        dmrDebug_log(DMR_DBG_LC, "slot %lu: 51=%02X 52=%02X 5F=%02X call %c",
                     (unsigned long)lastSlotCount, status, cach, syncSource,
                     ours ? 'T' : '-');
        C6000.setDmrSlotAction(ours ? C6000_DmrSlotAction::RECEIVE :
                                      C6000_DmrSlotAction::IDLE);
        return;
    }

    struct dmrRptSample sample;
    sample.repeater = (syncSource & C6000_DMR_SOURCE_MASK)
                   == C6000_DMR_SOURCE_BS;
    sample.checkFailed = (status & C6000_DMR_CHECK_FAILED) != 0;
    sample.colorCode = (cach >> 4) & 0x0F;
    sample.tc = (cach >> 2) & 1;

    /* Searching, skip, take, lost: what was decided for the slot coming next */
    static const char marks[] = { '.', '-', 'T', 'L' };

    bool wasAligned = rpt.aligned;
    enum dmrRptAction action = dmrRpt_takeSlot(&rpt, &sample, slots);
    dmrDebug_log(DMR_DBG_LC, "slot %lu: 51=%02X 52=%02X 5F=%02X %c",
                 (unsigned long)lastSlotCount, status, cach, syncSource,
                 marks[action]);

    switch (action) {
        case DMR_RPT_LOST:
            if (wasAligned)
                restartRepeater(sample.repeater ? "no colour code" :
                                                  "not a repeater");
            else
                armReceiver();
            return;

        case DMR_RPT_SKIP:
            C6000.setDmrSlotAction(C6000_DmrSlotAction::IDLE);
            break;

        case DMR_RPT_TAKE:
            C6000.setDmrSlotAction(C6000_DmrSlotAction::NEXT);
            break;

        case DMR_RPT_SEARCH:
            break;
    }

    if (rpt.aligned && (wasAligned == false)) {
        rptBlocksSwapped = false;
        dmrDebug_log(DMR_DBG_INFO, "repeater: aligned on timeslot %u",
                     config.timeslot);
    }

    /* Bursts count only once aligned, as the stock firmware's lock does. */
    rxLocked = rpt.aligned;
}

/**
 * Run the Connect Systems firmware's slot handler, once per slot: lock to a
 * transmission on a frame sync, or on a data sync with the configured colour
 * code, keep receiving both slots while locked, and restart the search once
 * the lock is lost or nothing shows up for a while. Once a call is accepted,
 * receive only the slot it is sent in.
 *
 * Which slot that is comes from a parity the stock firmware toggles at every
 * slot boundary and sets whenever the slot just gone carried the station's
 * sync: from then on it is set at the boundaries that follow the station's
 * slots, where the slot action written applies to the station's next slot.
 * It advances here by the number of slot interrupts since the last read, so
 * that a slot handled late cannot swap the two.
 */
static void handleSlot()
{
    if (repeaterMode()) {
        handleRepeaterSlot();
        return;
    }

    uint8_t status, cc;
    C6000.readDmrBurst(&status, &cc);
    uint8_t sync = status & C6000_DMR_SYNC_MASK;
    bool ccOk = (cc == configuredCc);
    bool stationSync = (sync == C6000_DMR_CLASS_VOICE_SYNC)
                    || ((sync == C6000_DMR_CLASS_DATA) && ccOk);

    /*
     * The slot a call goes out in is told by its own bursts: its frame A, its
     * voice header or its terminator. A repeater's downlink also carries idle
     * data bursts, with the same colour code, on the other slot.
     */
    uint8_t dataType = status >> 4;
    bool callSync = (sync == C6000_DMR_CLASS_VOICE_SYNC)
                 || ((sync == C6000_DMR_CLASS_DATA) && ccOk
                     && ((dataType == C6000_DMR_DATA_VOICE_HEADER)
                         || (dataType == C6000_DMR_DATA_TERMINATOR)));

    struct dmrIrqCounters counters;
    dmrIrq_getCounters(&counters);
    if (((counters.timeslot - lastSlotCount) & 1) != 0)
        slotParity = !slotParity;
    lastSlotCount = counters.timeslot;

    /*
     * During a call only the frame A sync counts: the call is lost after two
     * superframes without one, however the other slots read.
     */
    if (following) {
        if (sync == C6000_DMR_CLASS_VOICE_SYNC) {
            callSyncMisses = 0;
        } else {
            callSyncMisses += 1;
            if (callSyncMisses >= CALL_SYNC_MISS_LIMIT) {
                endCall(DMR_END_NO_VOICE_SYNC);
                return;
            }
        }

        C6000.setDmrSlotAction(slotParity ? C6000_DmrSlotAction::RECEIVE :
                                            C6000_DmrSlotAction::IDLE);
        return;
    }

    if (rxLocked == false) {
        if (stationSync) {
            dmrDebug_log(DMR_DBG_LC, "slot: locked, status %02X cc %u", status,
                         cc);
            rxLocked = true;
            rxMisses = 0;
            slotParity = true;
            C6000.setDmrSlotAction(C6000_DmrSlotAction::NEXT);
        } else if (sync == C6000_DMR_CLASS_VOICE) {
            rxMisses += 1;
            if (rxMisses >= UNLOCKED_MISS_LIMIT) {
                dmrDebug_log(DMR_DBG_LC, "slot: no sync, re-armed");
                armReceiver();
            }
        }

        return;
    }

    bool good = stationSync || ((sync == C6000_DMR_CLASS_VOICE) && ccOk);

    if (good) {
        rxMisses = 0;
    } else {
        rxMisses += 1;
        if (rxMisses >= LOCKED_MISS_LIMIT) {
            dmrDebug_log(DMR_DBG_LC, "slot: lock lost, status %02X cc %u",
                         status, cc);
            armReceiver();
            return;
        }
    }

    if (callSync)
        slotParity = true;

    C6000.setDmrSlotAction(C6000_DmrSlotAction::NEXT);
}

#endif

/*
 * Transmission, as the stock firmware runs it from its timeslot task: every
 * other slot is sent, starting with three voice link control headers, the
 * last one starting the vocoder encode, then voice superframes until the
 * transmission is asked to stop after a frame F, a terminator, an idle slot,
 * and the end.
 */
#define TX_HEADERS 3                   // Voice headers opening a call
#define TX_STOP_TIMEOUT 1500           // Longest wind down after unkey, ms

static volatile bool txKeyupRequested; // Key-up handed to the thread
static uint32_t txSrcId;               // Own ID, sent as the source
static struct dmrTxSequence txSeq;     // Bursts of the transmission
static bool rptTimingPending;          // Downlink timing owed at the next slot
static volatile bool wakeupRequested;  // Repeater wake-up handed to the thread
static bool wakeupRunning;             // The wake-up burst is being sent
static uint8_t wakeupSlots;            // Slots of the wake-up gone by
static volatile bool csbkRequested;    // A CSBK handed to the thread
static bool csbkRunning;               // The CSBK is being sent
static uint8_t csbkSlots;              // Slots of the CSBK gone by
static volatile bool dataRequested;    // Data bursts handed to the thread
static bool dataRunning;               // The data bursts are being sent
static bool dataGap;                   // The slot coming is left empty
static size_t dataSent;                // Data bursts set up so far
static size_t dataCount;               // Data bursts to send
static const struct dmrDataBurst *dataBursts; // The caller's bursts

/* The control block of the repeater wake-up, or of a CSBK sent. */
static uint8_t txCsbk[DMR_CSBK_LENGTH];

/**
 * Stop following the call being received, for a transmission: the layer
 * above is told the call ended.
 */
static void dropCall()
{
    if (following == false)
        return;

    following = false;
    lastPayloadValid = false;
    rxOps->ended(DMR_END_TRANSMITTING);
}

/**
 * Key up, as the stock firmware does: clear voice, transmission with the
 * chip generating its own slot timing and the receiver off, starting on the
 * next slot. A call being received is dropped; direct mode transmission does
 * not wait for the channel in the stock firmware either.
 *
 * Through a repeater the slot timing stays the downlink's instead, and the
 * receiver's alternation of the two timeslots goes on: the chip is switched to
 * the downlink's timing at the next slot, as in the stock firmware, and the
 * transmission sent on our timeslot's slots only.
 */
static void keyUp()
{
    txKeyupRequested = false;
    rxRestoreNeeded = false;

    /* The downlink can be lost between the rtx layer's check and here. */
    if (repeaterMode() && (rpt.aligned == false)) {
        txRunning = false;
        dmrDebug_log(DMR_DBG_INFO, "tx: refused, repeater timing lost");
        return;
    }

    dropCall();

    dmrTx_start(&txSeq, TX_HEADERS);
    txSequence = 0;

    C6000.setDmrPrivacy(false);
    C6000.setDmrOwnId(txSrcId);
    C6000.dmrTransmitMode();

    if (repeaterMode()) {
        rptTimingPending = true;
        dmrDebug_log(DMR_DBG_INFO, "tx: keyed, repeater timeslot %u",
                     config.timeslot);
        return;
    }

    C6000.setDmrTiming(C6000_DmrTiming::TRANSMIT);
    C6000.setDmrSlotAction(C6000_DmrSlotAction::NEXT);

    rxLocked = false;
    rxMisses = 0;

    dmrDebug_log(DMR_DBG_INFO, "tx: keyed, timing %02X", C6000.getDmrTiming());
}

/**
 * End the transmission, in the slot after the one following the terminator:
 * stop the vocoder encode, clear the vocoder buffers and stop transmitting.
 * The receiver comes back on the next event.
 *
 * @param reason: what ended it, for the log.
 */
static void endTransmission(const char *reason)
{
    C6000.setDmrVocoder(C6000_DmrVocoder::IDLE);
    C6000.clearDmrBuffers(C6000_DmrBuffers::ALL);
    C6000.setDmrSlotAction(C6000_DmrSlotAction::NEXT);

    wakeupRunning = false;
    csbkRunning = false;
    dataRunning = false;
    txRunning = false;
    rxRestoreNeeded = true;

    dmrDebug_log(DMR_DBG_INFO, "tx: ended, %s", reason);
}

/**
 * Write a link control to the chip, for the bursts set up from now on.
 *
 * @param lc: the link control, DMR_LC_LENGTH octets.
 */
static void writeLc(const uint8_t *lc)
{
    C6000.writeDmrLinkControl(lc);
    memcpy(chipLc, lc, DMR_LC_LENGTH);
}

/**
 * Write the link control of the voice superframe about to start, as the layer
 * above supplies it, ahead of frame A. The chip encodes the embedded
 * signalling of frames B to E from the link control it holds, so a talker
 * alias or a position can take a superframe's turn, as OpenGD77 sends its
 * talker alias on the same chip (transmitTalkerAlias() in
 * firmware/source/hardware/HR-C6000.c). A link control the chip already holds
 * is not written again.
 */
static void writeSuperframeLc()
{
    uint8_t lc[DMR_LC_LENGTH] = { 0 };

    txOps->superframe(lc);
    if (memcmp(lc, chipLc, DMR_LC_LENGTH) != 0)
        writeLc(lc);
}

/**
 * Send a burst of the transmission in the slot coming next, or end it. The link
 * control is written before the burst type, and the voice payload before the
 * burst it goes out in.
 *
 * @param burst: the burst, from the transmission's sequence.
 */
static void transmitBurst(const struct dmrTxBurst burst)
{
    if (burst.type == DMR_TX_END) {
        endTransmission("terminator sent");
        return;
    }

    C6000.setDmrSlotAction(C6000_DmrSlotAction::TRANSMIT);

    switch (burst.type) {
        case DMR_TX_HEADER:
            writeLc(txLc);
            C6000.setDmrBurstType(C6000_DmrBurstType::VOICE_HEADER);

            /* The vocoder starts encoding with the last header. */
            if (burst.lastHeader)
                C6000.setDmrVocoder(C6000_DmrVocoder::ENCODE);
            break;

        case DMR_TX_TERMINATOR:
            writeLc(txLc);
            C6000.setDmrBurstType(C6000_DmrBurstType::TERMINATOR);
            break;

        case DMR_TX_VOICE: {
            if (burst.frame == 0)
                writeSuperframeLc();

            uint8_t payload[VP_LENGTH];
            nextVoicePayload(payload);

            dmrPayload_write(payload);
            C6000.setDmrBurstType(C6000_DmrBurstType::VOICE, burst.frame);
            txSequence = txSeq.frame;
            break;
        }

        default:
            break;
    }
}

/**
 * Follow the downlink's slots while transmitting through a repeater: switch the
 * chip's slot timing to the downlink's at the first slot, as the stock
 * firmware does, and leave the other timeslot's slots empty.
 *
 * @return true if the slot coming is our timeslot's, to send in.
 */
static bool takeRepeaterTxSlot()
{
    uint32_t slots = takeDownlinkSlots();

    if (rptTimingPending) {
        rptTimingPending = false;
        C6000.setDmrTiming(C6000_DmrTiming::PASSIVE);
    }

    if (dmrRpt_advance(&rpt, slots) != DMR_RPT_TAKE) {
        C6000.setDmrSlotAction(C6000_DmrSlotAction::IDLE);
        return false;
    }

    return true;
}

/**
 * Set up the next slot of a transmission through a repeater, as the stock
 * firmware does: the chip's slot timing switched to the downlink's at the
 * first slot, then a burst on each of our timeslot's slots and nothing on the
 * other's, following the receiver's alternation of the two.
 */
static void txRepeaterSlot()
{
    if (takeRepeaterTxSlot())
        transmitBurst(dmrTx_nextBurst(&txSeq, txStopRequested));
}

/**
 * Start waking a repeater up, as the stock firmware does: restart the search
 * for its downlink, then transmit on the chip's own slot timing, as in direct
 * mode, for the wake-up burst to go out in the first slot.
 */
static void startWakeup()
{
    wakeupRequested = false;
    rxRestoreNeeded = false;

    armReceiver();
    dmrRpt_reset(&rpt, config.timeslot, configuredCc);
    rptBlocksSwapped = false;

    C6000.setDmrSlotAction(C6000_DmrSlotAction::IDLE);
    C6000.setDmrTiming(C6000_DmrTiming::TRANSMIT);

    wakeupSlots = 0;
    wakeupRunning = true;

    dmrDebug_log(DMR_DBG_INFO, "tx: waking the repeater up");
}

/**
 * Send the control block in the slot coming next.
 */
static void transmitCsbk()
{
    C6000.setDmrSlotAction(C6000_DmrSlotAction::TRANSMIT);
    C6000.writeDmrCsbk(txCsbk);
    C6000.setDmrBurstType(C6000_DmrBurstType::CSBK);
}

/**
 * Set up the next slot of a single control block sent on the chip's own slot
 * timing: the block, then the slot after it left empty, then the end.
 *
 * @param slot: slots of the transmission gone by.
 * @return true once it is over.
 */
static bool singleCsbkSlot(const uint8_t slot)
{
    switch (slot) {
        case 0:
            transmitCsbk();
            return false;

        case 1:
            C6000.setDmrSlotAction(C6000_DmrSlotAction::IDLE);
            return false;

        default:
            return true;
    }
}

/**
 * Set up the next slot of the repeater wake-up, after which the receiver
 * comes back as after any transmission.
 */
static void wakeupSlot()
{
    if (singleCsbkSlot(wakeupSlots++) == false)
        return;

    wakeupRunning = false;
    txRunning = false;
    rxRestoreNeeded = true;
    dmrDebug_log(DMR_DBG_INFO, "tx: wake-up sent");
}

/**
 * Start sending a CSBK. In direct mode it goes out on the chip's own slot
 * timing, as a key-up does. Through a repeater it follows the downlink's
 * timing, as a transmission through it does, and keeps the alignment.
 */
static void startCsbk()
{
    csbkRequested = false;
    rxRestoreNeeded = false;

    /* The downlink can be lost between the rtx layer's check and here. */
    if (repeaterMode() && (rpt.aligned == false)) {
        txRunning = false;
        dmrDebug_log(DMR_DBG_INFO, "tx: csbk refused, repeater timing lost");
        return;
    }

    dropCall();
    C6000.dmrTransmitMode();
    csbkSlots = 0;
    csbkRunning = true;

    if (repeaterMode()) {
        rptTimingPending = true;
        dmrDebug_log(DMR_DBG_INFO, "tx: csbk, repeater timeslot %u",
                     config.timeslot);
        return;
    }

    C6000.setDmrSlotAction(C6000_DmrSlotAction::IDLE);
    C6000.setDmrTiming(C6000_DmrTiming::TRANSMIT);
    rxLocked = false;
    rxMisses = 0;

    dmrDebug_log(DMR_DBG_INFO, "tx: csbk, timing %02X", C6000.getDmrTiming());
}

/**
 * End the CSBK: the receiver comes back as after any transmission.
 */
static void endCsbk()
{
    csbkRunning = false;
    txRunning = false;
    rxRestoreNeeded = true;
    dmrDebug_log(DMR_DBG_INFO, "tx: csbk sent");
}

/**
 * Set up the next slot of a CSBK through a repeater: the chip's slot timing
 * switched to the downlink's at the first slot, as for a transmission, then
 * the block on our timeslot's next slot, and the end on the one after, where
 * reception goes on.
 */
static void csbkRepeaterSlot()
{
    if (takeRepeaterTxSlot() == false)
        return;

    if (csbkSlots++ == 0) {
        transmitCsbk();
        return;
    }

    C6000.setDmrSlotAction(C6000_DmrSlotAction::NEXT);
    endCsbk();
}

/**
 * Set up the next slot of a CSBK.
 */
static void csbkSlot()
{
    if (repeaterMode()) {
        csbkRepeaterSlot();
        return;
    }

    if (singleCsbkSlot(csbkSlots++))
        endCsbk();
}

/**
 * Octets of the content of a data or control burst handed to the chip, by its
 * data type, as the TX RAM table of the HR_C6000 manual (table 5.2) lays it
 * out.
 *
 * @param dataType: data type of the burst.
 * @return octets, 0 for a data type that is not sent.
 */
static size_t dataBurstLength(const uint8_t dataType)
{
    switch (dataType) {
        case DMR_DATA_CSBK:
        case DMR_DATA_HEADER:
        case DMR_DATA_RATE_HALF:
            return 12;
        case DMR_DATA_RATE_3_4:
            return 18;
        default:
            return 0;
    }
}

/**
 * Burst type the chip builds for a data type, one dataBurstLength() knows.
 *
 * @param dataType: data type of the burst.
 * @return the burst type.
 */
static C6000_DmrBurstType dataBurstType(const uint8_t dataType)
{
    switch (dataType) {
        case DMR_DATA_CSBK:
            return C6000_DmrBurstType::CSBK;
        case DMR_DATA_HEADER:
            return C6000_DmrBurstType::DATA_HEADER;
        case DMR_DATA_RATE_HALF:
            return C6000_DmrBurstType::RATE_HALF;
        default:
            return C6000_DmrBurstType::RATE_3_4;
    }
}

/**
 * Start sending the data bursts, as the data transmission example of the
 * HR_C6000 manual (5.4.5) and the bench recon (OpenRTX DMR data TX recon,
 * 2026-12-02) do: clear voice, the own ID set, and in direct mode the chip's
 * own slot timing from the next slot. Through a repeater the downlink's
 * timing is taken at the first slot, as for a CSBK.
 */
static void startData()
{
    dataRequested = false;
    rxRestoreNeeded = false;

    /* The downlink can be lost between the rtx layer's check and here. */
    if (repeaterMode() && (rpt.aligned == false)) {
        txRunning = false;
        dmrDebug_log(DMR_DBG_INFO, "tx: data refused, repeater timing lost");
        return;
    }

    dropCall();
    C6000.setDmrPrivacy(false);
    C6000.setDmrOwnId(config.ownId);
    C6000.dmrTransmitMode();
    dataSent = 0;
    dataGap = false;
    dataRunning = true;

    if (repeaterMode()) {
        rptTimingPending = true;
        dmrDebug_log(DMR_DBG_INFO, "tx: data, %u bursts, repeater timeslot %u",
                     (unsigned)dataCount, config.timeslot);
        return;
    }

    C6000.setDmrTiming(C6000_DmrTiming::TRANSMIT);
    C6000.setDmrSlotAction(C6000_DmrSlotAction::NEXT);
    rxLocked = false;
    rxMisses = 0;

    dmrDebug_log(DMR_DBG_INFO, "tx: data, %u bursts, timing %02X",
                 (unsigned)dataCount, C6000.getDmrTiming());
}

/**
 * Send the next data burst in the slot coming.
 */
static void transmitData()
{
    const struct dmrDataBurst *burst = &dataBursts[dataSent];
    dataSent += 1;

    C6000.setDmrSlotAction(C6000_DmrSlotAction::TRANSMIT);
    C6000.writeDmrData(burst->octets, dataBurstLength(burst->dataType));
    C6000.setDmrBurstType(dataBurstType(burst->dataType));
}

/**
 * End the data bursts: the receiver comes back as after any transmission.
 */
static void endData()
{
    dataRunning = false;
    txRunning = false;
    rxRestoreNeeded = true;
    dmrDebug_log(DMR_DBG_INFO, "tx: data sent, %u bursts", (unsigned)dataSent);
}

/**
 * Set up the next slot of the data bursts. Each slot counts as a sign of life
 * of the slot clock: the run lasts as long as it has bursts, and only ends on
 * the stop timeout if the slots stop coming. In direct mode the slot after
 * each burst is left empty, as the chip loses bursts sent in consecutive slots
 * (run R6 of the recon), and the one after the last burst ends the run.
 * Through a repeater a burst goes out in each of our timeslot's slots, and the
 * one after the last carries on reception, as after a CSBK.
 */
static void dataSlot()
{
    txStopTick = getTick();

    if (repeaterMode()) {
        if (takeRepeaterTxSlot() == false)
            return;

        if (dataSent < dataCount) {
            transmitData();
            return;
        }

        C6000.setDmrSlotAction(C6000_DmrSlotAction::NEXT);
        endData();
        return;
    }

    if (dataGap) {
        dataGap = false;
        C6000.setDmrSlotAction(C6000_DmrSlotAction::IDLE);
        return;
    }

    if (dataSent >= dataCount) {
        endData();
        return;
    }

    transmitData();
    dataGap = true;
}

/**
 * Set up the next slot of the transmission, straight after the slot boundary:
 * in direct mode every other slot carries a burst.
 */
static void txSlot()
{
    if (wakeupRunning) {
        wakeupSlot();
        return;
    }

    if (dataRunning) {
        dataSlot();
        return;
    }

    if (csbkRunning) {
        csbkSlot();
        return;
    }

    if (repeaterMode()) {
        txRepeaterSlot();
        return;
    }

    struct dmrTxBurst burst = dmrTx_nextSlot(&txSeq, txStopRequested);
    if (burst.type == DMR_TX_IDLE)
        C6000.setDmrSlotAction(C6000_DmrSlotAction::IDLE);
    else
        transmitBurst(burst);
}

/**
 * Acknowledge the chip's interrupt flags while transmitting, when they carry
 * nothing to act on.
 */
static void acknowledgeFlags()
{
    uint8_t flags = C6000.getDmrInterrupts();
    if (flags != 0)
        C6000.clearDmrInterrupts(flags);
}

/**
 * Bring the receiver back after a transmission through a repeater, keeping the
 * alignment as the stock firmware does: the slot timing stays the downlink's
 * and the alternation of the two timeslots goes on, so that the reply in the
 * repeater's hang time is heard.
 */
static void resumeRepeater()
{
    uint32_t slots = takeDownlinkSlots();

    bool ours = (dmrRpt_advance(&rpt, slots) == DMR_RPT_TAKE);
    C6000.setDmrSlotAction(ours ? C6000_DmrSlotAction::NEXT :
                                  C6000_DmrSlotAction::IDLE);

    rxLocked = true;
    rxMisses = 0;
}

/**
 * Bring the receiver back after a transmission, as the stock firmware does:
 * clear the vocoder buffers and reset its decode, or on the MD-UV3x0 set the
 * DMR mode up again, then restart the search for a transmission, or through a
 * repeater carry on with the downlink.
 */
static void restoreAfterTx()
{
    rxRestoreNeeded = false;

    if (MODE_SETUP_AFTER_TX) {
        C6000.dmrMode();
        C6000.dmrDirectMode();
        C6000.setDmrColorCode(configuredCc);
    } else {
        C6000.resetDmrVoiceControl();
        C6000.clearDmrBuffers(C6000_DmrBuffers::ENCODE);
        C6000.setDmrVocoder(C6000_DmrVocoder::OFF);
        C6000.setDmrVocoder(C6000_DmrVocoder::IDLE);
    }

    if (repeaterMode() && rpt.aligned)
        resumeRepeater();
    else
        armReceiver();

    acknowledgeFlags();

    dmrDebug_log(DMR_DBG_INFO, "dmr: receiving after tx, timing %02X",
                 C6000.getDmrTiming());
}

/**
 * The DMR thread: woken by the interrupt lines, it does all the chip access for
 * reception and transmission through the normal, mutex protected, accessors,
 * as the stock firmware does from the tasks its interrupts wake. System events
 * are handled straight away; the slot handler runs a fixed delay after each
 * slot boundary when receiving, straight away when transmitting.
 */
static void *rxThreadFunc(void *arg)
{
    (void)arg;
    long long slotDue = -1;

    while (rxThreadRun) {
        uint32_t events = (slotDue < 0) ? dmrIrq_waitEvents() :
                                          dmrIrq_takeEvents();
        if (rxThreadRun == false)
            break;

        if (txKeyupRequested) {
            keyUp();
            slotDue = -1;
            continue;
        }

        if (wakeupRequested) {
            startWakeup();
            slotDue = -1;
            continue;
        }

        if (csbkRequested) {
            startCsbk();
            slotDue = -1;
            continue;
        }

        if (dataRequested) {
            startData();
            slotDue = -1;
            continue;
        }

        if (channelChanged) {
            channelChanged = false;
            if (following)
                endCall(DMR_END_CHANNEL_CHANGED);

            setupChannel();
            C6000.setDmrColorCode(configuredCc);
            C6000.setDmrTiming(C6000_DmrTiming::RX_IDLE);
            armReceiver();
            reportAccess();
            slotDue = -1;
            continue;
        }

        if (rxRestoreNeeded) {
            restoreAfterTx();
            slotDue = -1;
            continue;
        }

        if (dmr_txActive()) {
            slotDue = -1;

            if ((events & DMR_IRQ_EVENT_SYSTEM) != 0)
                acknowledgeFlags();

            if ((events & DMR_IRQ_EVENT_TIMESLOT) != 0)
                txSlot();

            /*
             * The transmission winds down on its own once unkeyed, within a
             * superframe or so; if the slot clock stopped it would not.
             */
            if (dmr_txActive() && txStopRequested
                && ((getTick() - txStopTick) > TX_STOP_TIMEOUT))
                endTransmission("timed out after unkey");

            continue;
        }

        if ((events & DMR_IRQ_EVENT_SYSTEM) != 0)
            handleSystemEvent();

        /*
         * Once a call is accepted the stock firmware reads the slot straight
         * away, without the delay it waits before then.
         */
        if ((events & DMR_IRQ_EVENT_TIMESLOT) != 0)
            slotDue = getTick() + (following ? 0 : SLOT_READ_DELAY);

        if ((slotDue >= 0) && (getTick() >= slotDue)) {
            handleSlot();
            slotDue = -1;
        }

        /*
         * A call whose bursts stopped without a terminator and without the
         * lock being dropped, which the slot handler normally catches first.
         */
        if (following && rxOps->expired(getTick())) {
            endCall(DMR_END_TIMEOUT);
            if (repeaterMode())
                restartRepeater("timeout");
        }

        if (repeaterSilent())
            restartRepeater("silent");

        if (slotDue >= 0)
            sleepFor(0u, 1u);
    }

    return NULL;
}

/**
 * Build the payload of the next voice burst: three encoded AMBE frames from
 * the microphone, any not yet available falling back to silence; or, with the
 * debug tap, the bench test pattern: a marker byte, the sequence number and
 * its complement, filler, and a checksum over the rest.
 *
 * @param payload: destination, VP_LENGTH bytes.
 */
static void nextVoicePayload(uint8_t *payload)
{
    for (int f = 0; f < VP_LENGTH / DMR_CODEC_FRAME_BYTES; f++) {
        uint8_t *slot = &payload[f * DMR_CODEC_FRAME_BYTES];
        if (dmrAudio_popFrame(slot) == false)
            memcpy(slot, DMR_VOICE_SILENCE_FRAME, DMR_CODEC_FRAME_BYTES);
    }

#if defined(CONFIG_DMR_DEBUG)
    if (txMarker == false)
        return;

    memset(payload, 0x5A, VP_LENGTH);
    payload[0] = 0xA5;
    payload[1] = txMarkerSeq;
    payload[2] = ~txMarkerSeq;
    txMarkerSeq += 1;

    uint8_t sum = 0;
    for (int i = 0; i < VP_LENGTH - 1; i++)
        sum ^= payload[i];
    payload[VP_LENGTH - 1] = sum;
#endif
}

#if defined(CONFIG_DMR_DEBUG)
/**
 * Debug tap command: send the test pattern in place of the voice, or the voice
 * again. Each burst's payload then carries a sequence number, so a receiver on
 * the bench can tell whether every payload handed to the baseband went out on
 * air exactly once: chip select timing on the CS7000 Plus vocoder bus once
 * lost a share of them, each going out as a repeat of the previous burst.
 */
static void toggleMarker()
{
    txMarker = !txMarker;
    txMarkerSeq = 0;
    dmrDebug_log(DMR_DBG_INFO, "tx: test pattern %s", txMarker ? "on" : "off");
}
#endif

enum dmrTxReadiness dmr_txReadiness()
{
    if (config.access != DMR_ACCESS_REPEATER)
        return DMR_TX_READY;

    if (repeaterMode() == false)
        return DMR_TX_UNABLE;

    /* Through a repeater, only on the timing of a downlink aligned to. */
    return rpt.aligned ? DMR_TX_READY : DMR_TX_WAKEUP;
}

void dmr_startWakeup(const uint8_t *csbk)
{
    if (repeaterMode() == false)
        return;

    memcpy(txCsbk, csbk, DMR_CSBK_LENGTH);

    /*
     * The wake-up ends on its own after its burst, but counts as unkeyed from
     * the start, so that it also ends if the slot clock stops.
     */
    txStopRequested = true;
    txStopTick = getTick();
    txRunning = true;

    wakeupRequested = true;
    dmrIrq_wakeWaiter();
}

void dmr_sendCsbk(const uint8_t *csbk)
{
    if (dmr_txReadiness() != DMR_TX_READY)
        return;

    memcpy(txCsbk, csbk, DMR_CSBK_LENGTH);

    /* As the wake-up, it counts as unkeyed from the start. */
    txStopRequested = true;
    txStopTick = getTick();
    txRunning = true;

    csbkRequested = true;
    dmrIrq_wakeWaiter();
}

int dmr_sendData(const struct dmrDataBurst *bursts, const size_t count)
{
    if (count == 0)
        return -EINVAL;

    for (size_t i = 0; i < count; i++) {
        if (dataBurstLength(bursts[i].dataType) == 0)
            return -ENOTSUP;
    }

    if (dmr_txReadiness() != DMR_TX_READY)
        return -EAGAIN;

    dataBursts = bursts;
    dataCount = count;

    /*
     * As the wake-up, it counts as unkeyed from the start, so that it ends if
     * the slot clock stops; each slot it sends in moves the stop timeout on.
     */
    txStopRequested = true;
    txStopTick = getTick();
    txRunning = true;

    dataRequested = true;
    dmrIrq_wakeWaiter();
    return 0;
}

bool dmr_txActive()
{
    return txRunning;
}

void dmr_startTx(const uint8_t *lc, const struct dmr_tx_ops *ops)
{
    /*
     * The key-up itself is left to the DMR thread, which runs the whole
     * transmission, so that it never interleaves with reception. The chip
     * fills in the parity after the link control.
     */
    memset(txLc, 0, sizeof(txLc));
    memcpy(txLc, lc, DMR_BURST_LC_LENGTH);
    txOps = ops;
    txSrcId = config.ownId;
    txStopRequested = false;
    txRunning = true;

    struct dmrIrqCounters counters;
    dmrIrq_getCounters(&counters);
    txReportedTs = counters.timeslot;
    txReportedTx = counters.transmit;
    txReportTick = getTick();

    txKeyupRequested = true;
    dmrIrq_wakeWaiter();

    struct dmrVoiceCall call;
    dmr_parseVoiceLc(txLc, &call);
    dmrDebug_log(DMR_DBG_INFO, "tx: keying, to %s %lu from %lu",
                 call.groupCall ? "TG" : "ID", (unsigned long)call.dstId,
                 (unsigned long)call.srcId);
}

void dmr_stopTx()
{
    /* The rtx layer asks on every step until the transmission is over. */
    if (txStopRequested == false) {
        txStopTick = getTick();
        dmrDebug_log(DMR_DBG_INFO, "tx: unkey requested");
    }

    txStopRequested = true;
}

void dmr_txTask()
{
    /*
     * The storm guard shuts the interrupt lines down when too many events pile
     * up between two feeds. During a transmission the timeslot interrupt runs
     * the slot clock at its normal rate, which is well within the limit, but
     * dmr_task(), which usually feeds the guard, is not called, so it is fed
     * from here instead.
     */
    dmrIrq_feedWatchdog();

    long long now = getTick();

    /* Let the thread check its wind down even if the slot clock stopped. */
    if (dmr_txActive() && txStopRequested
        && ((now - txStopTick) > TX_STOP_TIMEOUT))
        dmrIrq_wakeWaiter();

    if ((now - txReportTick) < TX_REPORT_INTERVAL)
        return;

    /*
     * Report the slot clock and the transmission's progress while sending. A
     * timeslot rate around 33Hz says the chip is driving the slots and the
     * voice frame sequence moving says the bursts are being set up; either
     * sitting still is the failure signature.
     */
    struct dmrIrqCounters counters;
    dmrIrq_getCounters(&counters);

    dmrDebug_log(DMR_DBG_IRQ,
                 "tx: state %u seq %u, timeslot %lu transmit %lu "
                 "in %lums",
                 txRunning ? 1u : 0u, txSequence,
                 (unsigned long)(counters.timeslot - txReportedTs),
                 (unsigned long)(counters.transmit - txReportedTx),
                 (unsigned long)(now - txReportTick));

    txReportedTs = counters.timeslot;
    txReportedTx = counters.transmit;
    txReportTick = now;
}

/**
 * Say on the tap what the configuration asks for that the baseband does not do
 * yet: repeater channels are received and sent in direct mode for now.
 */
static void reportAccess()
{
    if (config.access != DMR_ACCESS_REPEATER)
        return;

    if (REPEATER_RX)
        dmrDebug_log(DMR_DBG_INFO, "dmr: repeater channel, timeslot %u",
                     config.timeslot);
    else
        dmrDebug_log(DMR_DBG_INFO,
                     "dmr: repeater channel, timeslot %u: repeater mode is "
                     "not supported yet, running direct mode",
                     config.timeslot);
}

/**
 * Set the protocol side of the chip up for the channel, the way the radio's
 * stock firmware loads it: for direct mode, or for the repeater mode of the
 * channel's timeslot, and start following the downlink afresh.
 */
static void setupChannel()
{
#if REPEATER_RX
    if (config.access == DMR_ACCESS_REPEATER)
        C6000.dmrRepeaterMode(config.timeslot);
    else
        C6000.dmrDirectMode();
#else
    C6000.dmrDirectMode();
#endif

    dmrRpt_reset(&rpt, config.timeslot, configuredCc);
    rptBlocksSwapped = false;
}

void dmr_init(const struct dmrConfig *cfg, const struct dmr_rx_ops *ops)
{
    config = *cfg;
    rxOps = ops;

    following = false;
    lastPayloadValid = false;

    txRunning = false;
    txStopRequested = false;
    rxRestoreNeeded = false;
    wakeupRequested = false;
    wakeupRunning = false;
    csbkRequested = false;
    csbkRunning = false;
    dataRequested = false;
    dataRunning = false;

    configuredCc = config.colorCode & 0x0F;
    reportedTs = 0;
    reportedSys = 0;
    reportedTx = 0;
    reportTick = getTick();

    /* The voice payload rides on its own SPI bus, brought up here. */
    dmrPayload_init();

    /*
     * The protocol side of the chip, set up the way the radio's stock firmware
     * does it; the radio driver has already set up the board's front end.
     */
    channelChanged = false;
    setupChannel();

    /*
     * The receiver idles in passive timing so the chip can lock to the slot
     * clock of whoever transmits. Active timing made it free run instead:
     * the timeslot line ticked at a steady 33Hz while a transmission on
     * frequency produced no system events at all.
     */
    C6000.setDmrColorCode(configuredCc);
    C6000.setDmrTiming(C6000_DmrTiming::RX_IDLE);

    armReceiver();

    checkInitRegisters();
    dmrIrq_init();

    rxThreadRun = true;

    pthread_attr_t attr;
    pthread_attr_init(&attr);
#if defined(_MIOSIX)
    pthread_attr_setstacksize(&attr, RX_THREAD_STKSIZE);
    struct sched_param param;
    param.sched_priority = THREAD_PRIO_RT;
    pthread_attr_setschedparam(&attr, &param);
#endif

    if (pthread_create(&rxThread, &attr, rxThreadFunc, NULL) != 0) {
        rxThreadRun = false;
        dmrDebug_log(DMR_DBG_INFO, "dmr: reception thread not started");
    }

#if defined(CONFIG_DMR_DEBUG)
    dmrDebug_setCommand('c', dmr_codec_selfTest, "vocoder self-test");
    dmrDebug_setCommand('m', toggleMarker, "tx test pattern on/off");
#endif

    dmrDebug_log(DMR_DBG_INFO, "dmr: receiver running");
    reportAccess();
}

void dmr_terminate()
{
    if (rxThreadRun) {
        rxThreadRun = false;
        dmrIrq_wakeWaiter();
        pthread_join(rxThread, NULL);
    }

    dmrIrq_terminate();

    txRunning = false;
    txStopRequested = false;
    rxRestoreNeeded = false;
    wakeupRequested = false;
    wakeupRunning = false;
    csbkRequested = false;
    csbkRunning = false;
    dataRequested = false;
    dataRunning = false;

    C6000.setDmrSlotAction(C6000_DmrSlotAction::IDLE);
    dmrPayload_terminate();

#if defined(CONFIG_DMR_DEBUG)
    dmrDebug_setCommand('c', NULL, NULL);
    dmrDebug_setCommand('m', NULL, NULL);
#endif

    dmrDebug_log(DMR_DBG_INFO, "dmr: receiver stopped");
}

void dmr_configure(const struct dmrConfig *cfg)
{
    bool accessChanged = (cfg->access != config.access)
                      || (cfg->timeslot != config.timeslot);
    bool ccChanged = (cfg->colorCode & 0x0F) != configuredCc;
    config = *cfg;
    configuredCc = config.colorCode & 0x0F;

    /*
     * Another access or timeslot sets the chip up again, and so does another
     * colour code through a repeater, as the downlink is followed on it. The
     * DMR thread does it, as it owns the receiver.
     */
    if (accessChanged || (ccChanged && repeaterMode())) {
        channelChanged = true;
        dmrIrq_wakeWaiter();
        return;
    }

    if (ccChanged == false)
        return;

    C6000.setDmrColorCode(configuredCc);
    dmrDebug_log(DMR_DBG_INFO, "dmr: color code set to %u", configuredCc);
}

void dmr_task()
{
    /*
     * Reception runs on its own thread: this keeps the diagnostics going and
     * wakes the thread for the work it would otherwise only notice on its next
     * event, as the slot clock may have stopped:
     * bringing the receiver back after a transmission, or ending a call whose
     * bursts are gone.
     */
    if (gpio_readPin(DMR_TS_INT) == 0)
        seenLinesLow |= 0x01;
    if (gpio_readPin(DMR_SYS_INT) == 0)
        seenLinesLow |= 0x02;
    if (gpio_readPin(DMR_TX_INT) == 0)
        seenLinesLow |= 0x04;

    if (rxRestoreNeeded || (following && rxOps->expired(getTick()))
        || repeaterSilent())
        dmrIrq_wakeWaiter();

    reportIrqActivity();
}

#endif /* CONFIG_DMR */
