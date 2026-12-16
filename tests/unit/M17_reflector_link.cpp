/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <SDL2/SDL.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "core/audio_codec.h"
#include "interfaces/delays.h"
#include "interfaces/reflector.h"
#include "protocols/M17/Callsign.hpp"
#include "protocols/M17/IpFrame.hpp"
#include "protocols/M17/IpPacket.hpp"
#include "protocols/M17/LinkSetupFrame.hpp"
#include "protocols/M17/ReflectorClient.hpp"
#include "protocols/M17/SmsPacket.hpp"
#include "protocols/M17/m17.h"
#include "rtx/OpMode_M17.hpp"
#include "rtx/rtx.h"
#include "emulator.h"

using namespace M17;

/*
 * End to end tests of the link with a reflector, against a fake one listening
 * on the loopback interface: nothing here leaves the machine.
 */

static constexpr int64_t WAIT_MS = 5000;       // Limit for each wait
static constexpr int64_t RELINK_MS = 10000;    // Limit for a link to return
static constexpr int64_t PING_PERIOD_MS = 100; // Real reflectors: 3 s
static constexpr int64_t FRAME_PERIOD_MS = 40; // Pace of a stream
static constexpr uint16_t RX_STREAM_ID = 0x1234;

/**
 * Fake reflector: a UDP socket on the loopback interface and a thread
 * answering as mrefd does, to the one client linking to it.
 */
class FakeReflector
{
public:
    /**
     * Constructor: bind the socket to a free port and start the thread.
     *
     * @param refuse: answer the link requests with a refusal.
     */
    explicit FakeReflector(const bool refuseLinks = false) :
        connects(0), pongs(0), disconnects(0), linked(false),
        refuse(refuseLinks), running(true), planPos(0), planLast(-1),
        streamId(RX_STREAM_ID), peerLen(0)
    {
        connect.fill(0x00);
        disconnectCall.fill(0x00);
        sock = socket(AF_INET, SOCK_DGRAM, 0);

        struct sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        bind(sock, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr));

        socklen_t len = sizeof(addr);
        getsockname(sock, reinterpret_cast<struct sockaddr *>(&addr), &len);
        port = ntohs(addr.sin_port);

        thread = std::thread(&FakeReflector::run, this);
    }

    /**
     * Destructor: stop the thread and close the socket.
     */
    ~FakeReflector()
    {
        running = false;
        thread.join();
        close(sock);
    }

    /**
     * Send the linked client a stream from AB1CD, one frame every 40 ms.
     *
     * @param frames: number of frames, the last one closing the stream.
     */
    void sendStream(const int frames)
    {
        std::vector<int> order;
        for (int i = 0; i < frames; i++)
            order.push_back(i);

        sendStream(order, true);
    }

    /**
     * Send the linked client a stream from AB1CD the way a network may
     * deliver it. Each stream has an identifier of its own.
     *
     * @param order: frame numbers in the order they are sent, one every
     * 40 ms. A negative number is a turn in which nothing is sent.
     * @param close: true to mark the highest frame number as the last frame
     * of the stream.
     */
    void sendStream(const std::vector<int> &order, const bool close)
    {
        std::lock_guard<std::mutex> guard(framesMutex);
        extended = false;
        plan = order;
        planPos = 0;
        planLast = close ? *std::max_element(order.begin(), order.end()) : -1;
        streamId++;
    }

    /**
     * Send the linked client a stream as it comes from a station heard
     * through another reflector: the source is the link it came over, M17-ABC
     * module D, while the metadata name the station, W1AW, and the reflector
     * it is on, M17-XYZ module E.
     *
     * @param frames: number of frames, the last one closing the stream.
     */
    void sendExtendedStream(const int frames)
    {
        sendStream(frames);

        std::lock_guard<std::mutex> guard(framesMutex);
        extended = true;
    }

    /**
     * Send the linked client a text message from AB1CD.
     *
     * @param dst: callsign the message is for.
     * @param text: text of the message.
     * @param can: channel access number of the packet.
     */
    void sendMessage(const char *dst, const char *text, const uint8_t can = 0)
    {
        std::array<uint8_t, 64> data;
        size_t len = smsPacket_format(text, strlen(text), data.data(),
                                      data.size());

        LinkSetupFrame lsf;
        lsf.setSource(Callsign("AB1CD"));
        lsf.setDestination(Callsign(dst));

        streamType_t type;
        type.value = 0;
        type.fields.dataMode = DATAMODE_PACKET;
        type.fields.dataType = DATATYPE_DATA;
        type.fields.CAN = can;
        lsf.setType(type);

        IpPacket packet;
        packet.setLsf(lsf);
        packet.setPayload(data.data(), len);
        sendPacket(packet.data(), packet.size());
    }

    /**
     * Drop the link with the client, as a reflector does with one it has
     * not heard from for too long.
     */
    void drop()
    {
        linked = false;
        sendPacket("DISC", 4);
    }

    /**
     * Get the UDP ports the link requests came from.
     *
     * @return the source port of each link request, in order of arrival.
     */
    std::vector<uint16_t> getConnectPorts()
    {
        std::lock_guard<std::mutex> guard(framesMutex);
        return connectPorts;
    }

    /**
     * Get the packets received from the client so far.
     *
     * @return a copy of the packets, in order of arrival.
     */
    std::vector<IpPacket> getPackets()
    {
        std::lock_guard<std::mutex> guard(framesMutex);
        return packets;
    }

    /**
     * Get the stream frames received from the client so far.
     *
     * @return a copy of the frames, in order of arrival.
     */
    std::vector<IpFrame> getFrames()
    {
        std::lock_guard<std::mutex> guard(framesMutex);
        return frames;
    }

    /**
     * Get the latest link request received.
     *
     * @return the datagram, all zeroes if none came.
     */
    std::array<uint8_t, 11> getConnect()
    {
        std::lock_guard<std::mutex> guard(framesMutex);
        return connect;
    }

    /**
     * Get the callsign of the latest disconnection received.
     *
     * @return the encoded callsign, all zeroes if none came.
     */
    std::array<uint8_t, 6> getDisconnectCall()
    {
        std::lock_guard<std::mutex> guard(framesMutex);
        return disconnectCall;
    }

    uint16_t port;                ///< UDP port the reflector listens on.
    std::atomic<int> connects;    ///< Link requests received.
    std::atomic<int> pongs;       ///< Keep-alive answers received.
    std::atomic<int> disconnects; ///< Disconnections received.
    std::atomic<bool> linked;     ///< A client is linked.

