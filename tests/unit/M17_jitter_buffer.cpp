/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include "protocols/M17/Callsign.hpp"
#include "protocols/M17/Datatypes.hpp"
#include "protocols/M17/IpFrame.hpp"
#include "protocols/M17/JitterBuffer.hpp"
#include "protocols/M17/LinkSetupFrame.hpp"

using namespace M17;

static constexpr int64_t FRAME_MS = 40;
static constexpr int64_t DELAY_MS = 160; // Four frames of buffering
static constexpr int64_t STEP_MS = 5;    // Pace of the calls to pop()
static constexpr uint16_t STREAM_ID = 0x1234;
static constexpr int REPEAT = -1;        // A concealed frame repeating speech
static constexpr int SILENCE = -2;       // A concealed frame of silence

// 20 ms of silence in Codec2 3200 mode
static constexpr std::array<uint8_t, 8> SILENCE_FRAME = {
    0x01, 0x00, 0x09, 0x43, 0x9c, 0xe4, 0x21, 0x08,
};

/**
 * A frame reaching the buffer at a given time.
 */
struct arrival {
    int64_t time;  ///< Time of arrival, in milliseconds.
    IpFrame frame; ///< Frame received.
};

/**
 * A frame handed out by the buffer.
 */
struct playout {
    int64_t time; ///< Time the frame was handed out, in milliseconds.
    int frame;    ///< Frame number, REPEAT or SILENCE.
};

/**
 * Build a stream frame whose payload tells its frame number: the first half
 * holds it as it is, the second half with the top bit set.
 *
 * @param frameNum: frame number.
 * @param isLast: true for the last frame of the stream.
 * @param streamId: stream identifier.
 * @return the frame, with a valid CRC.
 */
static IpFrame makeFrame(const uint16_t frameNum, const bool isLast = false,
                         const uint16_t streamId = STREAM_ID)
{
    LinkSetupFrame lsf;
    lsf.setSource(Callsign("AB1CD"));

    payload_t payload;
    std::fill(payload.begin(), payload.begin() + 8, frameNum & 0x7F);
    std::fill(payload.begin() + 8, payload.end(), (frameNum & 0x7F) | 0x80);

    IpFrame frame;
    frame.setStreamId(streamId);
    frame.setLsf(lsf);
    frame.setFrameNumber(frameNum);
    frame.setPayload(payload);
    if (isLast)
        frame.lastFrame();

    frame.updateCrc();
    return frame;
}

/**
 * Tell what the frame handed out by the buffer is.
 *
 * @param buffer: buffer whose pop() just returned true.
 * @return the frame number carried by the payload, REPEAT or SILENCE.
 */
static int classify(const JitterBuffer &buffer)
{
    const uint8_t *payload = buffer.getPayload();
    if (buffer.isConcealed() == false) {
        REQUIRE(payload[8] == (payload[0] | 0x80));
        return payload[0];
    }

    // A concealed frame is twice the same 20 ms
    REQUIRE(std::equal(payload, payload + 8, payload + 8));
    if (std::equal(SILENCE_FRAME.begin(), SILENCE_FRAME.end(), payload))
        return SILENCE;

    return REPEAT;
}

/**
 * Feed a buffer the frames of a list at their time of arrival, calling pop()
 * every STEP_MS, and collect what the buffer hands out.
 *
 * @param buffer: buffer under test.
 * @param arrivals: frames, sorted by time of arrival.
 * @param from: time to start from, in milliseconds.
 * @param until: time to stop at, in milliseconds.
 * @return the frames handed out, in order.
 */
static std::vector<playout> run(JitterBuffer &buffer,
                                const std::vector<arrival> &arrivals,
                                const int64_t from, const int64_t until)
{
    std::vector<playout> played;
    size_t next = 0;

    for (int64_t now = from; now <= until; now += STEP_MS) {
        while ((next < arrivals.size()) && (arrivals[next].time <= now)) {
            buffer.push(arrivals[next].frame, now);
            next++;
        }

        if (buffer.pop(now))
            played.push_back({ now, classify(buffer) });
    }

    return played;
}

/**
 * Get the frames of a list still to come at a given time.
 *
 * @param arrivals: frames, sorted by time of arrival.
 * @param time: time already reached, in milliseconds.
 * @return the frames arriving later than that.
 */
static std::vector<arrival> after(const std::vector<arrival> &arrivals,
                                  const int64_t time)
{
    std::vector<arrival> rest;
    for (const auto &a : arrivals) {
        if (a.time > time)
            rest.push_back(a);
    }

    return rest;
}

/**
 * Get the frames handed out by the buffer without their times.
 *
 * @param played: frames handed out.
 * @return frame numbers, REPEAT and SILENCE, in order.
 */
