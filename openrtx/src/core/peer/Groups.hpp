/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PEER_GROUPS_H
#define PEER_GROUPS_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "core/state.h"
#include "peer.pb.h"
#include <cstdint>

namespace peer
{

/**
 * The groups the state is mirrored in. A group changes as a whole version at
 * a time; within it, only the fields that change cross the link.
 */
enum class Group : uint8_t {
    Tuning = 0, ///< Tuner mode, channel index, bank, step, tone, PTT gate
    Channel,    ///< The current channel
    Vfo,        ///< The VFO channel
    Settings,   ///< The settings that belong to the radio, not to a screen
#ifdef CONFIG_DUAL_RX
    TuningAlt,  ///< The other tuner's mode, channel index and bank
    ChannelAlt, ///< The other tuner's channel
    VfoAlt,     ///< The other tuner's VFO
#endif
};

#ifdef CONFIG_DUAL_RX
static constexpr size_t GROUP_COUNT = 7;
#else
static constexpr size_t GROUP_COUNT = 4;
#endif

/**
 * A group's fields as protobuf: all of them, or a delta.
 */
union GroupData {
    Tuning tuning;
    Channel channel;
    Settings settings;
};

/**
 * Fill a group's message with every field of the state.
 *
 * @param g: group.
 * @param st: state.
 * @param out: filled with the group, every field set.
 */
void groupEncode(const Group g, const state_t &st, GroupData &out);

/**
 * Keep in a group's message only the fields that differ from another.
 *
 * @param g: group.
 * @param before: the group as it was.
 * @param now: the group as it is; fields equal to before are cleared.
 * @return mask of the fields left, bit n for the field of tag n.
 */
uint32_t groupDiff(const Group g, const GroupData &before, GroupData &now);

/**
 * Get the fields a group's message carries.
 *
 * @param g: group.
 * @param msg: message.
 * @return mask of its fields, bit n for the field of tag n.
 */
uint32_t groupFields(const Group g, const GroupData &msg);

/**
 * Clear fields of a group's message.
 *
 * @param g: group.
 * @param msg: message.
 * @param mask: fields to clear, bit n for the field of tag n.
 */
void groupClear(const Group g, GroupData &msg, const uint32_t mask);

/**
 * Copy the fields a group's message carries into another message of the
 * same group, leaving its other fields as they are.
 *
 * @param g: group.
 * @param from: fields to copy.
 * @param to: message updated.
 */
void groupMerge(const Group g, const GroupData &from, GroupData &to);

/**
 * Write the fields a group's message carries into the state.
 *
 * @param g: group.
 * @param msg: message.
 * @param st: state updated.
 */
void groupApply(const Group g, const GroupData &msg, state_t &st);

/**
 * Put a group's message in a state message.
 *
 * @param g: group.
 * @param data: the group's fields.
 * @param msg: state message whose group is set.
 */
void groupToMsg(const Group g, const GroupData &data, StateMsg &msg);

/**
 * Take the group of a state message.
 *
 * @param msg: state message.
 * @param g: set to its group.
 * @param data: filled with its fields.
 * @return false if the message carries no group.
 */
bool groupFromMsg(const StateMsg &msg, Group &g, GroupData &data);

} // namespace peer

#endif // PEER_GROUPS_H