private:
    /**
     * Send a datagram to the client.
     *
     * @param data: pointer to the datagram.
     * @param len: length of the datagram, in bytes.
     */
    void sendPacket(const void *data, const size_t len)
    {
        std::lock_guard<std::mutex> guard(peerMutex);
        sendto(sock, data, len, 0, reinterpret_cast<struct sockaddr *>(&peer),
               peerLen);
    }

    /**
     * Receive a datagram and take its sender as the client.
     *
     * @param data: destination buffer.
     * @param size: size of the destination buffer, in bytes.
     * @return length of the datagram, negative if none was received.
     */
    ssize_t receivePacket(uint8_t *data, const size_t size)
    {
        struct sockaddr_storage from;
        socklen_t fromLen = sizeof(from);
        ssize_t len = recvfrom(sock, data, size, 0,
                               reinterpret_cast<struct sockaddr *>(&from),
                               &fromLen);
        if (len > 0) {
            std::lock_guard<std::mutex> guard(peerMutex);
            peer = from;
            peerLen = fromLen;
        }

        return len;
    }

    /**
     * Get the UDP port of the client.
     *
     * @return the port the latest datagram came from.
     */
    uint16_t peerPort()
    {
        std::lock_guard<std::mutex> guard(peerMutex);
        return ntohs(reinterpret_cast<struct sockaddr_in *>(&peer)->sin_port);
    }

    /**
     * Handle a datagram coming from the client.
     *
     * @param data: pointer to the datagram.
     * @param len: length of the datagram, in bytes.
     */
    void handlePacket(const uint8_t *data, const size_t len)
    {
        if ((len == 11) && (memcmp(data, "CONN", 4) == 0)) {
            {
                uint16_t from = peerPort();
                std::lock_guard<std::mutex> guard(framesMutex);
                memcpy(connect.data(), data, len);
                connectPorts.push_back(from);
            }

            connects++;
            linked = !refuse;
            sendPacket(refuse ? "NACK" : "ACKN", 4);
        } else if ((len == 10) && (memcmp(data, "PONG", 4) == 0)) {
            pongs++;
        } else if ((len == 10) && (memcmp(data, "DISC", 4) == 0)) {
            {
                std::lock_guard<std::mutex> guard(framesMutex);
                memcpy(disconnectCall.data(), data + 4, 6);
            }

            disconnects++;
            linked = false;
            sendPacket("DISC", 4);
        } else if (linked) {
            IpFrame frame;
            IpPacket packet;
            std::lock_guard<std::mutex> guard(framesMutex);
            if (frame.load(data, len))
                frames.push_back(frame);
            else if (packet.load(data, len))
                packets.push_back(packet);
        }
    }

    /**
     * Send the client the next frame of the stream.
     *
     * @param id: identifier of the stream.
     * @param frameNum: number of the frame.
     * @param isLast: true if this is the last frame of the stream.
     */
    void sendFrame(const uint16_t id, const uint16_t frameNum,
                   const bool isLast)
    {
        LinkSetupFrame lsf;
        lsf.setSource(Callsign("AB1CD"));

        streamType_t type;
        type.value = 0;
        type.fields.dataMode = DATAMODE_STREAM;
        type.fields.dataType = DATATYPE_VOICE;

        if (extended) {
            meta_t &meta = lsf.metadata();
            meta.extended_call_sign.call1 = Callsign("W1AW");
            meta.extended_call_sign.call2 = Callsign("M17-XYZ E");
            lsf.setSource(Callsign("M17-ABC D"));
            type.fields.encSubType = META_EXTD_CALLSIGN;
        }

        lsf.setType(type);

        payload_t payload;
        payload.fill(0x00);

        IpFrame frame;
        frame.setStreamId(id);
        frame.setLsf(lsf);
        frame.setFrameNumber(frameNum);
        frame.setPayload(payload);
        if (isLast)
            frame.lastFrame();

        frame.updateCrc();
        sendPacket(frame.data(), IpFrame::SIZE);
    }

    /**
     * Send the client what the stream under way has for this turn.
     *
     * @return false if there is no stream to send.
     */
    bool sendNextFrame()
    {
        std::lock_guard<std::mutex> guard(framesMutex);
        if (planPos >= plan.size())
            return false;

        int frameNum = plan[planPos];
        planPos++;
        if (frameNum >= 0)
            sendFrame(streamId, frameNum, frameNum == planLast);

        return true;
    }

    /**
     * Thread of the reflector.
     */
    void run()
    {
        // "PING" and the callsign M17-M17
        const uint8_t ping[10] = { 'P',  'I',  'N',  'G',  0x00,
                                   0x21, 0x19, 0xce, 0xca, 0xed };
        int64_t nextPing = getTick();
        int64_t nextFrame = getTick();

        while (running) {
            struct pollfd pfd = { sock, POLLIN, 0 };
            if (poll(&pfd, 1, 2) > 0) {
                uint8_t data[1024];
                ssize_t len = receivePacket(data, sizeof(data));
                if (len > 0)
                    handlePacket(data, len);
            }

            int64_t now = getTick();
            if (linked && (now >= nextPing)) {
                sendPacket(ping, sizeof(ping));
                nextPing = now + PING_PERIOD_MS;
            }

            if (linked && (now >= nextFrame) && sendNextFrame())
                nextFrame = now + FRAME_PERIOD_MS;
        }
    }

    bool refuse;                           ///< Refuse the link requests.
    std::atomic<bool> running;             ///< Thread has to keep running.
    std::vector<int> plan;                 ///< Frame numbers to send.
    size_t planPos;                        ///< Next element of the plan.
    int planLast;                          ///< Frame closing the stream.
    bool extended = false;                 ///< Stream with extended callsigns.
    uint16_t streamId;                     ///< Identifier of the stream.
    std::thread thread;                    ///< Thread of the reflector.
    std::mutex framesMutex;                ///< Protects what tests access.
    std::vector<IpFrame> frames;           ///< Stream frames received.
    std::vector<IpPacket> packets;         ///< Packets received.
    std::vector<uint16_t> connectPorts;    ///< Source of each link request.
    std::mutex peerMutex;                  ///< Protects the client address.
    std::array<uint8_t, 11> connect;       ///< Latest link request received.
    std::array<uint8_t, 6> disconnectCall; ///< Callsign of who left last.
    struct sockaddr_storage peer;          ///< Address of the client.
    socklen_t peerLen;                     ///< Length of the client address.
    int sock;                              ///< Socket of the reflector.
};

