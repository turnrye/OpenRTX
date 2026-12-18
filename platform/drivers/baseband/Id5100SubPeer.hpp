/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit: the SUB CPU running OpenRTX, core/peer's RF processor
 * (ROLE_RF). The main masters the Synth and Routing groups and the
 * reference trims; the SUB mirrors them onto its pins and reports the
 * version it applied, its PA rails and what it refused. Two backends feed
 * from one RF plan, the SUB register image (SubRegs) the radio driver
 * builds: the stock SUB takes it as register frames, a peer SUB as groups
 * (rfPlanFromRegs()).
 *
 * Pure logic over a chardev, with time given: the RX610 runs it on the SUB
 * line in a thread of its own (Id5100SubWire.cpp), tests on a computer.
 */
#ifndef ID5100_SUBPEER_HPP
#define ID5100_SUBPEER_HPP

#include "Id5100Sub.hpp"
#include "core/rtxlink/Link.hpp"
#include "peer.pb.h"
#include <cstddef>
#include <cstdint>
#include <pthread.h>

namespace id5100
{

/**
 * The groups of a SUB register image: registers 0x00-0x17 and 0x1E bit 0 are
 * the Synth group, 0x18-0x1B the Routing group bit for bit, 0x1C/0x1D the
 * trims. A parked receiver (1 GHz) is sent as 0.
 *
 * @param regs: the image.
 * @param synth: filled, every field present.
 * @param routing: filled, every field present.
 * @param refc: the trims, band A then B.
 */
void rfPlanFromRegs(const SubRegs &regs, Synth &synth, Routing &routing,
                    uint8_t refc[2]);

class SubPeer
{
public:
    /** Longest payload on the SUB link: the SUB's pruned schema's. */
    static constexpr size_t PAYLOAD = 96;
    static constexpr long long LINK_DOWN_MS = 2000; ///< Silence: down
    static constexpr long long RESYNC_MS = 5000;    ///< Groups whole again

    /**
     * @param dev: the SUB line.
     * @param epoch: a number different at every boot.
     */
    SubPeer(const struct chardev *dev, uint32_t epoch);

    /**
     * Take a new plan; a change bumps the version and goes as a delta.
     * Any thread.
     */
    void setPlan(const SubRegs &regs);

    /**
     * Read what the SUB sent and send what is due. The SUB line's thread.
     *
     * @param now: current time, in milliseconds.
     */
    void task(long long now);

    /** @return true while the SUB answers. */
    bool linkUp();

    /** @return the version of the plan last set. */
    uint32_t version();

    /** @return the version the SUB reports on its pins. */
    uint32_t applied();

    /** @return the SUB's PA rails: 0 off, 1 VHF, 2 UHF. */
    uint8_t rails();

    /** @return the SUB's refusals, rf_node.h enum rfFault. */
    uint8_t fault();

    /** Copy the firmware the SUB named in its hello (24 characters). */
    void firmware(char *out, size_t len);

    /** @return frames dropped by this end's decoder. */
    uint32_t dropped()
    {
        return link.dropped();
    }

private:
    static void onFrame(void *ctx, uint8_t port, const uint8_t *payload,
                        size_t len, long long now);
    void frame(uint8_t port, const uint8_t *payload, size_t len, long long now);
    bool sendMsg(uint8_t port, const pb_msgdesc_t *fields, const void *msg);
    bool sendState(bool full, bool synth);

    pthread_mutex_t mutex;
    rtxlink::Service service;
    uint8_t rxBuf[rtxlink::FrameCodec::frameSize(PAYLOAD)];
    uint8_t txBuf[rtxlink::FrameCodec::frameSize(PAYLOAD)];
    uint8_t scratch[PAYLOAD];
    rtxlink::Link link;
    Synth synth = Synth_init_zero;       ///< The plan
    Routing routing = Routing_init_zero; ///< The plan
    Synth sentSynth = Synth_init_zero;   ///< As the SUB holds it
    Routing sentRouting = Routing_init_zero;
    StateMsg msg = StateMsg_init_zero;   ///< Being built
    uint8_t refc[2] = { 0, 0 };
    uint8_t sentRefc[2] = { 0, 0 };
    uint32_t epoch;
    uint32_t ver = 1;
    uint32_t rxApplied = 0;
    uint8_t rxRails = 0;
    uint8_t rxFault = 0;
    char subFirmware[25] = "";
    long long lastRx = 0;
    long long fullAt = 0;
    bool up = false;
    bool havePlan = false;
    bool dirty = false; ///< The plan changed since the last delta
    bool fullDue = false;
    bool ackDue = false;
    bool pongDue = false;
    bool refcDue = false;
};

} // namespace id5100

#endif // ID5100_SUBPEER_HPP
