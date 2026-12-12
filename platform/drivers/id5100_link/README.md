# ID-5100 head <-> main link

Shared by the head (STM32F101) and main (RX610) targets. Spec: [LINK_PROTOCOL.md](LINK_PROTOCOL.md).

- `id5100_link.c/.h` — freestanding C99 (no libc), framing + message packing.
- `rtx_ID5100_proxy.c` — head: `rtx.h` over the link.
- `store_ID5100_head.c`, `records_ID5100.c` — head: `nvmem.h` and `cps_io.h` over the link,
  and the settings/channel/contact records.
- `test/test.sh` — host tests: C and Python framing and messages (each decodes the other's
  frames) and the head's records against OpenRTX's struct layout.
- `id5100_link.py` — reference implementation and bench tool:
  `uv run id5100_link.py play-main /dev/tty.usbserial-XXXX [--store cp.json]` (PC plays the
  main for a lone head, serving settings and a codeplug from a JSON file),
  `uv run id5100_link.py store PORT show|dump OUT.json|load IN.json` (PC reads or writes
  the settings and codeplug a main holds),
  `uv run id5100_link.py play-head socket://localhost:5555` (PC plays the head for a main or QEMU),
  `uv run id5100_link.py selftest`.