/**
 * Write the address of a fake reflector the way the settings hold it.
 *
 * @param reflector: fake reflector to link to.
 * @param address: destination buffer, as long as the setting.
 */
static void linkAddress(const FakeReflector &reflector,
                        char address[sizeof(rtxStatus_t::reflHost)])
{
    snprintf(address, sizeof(rtxStatus_t::reflHost), "127.0.0.1:%u",
             reflector.port);
}

/**
 * Run a step function until a condition holds.
 *
 * @param step: function to call over and over.
 * @param done: function returning true when the wait is over.
 * @param limitMs: longest time to wait, in milliseconds.
 * @return false if the condition did not hold within the limit.
 */
template <typename Step, typename Done>
static bool runUntil(Step step, Done done, const int64_t limitMs = WAIT_MS)
{
    int64_t limit = getTick() + limitMs;
    while (getTick() < limit) {
        step();
        if (done())
            return true;
    }

    return false;
}

/**
 * One round of a client talking to the reflector through the link driver.
 *
 * @param client: client side of the link.
 * @return true when the client hands out a stream frame.
 */
static bool pumpClient(ReflectorClient &client)
{
    ReflectorClient::packet_t packet;
    int64_t now = getTick();
    bool newFrame = false;

    ssize_t len = reflector_recv(packet.data(), packet.size());
    if (len > 0) {
        ReflectorRx rx = client.receive(packet.data(), len, now);
        newFrame = (rx == ReflectorRx::STREAM);
    }

    size_t txLen = client.update(now, packet);
    if (txLen > 0)
        reflector_send(packet.data(), txLen);

    delayMs(1);
    return newFrame;
}

/**
 * Open the link and, once it is up, start linking a client to the reflector.
 *
 * @param client: client side of the link.
 * @param reflector: fake reflector to link to.
 * @param module: module to ask for.
 */
static void openLink(ReflectorClient &client, const FakeReflector &reflector,
                     const char module)
{
    char address[sizeof(rtxStatus_t::reflHost)];
    uint8_t data[4];

    linkAddress(reflector, address);
    REQUIRE(reflector_open(address) == 0);
    REQUIRE(runUntil([]() { delayMs(1); },
                     [&]() {
                         return reflector_recv(data, sizeof(data)) != -ENOTCONN;
                     }));

    client.connect(Callsign("N0CALL"), module, getTick());
}

TEST_CASE("Reflector link takes a host with or without a port",
          "[m17][reflector][link]")
{
    uint8_t data[4] = { 'P', 'I', 'N', 'G' };

    SECTION("Addresses which are not one")
    {
        REQUIRE(reflector_open("") == -EINVAL);
        REQUIRE(reflector_open(":17000") == -EINVAL);
        REQUIRE(reflector_open("127.0.0.1:") == -EINVAL);
        REQUIRE(reflector_open("127.0.0.1:0") == -EINVAL);
        REQUIRE(reflector_open("127.0.0.1:70000") == -EINVAL);
        REQUIRE(reflector_open("127.0.0.1:17000x") == -EINVAL);
        REQUIRE(reflector_open("[::1") == -EINVAL);
        REQUIRE(reflector_open("[::1]17000") == -EINVAL);
        REQUIRE(reflector_open("[]:17000") == -EINVAL);

        // Nothing was opened
        REQUIRE(reflector_send(data, sizeof(data)) == -ENOTCONN);
    }

    SECTION("Host and port")
    {
        FakeReflector reflector;
        ReflectorClient client;
        openLink(client, reflector, 'D');
        REQUIRE(runUntil([&]() { pumpClient(client); },
                         [&]() { return reflector.linked.load(); }));
        REQUIRE(reflector.getConnect()[10] == 'D');
        reflector_close();
    }

    SECTION("Forms of the address of this machine")
    {
        // Nothing is sent: each link is closed as soon as it is open
        const char *const addresses[] = {
            "127.0.0.1", "localhost", "localhost:17001",
            "::1",       "[::1]",     "[::1]:17001",
        };

        for (const char *address : addresses) {
            REQUIRE(reflector_open(address) == 0);
            reflector_close();
        }
    }
}

