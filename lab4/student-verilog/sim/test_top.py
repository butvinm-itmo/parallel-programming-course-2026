from typing import Protocol

import cocotb
from cocotb.clock import Clock
from cocotb.handle import IntegerObject, LogicObject
from cocotb.triggers import FallingEdge


class Top(Protocol):
    HALF_PERIOD: IntegerObject
    clk: LogicObject
    led_n: LogicObject


@cocotb.test()
async def heartbeat(dut: Top) -> None:
    half_period = int(dut.HALF_PERIOD.value)
    Clock(dut.clk, 10, unit="ns").start()

    for cycle in range(1, 4 * half_period + 1):
        await FallingEdge(dut.clk)
        assert int(dut.led_n.value) == 1 - (cycle // half_period) % 2
