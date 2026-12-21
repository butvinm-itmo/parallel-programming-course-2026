"""Run an RTL testbench, optionally as the Level 0 worker of harness.py."""

import os
import sys
from pathlib import Path

from cocotb_tools.check_results import get_results
from cocotb_tools.runner import get_runner


ROOT = Path(__file__).resolve().parents[1]


def main(top: str, *args: str) -> None:
    env = {"BROKER_PORT": ""}
    if args:
        host, port, _maps, _parts, level = args
        if (top, host, level) != ("broker_ping", "127.0.0.1", "0"):
            raise SystemExit("Only the local Level 0 broker is supported")
        env["BROKER_PORT"] = port

    build = ROOT / "build" / ("integration" if args else top)
    waves = os.getenv("WAVES") == "1"
    runner = get_runner("icarus")
    runner.build(
        sources=sorted((ROOT / "rtl").glob("*.v")),
        hdl_toplevel=top,
        parameters={"HALF_PERIOD": 5} if top == "top" else {},
        build_dir=build,
        timescale=("1ns", "1ps"),
        always=True,
        waves=waves,
    )

    results = runner.test(
        hdl_toplevel=top,
        test_module=f"test_{top}",
        build_dir=build,
        extra_env=env,
        waves=waves,
    )
    tests, failures = get_results(results)
    if not tests or failures:
        raise SystemExit(f"{top}: {failures} failures in {tests} tests")


if __name__ == "__main__":
    main(sys.argv[1], *sys.argv[2:])
