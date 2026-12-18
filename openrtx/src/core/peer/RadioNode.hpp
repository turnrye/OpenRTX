/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PEER_RADIONODE_H
#define PEER_RADIONODE_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "Groups.hpp"
#include "Node.hpp"
#include <array>

namespace peer
{

/**
 * The processor holding the radio: it masters the state. UIs propose
 * changes; a proposal is applied unless one of its fields was changed by
 * another link since the version the UI saw, and every applied change goes
 * to every UI as a delta. Changes made on the radio itself (a console, CAT)
 * are found by comparing the state with what was last published. Each group
 * is sent whole now and then, so a lost delta heals.
 */
class RadioNode : public Node
{
public:
    /**
     * Constructor.
     *
     * @param links: links to the UIs, kept by the caller.
     * @param nLinks: number of links.
     * @param target: the target's hooks, kept by the caller.
     * @param st: the state it masters.
     * @param stMutex: the mutex guarding the state.
     * @param epoch: a number different at every boot.
     */
    RadioNode(const struct peerLink *links, const size_t nLinks,
              const struct peerTarget *target, state_t &st,
              pthread_mutex_t &stMutex, const uint32_t epoch);

    /**
     * Destructor.
     */
    ~RadioNode() override;

    void task(const long long now) override;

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
     * A proposal waiting to be applied.
     */
    struct Proposal {
        GroupData data; ///< Fields proposed
        uint32_t base;  ///< Version the UI saw
        uint32_t seq;   ///< The UI's sequence
        uint8_t link;   ///< Link it came on
        Group group;    ///< Its group
    };

    /**
     * Who last changed a field, and in which version.
     */
    struct FieldVersion {
        uint32_t version; ///< Version of the change
        uint32_t origin;  ///< ORIGIN_LOCAL or a link + 1
    };

    void prime();
    void applyProposals(bool &configure);
    void detectLocal(bool &configure);
    void stageDelta(const Group g, const GroupData &fields,
                    const uint32_t origin, const uint32_t seq);
    void stageRefusal(const Proposal &p);
    void stageFull(const Group g, const uint8_t link);
    void flushStaged();
    void scheduleResync(const long long now);
    void storeStateTask(const long long now);
    void retryReply();

    static constexpr size_t INBOX = 8;           ///< Proposals per tick
    static constexpr long long RESYNC_MS = 1250; ///< One group per period
    static constexpr long long STORE_STATE_MS = 1000;
    static constexpr uint8_t ALL_LINKS = 0xFF;   ///< Staged for every link

    /**
     * Resync bookkeeping of a link.
     */
    struct LinkSync {
        long long resyncAt; ///< Next periodic resync
        uint8_t full;       ///< Groups to send whole, bit each
        uint8_t next;       ///< Next group of the periodic resync
    };

    std::array<Proposal, INBOX> inbox;            ///< Received
    std::array<GroupData, GROUP_COUNT> published; ///< Last sent
    std::array<std::array<FieldVersion, 32>, GROUP_COUNT> fieldVer;
    std::array<uint32_t, GROUP_COUNT> version;    ///< Of each group
    std::array<LinkSync, MAX_LINKS> sync;         ///< Of each link
    Outbox staged; ///< State messages for the links, made under the state
    std::array<uint8_t, PAYLOAD> stageBuf; ///< A staged message
    StateMsg out;                          ///< A state message being built
    StoreMsg reply;                        ///< A storage answer being built
    GroupData tmp;                         ///< A group being compared
    state_t &st;                           ///< The state mastered
    pthread_mutex_t &stMutex;              ///< Its mutex
    long long storeStateAt;                ///< Last storage state sent
    size_t inboxLen;                       ///< Proposals received
    uint16_t lastGen;                      ///< Codeplug generation last sent
    uint8_t lastStoreState;                ///< Storage state last sent
    bool primed;                           ///< Published holds the state
    std::array<uint8_t, PAYLOAD> held;     ///< A storage answer, encoded,
                                           ///< its link's queue full
    size_t heldLen;                        ///< Its length, 0 for none
    uint8_t heldLink;                      ///< Its link
#ifdef CONFIG_DUAL_RX
    bool swapped; ///< A proposal swapped the tuners: send them whole
#endif
};

} // namespace peer

#endif // PEER_RADIONODE_H
