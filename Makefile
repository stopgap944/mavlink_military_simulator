# Build entry point for teensy_mavlink.
#
# Two applications sit side by side at the root: payload_manager_firmware (the
# Zephyr image for the device) and client_simulator (the Bench Client). deps,
# docs and scripts are shared by both - the dialect is generated once and
# reaches the C headers and the Python module from the same pinned definitions.
#
#   make dialect   generate the MAVLink-M headers from the pinned definition
#   make test      compile and run the host test binary (needs the headers)
#   make python-deps  create the pinned venv for the Python client simulator
#   make python-dialect  regenerate the Python dialect module from the same
#                        pinned definitions the C headers come from
#   make python-test run the Python suite (standard library runner), alongside
#                        the host suites rather than inside them
#   make python-run    run the Bench Client against the Bench link from a clean
#                        checkout, building the dialect it imports first
#   make teensy40  cross-build for the Teensy 4.0
#   make teensy41-eth  cross-build the Teensy 4.1 Ethernet (UDP) variant
#   make teensy40_uart teensy41_uart  cross-build the UART-transport variant,
#                        Bench link on pins 0(RX)/1(TX) instead of the USB CDC
#   make boards    cross-build for the other supported boards (teensy41,
#                        the Teensy UART variants, the Teensy 4.1 Ethernet
#                        variant, nucleo, arduino_portenta_h7,
#                        adafruit_feather_rp2040, rpi_pico, adafruit_trinket_m0)
#   make all       dialect + test + teensy40 + boards
#
# Override the build tree location with BUILD_ROOT=<dir>.
# Override the client simulator interpreter with PYCLIENT_PYTHON=<dir>.
# Per-machine settings live in an untracked local.mk (cp local.mk.example
# local.mk, edit paths); command line still beats both.
-include local.mk

# A python with pymavlink for the dialect generators; unset by default so the
# scripts auto-detect (PYMAVLINK_PYTHON env, client venv, then python3/python
# on PATH). Override per run: make dialect PYMAVLINK_PYTHON=<python>.
export PYMAVLINK_PYTHON
PYCLIENT_PYTHON  ?= $(CURDIR)/client_simulator/.client_venv/bin/python
WEST             ?= $(HOME)/zephyrproject/.venv/bin/west
export ZEPHYR_BASE              ?= $(HOME)/zephyrproject/zephyr
export ZEPHYR_TOOLCHAIN_VARIANT ?= zephyr
export ZEPHYR_SDK_INSTALL_DIR   ?= $(HOME)/zephyr-sdk-1.0.1

BUILD_ROOT ?= $(CURDIR)/build
FW_DIR       ?= payload_manager_firmware
DIALECT_FLAG := deps/generated/include/mavlink/v2.0/military/mavlink.h
PYTHON_DIALECT_FLAG := client_simulator/src/bench_client/mavlink_military.py

.PHONY: all dialect test python-deps python-dialect python-test teensy40 teensy41 teensy41-eth nucleo teensy40_uart teensy41_uart portenta feather_rp2040 rpi_pico trinket_m0 boards clean

all: dialect test teensy40 boards

dialect:
	./scripts/generate_dialect.sh

# Regenerate when the headers are absent; the script is the single source of truth.
$(DIALECT_FLAG):
	./scripts/generate_dialect.sh

test: $(DIALECT_FLAG)
	cmake -S $(FW_DIR)/tests -B $(BUILD_ROOT)/host-test
	# --clean-first rebuilds every suite from the tree: an incremental rebuild
	# can judge a hand-restored file no newer than the object just written and
	# leave ctest grading the old binary (issue #47).
	cmake --build $(BUILD_ROOT)/host-test --clean-first
	ctest --test-dir $(BUILD_ROOT)/host-test --output-on-failure

# One venv, pinned by client_simulator/requirements.txt; the interpreter the
# suite and the generator both run on. It stays out of the package so the
# interpreter path a run is quoted with never moves.
python-deps:
	python3 -m venv client_simulator/.client_venv
	client_simulator/.client_venv/bin/pip install -r client_simulator/requirements.txt

