/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The base station side of a TETRA cell for the Linux emulator, in step
 * with it: a scripted switching and management infrastructure.
 *
 * It writes the downlink of a synthetic cell as the baseband a CS7000-PLUS
 * would give the receiver, slot by slot, into the FIFO the emulator reads
 * as /tmp/baseband.raw; the FIFO is kept short, so that the emulator sets
 * the pace. It reads the bursts the emulator sends from its
 * /tmp/tetra_uplink.raw, demodulates them with a receiver of its own, has
 * libtetra's uplink receiver decode them, and answers on the downlink as a
 * cell does: acknowledgements, slot grants, registration, group attachment,
 * calls, permission to talk, short data and its reports.
 *
 * What it is told to start on its own - a group call with speech, a text,
 * an individual call - comes as lines of a command file; what it hears goes
 * as lines to a log. See scripts/tetra_emu_check.py.
 */

#include <fcntl.h>
#include <getopt.h>
#include <signal.h>
#include <unistd.h>

#include <tetra/tetra.h>
#include <tetra/tetra_sds.h>
#include <tetra/tetra_speech.h>
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "DqpskChannel.hpp"
#include "TetraRecords.hpp"
#include "TetraSignal.hpp"

static constexpr uint16_t MCC = 901;
static constexpr uint16_t MNC = 9999;
static constexpr uint8_t COLOUR = 5;
static constexpr uint16_t MAIN_CARRIER = 3700;
static constexpr uint16_t CALL_CARRIER = 3705;
static constexpr uint8_t CALL_SLOT = 2;
static constexpr uint8_t MARKER = 9;
static constexpr uint8_t BAND = 3;        // of the test cell: 300 MHz,
static constexpr uint8_t BAND_OFFSET = 3; // carriers 12.5 kHz up
static constexpr size_t SLOT_BITS = 510;
static constexpr size_t SLOT_SAMPLES = 680;
static constexpr size_t SLOTS = 4;
static constexpr size_t FRAMES = 18;
static constexpr size_t MULTIFRAMES = 60;
static constexpr size_t FIRST_FRAME = 17;  // the cell starts at its slot 1
static constexpr size_t UPLINK_SLOTS = 2;  // uplink after downlink
static constexpr size_t GUARD_BITS = 34;   // of a slot before a burst
static constexpr int FIFO_BYTES = 4096;
static constexpr uint8_t MM_LOCATION = 2;  // U-LOCATION UPDATE DEMAND
static constexpr uint8_t MM_ATTACH = 7;    // U-ATTACH/DETACH GROUP IDENTITY
static constexpr uint8_t MM_GROUP_ACK = 8; // its acknowledgement

// Slots of the uplink, on the air, that stay the call's after it ended
static constexpr size_t CALL_TAIL = 2 * SLOTS;

static constexpr uint8_t LLC_BL_DATA = 1;
static constexpr uint8_t LLC_BL_ACK = 3;
static constexpr uint8_t MAC_CAPACITY_REQUEST = 3;
static constexpr double PI = 3.14159265358979323846;

struct options {
    const char *downlink; ///< FIFO to write the baseband to.
    const char *uplink;   ///< File the emulator writes its bursts to.
    const char *commands; ///< File of commands.
    const char *log;      ///< File to write what happens to.
    double esN0;          ///< Symbol energy over noise density, dB.
    uint32_t issi;        ///< The mobile.
    uint32_t gssi;        ///< Its group.
    unsigned seconds;     ///< Time to run.
};

/**
 * The cell and what it knows of the mobile.
 */
struct swmi {
    explicit swmi(const char *uplink) :
        cell(MCC, MNC, COLOUR, MAIN_CARRIER), uplink(uplink)
    {
    }