TEST_CASE("Reflector client talks to a reflector over the link",
          "[m17][reflector][link]")
{
    FakeReflector reflector;
    ReflectorClient client;
    ReflectorClient::packet_t packet;
    openLink(client, reflector, 'C');

    // Link request, with the callsign and the module, and its answer
    REQUIRE(runUntil([&]() { pumpClient(client); },
                     [&]() {
                         return client.getState() == ReflectorState::CONNECTED;
                     }));
    const std::array<uint8_t, 11> expected = {
        0x43, 0x4f, 0x4e, 0x4e, 0x00, 0x00, 0x4b, 0x13, 0xd1, 0x06, 0x43,
    };
    REQUIRE(reflector.getConnect() == expected);
    REQUIRE(reflector.linked);

    // Keep-alives get their answers
    REQUIRE(runUntil([&]() { pumpClient(client); },
                     [&]() { return reflector.pongs >= 3; }));

    // A stream coming from the reflector
    int received = 0;
    bool closed = false;
    reflector.sendStream(10);
    REQUIRE(runUntil(
        [&]() {
            if (pumpClient(client) == false)
                return;

            const IpFrame &frame = client.getFrame();
            REQUIRE(frame.getFrameNumber() == received);
            REQUIRE(frame.getLsf().getSource() == Callsign("AB1CD"));
            closed = frame.isLastFrame();
            received++;
        },
        [&]() { return closed; }));
    REQUIRE(received == 10);

    // A stream going to the reflector
    LinkSetupFrame lsf;
    lsf.setSource(Callsign("N0CALL"));
    payload_t payload;
    payload.fill(0xA5);

    client.startStream(getTick());
    for (int i = 0; i < 5; i++) {
        size_t len = client.encodeStreamFrame(lsf, payload, i == 4, packet);
        REQUIRE(len == IpFrame::SIZE);
        REQUIRE(reflector_send(packet.data(), len) == 0);
    }

    REQUIRE(runUntil([&]() { pumpClient(client); },
                     [&]() { return reflector.getFrames().size() == 5; }));
    std::vector<IpFrame> frames = reflector.getFrames();
    for (size_t i = 0; i < frames.size(); i++) {
        REQUIRE(frames[i].getFrameNumber() == i);
        REQUIRE(frames[i].isLastFrame() == (i == 4));
        REQUIRE(frames[i].getLsf().getSource() == Callsign("N0CALL"));
        REQUIRE(frames[i].getPayload()[0] == 0xA5);
    }

    // Leaving
    size_t len = client.disconnect(packet);
    REQUIRE(len == 10);
    REQUIRE(reflector_send(packet.data(), len) == 0);
    REQUIRE(runUntil([]() { delayMs(1); },
                     [&]() { return reflector.disconnects == 1; }));
    REQUIRE_FALSE(reflector.linked);

    reflector_close();
    REQUIRE(reflector_send(packet.data(), len) == -ENOTCONN);
}

TEST_CASE("Reflector client keeps asking a reflector that refuses",
          "[m17][reflector][link]")
{
    FakeReflector reflector(true);
    ReflectorClient client;
    openLink(client, reflector, 'C');
    REQUIRE(runUntil([&]() { pumpClient(client); },
                     [&]() {
                         return client.getState() == ReflectorState::REFUSED;
                     }));
    REQUIRE(reflector.connects == 1);
    REQUIRE_FALSE(reflector.linked);

    reflector_close();
}

/**
 * M17 mode on its own, run as the rtx thread does, with the status it works
 * on. Speaker and microphone are SDL streams: the dummy driver plays and
 * captures silence in real time.
 */
class TestRadio
{
public:
    /**
     * Constructor: enter M17 mode as N0CALL, with no reflector.
     */
    TestRadio()
    {
        SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);
        REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO) == 0);

        memset(&status, 0x00, sizeof(status));
        status.opMode = OPMODE_M17;
        status.opStatus = OFF;
        status.reflModule = 'A';
        strncpy(status.source_address, "N0CALL", sizeof(status.source_address));
        emulator_state.PTTstatus = false;

        mode.enable();
    }

    /**
     * Destructor: leave M17 mode.
     */
    ~TestRadio()
    {
        emulator_state.PTTstatus = false;
        mode.disable();
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }

    /**
     * Set the reflector of the configuration. It is applied by the next
     * step taken with a new configuration.
     *
     * @param reflector: fake reflector to link to.
     * @param module: module to ask for.
     */
    void configure(const FakeReflector &reflector, const char module)
    {
        linkAddress(reflector, status.reflHost);
        status.reflModule = module;
    }

    /**
     * Run the mode once.
     *
     * @param newCfg: true if the configuration changed.
     */
    void step(const bool newCfg = false)
    {
        mode.update(&status, newCfg);
    }

    /**
     * Run the mode until a condition holds.
     *
     * @param done: function returning true when the wait is over.
     * @param limitMs: longest time to wait, in milliseconds.
     * @return false if the condition did not hold within the limit.
     */
    template <typename Done>
    bool stepUntil(Done done, const int64_t limitMs = WAIT_MS)
    {
        return runUntil([this]() { step(); }, done, limitMs);
    }

    /**
     * Run the mode for a given time.
     *
     * @param timeMs: time to run for, in milliseconds.
     */
    void stepFor(const int64_t timeMs)
    {
        runUntil([this]() { step(); }, []() { return false; }, timeMs);
    }

    /**
     * Run the mode until it is linked to the reflector.
     *
     * @return false if the link did not come up within WAIT_MS.
     */
    bool stepUntilLinked()
    {
        return stepUntil([this]() { return status.reflLink == REFL_LINK_UP; });
    }

    rtxStatus_t status; ///< Status of the rtx thread.
    OpMode_M17 mode;    ///< Mode under test.
};

