/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Fakes behind the DMR driver harness: the chip on its bus, the interrupt
 * lines, the payload bus, the audio, the debug log and time; and the layer
 * above the driver, which takes its bursts with the DMR receiver as the
 * operating mode does.
 */

#include <map>
#include <algorithm>
#include <vector>
#include "harness.h"
#include "hwconfig.h"
#include "peripherals/spi.h"
#include "peripherals/gpio.h"
#include "interfaces/delays.h"
#include "core/dmr_debug.h"
#include "interfaces/dmr.h"
#include "drivers/baseband/dmrIrq.h"
#include "drivers/baseband/dmrPayload.h"
#include "core/dmr_audio.h"
#include "protocols/DMR/LinkControl.h"
#include "protocols/DMR/Receiver.h"
#include "protocols/DMR/VoiceFrame.h"
#include <pthread.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <atomic>
#include <mutex>
#include <condition_variable>

using namespace harness;

/* ---------------------------------------------------------------- time */

static std::atomic<long long> clockMs{ 0 };

long long getTick()
{
    return clockMs.load();
}

void delayUs(unsigned int useconds)
{
    (void)useconds;
}

void delayMs(unsigned int mseconds)
{
    clockMs += mseconds;
}

void sleepFor(unsigned int seconds, unsigned int mseconds)
{
    clockMs += seconds * 1000 + mseconds;
    sched_yield();
}

/* ---------------------------------------------------------------- gpio */

static bool fakeGpioRead(const struct gpioDev *dev, const uint8_t pin)
{
    (void)dev;
    (void)pin;
    return true;
}
static void fakeGpioSet(const struct gpioDev *dev, const uint8_t pin)
{
    (void)dev;
    (void)pin;
}
static void fakeGpioClear(const struct gpioDev *dev, const uint8_t pin)
{
    (void)dev;
    (void)pin;
}
static int fakeGpioMode(const struct gpioDev *dev, const uint8_t pin,
                        const uint16_t mode)
{
    (void)dev;
    (void)pin;
    (void)mode;
    return 0;
}

static const struct gpioApi fakeGpioApi = { fakeGpioMode, fakeGpioSet,
                                            fakeGpioClear, fakeGpioRead };
static const struct gpioDev fakeGpioDev = { &fakeGpioApi, NULL };

/* Pin setup only happens in the chip bring-up, which no scenario runs. */
extern "C" void gpio_setMode(const void *port, const uint8_t pin,
                             const uint16_t mode)
{
    (void)port;
    (void)pin;
    (void)mode;
}

extern "C" void gpio_setPin(const void *port, const uint8_t pin)
{
    (void)port;
    (void)pin;
}

extern "C" void gpio_clearPin(const void *port, const uint8_t pin)
{
    (void)port;
    (void)pin;
}

extern "C" uint8_t gpio_readPin(const void *port, const uint8_t pin)
{
    (void)port;
    (void)pin;
    return 1; // Interrupt lines idle high
}

/* ---------------------------------------------------------------- chip */

static std::mutex chipMutex;
static uint8_t regs[8][1024];
static std::vector<Write> writeLog;

/*
 * A transaction is a command, page and address, then data, the address
 * counting up with every byte. The chip class sends the command and the data
 * in one transfer for register accesses, and in two for page reads: the
 * second has no transmit buffer and continues where the command left off.
 */
static uint8_t curPage;
static uint16_t curAddr;
static bool curRead;

static int chipTransfer(const struct spiDevice *dev, const void *txBuf,
                        void *rxBuf, const size_t size)
{
    (void)dev;
    const uint8_t *tx = (const uint8_t *)txBuf;
    uint8_t *rx = (uint8_t *)rxBuf;
    std::lock_guard<std::mutex> lk(chipMutex);

    size_t first = 0;
    if (tx != NULL) {
        if (size < 2)
            return 0;
        curRead = (tx[0] & 0x80) != 0;
        bool ext = (tx[0] & 0x40) != 0;
        curPage = tx[0] & 0x0F;
        curAddr = tx[1];
        first = 2;
        if (ext && (size >= 3)) {
            curAddr = tx[1] | ((tx[2] & 0x07) << 8);
            first = 3;
        }
    }

    for (size_t i = first; i < size; i++) {
        uint16_t a = curAddr & 0x3FF;
        curAddr += 1;
        if (curRead || (tx == NULL)) {
            if (rx != NULL)
                rx[i] = regs[curPage & 7][a];
        } else {
            uint8_t v = tx[i];
            /* Writing a flag's bit to 0x83 acknowledges it in 0x82. */
            if ((curPage == 4) && (a == 0x83))
                regs[4][0x82] &= ~v;
            else
                regs[curPage & 7][a] = v;
            writeLog.push_back({ curPage, a, v, clockMs.load() });
        }
    }

    return 0;
}