    TetraDownlink cell;
    std::unique_ptr<struct tetra_tmo_rx> rx; ///< Uplink receiver.
    struct tetra_speech_ws speechWs;         ///< Speech channel decoder.
    struct options opts;
    FILE *log;
    TetraRecords uplink;   ///< Bursts of the emulator.
    FILE *commands;        ///< Commands.
    std::string line;      ///< Command line not complete yet.
    size_t slot;           ///< Slots of the downlink written.
    size_t callEnded;      ///< Slot the last call ended in.
    size_t speechSlots;    ///< Traffic slots of speech left to send.
    uint32_t ceasedDst;    ///< Who to tell when the speech ends.
    uint16_t callId;       ///< Call in progress, or zero.
    uint16_t nextCall;     ///< Identifier for the next call.
    uint32_t frames;       ///< Speech frames heard.
    uint32_t badFrames;    ///< Of which with bad parity.
    uint32_t bursts;       ///< Bursts heard.
    uint32_t mistimed;     ///< Of which not in their slot.
    uint32_t offFrequency; ///< Of which not on the uplink frequency.
    double worstTiming;    ///< Largest timing error, samples.
    bool talking;          ///< The cell sends speech.
    bool silent;           ///< The cell is off the air.
    bool quit;
};

static void printHelp()
{
    puts("Usage: tetra_swmi [options]");
    puts("  -d <fifo>    FIFO the emulator reads as /tmp/baseband.raw");
    puts("  -u <file>    the emulator's /tmp/tetra_uplink.raw");
    puts("  -c <file>    commands, a line each:");
    puts("                 groupcall <talker> <speech frames>");
    puts("                 ring <caller>");
    puts("                 speech <frames>");
    puts("                 release");
    puts("                 drop (end the call without its release)");
    puts("                 text <sender> <text>");
    puts("                 stats");
    puts("                 quit");
    puts("  -l <file>    log of what the cell hears and does");
    puts("  -i <issi>    the mobile, default 1001");
    puts("  -g <gssi>    its group, default 5000");
    puts("  -e <dB>      Es/N0 of the downlink, default 25");
    puts("  -s <s>       seconds to run, default 300");
    puts("  -h           this help");
}

static void say(struct swmi &s, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static void say(struct swmi &s, const char *format, ...)
{
    va_list args;

    fprintf(s.log, "%7.3f ", s.slot * SLOT_SAMPLES / 48000.0);
    va_start(args, format);
    vfprintf(s.log, format, args);
    va_end(args);
    fputc('\n', s.log);
    fflush(s.log);
}

static void speechFrame(uint8_t *frame, uint32_t seed)
{
    for (size_t i = 0; i < TetraDownlink::SPEECH_BITS; i++) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        frame[i] = seed & 1;
    }
}

/**
 * Queue speech for the traffic slots of the call.
 */
static void sendSpeech(struct swmi &s, const unsigned frames,
                       const uint32_t ceasedDst)
{
    uint8_t frame[TetraDownlink::SPEECH_BITS];
    for (unsigned i = 0; i < frames; i++) {
        speechFrame(frame, 1000 + i);
        s.cell.speech(frame);
    }

    s.cell.traffic(CALL_SLOT, MARKER);
    s.speechSlots = frames / 2;
    s.ceasedDst = ceasedDst;
    s.talking = true;
}

static void endCall(struct swmi &s)
{
    s.cell.traffic(0, 0);
    s.talking = false;
    s.speechSlots = 0;
    s.callId = 0;
    s.callEnded = s.slot;
    say(s, "call ended in slot %zu", s.callEnded);
}

/**
 * What the uplink receiver made of the bursts, and the answers of a cell.
 */
