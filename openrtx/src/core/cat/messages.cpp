/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * CAT commands of the message inbox: how many messages it holds, each one's
 * header and text, deleting one, and a draft to send or to reply with.
 *
 * The inbox belongs to the UI thread, so every command hands its work to it
 * and waits (cat_messagesService()). Numbers are decimal and fixed-width, as
 * in the other commands. Text travels as hexadecimal byte pairs, a few bytes
 * per command: it may hold ';' and line breaks, and commands and answers are
 * short. A message is named by its sequence number, which stays the same
 * while others arrive or are deleted.
 */

#include "core/cat/cat.h"
#include "core/cat/commands.hpp"
#include <cerrno>

#ifdef CONFIG_MESSAGES

#include "core/cat/CatCall.hpp"
#include "core/messages.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

/**
 * An address of a message, null-terminated.
 */
using Address = std::array<char, MSG_ADDR_MAX_LEN>;

/**
 * Header of a message, copied out of the inbox.
 */
struct Header {
    uint32_t sequence; ///< Sequence number.
    uint16_t length;   ///< Characters of text.
    uint8_t direction; ///< enum messageDirection.
    uint8_t status;    ///< enum messageStatus.
    uint8_t unread;    ///< Nonzero until the user has seen it.
    Address sender;    ///< Originating address.
    Address recipient; ///< Destination address.
};

// Digits of a sequence number, a message index and a text offset
static constexpr size_t SEQ_DIGITS = 10;
static constexpr size_t INDEX_DIGITS = 3;
static constexpr size_t OFFSET_DIGITS = 3;

// Bytes of text in one ZT answer, and in one ZW1 command at most
static constexpr size_t READ_CHUNK = 16;
static constexpr size_t WRITE_CHUNK = 14;

// Recipient that sends to everyone, as ZD names the broadcast
static constexpr char BROADCAST[] = "ALL";

// Longest wait for the UI thread to take a call, in milliseconds
static constexpr unsigned int UI_TIMEOUT_MS = 500;

static CatCall uiCall;

// Text of the message ZS and ZY send
static std::array<char, MSG_BODY_MAX_LEN> draft;
static size_t draftLen;

/**
 * Parse a fixed-width decimal field.
 *
 * @param req: request.
 * @param pos: position of the field in the parameters.
 * @param digits: width of the field.
 * @param value: parsed number.
 * @return true if the parameters hold the field and it is a number.
 */
static bool field(const CatRequest &req, const size_t pos, const size_t digits,
                  uint32_t &value)
{
    if (req.len < (pos + digits))
        return false;

    // Ten digits may exceed 32 bits
    uint32_t high = 0;
    size_t split = (digits > 9) ? (digits - 9) : 0;
    if ((split > 0) && !cat_parseNumber(&req.args[pos], split, high))
        return false;

    uint32_t low;
    if (!cat_parseNumber(&req.args[pos + split], digits - split, low))
        return false;

    uint64_t whole = (static_cast<uint64_t>(high) * 1000000000u) + low;
    if (whole > UINT32_MAX)
        return false;

    value = static_cast<uint32_t>(whole);
    return true;
}

/**
 * Append a sequence number to an answer.
 *
 * @param answer: answer.
 * @param sequence: sequence number.
 */
static void appendSequence(CatAnswer &answer, const uint32_t sequence)
{
    // appendNumber() takes at most nine digits' worth without overflow
    answer.appendNumber(sequence / 1000000000u, SEQ_DIGITS - 9);
    answer.appendNumber(sequence % 1000000000u, 9);
}

/**
 * Get the value of a hexadecimal digit.
 *
 * @param c: character.
 * @return value, or -1 if c is not a hexadecimal digit.
 */
static int hexValue(const char c)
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
 * Send the draft from the UI thread, as the compose screen does.
 *
 * @param mode: operating mode.
 * @param sender: the radio's own address.
 * @param recipient: destination address.
 * @param sequence: sequence number of the outgoing message.
 * @return 0 on success, a negative error code otherwise.
 */
static int sendDraft(const uint8_t mode, const Address &sender,
                     const Address &recipient, uint32_t &sequence)
{
    if ((draftLen == 0) || (messages_canCompose(mode) == false))
        return -ENOTSUP;

    struct message msg = {};
    msg.body = draft.data();
    msg.bodyLen = draftLen;
    msg.mode = mode;
    strncpy(msg.sender, sender.data(), sizeof(msg.sender) - 1);
    strncpy(msg.recipient, recipient.data(), sizeof(msg.recipient) - 1);

    int ret = messages_send(&msg);
    if (ret < 0)
        return ret;

    // The outgoing message is the newest entry
    sequence = messages_get(0)->sequence;
    return 0;
}

