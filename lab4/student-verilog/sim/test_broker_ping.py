import os
import socket
from typing import Protocol

import cocotb
from cocotb.clock import Clock
from cocotb.handle import LogicArrayObject, LogicObject
from cocotb.triggers import FallingEdge


class BrokerPing(Protocol):
    clk: LogicObject
    reset: LogicObject
    tx_data: LogicArrayObject
    tx_valid: LogicObject
    tx_ready: LogicObject
    rx_data: LogicArrayObject
    rx_valid: LogicObject
    rx_ready: LogicObject
    done: LogicObject
    error: LogicObject


async def send_request(dut: BrokerPing) -> bytes:
    dut.reset.value = 1
    dut.rx_valid.value = 0
    dut.rx_data.value = 0
    dut.tx_ready.value = 0
    Clock(dut.clk, 10, unit="ns").start()
    await FallingEdge(dut.clk)
    dut.reset.value = 0
    await FallingEdge(dut.clk)

    request = bytearray()
    for _ in range(5):
        assert dut.tx_valid.value and not dut.rx_ready.value
        byte = int(dut.tx_data.value)

        # Stall the sender for one cycle before accepting each byte.
        await FallingEdge(dut.clk)
        assert dut.tx_valid.value and int(dut.tx_data.value) == byte
        dut.tx_ready.value = 1
        await FallingEdge(dut.clk)
        dut.tx_ready.value = 0
        request.append(byte)

    assert not dut.tx_valid.value and dut.rx_ready.value
    assert request == b"PING\n"
    return bytes(request)


async def receive_reply(dut: BrokerPing, reply: bytes) -> None:
    for byte in reply:
        assert dut.rx_ready.value and not dut.done.value
        dut.rx_valid.value = 0
        await FallingEdge(dut.clk)

        dut.rx_data.value = byte
        dut.rx_valid.value = 1
        await FallingEdge(dut.clk)

    dut.rx_valid.value = 0
    assert dut.done.value and not dut.rx_ready.value


@cocotb.test()
async def ping_pong(dut: BrokerPing) -> None:
    request = await send_request(dut)
    port = os.environ.get("BROKER_PORT")
    if port:
        # The simulator provides the transport until the W5500 driver exists.
        with socket.create_connection(("127.0.0.1", int(port)), timeout=3) as sock:
            sock.sendall(request)
            with sock.makefile("rb") as stream:
                reply = stream.readline(64)
    else:
        reply = b"PONG\n"

    await receive_reply(dut, reply)
    assert not dut.error.value


@cocotb.test()
async def rejects_bad_terminator(dut: BrokerPing) -> None:
    await send_request(dut)
    await receive_reply(dut, b"PONG!")
    assert dut.error.value