static void onUplink(void *user, const struct tetra_event *ev)
{
    struct swmi &s = *static_cast<struct swmi *>(user);
    TetraDownlink &cell = s.cell;

    switch (ev->type) {
        case TETRA_EV_PDU: {
            const struct tetra_pdu &pdu = ev->u.pdu;
            if (pdu.proto == TETRA_PROTO_LLC) {
                const uint8_t header = pdu.data[0] >> 3;
                if ((header >> 1) == LLC_BL_DATA)
                    cell.linkAck(pdu.addr, header & 1);
                else if ((header >> 1) == LLC_BL_ACK)
                    say(s, "ack %u", header & 1);
            } else if (pdu.proto == TETRA_PROTO_MGMT) {
                if (pdu.type == MAC_CAPACITY_REQUEST)
                    cell.slotGrant(pdu.addr);
            } else if (pdu.proto == TETRA_PROTO_MM) {
                if (pdu.type == MM_LOCATION) {
                    say(s, "location %u", pdu.addr);
                    cell.locationAccept(pdu.addr);
                } else if (pdu.type == MM_ATTACH) {
                    say(s, "attach %u", pdu.addr);
                    cell.groupAck(pdu.addr, false);
                } else if (pdu.type == MM_GROUP_ACK) {
                    say(s, "groupack %u", pdu.addr);
                }
            }
            break;
        }

        case TETRA_EV_CALL: {
            const struct tetra_call &call = ev->u.call;
            switch (call.what) {
                case TETRA_CALL_SETUP:
                    // The call is given its channel and connected at once,
                    // the caller with the permission to talk
                    s.callId = s.nextCall++;
                    say(s, "setup %u to %u %s call %u", call.src_ssi,
                        call.dst_ssi, call.group ? "group" : "unit", s.callId);
                    cell.callProceeding(call.src_ssi, s.callId);
                    cell.assign(CALL_CARRIER, CALL_SLOT, MARKER);
                    cell.connect(call.src_ssi, s.callId, false);
                    cell.traffic(CALL_SLOT, MARKER);
                    break;
                case TETRA_CALL_TX_DEMAND:
                    say(s, "demand %u call %u", call.src_ssi, call.call_id);
                    cell.txGranted(call.src_ssi, call.call_id, call.src_ssi,
                                   true);
                    break;
                case TETRA_CALL_TX_CEASED:
                    say(s, "ceased %u call %u", call.src_ssi, call.call_id);
                    cell.txCeased(call.src_ssi, call.call_id);
                    break;
                case TETRA_CALL_CONNECT:
                    say(s, "answer %u call %u", call.src_ssi, call.call_id);
                    cell.connect(s.opts.issi, call.call_id, true);
                    break;
                case TETRA_CALL_RELEASE:
                    say(s, "disconnect %u call %u", call.src_ssi, call.call_id);
                    cell.release(s.opts.issi, call.call_id);
                    endCall(s);
                    break;
                default:
                    break;
            }
            break;
        }

        case TETRA_EV_SDS: {
            const struct tetra_sds &sds = ev->u.sds;
            struct tetra_sds_text text;
            char utf8[256];

            if (sds.type == TETRA_SDS_STATUS) {
                say(s, "status %u to %u: %u", sds.src_ssi, sds.dst_ssi,
                    sds.status);
            } else if ((tetra_sds_parse_text(&sds, &text) == 0)
                       && (tetra_sds_text_utf8(&text, utf8, sizeof(utf8))
                           >= 0)) {
                say(s, "text %u to %u ref %u: %s", sds.src_ssi, sds.dst_ssi,
                    text.msg_ref, utf8);
                if (text.report_req != 0)
                    cell.sdsReport(sds.src_ssi, sds.dst_ssi, text.msg_ref, 0);
            } else {
                say(s, "sds %u to %u type %d bits %u first %02x%02x%02x%02x",
                    sds.src_ssi, sds.dst_ssi, sds.type, sds.nbits, sds.data[0],
                    sds.data[1], sds.data[2], sds.data[3]);
            }
            break;
        }

        case TETRA_EV_TRAFFIC: {
            struct tetra_speech speech;
            tetra_speech_decode(&s.speechWs, &ev->u.traffic, &speech);
            for (size_t i = 0; i < 2; i++) {
                if (ev->u.traffic.half[i] != TETRA_HALF_TCH)
                    continue;

                s.frames++;
                s.badFrames += speech.bfi[i] ? 1 : 0;
            }
            break;
        }

        default:
            break;
    }
}

/**
 * Root raised cosine pulse of roll-off 0.35.
 *
 * @param t: time in symbols.
 * @return its value, 1 at the top of a raised cosine made of two of them.
 */