// Link request of N0CALL for module C
static constexpr std::array<uint8_t, 11> CONNECT_N0CALL_C = {
    0x43, 0x4f, 0x4e, 0x4e, 0x00, 0x00, 0x4b, 0x13, 0xd1, 0x06, 0x43,
};

TEST_CASE("M17 mode links to the reflector of its configuration",
          "[m17][reflector][link][opmode]")
{
    FakeReflector reflector;
    TestRadio radio;

    // Without a reflector the mode is on its radio
    radio.step(true);
    REQUIRE(radio.status.reflLink == REFL_LINK_OFF);
    REQUIRE(radio.stepUntil([&]() { return radio.status.opStatus == RX; }));
    REQUIRE(reflector.connects == 0);

    // A reflector coming with a new configuration is linked to, with the
    // station callsign, and the status tells how far the link got
    radio.configure(reflector, 'C');
    radio.step(true);
    REQUIRE(radio.status.reflLink == REFL_LINK_CONNECTING);
    REQUIRE(radio.stepUntilLinked());
    REQUIRE(reflector.linked);
    REQUIRE(reflector.getConnect() == CONNECT_N0CALL_C);
    REQUIRE(radio.status.opStatus == RX);

    SECTION("A configuration with the same reflector changes nothing")
    {
        radio.step(true);
        REQUIRE(radio.status.reflLink == REFL_LINK_UP);

        int pongs = reflector.pongs;
        REQUIRE(radio.stepUntil([&]() { return reflector.pongs > pongs + 2; }));
        REQUIRE(reflector.connects == 1);
        REQUIRE(reflector.disconnects == 0);
    }

    SECTION("Another module: the mode leaves and links again")
    {
        radio.status.reflModule = 'D';
        radio.step(true);
        REQUIRE(radio.status.reflLink == REFL_LINK_CONNECTING);
        REQUIRE(radio.stepUntilLinked());

        REQUIRE(reflector.disconnects == 1);
        REQUIRE(reflector.connects == 2);
        REQUIRE(reflector.getConnect()[10] == 'D');
    }

    SECTION("Another callsign: the mode leaves and links again")
    {
        strncpy(radio.status.source_address, "AB1CD",
                sizeof(radio.status.source_address));
        radio.step(true);
        REQUIRE(radio.stepUntilLinked());

        // The link was left with the callsign it was made with
        const std::array<uint8_t, 6> oldCall = { 0x00, 0x00, 0x4b,
                                                 0x13, 0xd1, 0x06 };
        const std::array<uint8_t, 6> newCall = { 0x00, 0x00, 0x00,
                                                 0x9f, 0xdd, 0x51 };
        std::array<uint8_t, 11> connect = reflector.getConnect();
        REQUIRE(reflector.disconnects == 1);
        REQUIRE(reflector.getDisconnectCall() == oldCall);
        REQUIRE(std::equal(newCall.begin(), newCall.end(), &connect[4]));
    }

    SECTION("Another reflector: the mode moves to it")
    {
        FakeReflector other;
        radio.configure(other, 'F');
        radio.step(true);
        REQUIRE(radio.status.reflLink == REFL_LINK_CONNECTING);
        REQUIRE(radio.stepUntilLinked());

        REQUIRE(other.linked);
        REQUIRE(other.getConnect()[10] == 'F');
        REQUIRE(runUntil([]() { delayMs(1); },
                         [&]() { return reflector.disconnects == 1; }));
        REQUIRE_FALSE(reflector.linked);
    }

    SECTION("No reflector: the mode goes back to its radio")
    {
        radio.status.reflHost[0] = '\0';
        radio.step(true);
        REQUIRE(radio.status.reflLink == REFL_LINK_OFF);
        REQUIRE(runUntil([]() { delayMs(1); },
                         [&]() { return reflector.disconnects == 1; }));

        // Still in the mode, receiving
        REQUIRE(radio.stepUntil([&]() { return radio.status.opStatus == RX; }));
        REQUIRE(radio.status.reflLink == REFL_LINK_OFF);
    }

    SECTION("An address which is not one: the mode stays on its radio")
    {
        strncpy(radio.status.reflHost, "127.0.0.1:port",
                sizeof(radio.status.reflHost));
        radio.step(true);
        REQUIRE(radio.status.reflLink == REFL_LINK_OFF);
        REQUIRE(radio.stepUntil([&]() { return radio.status.opStatus == RX; }));
    }

    // The mode was never left
    REQUIRE(radio.status.opMode == OPMODE_M17);
}

TEST_CASE("M17 mode links again each time it is entered",
          "[m17][reflector][link][opmode]")
{
    FakeReflector reflector;
    TestRadio radio;

    radio.configure(reflector, 'C');
    REQUIRE(radio.stepUntilLinked());

    // Leaving the mode leaves the reflector
    radio.mode.disable();
    REQUIRE(runUntil([]() { delayMs(1); },
                     [&]() { return reflector.disconnects == 1; }));
    REQUIRE_FALSE(reflector.linked);

    // As the rtx thread does on a change of mode: enable, then an update
    // with the configuration, which still names the reflector
    radio.mode.enable();
    radio.status.opStatus = OFF;
    radio.step(true);
    REQUIRE(radio.status.reflLink == REFL_LINK_CONNECTING);
    REQUIRE(radio.stepUntilLinked());
    REQUIRE(reflector.connects == 2);
}