python-dialect:
	PYMAVLINK_PYTHON=$(PYCLIENT_PYTHON) ./scripts/generate_python_dialect.sh

# Regenerate when the module is absent; the script is the single source of
# truth, same as the C headers above.
$(PYTHON_DIALECT_FLAG):
	PYMAVLINK_PYTHON=$(PYCLIENT_PYTHON) ./scripts/generate_python_dialect.sh

# The package lives under src/, so PYTHONPATH carries it to the runner and to
# discovery; the tests are found from tests/ and import the wire helpers
# beside them.
python-test: $(PYTHON_DIALECT_FLAG)
	cd client_simulator && PYTHONPATH=src $(PYCLIENT_PYTHON) -m unittest discover -s tests

python-run: $(PYTHON_DIALECT_FLAG)
	cd client_simulator && PYTHONPATH=src $(PYCLIENT_PYTHON) -m bench_client

teensy40: $(DIALECT_FLAG)
	$(WEST) build -b teensy40 -s $(FW_DIR) -d $(BUILD_ROOT)/teensy40 --pristine=always

teensy41: $(DIALECT_FLAG)
	$(WEST) build -b teensy41 -s $(FW_DIR) -d $(BUILD_ROOT)/teensy41 --pristine=always

# The Ethernet variant of the same board: the UDP transport behind
# boards/teensy41_eth.conf (issue #77), built beside the default CDC image.
teensy41-eth: $(DIALECT_FLAG)
	$(WEST) build -b teensy41 -s $(FW_DIR) -d $(BUILD_ROOT)/teensy41-eth --pristine=always -- -DEXTRA_CONF_FILE=boards/teensy41_eth.conf

nucleo: $(DIALECT_FLAG)
	$(WEST) build -b nucleo_f103rb -s $(FW_DIR) -d $(BUILD_ROOT)/nucleo_f103rb --pristine=always

# The UART-transport variant of each Teensy (issue #76): the EXTRA_ fragments
# ride on top of the board defaults, moving the Bench link from the USB CDC
# device to LPUART4 (pins 0(RX)/1(TX)) with no code patch.
teensy40_uart: $(DIALECT_FLAG)
	$(WEST) build -b teensy40 -s $(FW_DIR) -d $(BUILD_ROOT)/teensy40_uart --pristine=always -- -DEXTRA_CONF_FILE=boards/teensy_uart.conf -DEXTRA_DTC_OVERLAY_FILE=boards/teensy_uart.overlay

teensy41_uart: $(DIALECT_FLAG)
	$(WEST) build -b teensy41 -s $(FW_DIR) -d $(BUILD_ROOT)/teensy41_uart --pristine=always -- -DEXTRA_CONF_FILE=boards/teensy_uart.conf -DEXTRA_DTC_OVERLAY_FILE=boards/teensy_uart.overlay

# The Portenta carries two cores, so its board target needs the M7 qualifier.
portenta: $(DIALECT_FLAG)
	$(WEST) build -b arduino_portenta_h7/stm32h747xx/m7 -s $(FW_DIR) -d $(BUILD_ROOT)/arduino_portenta_h7 --pristine=always

feather_rp2040: $(DIALECT_FLAG)
	$(WEST) build -b adafruit_feather_rp2040 -s $(FW_DIR) -d $(BUILD_ROOT)/adafruit_feather_rp2040 --pristine=always

rpi_pico: $(DIALECT_FLAG)
	$(WEST) build -b rpi_pico -s $(FW_DIR) -d $(BUILD_ROOT)/rpi_pico --pristine=always

trinket_m0: $(DIALECT_FLAG)
	$(WEST) build -b adafruit_trinket_m0 -s $(FW_DIR) -d $(BUILD_ROOT)/adafruit_trinket_m0 --pristine=always

boards: teensy41 teensy41-eth teensy40_uart teensy41_uart nucleo portenta feather_rp2040 rpi_pico trinket_m0

clean:
	rm -rf $(BUILD_ROOT)