static double rootRaisedCosine(const double t)
{
    static constexpr double A = 0.35;

    if (std::fabs(t) < 1e-9)
        return 1.0 - A + (4.0 * A / PI);

    if (std::fabs(std::fabs(t) - (1.0 / (4.0 * A))) < 1e-9) {
        return (A / std::sqrt(2.0))
             * (((1.0 + (2.0 / PI)) * std::sin(PI / (4.0 * A)))
                + ((1.0 - (2.0 / PI)) * std::cos(PI / (4.0 * A))));
    }

    const double x = 4.0 * A * t;
    return (std::sin(PI * t * (1.0 - A)) + (x * std::cos(PI * t * (1.0 + A))))
         / (PI * t * (1.0 - (x * x)));
}

/**
 * Demodulate a burst with a receiver that owes nothing to the firmware:
 * the signal from its frequency and amplitude, a matched filter at the
 * time each symbol is due in the slot, and the phase from symbol to symbol.
 *
 * @param burst: the burst.
 * @param shift: samples the symbols are taken late by.
 * @param bits: its bits, if not null.
 * @return how well the phase steps fit pi/4-DQPSK, 1 at best.
 */
static double demodulate(const TetraRecords::Burst &burst, const double shift,
                         std::vector<uint8_t> *bits)
{
    static constexpr double SYMBOL = 48000.0 / 18000.0; // samples
    static constexpr double SPAN = 4.0;                 // symbols either side
    static constexpr double TOP = 16384.0;

    std::vector<std::complex<double>> signal;
    double phase = 0.0;
    for (size_t i = 0; i < burst.hertz.size(); i++) {
        phase += 2.0 * PI * burst.hertz[i] / 48000.0;
        signal.push_back(std::polar(burst.amplitude[i] / TOP, phase));
    }

    const size_t first = GUARD_BITS / 2;
    const size_t count = static_cast<size_t>(signal.size() / SYMBOL) - first
                       - 2;
    std::complex<double> last(1.0, 0.0);
    double fit = 0.0;
    size_t fitted = 0;
    for (size_t k = 0; k < count; k++) {
        const double at = ((first + k) * SYMBOL) + shift;
        std::complex<double> value(0.0, 0.0);
        const long from = static_cast<long>(std::ceil(at - (SPAN * SYMBOL)));
        const long to = static_cast<long>(std::floor(at + (SPAN * SYMBOL)));
        for (long n = std::max(from, 0L);
             (n <= to) && (n < static_cast<long>(signal.size())); n++)
            value += signal[n] * rootRaisedCosine((at - n) / SYMBOL);

        // Too weak to be a symbol: the burst is over
        if (std::abs(value) < 0.3)
            break;

        const double step = std::arg(value * std::conj(last));
        last = value;
        if (k > 0) {
            fit -= std::cos(4.0 * step);
            fitted++;
        }

        if (bits != nullptr) {
            bits->push_back((step < 0.0) ? 1 : 0);
            bits->push_back((std::fabs(step) > (PI / 2.0)) ? 1 : 0);
        }
    }

    return (fitted > 0) ? (fit / fitted) : 0.0;
}

/**
 * Hear a burst of the emulator: check where it lies, and decode it.
 */
