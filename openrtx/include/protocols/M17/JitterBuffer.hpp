/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef JITTERBUFFER_H
#define JITTERBUFFER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include "protocols/M17/IpFrame.hpp"
#include "protocols/M17/LinkSetupFrame.hpp"

namespace M17
{

/**
 * Jitter buffer for an M17 stream received over IP. A network delivers the
 * frames of a stream at an uneven pace, sometimes out of order and sometimes
 * not at all, while the codec has to be fed one frame every 40 ms: this class
 * holds the frames for a short while, puts them back in order by their frame
 * number and hands them out at an even pace.
 *
 * The class does no I/O and keeps no clock: the application passes it the
 * frames it receives and the current time, and asks it at each turn whether a
 * frame is due. A missing frame is concealed: the first of a run by repeating
 * the last 20 ms of speech played, the following ones with silence, since a
 * longer repetition sounds like a tone.
 *
 * When the buffer runs dry the stream is held back for up to MAX_STRETCH
 * frames, so that a sender slightly slower than this station costs one
 * concealed frame now and then and not the stream. After that the playout
 * stops and starts over from the next frame received. Frames coming too late
 * to be played are dropped and a burst too long for the buffer drops its
 * oldest frames, so that the delay never grows past the buffer.
 */
class JitterBuffer
{
public:
    /**
     * Constructor.
     */
    JitterBuffer();

    /**
     * Destructor.
     */
    ~JitterBuffer();

    /**
     * Drop the stream being received and everything buffered.
     */
    void reset();

    /**
     * Add a received stream frame. The first frame of a stream opens it and
     * starts the delay before its playout.
     *
     * @param frame: stream frame, with a valid CRC.
     * @param now: current time, in milliseconds.
     */
    void push(const IpFrame &frame, const int64_t now);

    /**
     * Get the next frame to play, when it is time to: one every 40 ms, the
     * first of a stream DEPTH frames after it was received, or as soon as
     * more than those are waiting. The frame is then available through
     * getLsf() and getPayload() until the next call.
     *
     * @param now: current time, in milliseconds.
     * @return true when a frame, received or concealed, is to be played.
     */
    bool pop(const int64_t now);

    /**
     * Check if a stream is being received.
     *
     * @return true from the first frame received of a stream until its last
     * frame is played, or until the stream times out.
     */
    bool streamOpen() const
    {
        return state != State::IDLE;
    }

    /**
     * Get the Link Setup Frame of the frame to play. For a concealed frame it
     * is the one of the frame played before.
     *
     * @return the Link Setup Frame, with a valid CRC.
     */
    LinkSetupFrame getLsf() const
    {
        return out.getLsf();
    }

    /**
     * Get the payload of the frame to play.
     *
     * @return a pointer to the 16 bytes of payload.
     */
    const uint8_t *getPayload() const
    {
        return out.getPayload();
    }

    /**
     * Check if the frame to play stands in for a missing one.
     *
     * @return true if the frame was concealed.
     */
    bool isConcealed() const
    {
        return concealRun > 0;
    }

    /**
     * Get the number of frames of the stream that were concealed, either
     * lost on the way or late.
     *
     * @return number of concealed frames, for the current or latest stream.
     */
    uint16_t lostFrames() const
    {
        return lost;
    }

    /**
     * Get the number of frames of the stream that were received and not
     * played: duplicates, frames coming after their turn and the oldest ones
     * of a burst too long for the buffer.
     *
     * @return number of dropped frames, for the current or latest stream.
     */
    uint16_t droppedFrames() const
    {
        return dropped;
    }

    /// Time between two frames of a stream, in milliseconds.
    static constexpr int64_t FRAME_MS = 40;

    /// Frames received before the playout of a stream starts: the delay added
    /// to the voice, 160 ms, and how late a frame can be without being lost.
    /// A reflector forwards frames as they come and its clients are mostly
    /// hotspots and phones on home and mobile networks, where the delay of a
    /// packet commonly swings by some tens of milliseconds and now and then
    /// by more than a hundred. Four frames cover that and keep the total
    /// mouth to ear delay well below what makes a half-duplex conversation
    /// awkward.
    static constexpr uint8_t DEPTH = 4;