static pthread_mutex_t chipBusMutex = PTHREAD_MUTEX_INITIALIZER;
static const struct spiDevice chipSpi = { chipTransfer, NULL, &chipBusMutex };
HR_C6000 C6000(&chipSpi, { &fakeGpioDev, 0 });

void harness::setReg(uint8_t page, uint16_t addr, uint8_t value)
{
    std::lock_guard<std::mutex> lk(chipMutex);
    regs[page & 7][addr & 0x3FF] = value;
}

uint8_t harness::getReg(uint8_t page, uint16_t addr)
{
    std::lock_guard<std::mutex> lk(chipMutex);
    return regs[page & 7][addr & 0x3FF];
}

void harness::raiseFlags(uint8_t flags)
{
    std::lock_guard<std::mutex> lk(chipMutex);
    regs[4][0x82] |= flags;
}

void harness::setLinkControl(const std::vector<uint8_t> &lc)
{
    std::lock_guard<std::mutex> lk(chipMutex);
    for (size_t i = 0; i < lc.size() && i < 12; i++)
        regs[2][i] = lc[i];
}

void harness::setDataPage(const std::vector<uint8_t> &data)
{
    std::lock_guard<std::mutex> lk(chipMutex);
    for (size_t i = 0; i < data.size() && i < 24; i++)
        regs[2][i] = data[i];
}

void harness::setPayload(const std::vector<uint8_t> &payload)
{
    std::lock_guard<std::mutex> lk(chipMutex);
    for (size_t i = 0; i < payload.size() && i < 27; i++)
        regs[2][0x66 + i] = payload[i];
}

void harness::setRepeaterPayload(uint8_t block,
                                 const std::vector<uint8_t> &payload,
                                 bool voiceSync)
{
    static const uint8_t sync[6] = { 0x75, 0x5F, 0xD7, 0xDF, 0x75, 0xF7 };
    uint16_t base = (block == 0) ? 0x30 : 0x60;

    std::lock_guard<std::mutex> lk(chipMutex);
    for (size_t i = 0; i < 6; i++)
        regs[2][base + 3 + i] = voiceSync ? sync[i] : 0x00;
    for (size_t i = 0; i < payload.size() && i < 27; i++)
        regs[2][base + 9 + i] = payload[i];
}

std::vector<Write> harness::writes()
{
    std::lock_guard<std::mutex> lk(chipMutex);
    return writeLog;
}

std::vector<Write> harness::writes(uint8_t page, uint16_t addr)
{
    std::vector<Write> out;
    for (const auto &w : writes())
        if ((w.page == page) && (w.addr == addr))
            out.push_back(w);
    return out;
}

void harness::clearWrites()
{
    std::lock_guard<std::mutex> lk(chipMutex);
    writeLog.clear();
}

/* ---------------------------------------------------------------- irq */

static std::mutex irqMutex;
static std::condition_variable irqCond;
static uint32_t pendingEvents;
static bool waiting; // Driver thread blocked waiting
static struct dmrIrqCounters counters;

extern "C" {

void dmrIrq_init()
{
}
void dmrIrq_terminate()
{
}
void dmrIrq_getCounters(struct dmrIrqCounters *c)
{
    *c = counters;
}
void dmrIrq_clearCounters()
{
    memset(&counters, 0, sizeof(counters));
}
void dmrIrq_feedWatchdog()
{
}
bool dmrIrq_stormDetected()
{
    return false;
}

uint32_t dmrIrq_waitEvents()
{
    std::unique_lock<std::mutex> lk(irqMutex);
    waiting = true;
    irqCond.notify_all();
    irqCond.wait(lk, [] { return pendingEvents != 0; });
    waiting = false;
    uint32_t ev = pendingEvents;
    pendingEvents = 0;
    return ev;
}

uint32_t dmrIrq_takeEvents()
{
    std::lock_guard<std::mutex> lk(irqMutex);
    uint32_t ev = pendingEvents;
    pendingEvents = 0;
    return ev;
}

void dmrIrq_wakeWaiter()
{
    std::lock_guard<std::mutex> lk(irqMutex);
    pendingEvents |= DMR_IRQ_EVENT_WAKE;
    irqCond.notify_all();
}
}

