<!--
SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors

SPDX-License-Identifier: GPL-3.0-or-later
-->

# ID-5100 head <-> main link protocol (v3, rtx-level split)

OpenRTX runs on both CPUs, split at its own UI/radio boundary (`rtx.h`):

- **Head (STM32F101):** OpenRTX UI, state, display, keys/encoders, touch, GPS. Its
  `nvmem.h` / `cps_io.h` are proxies too: settings and the codeplug live on the main. Its radio is an **rtx proxy** that forwards `rtx_configure()` over this link
  and answers `rtx_getStatus()`, `rtx_getRssi()`, `rtx_rxSquelchOpen()` from the main's
  reports. Platform values that live on the main (battery, PTT, mic level, clock) also come
  from the main's reports.
- **Main (RX610):** OpenRTX's `rtx` task, op-modes (FM first), the RX610 radio driver,
  PTT, audio/volume, RTC, and the settings and codeplug in its EEPROM. A link endpoint
  feeds received configuration into the real `rtx_configure()`, reports status back and
  serves the storage messages.

## Versions
v2 added the storage messages (0x08-0x0B, 0x89-0x8C). v3 replaces v2's head-defined
settings record (SETTINGS_GET/PUT, SETTINGS: 0x08, 0x09, 0x89, now unused) with the
head's NVM area (NVM_READ/WRITE, NVM_DATA: 0x0C, 0x0D, 0x8D), carries the whole codeplug
v0.2 channel (158 bytes, was 94) and adds POWER_OFF (0x85). Everything else is unchanged.
HELLO / HELLO_ACK carry `proto_ver` and keep their layout. Mixed versions fail safe: a
v1 or v2 main ignores NVM_READ, so a v3 head times out and runs on defaults, and the v2
main's 94-byte channel records fail the v3 head's length check; a v3 main ignores
0x08/0x09 and refuses a 94-byte channel write (BAD_REQUEST), so a v2 head runs on
defaults and its own length check refuses the v3 main's 158-byte records.

## Physical
UART 8N1, 3.3 V TTL, head USART3 <-> main SCI1 over the J301/J3 link.
LINK_BAUD = 38400, the stock rate, which both ends are known to divide exactly. Traffic is
about 1.6 kbit/s, so a faster rate buys nothing.

## Framing
`COBS(type u8, seq u8, body..., crc16) 0x00`. CRC-16/CCITT-FALSE over type..body,
little-endian. Payload (type+seq+body) at most 1024 bytes. Receivers resync on `0x00`
and drop/count bad frames. **All multi-byte fields little-endian**, packed byte by byte
(the main CPU is big-endian; never memcpy a struct onto the wire).

