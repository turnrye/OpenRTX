/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PEER_H
#define PEER_H

#include "hwconfig.h"
#include "core/datetime.h"
#include "core/call_info.h"
#include "interfaces/chardev.h"
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * core/peer: OpenRTX on several processors of one radio.
 *
 * One processor holds the radio (CONFIG_PEER_RADIO): it masters the state,
 * the settings that belong to the radio and the codeplug. The others show a
 * user interface (CONFIG_PEER_UI): they mirror the state, propose changes to
 * it, and keep the settings of their own screen. Readings and controls cross
 * as values, the keys of a processor without a screen as events. Each link
 * between two processors is an rtxlink line.
 *
 * A single-processor radio defines neither and does not build this module.
 * The functions are called from the threads noted on each; peer_task() runs
 * on a thread of its own and does the input and output of every link.
 */

/** Version of the protocol, sent in the hello of each link. */
#define PEER_PROTO_VERSION 1

/** Ports of core/peer on an rtxlink line. */
enum peerPort {
    PEER_PORT_LINK = 0x10,   ///< Hello, ping, power off
    PEER_PORT_STATE = 0x11,  ///< The state groups
    PEER_PORT_VALUES = 0x12, ///< Readings and controls
    PEER_PORT_EVENTS = 0x13, ///< Keys of a processor without a screen
    PEER_PORT_STORE = 0x14,  ///< Codeplug and settings storage
    PEER_PORT_TARGET = 0x20, ///< First of the ports a target uses (to 0x2F)
};

/** Flags of a link, on the radio's side. */
enum peerLinkFlags {
    PEER_LINK_FRONT = 0x01,     ///< This UI receives the radio's key events
    PEER_LINK_REMOTE_TX = 0x02, ///< This UI may key the transmitter
};

/**
 * A link to another processor of the radio.
 */
struct peerLink {
    const struct chardev *dev; ///< The line, initialised by the target
    uint32_t rate;             ///< Bytes a second the line carries
    uint8_t flags;             ///< PEER_LINK_*, radio side
    uint8_t area;              ///< Radio side: the UI's settings area
};

/**
 * Readings and controls carried as values. A reading is sent by the radio,
 * a control by a UI; the latest value wins.
 */
enum peerValue {
    PEER_RSSI = 0,   ///< Radio: RSSI, dBm
    PEER_OP_STATUS,  ///< Radio: rtxStatus_t.opStatus
    PEER_SQUELCH,    ///< Radio: squelch open
    PEER_LSF_OK,     ///< Radio: an M17 LSF was received
    PEER_VBAT,       ///< Radio: supply voltage, mV
    PEER_MIC_LEVEL,  ///< Radio: microphone level
    PEER_PTT,        ///< Radio: PTT pressed
    PEER_VOLUME,     ///< Radio: the volume it plays at
    PEER_REFL_STATE, ///< Radio: state of the M17 reflector link
    PEER_RSSI_B,     ///< Radio: RSSI of the other receiver (CONFIG_DUAL_RX)
    PEER_SQUELCH_B,  ///< Radio: the other receiver's squelch open
    PEER_KNOB_VOL,   ///< UI: volume control, 0-255
    PEER_KNOB_VOL_B, ///< UI: second receiver's volume control
    PEER_KNOB_SQL,   ///< UI: squelch control, 0-255
    PEER_KNOB_SQL_B, ///< UI: second receiver's squelch control
    PEER_VALUE_COUNT,
};

/** What a storage request reads or writes. */
enum peerStoreKind {
    PEER_KIND_NVM = 0, ///< The UI's settings area
    PEER_KIND_CHANNEL = 1,
    PEER_KIND_CONTACT = 2,
    PEER_KIND_BANK = 3,
    PEER_KIND_INFO = 4,
};

/** Longest record or area block a storage message carries. */
#define PEER_STORE_DATA_MAX 512

/**
 * The radio's storage, implemented by the target. Records are in the
 * codeplug's v0.2 binary layout and are stored as they come: the radio does
 * not interpret them. Each returns zero on success or a negative errno code:
 * -ENOENT no such record (or nothing written there yet), -ENODEV no storage
 * initialised, -EINVAL a bad request, -ENOSPC full, -EIO the device failed.
 */
struct peerStoreOps {
    int (*read)(uint8_t kind, uint32_t index, uint8_t *data, size_t *len);
    int (*write)(uint8_t kind, uint32_t index, const uint8_t *data, size_t len);
    int (*areaRead)(uint8_t area, uint32_t offset, uint8_t *data, size_t len);
    int (*areaWrite)(uint8_t area, uint32_t offset, const uint8_t *data,
                     size_t len);
    uint8_t (*state)(void); ///< 0 ok, 1 not initialised, 2 unsupported, 3 failed
    uint16_t (*generation)(void); ///< Changes whenever the codeplug changes
};

/**
 * What a target adds to core/peer. Every member may be NULL.
 */
struct peerTarget {
    /** Every tick of the peer thread: read controls, publish readings. */
    void (*poll)(long long now);
    /** Radio: a UI control changed. */
    void (*onValue)(enum peerValue value, int32_t v);
    /** Radio: a UI set the clock. */
    void (*onSetTime)(const datetime_t *t);
    /** A frame on one of the target's ports. */
    void (*onFrame)(uint8_t port, const uint8_t *payload, size_t len);
    /** Radio: the state changed what the rtx is configured with. */
    void (*onConfigure)(void);
    /** Radio: the storage behind the codeplug and the settings areas. */
    const struct peerStoreOps *store;
};

