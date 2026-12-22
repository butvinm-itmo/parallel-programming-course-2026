"""Level 2 worker with a hardware CSV filter and combiner on UART channel B."""

import asyncio
import os
import struct
import sys
import time
from contextlib import contextmanager
from pathlib import Path
from typing import Generator

import ftdi1

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "student-python" / "src"))
from broker import Broker
from main import reducer
from student_worker import partition


CATEGORIES = ("books", "toys", "electronics", "groceries", "clothing", "home", "sports", "beauty")
REPLY = struct.Struct("<B8Q")
BAUD = 460800


@contextmanager
def serial_port() -> Generator[ftdi1.context, None, None]:
    dev = ftdi1.new()
    dev.module_detach_mode = ftdi1.AUTO_DETACH_REATACH_SIO_MODULE
    serial = os.environ.get("SIPEED_SERIAL", "2025030317")

    try:
        if ftdi1.set_interface(dev, ftdi1.INTERFACE_B) < 0:
            raise OSError(ftdi1.get_error_string(dev))

        if ftdi1.usb_open_desc(dev, 0x0403, 0x6010, None, serial) < 0:
            raise OSError(ftdi1.get_error_string(dev))

        try:
            if (
                ftdi1.set_baudrate(dev, BAUD) < 0
                or ftdi1.set_line_property(dev, ftdi1.BITS_8, ftdi1.STOP_BIT_1, ftdi1.NONE) < 0
                or ftdi1.setflowctrl(dev, ftdi1.SIO_DISABLE_FLOW_CTRL) < 0
                or ftdi1.setdtr_rts(dev, 1, 1) < 0
            ):
                raise OSError(ftdi1.get_error_string(dev))

            # Discard any boot banner buffered by the onboard USB debugger.
            dev.usb_read_timeout = 100
            deadline = time.monotonic() + 0.2
            while time.monotonic() < deadline:
                if ftdi1.read_data(dev, 4096)[0] < 0:
                    raise OSError(ftdi1.get_error_string(dev))

            yield dev
        finally:
            ftdi1.usb_close(dev)
    finally:
        ftdi1.free(dev)


def combine(dev: ftdi1.context, rows: list[str]) -> tuple[int, ...]:
    request = b"\x02" + "|".join(rows).encode("ascii") + b"|\x03"

    # Pace bursts to the physical UART. The debugger has a small TX FIFO.
    for pos in range(0, len(request), 192):
        packet = request[pos:pos + 192]
        if ftdi1.write_data(dev, packet) != len(packet):
            raise OSError(f"Incomplete UART write: {ftdi1.get_error_string(dev)}")
        time.sleep(len(packet) * 10 / BAUD + 0.0005)

    reply = bytearray()
    deadline = time.monotonic() + 2
    while len(reply) < REPLY.size:
        n, data = ftdi1.read_data(dev, REPLY.size - len(reply))
        if n < 0 or time.monotonic() > deadline:
            raise OSError(f"Received {len(reply)}/65 bytes. Load the combiner with make demo-load.")
        reply.extend(data[:n])

    magic, *totals = REPLY.unpack(reply)
    if magic != 0xA5:
        raise ValueError(f"Bad reply header: {magic:#x}")
    return tuple(totals)


async def mapper(host: str, port: int, partitions: int) -> None:
    start = time.monotonic()
    count = 0
    with serial_port() as dev:
        async with Broker.connect(host, port) as broker:
            while (chunk := await broker.poll()) is not None:
                totals = await asyncio.to_thread(combine, dev, chunk.rows)

                for category, total in zip(CATEGORIES, totals, strict=True):
                    if total:
                        key = f"{chunk.id}:{category}"
                        await broker.append(partition(category, partitions), key, category, total)

                await broker.ack(chunk.tag)

                count += 1
                if count == 1 or count % 10 == 0:
                    elapsed = time.monotonic() - start
                    print(
                        f"FPGA  {chunk.id}  books={totals[0]}  toys={totals[1]}  {elapsed:.1f}s",
                        flush=True,
                    )


async def main(host: str, port: int, maps: int, partitions: int, level: int) -> None:
    if maps != 1 or level != 2:
        raise ValueError("This demo requires --map-workers 1 --level 2")

    await asyncio.gather(
        mapper(host, port, partitions),
        *(reducer(host, port, p, level) for p in range(partitions)),
    )


if __name__ == "__main__":
    asyncio.run(main(sys.argv[1], *map(int, sys.argv[2:])))