TEST_CASE("M17 mode tells when the reflector refuses the link",
          "[m17][reflector][link][opmode]")
{
    FakeReflector reflector(true);
    TestRadio radio;

    radio.configure(reflector, 'C');
    radio.step(true);
    REQUIRE(radio.stepUntil(
        [&]() { return radio.status.reflLink == REFL_LINK_REFUSED; }));
    REQUIRE_FALSE(reflector.linked);

    // The state of the link is told again after each new configuration,
    // which overwrites the status
    radio.status.reflLink = REFL_LINK_OFF;
    radio.step(true);
    REQUIRE(radio.status.reflLink == REFL_LINK_REFUSED);

    // Without a link a packet is handed back at once, with the reason
    struct m17Packet packet = {};
    size_t len = smsPacket_format("Hello", 5, packet.payload,
                                  sizeof(packet.payload));
    strncpy(packet.src, "N0CALL", sizeof(packet.src));
    strncpy(packet.dst, "AB1CD", sizeof(packet.dst));

    struct pktDesc desc = { PKT_STATUS_SUBMITTED, &packet, 20 + len, 0 };
    REQUIRE(radio.mode.addPacketTx(&desc) == 0);
    REQUIRE(
        radio.stepUntil([&]() { return desc.status != PKT_STATUS_SUBMITTED; }));
    REQUIRE(desc.status == PKT_STATUS_ERROR);
    REQUIRE(desc.res == -ENOTCONN);

    // Nor does PTT transmit to nobody
    emulator_state.PTTstatus = true;
    radio.stepFor(300);
    REQUIRE(radio.status.opStatus != TX);

    emulator_state.PTTstatus = false;
    REQUIRE(radio.stepUntil([&]() { return radio.status.opStatus == RX; }));
}

