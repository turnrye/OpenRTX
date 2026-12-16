/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PEER_UINODE_H
#define PEER_UINODE_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "Groups.hpp"
#include "Node.hpp"
#include <array>

namespace peer
{

/**
 * A processor showing a user interface: it mirrors the radio's state. The UI
 * keeps writing its own copy of the state; sync() proposes what changed and
 * brings in what the radio sent. A field the UI changed and the radio has
 * not confirmed yet keeps the UI's value, so a fast dial does not jump back
 * when the echo of an older step arrives.
 */
class UiNode : public Node
{
public:
    /**
     * Constructor.
     *
     * @param links: the link to the radio, kept by the caller.
     * @param nLinks: number of links, one.
     * @param target: the target's hooks, kept by the caller.
     * @param st: the UI's state.
     */
    UiNode(const struct peerLink *links, const size_t nLinks,
           const struct peerTarget *target, state_t &st);

    /**
     * Destructor.
     */
    ~UiNode() override;

    /**
     * Apply what the radio sent to the state, then propose what the UI
     * changed. Called by the UI thread, holding the state's mutex.
     */
    void sync();

    /**
     * @return true once every group arrived since the link came up.
     */
    bool synced();

#ifdef CONFIG_DUAL_RX
    /**
     * Select the other tuner. The next sync swaps the tuners in the state at
     * once, so the screen shows it without waiting for the radio, and
     * proposes only the selection; the radio swaps its own and sends the
     * tuners back whole. Called by the UI thread, holding the state's mutex.
     */
    void selectOtherTuner();
#endif

    /**
     * Read or write the radio's storage and wait for the answer, running the
     * link meanwhile. Called from any thread but the peer thread.
     *
     * @param write: true to write.
     * @param kind: peerStoreKind.
     * @param index: record index, or offset in the settings area.
     * @param data: what to write, or filled with what was read.
     * @param len: bytes to write or room in data; set to the bytes read.
     * @param timeout: longest wait, in milliseconds.
     * @return zero or a negative errno code.
     */
    int store(const bool write, const uint8_t kind, const uint32_t index,
              uint8_t *data, size_t *len, const unsigned timeout);

    /**
     * Get the radio's storage state, as last received.
     *
     * @param gen: filled with the codeplug generation, may be NULL.
     * @return the state, 0xFF if none arrived.
     */
    uint8_t storeState(uint16_t *gen);

protected:
    void onState(LinkState &l, const StateMsg &msg,
                 const long long now) override;
    void onStore(LinkState &l, const StoreMsg &msg) override;
    void onLinkUp(LinkState &l, const HelloAck *ack) override;
    void onLinkDown(LinkState &l) override;
    int nextRoleFrame(LinkState &l, const int priority, uint8_t &port,
                      uint8_t *buf, const long long now) override;

private:
    /**
     * The UI's view of one group.
     */
    struct Mirror {
        GroupData shadow;                 ///< What the radio has or will have
        GroupData seen;                   ///< The state as the last sync left
        GroupData incoming;               ///< Received, for the state
        std::array<uint32_t, 32> pending; ///< Own proposal not echoed, by field
        uint32_t incomingFields;          ///< Fields of incoming
        uint32_t proposeFields;           ///< Fields to propose
        uint32_t version;                 ///< Last version received
        bool seenSynced;                  ///< seen holds the radio's state
    };

    /**
     * A storage request and its answer.
     */
    struct Request {
        std::array<uint8_t, PEER_STORE_DATA_MAX> data; ///< Answer's data
        size_t len;                                    ///< Bytes of data
        uint32_t index;                                ///< Record or offset
        int status;   ///< Answer, as an errno code
        uint8_t kind; ///< peerStoreKind
        bool waiting; ///< A thread waits for it
        bool done;    ///< The answer arrived
    };

    void reset();
    void take(const Group g, const GroupData &fields, const uint32_t origin,
              const uint32_t seq, const bool full);
    void onRefused(const StateMsg &msg);
#ifdef CONFIG_DUAL_RX
    bool swapTuners();
    bool selecting() const;
#endif

    std::array<Mirror, GROUP_COUNT> mirror; ///< One per group
    Request req;                            ///< The storage request
    StateMsg out;                           ///< A message being built
    StoreMsg storeOut;                      ///< A storage message being built
    GroupData tmp;                          ///< A group being compared
    GroupData rxGroup;                      ///< A group received
    state_t &st;                            ///< The UI's state
    uint32_t origin;                        ///< This UI, as the radio names it
    uint32_t radioEpoch;                    ///< The radio's boot
    uint32_t seq;                           ///< Last proposal sequence
    uint16_t storeGen;                      ///< Codeplug generation
    uint8_t storeSt;                        ///< Storage state
    uint8_t fullSeen;                       ///< Groups received whole
    bool epochKnown;                        ///< A hello answer arrived
    bool syncRequest;                       ///< Ask for the versions held
#ifdef CONFIG_DUAL_RX
    bool swapWanted; ///< The UI selected the other tuner, not yet swapped
#endif
};

} // namespace peer

#endif // PEER_UINODE_H