static void post(uint32_t ev)
{
    std::lock_guard<std::mutex> lk(irqMutex);
    pendingEvents |= ev;
    irqCond.notify_all();
}

void harness::waitIdle()
{
    std::unique_lock<std::mutex> lk(irqMutex);
    irqCond.wait(lk, [] { return waiting && (pendingEvents == 0); });
}

void harness::timeslot()
{
    timeslot(1);
}

/*
 * The slot action in force after each slot boundary, register 0x41 once the
 * driver has handled the boundary. Written at a boundary, it applies to the
 * slot after the one starting there: the bench showed the chip receiving the
 * slot two boundaries on.
 */
static std::map<uint32_t, uint8_t> slotActionAt;

void harness::timeslot(int count)
{
    counters.timeslot += count;
    post(DMR_IRQ_EVENT_TIMESLOT);
    waitIdle();

    std::lock_guard<std::mutex> lk(chipMutex);
    slotActionAt[counters.timeslot] = regs[4][0x41];
}

void harness::slot(uint8_t status, uint8_t colorCode)
{
    /*
     * The slot ending at this boundary started at the previous one, and its
     * action was written at the boundary before that. With 0x41 = 0x00 the
     * chip did not receive it and its status register still holds what the
     * slot before left there.
     */
    {
        std::lock_guard<std::mutex> lk(chipMutex);
        auto it = slotActionAt.find(counters.timeslot - 1);
        bool silenced = (it != slotActionAt.end()) && (it->second == 0x00);
        if (silenced == false) {
            regs[4][0x51] = status;
            regs[4][0x52] = colorCode << 4;
        }
    }

    timeslot();
}

void harness::downlinkSlot(uint8_t status, uint8_t colorCode, uint8_t tc,
                           bool repeater)
{
    {
        std::lock_guard<std::mutex> lk(chipMutex);
        auto it = slotActionAt.find(counters.timeslot - 1);
        bool silenced = (it != slotActionAt.end()) && (it->second == 0x00);
        if (silenced == false) {
            regs[4][0x51] = status;
            regs[4][0x52] = (colorCode << 4) | ((tc & 1) << 2);
        }
        regs[4][0x5F] = repeater ? 0xC1 : 0xC0;
    }

    timeslot();
}

void harness::system()
{
    counters.system += 1;
    post(DMR_IRQ_EVENT_SYSTEM);
    waitIdle();
}

/* ---------------------------------------------------------------- payload bus */

static std::vector<std::vector<uint8_t>> payloadLog;

extern "C" {
void dmrPayload_init()
{
}
void dmrPayload_terminate()
{
}
void dmrPayload_write(const uint8_t *payload)
{
    std::lock_guard<std::mutex> lk(chipMutex);
    payloadLog.push_back(std::vector<uint8_t>(payload, payload + 27));
}
}

std::vector<std::vector<uint8_t>> harness::payloadsWritten()
{
    std::lock_guard<std::mutex> lk(chipMutex);
    return payloadLog;
}

/* ---------------------------------------------------------------- audio */

static std::atomic<int> framesPushed{ 0 };
static std::mutex frameMutex;
static std::vector<uint8_t> lastFrame;

extern "C" {
void dmrAudio_pushFrame(const uint8_t *frame)
{
    std::lock_guard<std::mutex> lk(frameMutex);
    lastFrame.assign(frame, frame + 9);
    framesPushed++;
}
bool dmrAudio_popFrame(uint8_t *frame)
{
    (void)frame;
    return false;
}
}

int harness::audioFramesPushed()
{
    return framesPushed;
}

std::vector<uint8_t> harness::lastFramePushed()
{
    std::lock_guard<std::mutex> lk(frameMutex);
    return lastFrame;
}

/* ---------------------------------------------------------------- debug log */

static std::mutex logMutex;
static std::vector<std::string> lines;

extern "C" {
void dmrDebug_init()
{
}
void dmrDebug_terminate()
{
}
void dmrDebug_task()
{
}
void dmrDebug_enableChannels(const uint8_t channels, const bool enable)
{
    (void)channels;
    (void)enable;
}
bool dmrDebug_channelEnabled(const enum dmrDebugChannel channel)
{
    (void)channel;
    return false;
}
int dmrDebug_setCommand(const char key, dmrDebugCommand command,
                        const char *help)
{
    (void)key;
    (void)command;
    (void)help;
    return 0;
}
void dmr_codec_selfTest(void)
{
}
void dmrDebug_record(const enum dmrDebugChannel channel, const char *tag,
                     const void *data, const size_t len)
{
    (void)channel;
    (void)tag;
    (void)data;
    (void)len;
}
void dmrDebug_log(const enum dmrDebugChannel channel, const char *fmt, ...)
{
    (void)channel;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> lk(logMutex);
    lines.push_back(buf);
}
}