/**
 * Get the operating mode and the radio's own address.
 *
 * @param sender: the callsign in the settings.
 * @return operating mode.
 */
static uint8_t modeAndSender(Address &sender)
{
    return cat_lockState([&sender](const state_t &s) {
        sender = {};
        strncpy(sender.data(), s.settings.callsign, sender.size() - 1);
        return s.channel.mode;
    });
}

void cat_messagesService()
{
    uiCall.service();
}

int cat_cmdZI(const CatRequest &req, CatAnswer &answer)
{
    if (req.len != 0)
        return -EINVAL;

    size_t count = 0;
    size_t unread = 0;
    int ret = uiCall.run(
        [&count, &unread]() {
            count = messages_count();
            unread = messages_countUnread();
            return 0;
        },
        UI_TIMEOUT_MS);
    if (ret < 0)
        return ret;

    answer.append("ZI", 2);
    answer.appendNumber(count, INDEX_DIGITS);
    answer.appendNumber(unread, INDEX_DIGITS);
    return 0;
}

int cat_cmdZH(const CatRequest &req, CatAnswer &answer)
{
    uint32_t index;
    if ((req.len != INDEX_DIGITS) || !field(req, 0, INDEX_DIGITS, index))
        return -EINVAL;

    Header hdr = {};
    int ret = uiCall.run(
        [index, &hdr]() {
            const struct message *msg = messages_get(index);
            if (msg == nullptr)
                return -ENOENT;

            hdr.sequence = msg->sequence;
            hdr.length = msg->bodyLen;
            hdr.direction = msg->direction;
            hdr.status = msg->status;
            hdr.unread = (msg->unread != 0) ? 1 : 0;
            strncpy(hdr.sender.data(), msg->sender, hdr.sender.size() - 1);
            strncpy(hdr.recipient.data(), msg->recipient,
                    hdr.recipient.size() - 1);
            return 0;
        },
        UI_TIMEOUT_MS);
    if (ret < 0)
        return ret;

    // Index, sequence, direction, status, unread, length, sender and
    // recipient, each address padded with spaces to nine characters
    answer.append("ZH", 2);
    answer.appendNumber(index, INDEX_DIGITS);
    appendSequence(answer, hdr.sequence);
    answer.appendNumber(hdr.direction, 1);
    answer.appendNumber(hdr.status, 1);
    answer.appendNumber(hdr.unread, 1);
    answer.appendNumber(hdr.length, OFFSET_DIGITS);
    for (const Address &addr : { hdr.sender, hdr.recipient }) {
        size_t len = strnlen(addr.data(), MSG_ADDR_MAX_LEN - 1);
        answer.append(addr.data(), len);
        for (size_t i = len; i < (MSG_ADDR_MAX_LEN - 1); i++)
            answer.append(' ');
    }

    return 0;
}

int cat_cmdZT(const CatRequest &req, CatAnswer &answer)
{
    uint32_t sequence;
    uint32_t offset;
    bool valid = (req.len == (SEQ_DIGITS + OFFSET_DIGITS))
              && field(req, 0, SEQ_DIGITS, sequence)
              && field(req, SEQ_DIGITS, OFFSET_DIGITS, offset);
    if (valid == false)
        return -EINVAL;

    std::array<char, READ_CHUNK> text;
    size_t count = 0;
    int ret = uiCall.run(
        [sequence, offset, &text, &count]() {
            const struct message *msg =
                messages_get(messages_findBySequence(sequence));
            if (msg == nullptr)
                return -ENOENT;

            if (offset < msg->bodyLen) {
                count = std::min<size_t>(text.size(), msg->bodyLen - offset);
                std::copy_n(&msg->body[offset], count, text.begin());
            }

            return 0;
        },
        UI_TIMEOUT_MS);
    if (ret < 0)
        return ret;

    answer.append("ZT", 2);
    appendSequence(answer, sequence);
    answer.appendNumber(offset, OFFSET_DIGITS);
    for (size_t i = 0; i < count; i++)
        answer.appendNumber(static_cast<uint8_t>(text[i]), 2, 16);

    return 0;
}

int cat_cmdZX(const CatRequest &req, CatAnswer &answer)
{
    (void)answer;

    uint32_t sequence;
    if ((req.len != SEQ_DIGITS) || !field(req, 0, SEQ_DIGITS, sequence))
        return -EINVAL;

    return uiCall.run(
        [sequence]() {
            return messages_delete(messages_findBySequence(sequence));
        },
        UI_TIMEOUT_MS);
}

