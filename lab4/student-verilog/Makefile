.DEFAULT_GOAL := check
.DELETE_ON_ERROR:

export PATH := $(CURDIR)/.venv/bin:$(CURDIR)/.tools/usr/bin:$(PATH)
export YOWASP_CACHE_DIR := $(CURDIR)/.venv/wasm
YOSYS   ?= yowasp-yosys
NEXTPNR ?= yowasp-nextpnr-himbaechel-gowin
PACK    ?= gowin_pack
LOADER  ?= openFPGALoader

DEVICE := GW2AR-LV18QN88C8/I7
FAMILY := GW2A-18C
CST    := constraints/tangnano20k.cst
RTL    := $(sort $(wildcard rtl/*.v))
WAVES  ?= 0
export WAVES

.PHONY: setup check lint sim integration synth pnr bitstream loader-check load clean

setup:
	uv sync --locked
	@command -v iverilog && command -v vvp
	$(YOSYS) -V
	$(NEXTPNR) --version

check: lint sim bitstream

lint:
	iverilog -g2012 -Wall -tnull $(RTL)
	$(YOSYS) -q -p 'read_verilog $(RTL); hierarchy -check; proc; opt; check -assert'
	ty check sim

sim:
	python3 sim/run.py top
	python3 sim/run.py broker_ping

integration:
	python3 ../harness.py --level 0 --timeout 20 --cmd python3 sim/run.py broker_ping

synth: build/top.json
pnr: build/top.pnr.json
bitstream: build/top.fs

build:
	mkdir -p $@

build/top.json: $(RTL) Makefile uv.lock | build
	$(YOSYS) -q -l build/synth.log -p 'read_verilog $(RTL); synth_gowin -top top -json $@; check -assert'

build/top.pnr.json: build/top.json $(CST)
	$(NEXTPNR) --device $(DEVICE) --vopt family=$(FAMILY) --vopt cst=$(CST) \
		--freq 27 --json $< --write $@ --report build/timing.json --log build/pnr.log

build/top.fs: build/top.pnr.json
	$(PACK) -d $(FAMILY) -o $@ $<

loader-check load demo-load: private export LD_LIBRARY_PATH := $(CURDIR)/.tools/usr/lib$(if $(LD_LIBRARY_PATH),:$(LD_LIBRARY_PATH))
loader-check:
	$(LOADER) --list-boards | grep -w tangnano20k

# Explicit, volatile SRAM load only. Never part of check.
load: build/top.fs loader-check
	$(LOADER) -b tangnano20k -m $<

.PHONY: demo-build demo-load demo-test demo
demo-build: build/combiner.fs

build/combiner.fs: demo/uart.v demo/combiner.v demo/combiner.cst Makefile uv.lock | build
	$(YOSYS) -q -l build/combiner-synth.log -p 'read_verilog demo/uart.v demo/combiner.v; synth_gowin -top combiner -json build/combiner.json; check -assert'
	$(NEXTPNR) --device $(DEVICE) --vopt family=$(FAMILY) --vopt cst=demo/combiner.cst \
		--freq 27 --json build/combiner.json --write build/combiner.pnr.json --log build/combiner-pnr.log
	$(PACK) -d $(FAMILY) -o $@ build/combiner.pnr.json

demo-load: build/combiner.fs loader-check
	$(LOADER) -b tangnano20k -m $<

demo-test: | build
	ty check --python /usr/bin/python3 --extra-search-path ../student-python/src demo/worker.py
	iverilog -g2012 -Wall -s test_combiner -o build/test_combiner demo/*.v
	vvp build/test_combiner

SEED ?= 404
demo:
	/usr/bin/python3 ../harness.py --level 2 --seed $(SEED) --map-workers 1 --timeout 180 --cmd /usr/bin/python3 demo/worker.py

clean:
	rm -rf build
