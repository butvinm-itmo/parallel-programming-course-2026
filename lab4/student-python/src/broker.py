"""Line-oriented client for lab4/harness.py. Each worker owns one connection."""

import asyncio
from contextlib import asynccontextmanager, suppress
from typing import AsyncGenerator, NamedTuple, Optional


class Chunk(NamedTuple):
    tag: str
    id: str
    rows: list[str]


class Record(NamedTuple):
    offset: int
    key: str
    category: str
    value: int


class Broker:
    def __init__(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        self.reader = reader
        self.writer = writer

    @classmethod
    @asynccontextmanager
    async def connect(cls, host: str, port: int) -> AsyncGenerator["Broker", None]:
        reader, writer = await asyncio.open_connection(host, port)
        try:
            yield cls(reader, writer)
        finally:
            writer.close()
            with suppress(ConnectionError):
                await writer.wait_closed()

    async def _request(self, command: str) -> str:
        self.writer.write((command + "\n").encode())
        await self.writer.drain()
        line = await self.reader.readline()
        if not line.endswith(b"\n"):
            raise ConnectionError("Broker closed the connection")
        reply = line.decode().rstrip("\r\n")
        if reply.startswith("ERR"):
            raise RuntimeError(reply)
        return reply

    async def _expect(self, command: str, expected: str = "OK") -> None:
        reply = await self._request(command)
        if reply != expected:
            raise RuntimeError(f"Expected {expected}, got {reply}")

    async def ping(self) -> None:
        await self._expect("PING", "PONG")

    async def poll(self) -> Optional[Chunk]:
        while True:
            reply = await self._request("POLL map_chunks")
            if reply == "DONE":
                return None
            if reply == "EMPTY":
                await asyncio.sleep(0.005)
                continue
            kind, tag, chunk_id, rows = reply.split(" ", 3)
            if kind != "MSG":
                raise RuntimeError(reply)
            return Chunk(tag, chunk_id, rows.split("|"))

    async def append(self, part: int, key: str, category: str, value: int) -> None:
        reply = await self._request(f"APPEND shuffle {part} {key} {category} {value}")
        if not reply.startswith("OK "):
            raise RuntimeError(reply)

    async def dlq(self, row: str) -> None:
        await self._expect(f"DLQ {row}")

    async def ack(self, tag: str) -> None:
        await self._expect(f"ACK map_chunks {tag}")

    async def offset(self, part: int) -> int:
        reply = await self._request(f"OFFSET {part}")
        if not reply.startswith("OFFSET "):
            raise RuntimeError(reply)
        return int(reply.split()[1])

    async def read(self, part: int, offset: int, limit: int = 128) -> Optional[list[Record]]:
        """Return None at EOF, or an empty list if no records are ready yet."""
        reply = await self._request(f"READ {part} {offset} {limit}")
        if reply == "EOF":
            return None
        if reply == "WAIT":
            return []
        kind, count, payload = reply.split(" ", 2)
        records = []
        for raw in payload.split(";"):
            pos, key, category, value = raw.split(",")
            records.append(Record(int(pos), key, category, int(value)))
        if kind != "RECORDS" or len(records) != int(count):
            raise RuntimeError("Invalid batch from broker")
        return records

    async def commit(self, part: int, offset: int) -> None:
        await self._expect(f"COMMIT {part} {offset}")

    async def result(self, part: int, category: str, total: int) -> None:
        await self._expect(f"RESULT {part} {category} {total}")
