/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/rtxlink/Link.hpp"
#include <cerrno>

using namespace rtxlink;

Link::Link(const struct chardev *dev, const Service *services,
           const size_t nServices, uint8_t *rx, uint8_t *tx,
           const size_t maxPayload) :
    codec(rx, tx, maxPayload), dev(dev), services(services),
    nServices(nServices)
{
}

Link::~Link()
{
}

void Link::task(const long long now)
{
    uint8_t buf[READ_CHUNK];
    ssize_t n;

    while ((n = chardev_read(dev, buf, sizeof(buf))) > 0) {
        for (ssize_t i = 0; i < n; i++) {
            if (codec.push(buf[i], now) == false)
                continue;

            // A frame failing its CRC can leave whole frames behind it
            do {
                const uint8_t port = codec.port();
                for (size_t s = 0; s < nServices; s++) {
                    const Service &svc = services[s];
                    if ((port < svc.port) || (port >= (svc.port + svc.count)))
                        continue;

                    svc.handle(svc.ctx, port, codec.payload(),
                               codec.payloadSize(), now);
                    break;
                }
            } while (codec.next(now));
        }
    }
}

int Link::send(const uint8_t port, const uint8_t *payload, const size_t len)
{
    size_t size = codec.encode(port, payload, len);

    if (size == 0)
        return -EMSGSIZE;

    ssize_t ret = chardev_write(dev, codec.encoded(), size);
    if (ret < 0)
        return static_cast<int>(ret);

    return 0;
}
