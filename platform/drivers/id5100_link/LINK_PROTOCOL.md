# ID-5100 head <-> main link protocol (v1, rtx-level split)

OpenRTX runs on both CPUs, split at its own UI/radio boundary (`rtx.h`):

- **Head (STM32F101):** OpenRTX UI, state, settings/codeplug, display, keys/encoders,
  touch, GPS. Its radio is an **rtx proxy** that forwards `rtx_configure()` over this link
  and answers `rtx_getStatus()`, `rtx_getRssi()`, `rtx_rxSquelchOpen()` from the main's
  reports. Platform values that live on the main (battery, PTT, mic level, clock) also come
  from the main's reports.
- **Main (RX610):** OpenRTX's `rtx` task, op-modes (FM first), the RX610 radio driver,
  PTT, audio/volume, RTC. A link endpoint feeds received configuration into the real
  `rtx_configure()` and reports status back.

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

RTX_STATUS `flags`: bit0 squelch open, bit1 PTT pressed, bit2 lsfOk. Sent at 10 Hz and on
change. `datetime` = `hour, minute, second, day, date, month, year` (one byte each, as
OpenRTX's `datetime_t`).

## Safety rules (main side)
- **No TX before the first valid RTX_CONFIG**: the main forces txDisable until the head has
  configured a frequency.
- TX is gated by the main's own PTT input and the configured txDisable/pttDisable; the head
  never keys the transmitter directly.
- Link loss (no frame for 2 s): the main keeps receiving on the last configuration, stays
  TX-capable only on that configuration, and re-enters the HELLO handshake.

## Reserved
0x07 / 0x87 PKT_TX / PKT_RX for `rtx_addPacketTx/Rx` (M17 data), not used in v1.