static std::vector<int> frames(const std::vector<playout> &played)
{
    std::vector<int> list;
    for (const auto &p : played)
        list.push_back(p.frame);

    return list;
}

/**
 * Build the arrivals of a stream coming at an even pace from time zero.
 *
 * @param count: number of frames, the last one closing the stream.
 * @return the frames, one every 40 ms.
 */
static std::vector<arrival> evenStream(const uint16_t count)
{
    std::vector<arrival> arrivals;
    for (uint16_t i = 0; i < count; i++)
        arrivals.push_back({ i * FRAME_MS, makeFrame(i, i == (count - 1)) });

    return arrivals;
}

TEST_CASE("Jitter buffer delays a stream and keeps its pace", "[m17][jitter]")
{
    JitterBuffer buffer;
    REQUIRE_FALSE(buffer.streamOpen());
    REQUIRE_FALSE(buffer.pop(0));

    auto played = run(buffer, evenStream(20), 0, 2000);

    // Every frame once, in order, each 160 ms after it came
    REQUIRE(played.size() == 20);
    for (int i = 0; i < static_cast<int>(played.size()); i++) {
        REQUIRE(played[i].frame == i);
        REQUIRE(played[i].time == (DELAY_MS + (i * FRAME_MS)));
    }

    REQUIRE(buffer.lostFrames() == 0);
    REQUIRE(buffer.droppedFrames() == 0);
    REQUIRE_FALSE(buffer.streamOpen());
}

TEST_CASE("Jitter buffer reports the stream from its first frame",
          "[m17][jitter]")
{
    JitterBuffer buffer;
    buffer.push(makeFrame(0), 0);

    REQUIRE(buffer.streamOpen());
    REQUIRE_FALSE(buffer.pop(DELAY_MS - 1));
    REQUIRE(buffer.pop(DELAY_MS));
    REQUIRE(buffer.getLsf().valid());
    REQUIRE(buffer.getLsf().getSource() == Callsign("AB1CD"));
    REQUIRE_FALSE(buffer.isConcealed());

    // One frame at a time
    REQUIRE_FALSE(buffer.pop(DELAY_MS));
}

TEST_CASE("Jitter buffer puts frames back in order", "[m17][jitter]")
{
    JitterBuffer buffer;
    auto arrivals = evenStream(12);

    SECTION("Neighbours swapped")
    {
        std::swap(arrivals[4].frame, arrivals[5].frame);
        std::swap(arrivals[8].frame, arrivals[9].frame);
    }

    SECTION("First frame coming second")
    {
        std::swap(arrivals[0].frame, arrivals[1].frame);
    }

    SECTION("A frame three places late")
    {
        // Frame 3 is due at 280 ms and comes at 220 ms
        IpFrame late = arrivals[3].frame;
        arrivals.erase(arrivals.begin() + 3);
        arrivals.insert(arrivals.begin() + 5, arrival{ 220, late });
    }

    auto played = frames(run(buffer, arrivals, 0, 2000));
    REQUIRE(played == std::vector<int>{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 });
    REQUIRE(buffer.lostFrames() == 0);
    REQUIRE(buffer.droppedFrames() == 0);
}

TEST_CASE("Jitter buffer absorbs frames coming late", "[m17][jitter]")
{
    JitterBuffer buffer;
    auto arrivals = evenStream(12);

    // Frames 4 to 6 are held up on the way and come together, 120 ms late
    arrivals[4].time = 280;
    arrivals[5].time = 280;
    arrivals[6].time = 280;
    std::sort(arrivals.begin(), arrivals.end(),
              [](const arrival &a, const arrival &b) {
                  return a.time < b.time;
              });

    auto played = run(buffer, arrivals, 0, 2000);
    REQUIRE(played.size() == 12);
    for (int i = 0; i < static_cast<int>(played.size()); i++) {
        REQUIRE(played[i].frame == i);
        REQUIRE(played[i].time == (DELAY_MS + (i * FRAME_MS)));
    }
}