std::vector<std::string> harness::logLines()
{
    std::lock_guard<std::mutex> lk(logMutex);
    return lines;
}

/* ---------------------------------------------------------------- receiver */

/*
 * The layer above the driver, as the operating mode runs it: the receiver on
 * the driver's thread, its call read by the scenario.
 */
static std::mutex rxMutex;
static struct dmrReceiver receiver;
static std::vector<struct dmrBurst> taken; // Every burst handed up

static enum dmrRxAction takeBurst(const struct dmrBurst *burst)
{
    std::lock_guard<std::mutex> lk(rxMutex);
    taken.push_back(*burst);
    return dmrRx_takeBurst(&receiver, burst, getTick());
}

std::vector<struct dmrBurst> harness::burstsTaken()
{
    std::lock_guard<std::mutex> lk(rxMutex);
    return taken;
}

static void playVoice(const uint8_t *payload)
{
    for (size_t f = 0; f < DMR_BURST_VOICE_FRAMES; f++)
        dmrAudio_pushFrame(&payload[f * DMR_VOICE_FRAME_LENGTH]);
}

static void callEnded(const enum dmrCallEnd reason)
{
    std::lock_guard<std::mutex> lk(rxMutex);
    dmrRx_endCall(&receiver, reason);
}

static bool callExpired(const long long now)
{
    std::lock_guard<std::mutex> lk(rxMutex);
    return dmrRx_expired(&receiver, now);
}

static const struct dmr_rx_ops RX_OPS = {
    takeBurst,
    playVoice,
    callEnded,
    callExpired,
};

/*
 * What the layer above sends in the superframes of a transmission: the call's
 * link control, unless a scenario hands the link controls to take turns.
 */
static std::mutex txMutex;
static uint8_t callLc[DMR_LC_LENGTH];
static std::vector<std::vector<uint8_t>> rotation;
static size_t superframes; // Superframe link controls asked for

static void superframeLc(uint8_t *lc)
{
    std::lock_guard<std::mutex> lk(txMutex);
    if (rotation.empty())
        memcpy(lc, callLc, DMR_BURST_LC_LENGTH);
    else
        memcpy(lc, rotation[superframes % rotation.size()].data(),
               DMR_BURST_LC_LENGTH);
    superframes++;
}

static const struct dmr_tx_ops TX_OPS = {
    superframeLc,
};

void harness::superframeLcs(const std::vector<std::vector<uint8_t>> &lcs)
{
    std::lock_guard<std::mutex> lk(txMutex);
    rotation = lcs;
}

int harness::superframesAsked()
{
    std::lock_guard<std::mutex> lk(txMutex);
    return superframes;
}

/* ---------------------------------------------------------------- control */

/*
 * With DMR_HARNESS_TRACE set to a file name, every write the driver makes to
 * the chip and the payload bus, and every log line, is appended to it, one per
 * line, scenario by scenario: a refactor of the driver can then be checked to
 * leave its behaviour exactly as it was.
 */
void harness::trace()
{
    const char *path = getenv("DMR_HARNESS_TRACE");
    if (path == NULL)
        return;

    FILE *f = fopen(path, "a");
    if (f == NULL)
        return;

    std::lock_guard<std::mutex> lk(chipMutex);
    fprintf(f, "--- scenario\n");
    for (const auto &w : writeLog)
        fprintf(f, "w %lld %u %03X %02X\n", w.tick, w.page, w.addr, w.value);
    for (const auto &p : payloadLog) {
        fprintf(f, "p");
        for (uint8_t b : p)
            fprintf(f, " %02X", b);
        fprintf(f, "\n");
    }
    {
        std::lock_guard<std::mutex> lk2(logMutex);
        for (const auto &l : lines)
            fprintf(f, "l %s\n", l.c_str());
    }
    fclose(f);
}

void harness::reset()
{
    {
        std::lock_guard<std::mutex> lk(chipMutex);
        memset(regs, 0, sizeof(regs));
        writeLog.clear();
        payloadLog.clear();
        slotActionAt.clear();
    }
    {
        std::lock_guard<std::mutex> lk(logMutex);
        lines.clear();
    }
    {
        std::lock_guard<std::mutex> lk(txMutex);
        rotation.clear();
        superframes = 0;
    }
    clockMs = 0;
    framesPushed = 0;
    {
        std::lock_guard<std::mutex> lk(frameMutex);
        lastFrame.clear();
    }
    memset(&counters, 0, sizeof(counters));
    pendingEvents = 0;
}