static void hearBurst(struct swmi &s, const TetraRecords::Burst &burst)
{
    static constexpr double STEP = 0.25; // samples, of the timing search
    static constexpr int STEPS = 8;      // either side

    // The slot of the uplink with these numbers nearest to now
    const size_t period = MULTIFRAMES * FRAMES * SLOTS;
    const size_t numbered =
        (((((burst.mn - 1) * FRAMES) + burst.fn - 1) * SLOTS) + burst.tn - 1
         + period - ((FIRST_FRAME - 1) * SLOTS))
        % period;
    size_t index = (s.slot / period) * period + numbered;
    if ((index > s.slot + (period / 2)) && (index >= period))
        index -= period;

    const int64_t expected =
        static_cast<int64_t>((index + UPLINK_SLOTS) * SLOT_SAMPLES);
    const int64_t error = static_cast<int64_t>(burst.start) - expected;

    // Where its symbols are best taken, about the place the slot gives
    double best = 0.0;
    double bestFit = -2.0;
    for (int i = -STEPS; i <= STEPS; i++) {
        const double fit = demodulate(burst, i * STEP, nullptr);
        if (fit > bestFit) {
            bestFit = fit;
            best = i * STEP;
        }
    }

    const double timing = static_cast<double>(error) + best;
    /*
     * The mobile may answer in the call until the release reaches it, as
     * when its own disconnect crossed a message it acknowledges. That is
     * counted at the slot the burst was sent in: when the burst arrives
     * depends on how far ahead of the emulator the downlink is.
     */
    const bool inCall = (s.callId != 0) || (index <= s.callEnded + CALL_TAIL);
    const uint32_t wanted = tetra_uplink_hz(
        tetra_carrier_hz(BAND,
                         (burst.tn == CALL_SLOT) && inCall ? CALL_CARRIER :
                                                             MAIN_CARRIER,
                         BAND_OFFSET),
        BAND, 0, false);

    s.bursts++;
    if (std::fabs(timing) > 1.5)
        s.mistimed++;
    if (burst.frequency != wanted)
        s.offFrequency++;
    if (std::fabs(timing) > std::fabs(s.worstTiming))
        s.worstTiming = timing;

    say(s,
        "burst kind %u slot %u/%u/%u at %u (%+ld) timing %+.2f fit %.2f "
        "on %u Hz, sent in slot %zu heard in %zu%s",
        burst.kind, burst.mn, burst.fn, burst.tn, burst.start,
        static_cast<long>(error), timing, bestFit, burst.frequency, index,
        s.slot, (burst.frequency != wanted) ? " WRONG" : "");

    // The bits in their place in a slot, for libtetra's uplink receiver
    std::vector<uint8_t> bits(GUARD_BITS, 0);
    demodulate(burst, best, &bits);
    bits.resize(std::max(bits.size(), SLOT_BITS), 0);
    tetra_tmo_push_bits(s.rx.get(), bits.data(), bits.size());
}

/**
 * Take what the emulator wrote since the last time.
 */
static void readUplink(struct swmi &s)
{
    std::vector<TetraRecords::Burst> bursts;

    if (s.uplink.read(bursts) == false)
        say(s, "bad record");

    for (const TetraRecords::Burst &burst : bursts)
        hearBurst(s, burst);
}

static void stats(struct swmi &s)
{
    say(s,
        "stats bursts %u mistimed %u offfrequency %u worst %+.2f "
        "frames %u bad %u",
        s.bursts, s.mistimed, s.offFrequency, s.worstTiming, s.frames,
        s.badFrames);
}

/**
 * Do what a line of the command file asks for.
 */
