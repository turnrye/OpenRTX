/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/reflector.h"
#include <sys/socket.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>

/*
 * UDP link to an M17 reflector for the emulator.
 *
 * Finding the address of the host can block for seconds, so it is done by a
 * thread of its own: the socket is then created by the first call asking for
 * it once the address is known.
 */

/* Port the reflectors listen on, unless the address gives another one:
 * "Standard IP Framing" in the "IP Networking" chapter of the M17
 * specification, revision 1.4.0,
 * https://github.com/M17-Project/M17_spec/blob/a3740a68bcc0475462e4802c4400b321638f553c/M17_spec.tex#L1487
 */
#define DEFAULT_PORT 17000

/* Seconds between two attempts to find the address of the reflector */
#define RESOLVE_RETRY_S 5

#define HOST_MAXLEN 64

struct resolveReq {
    char host[HOST_MAXLEN];
    uint32_t generation;
    uint16_t port;
};

static pthread_mutex_t addrMutex = PTHREAD_MUTEX_INITIALIZER;
static struct sockaddr_storage peerAddr;
static socklen_t peerAddrLen;
static uint32_t generation = 0;  /* Counts the open and close calls */
static uint32_t resolvedGen = 0; /* Generation peerAddr belongs to  */
static int sock = -1;

/**
 * Parse a port number.
 *
 * @param text: the port, in decimal digits.
 * @param port: set to the port number.
 * @return zero on success, -EINVAL if the text is not a port number.
 */
static int parsePort(const char *text, uint16_t *port)
{
    char *end = NULL;

    unsigned long value = strtoul(text, &end, 10);
    if ((end == text) || (*end != '\0'))
        return -EINVAL;

    if ((value == 0) || (value > UINT16_MAX))
        return -EINVAL;

    *port = (uint16_t)value;
    return 0;
}

/**
 * Split the address of a reflector in its host and its port.
 *
 * @param address: text in the form "host", "host:port" or "[host]:port".
 * @param req: request to fill with the host and the port.
 * @return zero on success, -EINVAL if the address is not a valid one.
 */
static int parseAddress(const char *address, struct resolveReq *req)
{
    const char *host = address;
    const char *port = NULL;
    size_t hostLen = strlen(address);

    if (address[0] == '[') {
        // An IPv6 address between brackets, the only way to give it a port
        const char *close = strchr(address, ']');
        if (close == NULL)
            return -EINVAL;

        host = address + 1;
        hostLen = close - host;
        if (close[1] == ':')
            port = close + 2;
        else if (close[1] != '\0')
            return -EINVAL;
    } else {
        // More than one colon: a bare IPv6 address, all of it the host
        const char *colon = strchr(address, ':');
        if ((colon != NULL) && (strchr(colon + 1, ':') == NULL)) {
            hostLen = colon - address;
            port = colon + 1;
        }
    }

    if ((hostLen == 0) || (hostLen >= sizeof(req->host)))
        return -EINVAL;

    memcpy(req->host, host, hostLen);
    req->host[hostLen] = '\0';
    req->port = DEFAULT_PORT;

    return (port != NULL) ? parsePort(port, &req->port) : 0;
}

/**
 * Thread finding the address of the reflector. It tries until it succeeds or
 * until the link it works for is closed.
 *
 * @param arg: pointer to a struct resolveReq, freed by the thread.
 */
static void *resolveFunc(void *arg)
{
    struct resolveReq *req = (struct resolveReq *)arg;
    const struct addrinfo hints = {
        .ai_family = AF_UNSPEC,
        .ai_socktype = SOCK_DGRAM,
    };
    char service[8];
    bool retry = true;
    bool reported = false;

    snprintf(service, sizeof(service), "%u", req->port);

    while (retry) {
        struct addrinfo *res = NULL;
        int ret = getaddrinfo(req->host, service, &hints, &res);

        pthread_mutex_lock(&addrMutex);
        bool current = (req->generation == generation);
        if (current && (ret == 0)) {
            memcpy(&peerAddr, res->ai_addr, res->ai_addrlen);
            peerAddrLen = res->ai_addrlen;
            resolvedGen = req->generation;
        }
        pthread_mutex_unlock(&addrMutex);

        if (ret == 0) {
            freeaddrinfo(res);
        } else if (reported == false) {
            printf("reflector_linux: cannot find %s: %s\n", req->host,
                   gai_strerror(ret));
            reported = true;
        }

        retry = current && (ret != 0);
        if (retry)
            sleep(RESOLVE_RETRY_S);
    }

    free(req);
    return NULL;
}

/**
 * Create the socket, once the address of the reflector is known.
 *
 * @return zero if the socket exists, -ENOTCONN if the address is not known yet
 * or another negative error code if the socket could not be created.
 */
static int openSocket(void)
{
    struct sockaddr_storage addr;
    socklen_t addrLen = 0;

    if (sock >= 0)
        return 0;

    pthread_mutex_lock(&addrMutex);
    if ((generation != 0) && (resolvedGen == generation)) {
        addr = peerAddr;
        addrLen = peerAddrLen;
    }
    pthread_mutex_unlock(&addrMutex);

    if (addrLen == 0)
        return -ENOTCONN;

    int fd = socket(addr.ss_family, SOCK_DGRAM, 0);
    if (fd < 0)
        return -errno;

    int ret = 0;
    if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0)
        ret = -errno;
    else if (connect(fd, (const struct sockaddr *)&addr, addrLen) < 0)
        ret = -errno;

    if (ret < 0) {
        close(fd);
        return ret;
    }

    sock = fd;
    return 0;
}

int reflector_open(const char *address)
{
    pthread_attr_t attr;
    pthread_t thread;

    struct resolveReq *req = malloc(sizeof(struct resolveReq));
    if (req == NULL)
        return -ENOMEM;

    int ret = parseAddress(address, req);
    if (ret < 0) {
        printf("reflector_linux: \"%s\" is not \"host\" or \"host:port\"\n",
               address);
        free(req);
        return ret;
    }

    printf("reflector_linux: linking to %s port %u\n", req->host, req->port);

    pthread_mutex_lock(&addrMutex);
    generation += 1;
    req->generation = generation;
    pthread_mutex_unlock(&addrMutex);

    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    ret = pthread_create(&thread, &attr, resolveFunc, req);
    pthread_attr_destroy(&attr);
    if (ret != 0) {
        free(req);
        return -ret;
    }

    return 0;
}

int reflector_send(const uint8_t *data, const size_t len)
{
    int ret = openSocket();
    if (ret < 0)
        return ret;

    if (send(sock, data, len, 0) < 0)
        return -errno;

    return 0;
}

ssize_t reflector_recv(uint8_t *data, const size_t size)
{
    int ret = openSocket();
    if (ret < 0)
        return ret;

    ssize_t len = recv(sock, data, size, 0);
    if (len < 0)
        return -errno;

    return len;
}

void reflector_close(void)
{
    // A thread still looking for the address gives up on the next attempt
    pthread_mutex_lock(&addrMutex);
    generation += 1;
    pthread_mutex_unlock(&addrMutex);

    if (sock >= 0)
        close(sock);

    sock = -1;
}