## Head -> main
| type | name | body |
|---|---|---|
| 0x01 | HELLO | `proto_ver u8, fw_ver u16` - resent every 200 ms until HELLO_ACK |
| 0x02 | RTX_CONFIG | see below (42 bytes) |
| 0x03 | PLATFORM | `vol_a u8, vol_b u8, sql_a u8, sql_b u8` (the head's four pots; a 1-byte body is the legacy form: band A volume only) |
| 0x04 | SET_TIME | `datetime` (7 bytes) |
| 0x05 | SHUTDOWN | empty - main powers the radio down |
| 0x06 | PING | empty |
| 0x0A | CPS_READ | `kind u8, index u16` - answered by CPS_RECORD |
| 0x0B | CPS_WRITE | `kind u8, index u16, record` - answered by STORE_RESULT |
| 0x0C | NVM_READ | `offset u16, len u16` - answered by NVM_DATA |
| 0x0D | NVM_WRITE | `offset u16, len u16, data[len]` - answered by STORE_RESULT (kind 0, index = offset) |
| 0x0E | DEBUG_STATS | UI timing, every second while linked - debug heads only, see Debug |

RTX_CONFIG body (the configuration half of `rtxStatus_t`):
`cfg_seq u8, opMode u8, flags u8, rxFrequency u32, txFrequency u32, txPower_mW u32,
sqlLevel u8, rxTone u16, txTone u16, m17_can u8, m17_flags u8, src_addr[10], dst_addr[10]`.
`flags`: bits 0-1 bandwidth, 2 txDisable, 3 pttDisable, 4 scan, 5 rxToneEn, 6 txToneEn,
7 toneEn. `m17_flags`: bit0 canRxEn, bit1 invertRxPhase. The head bumps `cfg_seq` on every
`rtx_configure()` and resends every 500 ms until the main reports that seq as applied.

## Main -> head
| type | name | body |
|---|---|---|
| 0x81 | HELLO_ACK | `proto_ver u8, fw_ver u16, caps u8` (bit0 FM, bit1 M17) |
| 0x82 | RTX_STATUS | `cfg_seq_applied u8, opStatus u8, flags u8, rssi i32, vbat_mV u16, mic_level u8`; flags: b0 = squelch open, b1 = PTT, b2 = LSF OK, b3 = the mic's UP key held, b4 = the mic's DOWN key held |
| 0x83 | M17_INFO | `dst[10], src[10], link[10], refl[10], meta_text[53]` - on change (later) |
| 0x84 | TIME | `datetime` (7 bytes) - every second |
| 0x85 | POWER_OFF | empty - the radio is about to lose power: the head shuts down, saving its settings, and answers SHUTDOWN |
| 0x86 | PONG | `uptime_ms u32, crc_errors u16, overruns u16` |
| 0x88 | ENTER_LOADER | empty - head jumps to Icom's resident loader (for reflashing over the cable) |
| 0x8A | CPS_RECORD | `status u8, kind u8, index u16, record` (record only when status is OK) |
| 0x8B | STORE_RESULT | `status u8, kind u8, index u16` |
| 0x8C | STORE_STATE | `store_state u8, cps_gen u16` - every second and on change |
| 0x8D | NVM_DATA | `status u8, store_state u8, offset u16, data[len]` (no data when status is BAD_REQUEST) |
| 0x8E | DEBUG_TAP | `x u16, y u16, hold_ms u16` - debug heads only, see Debug |

RTX_STATUS `flags`: bit0 squelch open, bit1 PTT pressed, bit2 lsfOk. Sent at 10 Hz and on
change. `datetime` = `hour, minute, second, day, date, month, year` (one byte each, as
OpenRTX's `datetime_t`).

## Storage (v3)
Settings and the codeplug are kept in the main unit's EEPROM; the head reads and writes
them with these messages, one request at a time, and matches a reply by its type and
`kind, index` (NVM_DATA: its `offset`). The main never interprets what it stores: the
NVM area and the records are the bytes the head sent.

`status`: 0 OK, 1 NOT_FOUND (no such record, or nothing written to the NVM area yet),
2 NOT_INIT (the EEPROM has no OpenRTX area: the NVM area is held in RAM only, the
codeplug is empty and read-only), 3 BAD_REQUEST (length, kind, index or range), 4
IO_ERROR (EEPROM not answering), 5 FULL.

`store_state`: 0 ok, 1 not initialised (blank or stock EEPROM; the main waits for
`eeinit` on its [DATA] console, see the main README), 2 unsupported (an OpenRTX area of
another layout version, such as layout 1 of link v2, left alone until `eeinit`), 3
failed (no EEPROM). `cps_gen` changes whenever the codeplug changes; the head empties its
record cache when it does.

### NVM area
512 bytes the head uses as its settings memory, laid out as OpenRTX's own NVM partitions
(as the Linux emulator's state file): 0x000-0x0FF the VFO (`vfo.c`: version u16 and
`channel_t`, in 16-byte slices each after its CRC-8), 0x100-0x17F and 0x180-0x1FF the
two copies of the settings (`settings.c`: magic "OPNX", length, counter, CRC, `struct
settings`). Both are OpenRTX's in-memory layouts on the head (little-endian). An area
never written reads as 0xFF with status NOT_FOUND.

The head reads the whole area at boot (2 s at most; defaults if the main does not
answer) into a RAM mirror. `settings.c` and `vfo.c` write the mirror, as on any radio:
changes are saved once they have not changed for 3 s, and on shutdown. The head sends the
changed 16-byte blocks back as one NVM_WRITE per span, and sends them again if no
STORE_RESULT comes or it is not OK or NOT_INIT. A head that booted without the main asks
for the area once the link is up and writes it back only if the main holds nothing.

On POWER_OFF the head stops (`platform_pwrButtonStatus()` false): `state_terminate()`
saves the settings and the VFO, then the head writes the area back and waits for the
result (1 s at most) before it sends SHUTDOWN.

### Codeplug
`kind`: 0 the NVM area (STORE_RESULT only), 1 channel, 2 contact, 3 bank, 4 info.

- **CPS_READ** of an index below the count returns the record. **CPS_WRITE** of an index
  below the count replaces the record; the index equal to the count appends one. No
  insertion or removal.
- **Info** (read): `ch_count, ct_count, b_count, ch_max, ct_max, b_max, bank_max_ch`
  (u16 each; the main holds 1024 / 256 / 42, 239 channels a bank). Info (write):
  `ch_count, ct_count, b_count`, each at most the current one: truncates.
- **Channel** (158 bytes) and **contact** (39 bytes) are OpenRTX's `channel_t` and
  `contact_t` as its binary codeplug (v0.2) lays them out on a little-endian target
  (packed, bit-fields from bit 0). Channel: `mode u8, bw:2|rx_only:1|m17_can:4 u8,
  power u32, rx u32, tx u32, scanList u8, groupList u8, name[32], descr[32], lat_int i8,
  lat_dec u16, lon_int i16, lon_dec u16, altitude u16, info[5], m17_dest[10],
  M17_meta_text[53], sqlLevel u8`; for FM `info` is `rxToneEn:1|rxTone:7,
  txToneEn:1|txTone:7, 0, 0, 0` (CTCSS table indices). Contact: `name[32], mode u8,
  info[6]`.
- **Bank**: `name[32], ch_count u16, channel u16[ch_count]` (at most 239).

Codeplug records are fetched on demand through a 12-record cache plus the last bank.

## Safety rules (main side)
- **No TX before the first valid RTX_CONFIG**: the main forces txDisable until the head has
  configured a frequency.
- TX is gated by the main's own PTT input and the configured txDisable/pttDisable; the head
  never keys the transmitter directly.
- Link loss (no frame for 2 s): the main keeps receiving on the last configuration, stays
  TX-capable only on that configuration, and re-enters the HELLO handshake.

## Debug
For the bench, in heads built with `-Did5100_debug=true`; the main ignores DEBUG_STATS. **DEBUG_STATS** (77 bytes) is the head's
UI loop over the window since the last one, times in microseconds:
`core_hz u32, window_ms u16, window_cycles u32, loops u16, loop_max u32`, then for each
stage input, sync, paint and flush `count u16, avg u32, max u32`, then `rows u16,
busy u32, events u16, event_max u32, event_last u32, tap u32, flash_acr u8`.

- `loops`: UI loop passes; `loop_max` the longest time between two, which is how
  long the touch panel can go unread.
- Stages: input (touch, keys and the event, `ui_updateFSM`), sync (the view takes the
  radio state), paint (the dirty rows drawn), flush (sent to the display). `rows`:
  rows flushed. `busy`: the four stages' total.
- `window_cycles`: DWT cycles in the window. The counter keeps running while the core
  sleeps, so this is not a CPU load; use `busy` against `window_ms` for the UI's share.
- `events`: input events whose screen was flushed in the same loop pass, `event_*` from
  the event to the end of that flush. `tap`: the last DEBUG_TAP, from its release to
  the end of the flush (0 if none).
- `flash_acr`: the flash wait states (bits 0-2) and prefetch (bit 4).

**DEBUG_TAP** presses the touch panel at `x, y` (screen coordinates) for `hold_ms`,
then releases it, as a finger would. Only heads built with `-Did5100_debug=true`
answer it.

## Reserved
0x07 / 0x87 PKT_TX / PKT_RX for `rtx_addPacketTx/Rx` (M17 data), not used yet.
