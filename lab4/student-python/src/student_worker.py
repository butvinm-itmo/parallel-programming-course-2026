import asyncio
import zlib
from collections import Counter
from typing import Optional

from broker import Broker, Chunk


def partition(category: str, partitions: int) -> int:
    # Unlike Python's hash(), CRC32 is stable across worker processes.
    return zlib.crc32(category.encode()) % partitions


def parse_order(row: str) -> Optional[tuple[str, str, int, str]]:
    fields = row.split(",")
    if len(fields) != 4:
        return None

    order_id, category, amount, status = fields

    if not order_id.strip() or not category.strip():
        return None

    if status not in ("PAID", "PENDING", "CANCELLED"):
        return None

    if not amount.isascii() or not amount.isdigit():
        return None

    # Bound conversion even for malformed rows with thousands of digits.
    digits = amount.lstrip("0") or "0"
    if len(digits) > 19:
        return None

    value = int(digits)
    if value > 2**63 - 1:
        return None

    return order_id, category, value, status


async def map(chunk: Chunk, partitions: int, level: int, broker: Broker) -> None:
    totals = Counter()

    for row in chunk.rows:
        order = parse_order(row)
        if order is None:
            await broker.dlq(row)
            continue

        order_id, category, amount, status = order
        if status != "PAID":
            continue

        if level == 1:
            await broker.append(partition(category, partitions), order_id, category, amount)
        else:
            totals[category] += amount

    for category, total in totals.items():
        # A redelivery has a new tag but the same chunk ID.
        key = f"{chunk.id}:{category}"
        await broker.append(partition(category, partitions), key, category, total)

    await broker.ack(chunk.tag)


async def reduce(part: int, level: int, broker: Broker) -> None:
    totals = Counter()
    seen = set()
    offset = await broker.offset(part)

    while (batch := await broker.read(part, offset)) is not None:
        if not batch:
            await asyncio.sleep(0.005)
            continue

        for record in batch:
            if level == 4:
                if record.key in seen:
                    continue

                seen.add(record.key)

            totals[record.category] += record.value

        # Commit the whole batch, including any duplicates at the end.
        offset = batch[-1].offset + 1
        await broker.commit(part, offset)

    for category, total in totals.items():
        if total:
            await broker.result(part, category, total)