    /// Frames the buffer can hold: room for a burst twice the usual depth.
    static constexpr uint8_t CAPACITY = 8;

    /// Frames a stream is held back for when the buffer runs dry, before the
    /// playout stops.
    static constexpr uint8_t MAX_STRETCH = DEPTH;

    /// A stream ends after this time without frames.
    static constexpr int64_t STREAM_TIMEOUT_MS = 1000;

private:
    /**
     * Open a stream on its first frame received.
     *
     * @param frame: first frame received.
     * @param now: current time, in milliseconds.
     */
    void start(const IpFrame &frame, const int64_t now);

    /**
     * Close the stream.
     *
     * @param now: current time, in milliseconds.
     * @param ended: true if the frames of this stream still to come have to
     * be ignored, false if they are to open it again.
     */
    void close(const int64_t now, const bool ended);

    /**
     * Check if a frame belongs to a stream closed a short while ago.
     *
     * @param id: stream identifier of the frame.
     * @param now: current time, in milliseconds.
     * @return true if the frame has to be ignored.
     */
    bool isStraggler(const uint16_t id, const int64_t now) const;

    /**
     * Empty all the slots of the buffer.
     */
    void clearSlots();

    /**
     * Drop the oldest frames of the buffer, moving the playout forward.
     *
     * @param frames: number of frame numbers to skip.
     */
    void skip(const uint16_t frames);

    /**
     * Find where a frame goes in the buffer, making room for it if needed.
     *
     * @param frameNum: frame number.
     * @param offset: set to the distance of the frame from the next to play.
     * @return false if the frame is too late to be played.
     */
    bool place(const uint16_t frameNum, uint16_t &offset);

    /**
     * Take the next frame out of its slot, as the one to play.
     */
    void take();

    /**
     * Make the frame to play out of the one played before it.
     */
    void conceal();

    /**
     * Status of the buffer.
     */
    enum class State : uint8_t {
        IDLE,      ///< No stream.
        BUFFERING, ///< Stream open, waiting before starting its playout.
        PLAYING,   ///< Handing out a frame every 40 ms.
        STARVED,   ///< Ran dry for too long, waiting for a frame.
    };

    /// Bitmask for the frame sequence number.
    static constexpr uint16_t FN_MASK = 0x7FFF;

    /// Frame numbers span 15 bits: a step longer than this goes backwards.
    static constexpr uint16_t FN_HALF_RANGE = 0x4000;

    /// Size of a Codec2 frame, half the payload of a stream frame.
    static constexpr size_t CODEC_FRAME_SIZE = 8;

    /// 20 ms of silence in Codec2 3200 mode, as in mrefd's packet.cpp.
    static constexpr std::array<uint8_t, CODEC_FRAME_SIZE> SILENCE = {
        0x01, 0x00, 0x09, 0x43, 0x9c, 0xe4, 0x21, 0x08,
    };

    std::array<IpFrame, CAPACITY> slots; ///< Frames waiting for their turn.
    std::array<bool, CAPACITY> filled;   ///< Slots holding a frame.
    IpFrame out;                         ///< Frame to play.
    int64_t nextDue;                     ///< Time the next frame is due.
    int64_t lastRx;                      ///< Time of the latest frame.
    int64_t oldTime;                     ///< Time the old stream was closed.
    uint16_t streamId;                   ///< Identifier of the stream.
    uint16_t oldStreamId;                ///< Identifier of the old stream.
    uint16_t nextFn;                     ///< Number of the next frame to play.
    uint16_t lost;                       ///< Frames concealed.
    uint16_t dropped;                    ///< Frames received and not played.
    uint8_t count;                       ///< Slots holding a frame.
    uint8_t concealRun;                  ///< Frames concealed in a row.
    uint8_t stretch;                     ///< Frames the stream is held back.
    State state;                         ///< Status of the buffer.
    bool oldValid;                       ///< The old stream is to be ignored.
};

} // namespace M17

#endif // JITTERBUFFER_H
