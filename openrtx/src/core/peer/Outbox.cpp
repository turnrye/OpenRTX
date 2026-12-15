/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Outbox.hpp"

using namespace peer;

constexpr size_t Outbox::SIZE;
constexpr size_t Outbox::ENTRY_HEADER;

Outbox::Outbox() : ring{}, head(0), used(0)
{
}

Outbox::~Outbox()
{
}

uint8_t Outbox::at(const size_t pos) const
{
    return ring[(head + pos) % SIZE];
}

bool Outbox::push(const uint8_t port, const uint8_t *payload, const size_t len)
{
    if ((used + ENTRY_HEADER + len) > SIZE)
        return false;

    size_t pos = (head + used) % SIZE;
    const uint8_t header[ENTRY_HEADER] = { static_cast<uint8_t>(len & 0xFF),
                                           static_cast<uint8_t>(len >> 8),
                                           port };

    for (size_t i = 0; i < ENTRY_HEADER; i++)
        ring[(pos + i) % SIZE] = header[i];

    pos += ENTRY_HEADER;
    for (size_t i = 0; i < len; i++)
        ring[(pos + i) % SIZE] = payload[i];

    used += ENTRY_HEADER + len;
    return true;
}

int Outbox::peek(uint8_t &port, uint8_t *payload) const
{
    if (used == 0)
        return -1;

    size_t len = at(0) | (at(1) << 8);
    port = at(2);
    for (size_t i = 0; i < len; i++)
        payload[i] = at(ENTRY_HEADER + i);

    return static_cast<int>(len);
}

void Outbox::pop()
{
    if (used == 0)
        return;

    size_t len = at(0) | (at(1) << 8);
    head = (head + ENTRY_HEADER + len) % SIZE;
    used -= ENTRY_HEADER + len;
}

void Outbox::clear()
{
    head = 0;
    used = 0;
}