int cat_cmdZW(const CatRequest &req, CatAnswer &answer)
{
    if (req.len == 0) {
        answer.append("ZW", 2);
        answer.appendNumber(draftLen, OFFSET_DIGITS);
        return 0;
    }

    // ZW0 clears the draft
    if (req.args[0] == '0') {
        if (req.len != 1)
            return -EINVAL;

        draftLen = 0;
        return 0;
    }

    // ZW1 and byte pairs append to it
    size_t digits = req.len - 1;
    size_t count = digits / 2;
    bool valid = (req.args[0] == '1') && (count > 0) && ((digits % 2) == 0)
              && (count <= WRITE_CHUNK) && ((draftLen + count) < draft.size());
    if (valid == false)
        return -EINVAL;

    std::array<char, WRITE_CHUNK> bytes;
    for (size_t i = 0; i < count; i++) {
        int high = hexValue(req.args[1 + (2 * i)]);
        int low = hexValue(req.args[2 + (2 * i)]);
        // A NUL would end the text early
        if ((high < 0) || (low < 0) || ((high == 0) && (low == 0)))
            return -EINVAL;

        bytes[i] = static_cast<char>((high << 4) | low);
    }

    std::copy_n(bytes.begin(), count, &draft[draftLen]);
    draftLen += count;
    draft[draftLen] = '\0';
    return 0;
}

int cat_cmdZS(const CatRequest &req, CatAnswer &answer)
{
    if ((req.len == 0) || (req.len >= MSG_ADDR_MAX_LEN))
        return -EINVAL;

    Address recipient = {};
    auto upper = [](const char c) {
        bool lower = (c >= 'a') && (c <= 'z');
        return lower ? static_cast<char>(c - 'a' + 'A') : c;
    };
    std::transform(req.args, req.args + req.len, recipient.begin(), upper);

    Address sender;
    uint8_t mode = modeAndSender(sender);
    uint32_t sequence = 0;
    int ret = uiCall.run(
        [mode, &sender, &recipient, &sequence]() {
            if (strcmp(recipient.data(), BROADCAST) == 0) {
                const char *all = messages_broadcastAddr(mode);
                if (all == nullptr)
                    return -ENOTSUP;

                recipient = {};
                strncpy(recipient.data(), all, recipient.size() - 1);
            }

            return sendDraft(mode, sender, recipient, sequence);
        },
        UI_TIMEOUT_MS);
    if (ret < 0)
        return ret;

    draftLen = 0;
    answer.append("ZS", 2);
    appendSequence(answer, sequence);
    return 0;
}

int cat_cmdZY(const CatRequest &req, CatAnswer &answer)
{
    uint32_t original;
    if ((req.len != SEQ_DIGITS) || !field(req, 0, SEQ_DIGITS, original))
        return -EINVAL;

    Address sender;
    uint8_t mode = modeAndSender(sender);
    uint32_t sequence = 0;
    int ret = uiCall.run(
        [mode, original, &sender, &sequence]() {
            const struct message *msg =
                messages_get(messages_findBySequence(original));
            if (msg == nullptr)
                return -ENOENT;

            // Only received messages of the current mode can be replied to
            if ((msg->direction != MSG_DIR_RX) || (msg->mode != mode))
                return -ENOTSUP;

            // Copied first: sending moves the entry msg points to
            Address recipient = {};
            strncpy(recipient.data(), msg->sender, recipient.size() - 1);
            return sendDraft(mode, sender, recipient, sequence);
        },
        UI_TIMEOUT_MS);
    if (ret < 0)
        return ret;

    draftLen = 0;
    answer.append("ZY", 2);
    appendSequence(answer, sequence);
    return 0;
}

#else  // CONFIG_MESSAGES

void cat_messagesService()
{
}

/**
 * Refuse a message command on a radio without a message inbox.
 *
 * @return -ENOTSUP.
 */
static int noInbox(const CatRequest &req, CatAnswer &answer)
{
    (void)req;
    (void)answer;

    return -ENOTSUP;
}

int cat_cmdZI(const CatRequest &req, CatAnswer &answer)
{
    return noInbox(req, answer);
}

int cat_cmdZH(const CatRequest &req, CatAnswer &answer)
{
    return noInbox(req, answer);
}

int cat_cmdZT(const CatRequest &req, CatAnswer &answer)
{
    return noInbox(req, answer);
}

int cat_cmdZX(const CatRequest &req, CatAnswer &answer)
{
    return noInbox(req, answer);
}

int cat_cmdZW(const CatRequest &req, CatAnswer &answer)
{
    return noInbox(req, answer);
}

int cat_cmdZS(const CatRequest &req, CatAnswer &answer)
{
    return noInbox(req, answer);
}

int cat_cmdZY(const CatRequest &req, CatAnswer &answer)
{
    return noInbox(req, answer);
}

#endif // CONFIG_MESSAGES