/**
 * Start core/peer on the given links, with the global state. Called once,
 * before the state is loaded: a UI reads its settings through its link.
 *
 * @param links: links of this processor, kept by the caller.
 * @param n: number of links.
 * @param target: the target's hooks, kept by the caller.
 * @return zero on success, a negative errno code otherwise.
 */
int peer_init(const struct peerLink *links, size_t n,
              const struct peerTarget *target);

/**
 * Do the input and output of every link. Called every few milliseconds by
 * the peer thread.
 */
void peer_task(void);

/**
 * @return true while a UI's link to the radio is up (UI), or while at least
 * one UI is linked (radio).
 */
bool peer_linkUp(void);

/**
 * UI: whether the state was received from the radio since the link came up.
 * Until then the state holds nothing worth showing.
 *
 * @return true once every group was received.
 */
bool peer_synced(void);

/**
 * UI: apply the changes received from the radio to the state, then propose
 * the state's own changes to the radio. Called by the UI thread after the
 * UI has run, holding state_mutex.
 */
void peer_uiSync(void);

#ifdef CONFIG_DUAL_RX
/**
 * UI: select the other tuner. The next peer_uiSync() swaps the tuners in the
 * state, so the screen shows it at once, and the radio follows. Called by
 * the UI thread, holding state_mutex.
 */
void peer_selectOtherTuner(void);
#endif

/**
 * Get a value: on a UI, the radio's latest reading; on the radio, the
 * latest control of any UI.
 *
 * @param value: value.
 * @return its latest value, 0 if none arrived.
 */
int32_t peer_value(enum peerValue value);

/**
 * Publish a value: a reading (radio) or a control (UI). Sent if it changed.
 *
 * @param value: value.
 * @param v: its value.
 */
void peer_setValue(enum peerValue value, int32_t v);

/**
 * Radio: publish the call a receiver hears. Sent if it changed.
 *
 * @param call: the call, OPMODE_NONE as its mode for none.
 */
void peer_setCall(const struct callInfo *call);

/**
 * UI: get the call the radio hears, as last received.
 *
 * @param call: filled with it, cleared if none arrived.
 * @return true if the radio heard one since the link came up.
 */
bool peer_call(struct callInfo *call);

/**
 * UI: get the operating modes the radio runs.
 *
 * @return bit n set for mode n (enum opmode), 0 when the radio did not say.
 */
uint32_t peer_radioModes(void);

/**
 * Get the time: on a UI, the radio's clock as last received.
 *
 * @param t: filled with the time, left as is if none arrived.
 * @return true if a time arrived since the link came up.
 */
bool peer_getTime(datetime_t *t);

/**
 * Radio: publish the time of its clock. UI: ask the radio to set its clock.
 *
 * @param t: time.
 */
void peer_setTime(const datetime_t *t);

/**
 * Radio: publish the keys held on a device of the radio without a screen,
 * as OpenRTX key codes. Sent to the front UI when they change.
 *
 * @param source: device, as the target numbers them.
 * @param held: keys held now.
 */
void peer_setKeys(uint8_t source, uint32_t held);

/**
 * UI: get the keys held on the radio's devices, as OpenRTX key codes.
 *
 * @return keys held, 0 unless this UI is the front one.
 */
uint32_t peer_keys(void);

/**
 * Send a frame on a target port to every linked processor.
 *
 * @param port: port, PEER_PORT_TARGET to PEER_PORT_TARGET + 15.
 * @param payload: payload.
 * @param len: length.
 * @return zero on success, -ENOBUFS if it cannot be queued now.
 */
int peer_sendTarget(uint8_t port, const uint8_t *payload, size_t len);

/**
 * Radio: tell every UI the radio is about to lose power.
 */
void peer_powerOff(void);

/**
 * Radio: whether every UI linked when peer_powerOff() was called answered,
 * or two seconds passed.
 *
 * @return true when the radio may power off.
 */
bool peer_powerOffDone(void);

/**
 * UI: whether the radio said it is about to lose power.
 *
 * @return true once it did.
 */
bool peer_powerOffAsked(void);

/**
 * UI: write back what is left of the settings, then tell the radio this UI
 * is ready to lose power. Called once the state is saved.
 */
void peer_shutdown(void);

/**
 * UI: read or write the radio's storage, waiting for the answer.
 *
 * @param write: true to write, false to read.
 * @param kind: peerStoreKind.
 * @param index: record index, or offset in the settings area.
 * @param data: what to write, or filled with what was read.
 * @param len: bytes to write, or the room in data; set to the bytes read.
 * @param timeout: longest wait, in milliseconds.
 * @return zero on success or a negative errno code, as peerStoreOps, plus
 * -ETIMEDOUT when the radio did not answer and -EBUSY while another request
 * waits. The calling thread runs the link while it waits.
 */
int peer_store(bool write, uint8_t kind, uint32_t index, uint8_t *data,
               size_t *len, unsigned timeout);

/**
 * UI: the radio's storage state and codeplug generation, as last received.
 *
 * @param gen: filled with the generation, may be NULL.
 * @return 0 ok, 1 not initialised, 2 unsupported, 3 failed, 0xFF unknown.
 */
uint8_t peer_storeState(uint16_t *gen);

#ifdef __cplusplus
}
#endif

#endif // PEER_H