TEST_CASE("Jitter buffer conceals lost frames", "[m17][jitter]")
{
    JitterBuffer buffer;
    auto arrivals = evenStream(12);

    SECTION("One frame: the last 20 ms played are repeated")
    {
        arrivals.erase(arrivals.begin() + 5);

        auto played = frames(run(buffer, arrivals, 0, 320));
        REQUIRE(played == std::vector<int>{ 0, 1, 2, 3, 4 });

        REQUIRE(buffer.pop(360));
        REQUIRE(buffer.isConcealed());
        REQUIRE(buffer.getLsf().getSource() == Callsign("AB1CD"));
        for (size_t i = 0; i < 16; i++)
            REQUIRE(buffer.getPayload()[i] == (4 | 0x80));

        played = frames(run(buffer, after(arrivals, 320), 365, 2000));
        REQUIRE(played == std::vector<int>{ 6, 7, 8, 9, 10, 11 });
        REQUIRE(buffer.lostFrames() == 1);
    }

    SECTION("Three frames in a row: a repetition, then silence")
    {
        arrivals.erase(arrivals.begin() + 5, arrivals.begin() + 8);

        auto played = frames(run(buffer, arrivals, 0, 2000));
        REQUIRE(played
                == std::vector<int>{ 0, 1, 2, 3, 4, REPEAT, SILENCE, SILENCE, 8,
                                     9, 10, 11 });
        REQUIRE(buffer.lostFrames() == 3);
    }

    SECTION("The frame before the last one")
    {
        arrivals.erase(arrivals.begin() + 10);

        auto played = frames(run(buffer, arrivals, 0, 2000));
        REQUIRE(
            played
            == std::vector<int>{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, REPEAT, 11 });
        REQUIRE_FALSE(buffer.streamOpen());
    }

    // The loss of frames does not change the pace nor the delay
    REQUIRE(buffer.droppedFrames() == 0);
}

TEST_CASE("Jitter buffer drops repeated and overdue frames", "[m17][jitter]")
{
    JitterBuffer buffer;
    auto arrivals = evenStream(12);

    SECTION("A frame received twice")
    {
        arrivals.insert(arrivals.begin() + 4, arrivals[3]);

        auto played = frames(run(buffer, arrivals, 0, 2000));
        REQUIRE(played
                == std::vector<int>{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 });
        REQUIRE(buffer.lostFrames() == 0);
    }

    SECTION("A frame coming after its turn")
    {
        // Frame 3 is due at 280 ms
        IpFrame late = arrivals[3].frame;
        arrivals.erase(arrivals.begin() + 3);
        arrivals.insert(arrivals.begin() + 7, arrival{ 300, late });

        auto played = frames(run(buffer, arrivals, 0, 2000));
        REQUIRE(
            played
            == std::vector<int>{ 0, 1, 2, REPEAT, 4, 5, 6, 7, 8, 9, 10, 11 });
        REQUIRE(buffer.lostFrames() == 1);
    }

    REQUIRE(buffer.droppedFrames() == 1);
}

TEST_CASE("Jitter buffer holds back a stream which runs dry", "[m17][jitter]")
{
    JitterBuffer buffer;
    std::vector<arrival> arrivals;

    // The sender stops for a while after frame 5, then goes on where it was
    for (uint16_t i = 0; i < 6; i++)
        arrivals.push_back({ i * FRAME_MS, makeFrame(i) });

    SECTION("For three frames: nothing of the stream is skipped")
    {
        for (uint16_t i = 6; i < 12; i++) {
            int64_t time = (i + 7) * FRAME_MS;
            arrivals.push_back({ time, makeFrame(i, i == 11) });
        }

        // Frames 0 to 5 play until 360 ms, frame 6 comes at 520 ms
        auto played = run(buffer, arrivals, 0, 2000);
        REQUIRE(frames(played)
                == std::vector<int>{ 0, 1, 2, 3, 4, 5, REPEAT, SILENCE, SILENCE,
                                     6, 7, 8, 9, 10, 11 });

        // Without a gap: the codec gets a frame every 40 ms all the way
        for (size_t i = 1; i < played.size(); i++)
            REQUIRE((played[i].time - played[i - 1].time) == FRAME_MS);
    }

    SECTION("For longer: the playout stops and starts over")
    {
        // A whole second of frames lost on the way
        for (uint16_t i = 30; i < 36; i++) {
            int64_t time = i * FRAME_MS;
            arrivals.push_back({ time, makeFrame(i, i == 35) });
        }

        auto played = run(buffer, arrivals, 0, 1000);
        REQUIRE(frames(played)
                == std::vector<int>{ 0, 1, 2, 3, 4, 5, REPEAT, SILENCE, SILENCE,
                                     SILENCE });
        REQUIRE(buffer.streamOpen());

        // Starting over with the same delay as a new stream
        played = run(buffer, after(arrivals, 1000), 1005, 3000);
        REQUIRE(frames(played) == std::vector<int>{ 30, 31, 32, 33, 34, 35 });
        REQUIRE(played[0].time == ((30 * FRAME_MS) + DELAY_MS));
        REQUIRE_FALSE(buffer.streamOpen());
    }
}