static void command(struct swmi &s, const std::string &line)
{
    char word[32] = "";
    unsigned a = 0;
    unsigned b = 0;
    int used = 0;

    sscanf(line.c_str(), "%31s %u %u%n", word, &a, &b, &used);
    say(s, "command %s", line.c_str());
    if (strcmp(word, "groupcall") == 0) {
        s.callId = s.nextCall++;
        s.cell.setup(s.opts.gssi, a, true, s.callId, CALL_CARRIER, CALL_SLOT,
                     MARKER);
        sendSpeech(s, b, s.opts.gssi);
    } else if (strcmp(word, "ring") == 0) {
        s.callId = s.nextCall++;
        s.cell.setup(s.opts.issi, a, false, s.callId, CALL_CARRIER, CALL_SLOT,
                     MARKER);
    } else if (strcmp(word, "speech") == 0) {
        sendSpeech(s, a, s.opts.issi);
    } else if (strcmp(word, "release") == 0) {
        s.cell.release(s.opts.issi, s.callId);
        s.cell.release(s.opts.gssi, s.callId);
        if ((s.ceasedDst != s.opts.issi) && (s.ceasedDst != s.opts.gssi))
            s.cell.release(s.ceasedDst, s.callId);
        endCall(s);
    } else if (strcmp(word, "drop") == 0) {
        // The traffic ends unannounced, as when the release is lost: what
        // the mobile sends in the call is still on the call's uplink
        s.cell.traffic(0, 0);
        s.talking = false;
        s.speechSlots = 0;
    } else if ((strcmp(word, "text") == 0) || (strcmp(word, "ask") == 0)) {
        // "ask" wants the mobile to report the receipt
        const char *text = strchr(line.c_str() + strlen(word) + 1, ' ');
        s.cell.sdsText(s.opts.issi, a, (text != nullptr) ? text + 1 : "",
                       word[0] == 'a');
    } else if (strcmp(word, "priority") == 0) {
        s.cell.setPriority(static_cast<uint8_t>(a));
    } else if (strcmp(word, "assign") == 0) {
        s.cell.groupAssign(s.opts.issi, a, b != 0);
    } else if (strcmp(word, "callto") == 0) {
        // A call to another group than the mobile's own
        s.callId = s.nextCall++;
        s.cell.setup(a, b, true, s.callId, CALL_CARRIER, CALL_SLOT, MARKER);
        sendSpeech(s, 60, a);
    } else if (strcmp(word, "neighbour") == 0) {
        s.cell.neighbour(s.opts.issi, static_cast<uint16_t>(a));
    } else if (strcmp(word, "silent") == 0) {
        // The cell goes off the air, or comes back
        s.silent = (a != 0);
    } else if (strcmp(word, "stats") == 0) {
        stats(s);
    } else if (strcmp(word, "quit") == 0) {
        s.quit = true;
    }
}

static void readCommands(struct swmi &s)
{
    if (s.commands == nullptr) {
        s.commands = fopen(s.opts.commands, "r");
        if (s.commands == nullptr)
            return;
    }

    int c;
    clearerr(s.commands);
    while ((c = fgetc(s.commands)) != EOF) {
        if (c != '\n') {
            s.line.push_back(static_cast<char>(c));
            continue;
        }

        command(s, s.line);
        s.line.clear();
    }
}

/**
 * The speech of the cell ends when its frames are sent.
 */
static void countSpeech(struct swmi &s)
{
    const size_t tn = (s.slot % SLOTS) + 1;
    const size_t fn = (((s.slot / SLOTS) + FIRST_FRAME - 1) % FRAMES) + 1;

    if ((s.talking == false) || (tn != CALL_SLOT) || (fn == FRAMES))
        return;

    if (s.speechSlots > 0)
        s.speechSlots--;
    if (s.speechSlots > 0)
        return;

    s.talking = false;
    s.cell.txCeased(s.ceasedDst, s.callId);
    say(s, "speech sent");
}

/**
 * The baseband of a slot, from its bits and the nearest ones of the slots
 * around it: the filters of the channel reach no further.
 */
static std::vector<int16_t>
render(const struct swmi &s, const std::deque<std::vector<uint8_t>> &slots)
{
    static constexpr size_t MARGIN_BITS = 96;     // 48 symbols
    static constexpr size_t MARGIN_SAMPLES = 128; // the same

    struct dqpskChannelSetup setup = DqpskChannel::clean();
    setup.esN0 = s.opts.esN0;
    setup.noise = true;
    setup.seed = static_cast<uint32_t>(s.slot + 1);

    std::vector<uint8_t> bits(slots[0].end() - MARGIN_BITS, slots[0].end());
    bits.insert(bits.end(), slots[1].begin(), slots[1].end());
    bits.insert(bits.end(), slots[2].begin(), slots[2].begin() + MARGIN_BITS);

    DqpskChannel channel(setup);
    channel.transmit(bits);
    const std::vector<int16_t> all = channel.samples();

    return std::vector<int16_t>(all.begin() + MARGIN_SAMPLES,
                                all.begin() + MARGIN_SAMPLES + SLOT_SAMPLES);
}

