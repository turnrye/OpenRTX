/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRARECORDS_H
#define TETRARECORDS_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

/**
 * Reader of the file the Linux emulator keeps of what its TETRA station
 * transmits, /tmp/tetra_uplink.raw, while the emulator still writes it.
 *
 * The file holds the bursts, each with the sample of the reception its slot
 * starts at, and between them how far the reception got: every burst that
 * starts less than three slots after that is in the file by then.
 */
class TetraRecords
{
public:
    /**
     * A burst as the emulator wrote it. The samples start with the slot.
     */
    struct Burst {
        uint32_t start;                 ///< Sample its slot starts at.
        uint32_t frequency;             ///< Frequency it is sent on, Hz.
        uint8_t mn;                     ///< Multiframe.
        uint8_t fn;                     ///< Frame.
        uint8_t tn;                     ///< Slot.
        uint8_t kind;                   ///< Kind of burst.
        std::vector<int16_t> hertz;     ///< Frequency of each sample, 48 kHz.
        std::vector<int16_t> amplitude; ///< Amplitude of each sample.
    };

    /**
     * Constructor.
     *
     * @param path: the file, which may not exist yet.
     */
    explicit TetraRecords(const char *path);

    /**
     * Destructor.
     */
    ~TetraRecords();

    /**
     * Take what the emulator wrote since the last time.
     *
     * @param bursts: the new bursts are appended to it.
     * @return false if the file holds something else than records.
     */
    bool read(std::vector<Burst> &bursts);

    /**
     * @return samples the emulator had received when it last told.
     */
    uint32_t received() const
    {
        return tick;
    }

    /**
     * Slots ahead of its reception the emulator decides what it sends.
     */
    static constexpr uint32_t LEAD_SLOTS = 3;

private:
    static constexpr size_t BURST_HEADER = 20; ///< Bytes before the samples.
    static constexpr size_t TICK_SIZE = 8;     ///< Bytes of a tick record.

    FILE *file;                                ///< The file, once it exists.
    const char *path;                          ///< Its name.
    std::vector<uint8_t> pending;              ///< Bytes of a partial record.
    uint32_t tick;                             ///< Samples it received.
};

#endif /* TETRARECORDS_H */
