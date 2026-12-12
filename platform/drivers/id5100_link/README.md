# ID-5100 head <-> main link

Shared by the head (STM32F101) and main (RX610) targets. Spec: [LINK_PROTOCOL.md](LINK_PROTOCOL.md).

- `id5100_link.c/.h` — freestanding C99 (no libc), framing + message packing.
- `test_link.c` — host test: `cc -std=c99 -Wall -Wextra -o test_link test_link.c id5100_link.c && ./test_link`
- `id5100_link.py` — reference implementation and bench tool:
  `uv run id5100_link.py play-main /dev/tty.usbserial-XXXX` (PC plays the main for a lone head),
  `uv run id5100_link.py play-head socket://localhost:5555` (PC plays the head for a main or QEMU),
  `uv run id5100_link.py selftest`.