static int run(struct swmi &s)
{
    signal(SIGPIPE, SIG_IGN);

    // The emulator opens its end when the TETRA mode starts to receive
    const int fifo = open(s.opts.downlink, O_WRONLY);
    if (fifo < 0) {
        puts("Error: cannot open the downlink FIFO");
        return -1;
    }
    fcntl(fifo, F_SETPIPE_SZ, FIFO_BYTES);
    say(s, "emulator listening");

    // Three slots at a time: the one written, between its neighbours
    std::deque<std::vector<uint8_t>> slots;
    slots.push_back(std::vector<uint8_t>(SLOT_BITS, 0));
    for (size_t i = 0; i < 2; i++) {
        s.cell.run(1);
        slots.push_back(s.cell.take());
    }

    const size_t limit = (s.opts.seconds * 48000ull) / SLOT_SAMPLES;
    while ((s.quit == false) && (s.slot < limit)) {
        std::vector<int16_t> samples = render(s, slots);
        if (s.silent)
            std::fill(samples.begin(), samples.end(), 0);
        const char *data = reinterpret_cast<const char *>(samples.data());
        size_t left = samples.size() * sizeof(int16_t);
        while (left > 0) {
            const ssize_t n = write(fifo, data, left);
            if (n <= 0) {
                say(s, "emulator gone");
                stats(s);
                close(fifo);
                return 0;
            }
            data += n;
            left -= static_cast<size_t>(n);
        }

        countSpeech(s);
        s.slot++;
        readUplink(s);
        readCommands(s);

        s.cell.run(1);
        slots.pop_front();
        slots.push_back(s.cell.take());
    }

    stats(s);
    close(fifo);
    return 0;
}

int main(int argc, char *argv[])
{
    struct options opts = { nullptr, nullptr, nullptr, nullptr,
                            25.0,    1001,    5000,    300 };

    int opt;
    while ((opt = getopt(argc, argv, "d:u:c:l:i:g:e:s:h")) != -1) {
        switch (opt) {
            case 'd':
                opts.downlink = optarg;
                break;
            case 'u':
                opts.uplink = optarg;
                break;
            case 'c':
                opts.commands = optarg;
                break;
            case 'l':
                opts.log = optarg;
                break;
            case 'i':
                opts.issi = static_cast<uint32_t>(atol(optarg));
                break;
            case 'g':
                opts.gssi = static_cast<uint32_t>(atol(optarg));
                break;
            case 'e':
                opts.esN0 = atof(optarg);
                break;
            case 's':
                opts.seconds = static_cast<unsigned>(atoi(optarg));
                break;
            case 'h':
                printHelp();
                return 0;
            default:
                printHelp();
                return -1;
        }
    }

    if ((opts.downlink == nullptr) || (opts.uplink == nullptr)
        || (opts.commands == nullptr) || (opts.log == nullptr)) {
        puts("Error: -d, -u, -c and -l are needed");
        printHelp();
        return -1;
    }

    auto s = std::make_unique<struct swmi>(opts.uplink);
    s->opts = opts;
    s->silent = false;
    s->log = fopen(s->opts.log, "w");
    if (s->log == nullptr) {
        puts("Error: cannot write the log");
        return -1;
    }

    struct tetra_rx_config cfg = {};
    cfg.cb = onUplink;
    cfg.user = s.get();
    cfg.promiscuous = true;
    s->rx = std::make_unique<struct tetra_tmo_rx>();
    tetra_tmo_init(s->rx.get(), &cfg);
    tetra_tmo_set_uplink_cell(s->rx.get(), MCC, MNC, COLOUR);

    // What is for the mobile alone goes in the acknowledged service
    s->cell.setAcknowledged(s->opts.issi);
    s->commands = nullptr;
    s->slot = 0;
    s->callEnded = 0;
    s->speechSlots = 0;
    s->ceasedDst = 0;
    s->callId = 0;
    s->nextCall = 100;
    s->frames = 0;
    s->badFrames = 0;
    s->bursts = 0;
    s->mistimed = 0;
    s->offFrequency = 0;
    s->worstTiming = 0.0;
    s->talking = false;
    s->quit = false;

    const int ret = run(*s);
    fclose(s->log);
    return ret;
}
