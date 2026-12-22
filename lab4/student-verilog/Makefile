.DEFAULT_GOAL := check
.DELETE_ON_ERROR:

export PATH := $(CURDIR)/.venv/bin:$(CURDIR)/.tools/usr/bin:$(PATH)
export YOWASP_CACHE_DIR := $(CURDIR)/.venv/wasm
YOSYS   ?= yowasp-yosys
NEXTPNR ?= yowasp-nextpnr-himbaechel-gowin
PACK    ?= gowin_pack
LOADER  ?= openFPGALoader
HOST_PYTHON ?= /usr/bin/python3
SEED ?= 404

DEVICE := GW2AR-LV18QN88C8/I7
FAMILY := GW2A-18C
CST    := src/combiner.cst
RTL    := src/uart.v src/combiner.v

.PHONY: setup check lint demo-test demo-build loader-check demo-load demo clean

setup:
	uv sync --locked
	@command -v iverilog && command -v vvp
	$(YOSYS) -V
	$(NEXTPNR) --version

check: demo-test demo-build

lint:
	iverilog -g2012 -Wall -tnull $(RTL)
	ty check src

build:
	mkdir -p $@

demo-test: lint | build
	iverilog -g2012 -Wall -s test_combiner -o build/test_combiner $(RTL) tests/test_combiner.v
	vvp build/test_combiner

demo-build: build/combiner.fs

build/combiner.fs: $(RTL) $(CST) Makefile uv.lock | build
	$(YOSYS) -q -l build/combiner-synth.log -p 'read_verilog $(RTL); synth_gowin -top combiner -json build/combiner.json; check -assert'
	$(NEXTPNR) --device $(DEVICE) --vopt family=$(FAMILY) --vopt cst=$(CST) \
		--freq 27 --json build/combiner.json --write build/combiner.pnr.json --log build/combiner-pnr.log
	$(PACK) -d $(FAMILY) -o $@ build/combiner.pnr.json

loader-check demo-load: private export LD_LIBRARY_PATH := $(CURDIR)/.tools/usr/lib$(if $(LD_LIBRARY_PATH),:$(LD_LIBRARY_PATH))
loader-check:
	$(LOADER) --list-boards | grep -w tangnano20k

demo-load: build/combiner.fs loader-check
	$(LOADER) -b tangnano20k -m $<

demo:
	$(HOST_PYTHON) ../harness.py --level 2 --seed $(SEED) --map-workers 1 --timeout 180 --cmd $(HOST_PYTHON) src/worker.py

clean:
	rm -rf build
