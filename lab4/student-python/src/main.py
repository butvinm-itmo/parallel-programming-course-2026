import asyncio
import sys

from broker import Broker
import student_worker


async def mapper(host: str, port: int, partitions: int, level: int) -> None:
    while True:
        async with Broker.connect(host, port) as broker:
            try:
                while (chunk := await broker.poll()) is not None:
                    await student_worker.map(chunk, partitions, level, broker)
                return
            except ConnectionError:
                # The broker requeues unfinished chunks. Start with a new POLL.
                continue


async def reducer(host: str, port: int, part: int, level: int) -> None:
    async with Broker.connect(host, port) as broker:
        await student_worker.reduce(part, level, broker)


async def main(host: str, port: int, maps: int, partitions: int, level: int) -> None:
    if level == 0:
        async with Broker.connect(host, port) as broker:
            await broker.ping()
        return

    workers = [mapper(host, port, partitions, level) for _ in range(maps)]
    workers.extend(reducer(host, port, p, level) for p in range(partitions))
    await asyncio.gather(*workers)


if __name__ == "__main__":
    asyncio.run(main(sys.argv[1], *map(int, sys.argv[2:])))