static struct dmrConfig harnessConfig;
static struct dmrRxFilter harnessFilter;

/* Start the receiver taking every call, then the driver. */
static void startDriver()
{
    harnessFilter = {};
    harnessFilter.promiscuous = true;
    dmrRx_reset(&receiver, &harnessFilter);
    taken.clear();
    dmr_init(&harnessConfig, &RX_OPS);
    waitIdle();
}

void harness::start(uint8_t colorCode)
{
    harnessConfig = {};
    harnessConfig.access = DMR_ACCESS_DIRECT;
    harnessConfig.colorCode = colorCode;
    harnessConfig.timeslot = 1;
    startDriver();
}

void harness::startRepeater(uint8_t colorCode, uint8_t timeslot)
{
    harnessConfig = {};
    harnessConfig.access = DMR_ACCESS_REPEATER;
    harnessConfig.colorCode = colorCode;
    harnessConfig.timeslot = timeslot;
    startDriver();
}

void harness::configure(bool repeater, uint8_t timeslot, uint8_t colorCode)
{
    harnessConfig.access = repeater ? DMR_ACCESS_REPEATER : DMR_ACCESS_DIRECT;
    harnessConfig.timeslot = timeslot;
    harnessConfig.colorCode = colorCode;
    dmr_configure(&harnessConfig);
    waitIdle();
}

void harness::listen(bool promiscuous, uint32_t ownId, uint32_t talkgroup)
{
    harnessFilter.promiscuous = promiscuous;
    harnessFilter.ownId = ownId;
    harnessFilter.talkgroup = talkgroup;
    {
        std::lock_guard<std::mutex> lk(rxMutex);
        dmrRx_setFilter(&receiver, &harnessFilter);
    }

    harnessConfig.ownId = ownId;
    dmr_configure(&harnessConfig);
    waitIdle();
}

void harness::stop()
{
    dmr_terminate();
}

long long harness::now()
{
    return clockMs;
}
void harness::advance(long long ms)
{
    clockMs += ms;
}
void harness::setTime(long long ms)
{
    long long c = clockMs;
    if (ms > c)
        clockMs = ms;
}

RxState harness::poll()
{
    dmr_task();

    std::lock_guard<std::mutex> lk(rxMutex);
    const struct dmrRxCall &rx = receiver.call;
    return { rx.call.srcId,     rx.call.dstId,     rx.colorCode,
             rx.call.groupCall, rx.call.encrypted, rx.active };
}

void harness::keyUp(bool group, uint32_t dst, uint32_t src)
{
    harnessConfig.ownId = src;
    dmr_configure(&harnessConfig);
    dmr_buildVoiceLc(callLc, group, dst, src);
    dmr_startTx(callLc, &TX_OPS);
    waitIdle();
}

void harness::unkey()
{
    dmr_stopTx();
}

enum dmrTxReadiness harness::txReadiness()
{
    return dmr_txReadiness();
}

void harness::startWakeup(uint32_t src)
{
    harnessConfig.ownId = src;
    dmr_configure(&harnessConfig);
    uint8_t csbk[DMR_CSBK_LENGTH];
    dmr_buildWakeupCsbk(csbk, src);
    dmr_startWakeup(csbk);
    waitIdle();
}

void harness::sendCsbk(const std::vector<uint8_t> &csbk)
{
    dmr_sendCsbk(csbk.data());
    waitIdle();
}

static std::vector<struct dmrDataBurst> dataBursts; // Kept while sent

int harness::sendData(
    const std::vector<std::pair<uint8_t, std::vector<uint8_t>>> &b)
{
    dataBursts.assign(b.size(), dmrDataBurst{});
    for (size_t i = 0; i < b.size(); i++) {
        dataBursts[i].dataType = b[i].first;
        std::copy(b[i].second.begin(), b[i].second.end(), dataBursts[i].octets);
    }

    int ret = dmr_sendData(dataBursts.data(), dataBursts.size());
    waitIdle();
    return ret;
}

bool harness::txActive()
{
    return dmr_txActive();
}

void harness::txTask()
{
    dmr_txTask();
}

void harness::burst(uint8_t status, uint8_t colorCode, uint8_t flags)
{
    setReg(4, 0x51, status);
    setReg(4, 0x52, colorCode << 4);
    raiseFlags(flags);
    system();
}