TEST_CASE("Jitter buffer closes a stream which stops coming", "[m17][jitter]")
{
    JitterBuffer buffer;
    std::vector<arrival> arrivals;
    for (uint16_t i = 0; i < 6; i++)
        arrivals.push_back({ i * FRAME_MS, makeFrame(i) });

    // Frame 5 comes at 200 ms: the stream is over one second later
    run(buffer, arrivals, 0, 1200);
    REQUIRE(buffer.streamOpen());
    REQUIRE_FALSE(buffer.pop(1201));
    REQUIRE_FALSE(buffer.streamOpen());

    // It opens again if it was only the network being away
    buffer.push(makeFrame(60), 2400);
    REQUIRE(buffer.streamOpen());
    REQUIRE(buffer.pop(2400 + DELAY_MS));
    REQUIRE(classify(buffer) == 60);
}

TEST_CASE("Jitter buffer bounds its delay", "[m17][jitter]")
{
    JitterBuffer buffer;
    std::vector<arrival> arrivals;

    SECTION("A burst opening the stream is played at once")
    {
        for (uint16_t i = 0; i < 6; i++)
            arrivals.push_back({ 0, makeFrame(i) });

        auto played = run(buffer, arrivals, 0, 400);
        REQUIRE(played[0].frame == 0);
        REQUIRE(played[0].time == 0);
        REQUIRE(buffer.droppedFrames() == 0);
    }

    SECTION("A burst longer than the buffer loses its oldest frames")
    {
        for (uint16_t i = 0; i < 12; i++)
            arrivals.push_back({ 0, makeFrame(i, i == 11) });

        // Frames 0 to 7 fill the buffer, frame 8 keeps the newest three
        auto played = run(buffer, arrivals, 0, 2000);
        REQUIRE(frames(played) == std::vector<int>{ 5, 6, 7, 8, 9, 10, 11 });
        REQUIRE(played[0].time == 0);
        REQUIRE(buffer.droppedFrames() == 5);
    }
}

TEST_CASE("Jitter buffer follows the frame numbers when they wrap",
          "[m17][jitter]")
{
    JitterBuffer buffer;
    std::vector<arrival> arrivals;
    for (uint16_t i = 0; i < 12; i++) {
        uint16_t frameNum = (0x7FFA + i) & 0x7FFF;
        arrivals.push_back({ i * FRAME_MS, makeFrame(frameNum, i == 11) });
    }

    // Reordered and with a loss right across the wrap
    std::swap(arrivals[5].frame, arrivals[6].frame);
    arrivals.erase(arrivals.begin() + 8);

    auto played = frames(run(buffer, arrivals, 0, 2000));
    REQUIRE(played
            == std::vector<int>{ 0x7A, 0x7B, 0x7C, 0x7D, 0x7E, 0x7F, 0, 1,
                                 REPEAT, 3, 4, 5 });
    REQUIRE(buffer.lostFrames() == 1);
}

TEST_CASE("Jitter buffer tells one stream from the next", "[m17][jitter]")
{
    JitterBuffer buffer;
    auto arrivals = evenStream(6);

    SECTION("Frames coming after the last one are ignored")
    {
        auto played = frames(run(buffer, arrivals, 0, 600));
        REQUIRE(played == std::vector<int>{ 0, 1, 2, 3, 4, 5 });
        REQUIRE_FALSE(buffer.streamOpen());

        buffer.push(makeFrame(4), 610);
        REQUIRE_FALSE(buffer.streamOpen());
    }

    SECTION("A new stream opens right after the last frame")
    {
        for (uint16_t i = 0; i < 4; i++) {
            int64_t time = 400 + (i * FRAME_MS);
            arrivals.push_back({ time, makeFrame(i + 20, i == 3, 0x4321) });
        }

        auto played = frames(run(buffer, arrivals, 0, 2000));
        REQUIRE(played == std::vector<int>{ 0, 1, 2, 3, 4, 5, 20, 21, 22, 23 });
    }

    SECTION("A new stream takes over one which never ended")
    {
        arrivals.pop_back();
        for (uint16_t i = 0; i < 4; i++) {
            int64_t time = 200 + (i * FRAME_MS);
            arrivals.push_back({ time, makeFrame(i + 20, i == 3, 0x4321) });
        }

        // A frame of the old stream, late, must not bring it back
        arrivals.insert(arrivals.end() - 2, arrival{ 250, makeFrame(5) });

        auto played = frames(run(buffer, arrivals, 0, 2000));
        REQUIRE(played == std::vector<int>{ 0, 20, 21, 22, 23 });
        REQUIRE(buffer.droppedFrames() == 0);
    }
}

TEST_CASE("Jitter buffer reset drops the stream", "[m17][jitter]")
{
    JitterBuffer buffer;
    run(buffer, evenStream(6), 0, 200);
    REQUIRE(buffer.streamOpen());

    buffer.reset();
    REQUIRE_FALSE(buffer.streamOpen());
    REQUIRE_FALSE(buffer.pop(240));
}