TEST_CASE("M17 mode uses the reflector as its radio",
          "[m17][reflector][link][opmode]")
{
    FakeReflector reflector;
    TestRadio radio;
    rtxStatus_t &status = radio.status;
    OpMode_M17 &mode = radio.mode;
    auto step = [&]() { radio.step(); };

    radio.configure(reflector, 'C');
    REQUIRE(radio.stepUntilLinked());
    REQUIRE(reflector.getConnect() == CONNECT_N0CALL_C);
    REQUIRE(status.opStatus == RX);
    REQUIRE_FALSE(mode.rxSquelchOpen());

    SECTION("A stream from the reflector is received as one from the air")
    {
        reflector.sendStream(25);
        REQUIRE(runUntil(step, [&]() { return mode.rxSquelchOpen(); }));
        REQUIRE(status.lsfOk);
        REQUIRE(strcmp(status.M17_src, "AB1CD") == 0);
        REQUIRE(strcmp(status.M17_dst, "ALL") == 0);

        // Its voice goes to the codec, on its way to the speaker
        REQUIRE(runUntil(step, []() { return codec_running(); }));

        // The squelch closes with the last frame of the stream
        REQUIRE(runUntil(step, [&]() { return !mode.rxSquelchOpen(); }));
        REQUIRE_FALSE(status.lsfOk);
        REQUIRE(reflector.getFrames().empty());
    }

    SECTION("Extended callsign data are told as for a stream from the air")
    {
        reflector.sendExtendedStream(25);
        REQUIRE(runUntil(step, [&]() { return mode.rxSquelchOpen(); }));
        REQUIRE(status.lsfOk);
        REQUIRE(strcmp(status.M17_src, "W1AW") == 0);
        REQUIRE(strcmp(status.M17_refl, "M17-XYZ E") == 0);
        REQUIRE(strcmp(status.M17_link, "M17-ABC D") == 0);
        REQUIRE(strcmp(status.M17_dst, "ALL") == 0);

        // And cleared at the end of the stream
        REQUIRE(runUntil(step, [&]() { return !mode.rxSquelchOpen(); }));
        REQUIRE_FALSE(status.lsfOk);
        REQUIRE(status.M17_refl[0] == '\0');
        REQUIRE(status.M17_link[0] == '\0');
    }

    SECTION("The playout of a stream waits for the jitter buffer")
    {
        int64_t start = getTick();
        reflector.sendStream(25);
        REQUIRE(runUntil(step, [&]() { return mode.rxSquelchOpen(); }));
        int64_t opened = getTick();

        // Four frames of delay, less the time the first frame took to come
        REQUIRE((opened - start) >= 150);

        // Then one frame every 40 ms, down to the last one
        REQUIRE(runUntil(step, [&]() { return !mode.rxSquelchOpen(); }));
        REQUIRE((getTick() - opened) >= (20 * FRAME_PERIOD_MS));
    }

    SECTION("A stream coming out of order and with gaps plays to its end")
    {
        reflector.sendStream({ 1,  0,  2,  3,  5,  4,  6,  -1, 8,
                               9,  -1, -1, 12, 14, 13, 15, 16, 17,
                               18, 19, 21, 20, 22, 23, 24 },
                             true);
        REQUIRE(runUntil(step, [&]() { return mode.rxSquelchOpen(); }));
        int64_t opened = getTick();
        REQUIRE(status.lsfOk);
        REQUIRE(strcmp(status.M17_src, "AB1CD") == 0);

        // The squelch stays open across the gaps, until the last frame
        REQUIRE(runUntil(step, [&]() { return !mode.rxSquelchOpen(); }));
        REQUIRE((getTick() - opened) >= (20 * FRAME_PERIOD_MS));
        REQUIRE_FALSE(status.lsfOk);
    }

    SECTION("A stream which stops coming ends on its own")
    {
        reflector.sendStream({ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 }, false);
        REQUIRE(runUntil(step, [&]() { return mode.rxSquelchOpen(); }));
        REQUIRE(runUntil(step, [&]() { return !mode.rxSquelchOpen(); }));
        REQUIRE_FALSE(status.lsfOk);

        // The next stream is received as usual
        reflector.sendStream(10);
        REQUIRE(runUntil(step, [&]() { return mode.rxSquelchOpen(); }));
        REQUIRE(status.lsfOk);
        REQUIRE(runUntil(step, [&]() { return !mode.rxSquelchOpen(); }));
    }

    SECTION("PTT sends the voice stream to the reflector")
    {
        emulator_state.PTTstatus = true;
        REQUIRE(runUntil(step,
                         [&]() { return reflector.getFrames().size() >= 5; }));
        REQUIRE(status.opStatus == TX);

        // Keep-alives are answered while transmitting, too
        int pongs = reflector.pongs;
        REQUIRE(runUntil(step, [&]() { return reflector.pongs > pongs + 2; }));

        emulator_state.PTTstatus = false;
        REQUIRE(runUntil(step, [&]() { return status.opStatus == RX; }));
        REQUIRE(runUntil(step, [&]() {
            return reflector.getFrames().back().isLastFrame();
        }));

        // One stream, from the station callsign, with nothing missing
        std::vector<IpFrame> frames = reflector.getFrames();
        uint16_t streamId = frames[0].getStreamId();
        REQUIRE(streamId != 0);
        for (size_t i = 0; i < frames.size(); i++) {
            LinkSetupFrame lsf = frames[i].getLsf();
            REQUIRE(frames[i].getStreamId() == streamId);
            REQUIRE(frames[i].getFrameNumber() == i);
            REQUIRE(frames[i].isLastFrame() == (i == (frames.size() - 1)));
            REQUIRE(lsf.getSource() == Callsign("N0CALL"));
            REQUIRE(lsf.getDestination().isSpecial());
            REQUIRE(lsf.getType().fields.dataMode == DATAMODE_STREAM);
            REQUIRE(lsf.getType().fields.dataType == DATATYPE_VOICE);
        }
    }

    SECTION("A transmission ends with its link and waits for PTT again")
    {
        emulator_state.PTTstatus = true;
        REQUIRE(runUntil(step,
                         [&]() { return reflector.getFrames().size() >= 5; }));

        // The reflector drops the station, which is still talking
        reflector.drop();
        REQUIRE(runUntil(step, [&]() { return status.opStatus != TX; }));
        REQUIRE(status.reflLink == REFL_LINK_CONNECTING);
        size_t sent = reflector.getFrames().size();

        // The link is asked for again, from a new socket: the old one may
        // belong to a network which is no longer there
        REQUIRE(radio.stepUntil(
            [&]() { return status.reflLink == REFL_LINK_UP; }, RELINK_MS));
        std::vector<uint16_t> ports = reflector.getConnectPorts();
        REQUIRE(ports.size() == 2);
        REQUIRE(ports[0] != ports[1]);

        // PTT still pressed does not start talking again on its own
        radio.stepFor(300);
        REQUIRE(status.opStatus != TX);
        REQUIRE(reflector.getFrames().size() == sent);

        // Released, the mode listens again, and the next PTT transmits
        emulator_state.PTTstatus = false;
        REQUIRE(runUntil(step, [&]() { return status.opStatus == RX; }));

        emulator_state.PTTstatus = true;
        REQUIRE(runUntil(step, [&]() {
            return reflector.getFrames().size() >= sent + 5;
        }));
        std::vector<IpFrame> frames = reflector.getFrames();
        REQUIRE(frames[sent].getStreamId() != frames[0].getStreamId());
        REQUIRE(frames[sent].getFrameNumber() == 0);

        emulator_state.PTTstatus = false;
        REQUIRE(runUntil(step, [&]() { return status.opStatus == RX; }));
    }

    SECTION("PTT sends nothing when transmission is disabled")
    {
        status.txDisable = 1;
        status.pttDisable = 1;
        emulator_state.PTTstatus = true;

        // The link stays up, as the keep-alives still answered show
        int pongs = reflector.pongs;
        REQUIRE(runUntil(step, [&]() { return reflector.pongs > pongs + 3; }));
        REQUIRE(status.opStatus != TX);
        REQUIRE(reflector.getFrames().empty());
    }

    SECTION("A text message from the reflector is received as from the air")
    {
        struct m17Packet packet = {};
        struct pktDesc desc = { PKT_STATUS_SUBMITTED, &packet, sizeof(packet),
                                0 };
        REQUIRE(mode.addPacketRx(&desc) == 0);

        SECTION("Sent to this station")
        {
            reflector.sendMessage("N0CALL", "Hello");
            REQUIRE(runUntil(step, [&]() {
                return desc.status != PKT_STATUS_SUBMITTED;
            }));
            REQUIRE(strcmp(packet.dst, "N0CALL") == 0);
        }

        SECTION("Sent to everybody")
        {
            reflector.sendMessage("ALL", "Hello");
            REQUIRE(runUntil(step, [&]() {
                return desc.status != PKT_STATUS_SUBMITTED;
            }));
            REQUIRE(strcmp(packet.dst, "ALL") == 0);
        }

        SECTION("After ones for another station and on another channel")
        {
            status.m17_can = 2;
            status.canRxEn = 1;
            reflector.sendMessage("W1AW", "Not for you", 2);
            reflector.sendMessage("N0CALL", "Not here", 3);

            // Both went by: the keep-alives coming after them were answered
            int pongs = reflector.pongs;
            REQUIRE(
                runUntil(step, [&]() { return reflector.pongs > pongs + 2; }));
            REQUIRE(desc.status == PKT_STATUS_SUBMITTED);

            reflector.sendMessage("N0CALL", "Hello", 2);
            REQUIRE(runUntil(step, [&]() {
                return desc.status != PKT_STATUS_SUBMITTED;
            }));
        }

        REQUIRE(desc.status == PKT_STATUS_DONE);
        REQUIRE(strcmp(packet.src, "AB1CD") == 0);

        size_t textLen = 0;
        const char *text = smsPacket_getText(packet.payload, desc.res,
                                             &textLen);
        REQUIRE(text != nullptr);
        REQUIRE(textLen == 5);
        REQUIRE(memcmp(text, "Hello", 5) == 0);

        // Receiving a packet does not take the mode out of reception
        REQUIRE(status.opStatus == RX);
    }

    SECTION("A packet longer than its buffer is an error")
    {
        struct m17Packet packet = {};
        struct pktDesc desc = { PKT_STATUS_SUBMITTED, &packet, 20 + 4, 0 };
        REQUIRE(mode.addPacketRx(&desc) == 0);

        reflector.sendMessage("N0CALL", "Hello");
        REQUIRE(runUntil(step, [&]() {
            return desc.status != PKT_STATUS_SUBMITTED;
        }));
        REQUIRE(desc.status == PKT_STATUS_ERROR);
        REQUIRE(desc.res == -EIO);
    }

    SECTION("A text message is sent to the reflector as one datagram")
    {
        struct m17Packet packet = {};
        size_t len = 0;
        const char *dst = "AB1CD";

        SECTION("A short one, to a station")
        {
            len = smsPacket_format("Hello", 5, packet.payload,
                                   sizeof(packet.payload));
            REQUIRE(len == 7);
        }

        SECTION("One to everybody")
        {
            dst = M17_BROADCAST_CALLSIGN;
            len = smsPacket_format("Hello", 5, packet.payload,
                                   sizeof(packet.payload));
        }

        SECTION("The longest packet there is")
        {
            len = IpPacket::MAX_PAYLOAD;
            for (size_t i = 0; i < len; i++)
                packet.payload[i] = i;
        }

        strncpy(packet.src, "N0CALL", sizeof(packet.src));
        strncpy(packet.dst, dst, sizeof(packet.dst));
        status.m17_can = 5;

        struct pktDesc desc = { PKT_STATUS_SUBMITTED, &packet, 20 + len, 0 };
        REQUIRE(mode.addPacketTx(&desc) == 0);
        REQUIRE(runUntil(step, [&]() {
            return desc.status != PKT_STATUS_SUBMITTED;
        }));
        REQUIRE(desc.status == PKT_STATUS_DONE);
        REQUIRE(desc.res == static_cast<ssize_t>(len));

        // Both CRCs of the datagram were right, or it would not be here
        REQUIRE(runUntil(step,
                         [&]() { return reflector.getPackets().size() == 1; }));
        IpPacket sent = reflector.getPackets()[0];
        LinkSetupFrame lsf = sent.getLsf();
        REQUIRE(lsf.getSource() == Callsign("N0CALL"));
        REQUIRE(lsf.getDestination() == Callsign(dst));
        REQUIRE(lsf.getType().fields.dataMode == DATAMODE_PACKET);
        REQUIRE(lsf.getType().fields.dataType == DATATYPE_DATA);
        REQUIRE(lsf.getType().fields.CAN == 5);
        REQUIRE(sent.payloadSize() == len);
        REQUIRE(memcmp(sent.getPayload(), packet.payload, len) == 0);

        // Back to reception, with the link as it was and no stream sent
        REQUIRE(runUntil(step, [&]() { return status.opStatus == RX; }));
        REQUIRE(status.reflLink == REFL_LINK_UP);
        REQUIRE(reflector.getFrames().empty());
    }

    SECTION("A packet is not sent when transmission is locked out")
    {
        struct m17Packet packet = {};
        size_t len = smsPacket_format("Hello", 5, packet.payload,
                                      sizeof(packet.payload));
        strncpy(packet.src, "N0CALL", sizeof(packet.src));
        strncpy(packet.dst, "AB1CD", sizeof(packet.dst));
        status.txDisable = 1;
        status.pttDisable = 1;

        struct pktDesc desc = { PKT_STATUS_SUBMITTED, &packet, 20 + len, 0 };
        REQUIRE(mode.addPacketTx(&desc) == 0);
        REQUIRE(runUntil(step, [&]() {
            return desc.status != PKT_STATUS_SUBMITTED;
        }));
        REQUIRE(desc.status == PKT_STATUS_ERROR);
        REQUIRE(desc.res == -EPERM);

        int pongs = reflector.pongs;
        REQUIRE(runUntil(step, [&]() { return reflector.pongs > pongs + 2; }));
        REQUIRE(reflector.getPackets().empty());
    }

    // Leaving the mode leaves the reflector
    emulator_state.PTTstatus = false;
    mode.disable();
    REQUIRE(runUntil([]() { delayMs(1); },
                     [&]() { return reflector.disconnects == 1; }));
    REQUIRE_FALSE(reflector.linked);
}
