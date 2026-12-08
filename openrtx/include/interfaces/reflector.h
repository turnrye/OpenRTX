/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef REFLECTOR_H
#define REFLECTOR_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Datagram link to an M17 reflector, for the targets that reach one over a
 * network in place of a radio: those defining CONFIG_M17_REFLECTOR.
 *
 * The driver owns the transport; which reflector to reach and what goes over
 * the link are up to the caller. None of these functions blocks, so that they
 * can be called from the rtx thread.
 */

/**
 * Open the link to a reflector. The link comes up in the background, since
 * finding the address of the reflector can take time: until then, and whenever
 * the network is missing, nothing is sent or received.
 *
 * @param address: where the reflector is, as "host" or "host:port" with the
 * host being a name or an IP address. An IPv6 address followed by a port goes
 * between square brackets. Without a port the link uses the one M17 reflectors
 * listen on.
 * @return zero on success, -EINVAL if the address is not in one of the forms
 * above or another negative error code if the link could not be opened.
 */
int reflector_open(const char *address);

/**
 * Send a datagram to the reflector.
 *
 * @param data: pointer to the datagram.
 * @param len: length of the datagram, in bytes.
 * @return zero on success, -ENOTCONN if the link is not up or another
 * negative error code if the datagram could not be sent.
 */
int reflector_send(const uint8_t *data, const size_t len);

/**
 * Get a datagram received from the reflector, if there is one. A datagram
 * longer than the buffer is cut short.
 *
 * @param data: pointer to the destination buffer.
 * @param size: size of the destination buffer, in bytes.
 * @return length of the datagram in bytes, -EAGAIN if there is none, -ENOTCONN
 * if the link is not up or another negative error code on failure.
 */
ssize_t reflector_recv(uint8_t *data, const size_t size);

/**
 * Close the link to the reflector.
 */
void reflector_close(void);

#ifdef __cplusplus
}
#endif

#endif /* REFLECTOR_H */
