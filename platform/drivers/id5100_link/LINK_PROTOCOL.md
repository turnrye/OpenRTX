# ID-5100 head <-> main link protocol (v2, rtx-level split)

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
v2 adds the storage messages (0x08-0x0B, 0x89-0x8C); everything in v1 is unchanged.
HELLO / HELLO_ACK carry `proto_ver`; a v1 main ignores the storage messages, so a v2
head times out and runs on defaults.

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
| 0x03 | PLATFORM | `volume u8` (head pot -> main audio volume) |
| 0x04 | SET_TIME | `datetime` (7 bytes) |
| 0x05 | SHUTDOWN | empty - main powers the radio down |
| 0x06 | PING | empty |
| 0x08 | SETTINGS_GET | empty - answered by SETTINGS |
| 0x09 | SETTINGS_PUT | `data[1..240]` - answered by STORE_RESULT (kind 0) |
| 0x0A | CPS_READ | `kind u8, index u16` - answered by CPS_RECORD |
| 0x0B | CPS_WRITE | `kind u8, index u16, record` - answered by STORE_RESULT |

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
| 0x82 | RTX_STATUS | `cfg_seq_applied u8, opStatus u8, flags u8, rssi i32, vbat_mV u16, mic_level u8` |
| 0x83 | M17_INFO | `dst[10], src[10], link[10], refl[10], meta_text[53]` - on change (later) |
| 0x84 | TIME | `datetime` (7 bytes) - every second |
| 0x86 | PONG | `uptime_ms u32, crc_errors u16, overruns u16` |
| 0x88 | ENTER_LOADER | empty - head jumps to Icom's resident loader (for reflashing over the cable) |
| 0x89 | SETTINGS | `status u8, store_state u8, data[]` (data only when status is OK) |
| 0x8A | CPS_RECORD | `status u8, kind u8, index u16, record` (record only when status is OK) |
| 0x8B | STORE_RESULT | `status u8, kind u8, index u16` |
| 0x8C | STORE_STATE | `store_state u8, cps_gen u16` - every second and on change |

RTX_STATUS `flags`: bit0 squelch open, bit1 PTT pressed, bit2 lsfOk. Sent at 10 Hz and on
change. `datetime` = `hour, minute, second, day, date, month, year` (one byte each, as
OpenRTX's `datetime_t`).

## Storage (v2)
Settings and the codeplug are kept in the main unit's EEPROM; the head reads and writes
them with these messages, one request at a time, and matches a reply by its type and
`kind, index`. The main never interprets a record: it stores the bytes the head sent.

`status`: 0 OK, 1 NOT_FOUND (no such record, or no settings stored), 2 NOT_INIT (the
EEPROM has no OpenRTX area: settings are held in RAM only, the codeplug is empty and
read-only), 3 BAD_REQUEST (length, kind or index), 4 IO_ERROR (EEPROM not answering),
5 FULL.

`store_state`: 0 ok, 1 not initialised (blank or stock EEPROM; the main waits for
`eeinit` on its [DATA] console, see the main README), 2 unsupported (an OpenRTX area of
another layout version, left alone), 3 failed (no EEPROM). `cps_gen` changes whenever the
codeplug changes; the head empties its record cache when it does.

`kind`: 0 settings (STORE_RESULT only), 1 channel, 2 contact, 3 bank, 4 info.

- **CPS_READ** of an index below the count returns the record. **CPS_WRITE** of an index
  below the count replaces the record; the index equal to the count appends one. No
  insertion or removal.
- **Info** (read): `ch_count, ct_count, b_count, ch_max, ct_max, b_max, bank_max_ch`
  (u16 each; the main holds 1024 / 512 / 62, 239 channels a bank). Info (write):
  `ch_count, ct_count, b_count`, each at most the current one: truncates.
- **Channel** (94 bytes) and **contact** (39 bytes) are OpenRTX's `channel_t`, up to its
  squelch, M17 destination and meta text, and `contact_t` as its binary codeplug lays them
  out on a little-endian target (packed, bit-fields from bit 0). Channel: `mode u8,
  bw:2|rx_only:1|m17_can:4 u8, power u32, rx u32, tx u32,
  scanList u8, groupList u8, name[32], descr[32], lat_int i8, lat_dec u16, lon_int i16,
  lon_dec u16, altitude u16, info[5]`; for FM `info` is `rxToneEn:1|rxTone:7,
  txToneEn:1|txTone:7, 0, 0, 0` (CTCSS table indices). Contact: `name[32], mode u8,
  info[6]`.
- **Bank**: `name[32], ch_count u16, channel u16[ch_count]` (at most 239).
- **Settings** (head-defined, 179 bytes): `version u8 (1), settings fields (84 bytes:
  brightness, contrast, sqlLevel, voxLevel, utc_timezone i8, gps_enabled, callsign[10],
  display_timer:4|m17_can:4, vp flags, m17_can_rx, m17_dest[10], showBatteryIcon,
  gpsSetTime, M17_meta_text[53]), VFO channel (94 bytes)`. sqlLevel, m17_can, m17_dest and
  M17_meta_text are the VFO channel's.

The head fetches the settings at boot (up to 2 s, defaults if the main does not answer),
keeps them in RAM and writes them back 2 s after they last changed. Codeplug records are
fetched on demand through a 12-record cache plus the last bank.

## Safety rules (main side)
- **No TX before the first valid RTX_CONFIG**: the main forces txDisable until the head has
  configured a frequency.
- TX is gated by the main's own PTT input and the configured txDisable/pttDisable; the head
  never keys the transmitter directly.
- Link loss (no frame for 2 s): the main keeps receiving on the last configuration, stays
  TX-capable only on that configuration, and re-enters the HELLO handshake.

## Reserved
0x07 / 0x87 PKT_TX / PKT_RX for `rtx_addPacketTx/Rx` (M17 data), not used in v2.
