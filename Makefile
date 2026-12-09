# Build entry point for teensy_mavlink.
#
# Two applications sit side by side at the root: payload_manager_firmware (the
# Zephyr image for the device) and client_simulator (the Bench Client). deps,
# docs and scripts are shared by both - the dialect is generated once and
# reaches the C headers and the Python module from the same pinned definitions.
#
#   make dialect   generate the MAVLink-M headers from the pinned definition
#   make test      compile and run the host test binary (needs the headers),
#                        at the header default capacities and at the Nucleo's
#                        smaller ones (test-nucleo-config, #67)
#   make test-nucleo-config  run the host suites at the Nucleo's capacities
#                        (-DPM_MAX_EMIT=8 -DPM_MAX_OPERATION_RECORDS=8
#                        -DPM_EVENT_RING=4, PR #65), in a separate build tree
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
#   make matrix    the hardware support matrix (#83): every board x transport
#                        row (Teensy 4.0 CDC + UART; Teensy 4.1 CDC + UART +
#                        Ethernet; Portenta H7 UART-only; Feather RP2040
#                        CDC + UART; Raspberry Pi Pico CDC + UART; Trinket M0
#                        CDC + UART degraded; Nucleo F103RB UART) x the bomb,
#                        firearm and dropper payloads, all in the modeling
#                        persona (CONFIG_PGM_BENCH_PROFILE=n) - 39 pristine
#                        cross-builds with the linker's region checks as the
#                        size referee, plus the board-agnostic host suites
#                        once. A green run is the definition of supported.
#                        make -j<N> matrix fans the cells out; matrix-<row>-<PAYLOAD>
#                        builds a single cell. Excluded: Arduino Nano
#                        (ATmega4809) - no AVR architecture in the pinned
#                        Zephyr, a port not a board file (#72); Feather
#                        USB-host mode waits for the C-module Bench Client
#                        and is owner-tracked.
#
# Override the build tree location with BUILD_ROOT=<dir>.
# Override the client simulator interpreter with PYCLIENT_PYTHON=<dir>.
# Per-machine settings live in an untracked local.mk (cp local.mk.example
# local.mk, edit paths); command line still beats both.
-include local.mk

# shortcut: macOS /usr/bin/make is GNU make 3.81, whose jobserver pipe dies on
# "read jobs pipe: Resource temporarily unavailable" when ctest/cmake children
# share it under -j. The children ignore that pipe jobserver anyway (ninja
# says so), so they do not need it: make -j<N> still fans the matrix cells
# out, each cell's ninja parallel on its own. Upgrade: drop when 3.81 goes.
unexport MAKEFLAGS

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

.PHONY: all dialect test test-nucleo-config python-deps python-dialect python-test teensy40 teensy41 teensy41-eth nucleo teensy40_uart teensy41_uart portenta feather_rp2040 rpi_pico trinket_m0 boards matrix clean

all: dialect test teensy40 boards

dialect:
	./scripts/generate_dialect.sh

# Regenerate when the headers are absent; the script is the single source of truth.
$(DIALECT_FLAG):
	./scripts/generate_dialect.sh

# The suites run at two capacities: the header defaults the expectations are
# written at, and the Nucleo's smaller shipped ones (#67), so the config the
# small boards flash is RUN by CI, not just compiled and linked.
test: $(DIALECT_FLAG) test-nucleo-config
	cmake -S $(FW_DIR)/tests -B $(BUILD_ROOT)/host-test
	# --clean-first rebuilds every suite from the tree: an incremental rebuild
	# can judge a hand-restored file no newer than the object just written and
	# leave ctest grading the old binary (issue #47).
	cmake --build $(BUILD_ROOT)/host-test --clean-first
	ctest --test-dir $(BUILD_ROOT)/host-test --output-on-failure

# The same suites at the Nucleo's capacities (PR #65, the config its CMakeLists
# compiles with): a regression that bites only at the small sizes fails here
# instead of shipping (#67). Its own tree, so the two variants never share a
# configured cache; --clean-first for the same #47 reason as above.
test-nucleo-config: $(DIALECT_FLAG)
	cmake -S $(FW_DIR)/tests -B $(BUILD_ROOT)/host-test-nucleo -DPM_MAX_EMIT=8 -DPM_MAX_OPERATION_RECORDS=8 -DPM_EVENT_RING=4
	cmake --build $(BUILD_ROOT)/host-test-nucleo --clean-first
	ctest --test-dir $(BUILD_ROOT)/host-test-nucleo --output-on-failure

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

# The hardware support matrix (#83): one scripted green sweep is the
# definition of "supported". The rows are the spec's board x transport table
# (.scratch/hardware-support/spec.md); the Portenta is UART-only by its #81
# fallback, so its CDC slot is not a cell. Every cell builds all three
# payload variants in the modeling persona: CONFIG_PGM_BENCH_PROFILE=n rides
# on the cmake line (the pattern teensy40.conf documents), which is what the
# smallest chips ship, and the linker's region checks referee the fit. The
# board-agnostic host suites grade the Payload Manager once, not per cell.
PGM_PAYLOADS := BOMB FIREARM DROPPER
MATRIX_ROWS := teensy40_cdc teensy40_uart teensy41_cdc teensy41_uart teensy41_eth \
               portenta_uart feather_rp2040_cdc feather_rp2040_uart \
               rpi_pico_cdc rpi_pico_uart trinket_m0_cdc trinket_m0_uart nucleo_uart

# Row table: the west board and the variant fragments the transport choice
# needs; the cdc rows carry none because CDC is each board's default.
matrix_board_teensy40_cdc := teensy40
matrix_args_teensy40_cdc :=
matrix_board_teensy40_uart := teensy40
matrix_args_teensy40_uart := -DEXTRA_CONF_FILE=boards/teensy_uart.conf -DEXTRA_DTC_OVERLAY_FILE=boards/teensy_uart.overlay
matrix_board_teensy41_cdc := teensy41
matrix_args_teensy41_cdc :=
matrix_board_teensy41_uart := teensy41
matrix_args_teensy41_uart := -DEXTRA_CONF_FILE=boards/teensy_uart.conf -DEXTRA_DTC_OVERLAY_FILE=boards/teensy_uart.overlay
matrix_board_teensy41_eth := teensy41
matrix_args_teensy41_eth := -DEXTRA_CONF_FILE=boards/teensy41_eth.conf
matrix_board_portenta_uart := arduino_portenta_h7/stm32h747xx/m7
matrix_args_portenta_uart :=
matrix_board_feather_rp2040_cdc := adafruit_feather_rp2040
matrix_args_feather_rp2040_cdc :=
matrix_board_feather_rp2040_uart := adafruit_feather_rp2040
matrix_args_feather_rp2040_uart := -DEXTRA_CONF_FILE=boards/rp2040_uart.conf -DEXTRA_DTC_OVERLAY_FILE=boards/rp2040_uart.overlay
matrix_board_rpi_pico_cdc := rpi_pico
matrix_args_rpi_pico_cdc :=
matrix_board_rpi_pico_uart := rpi_pico
matrix_args_rpi_pico_uart := -DEXTRA_CONF_FILE=boards/rp2040_uart.conf -DEXTRA_DTC_OVERLAY_FILE=boards/rp2040_uart.overlay
matrix_board_trinket_m0_cdc := adafruit_trinket_m0
matrix_args_trinket_m0_cdc :=
matrix_board_trinket_m0_uart := adafruit_trinket_m0
matrix_args_trinket_m0_uart := -DEXTRA_CONF_FILE=boards/trinket_m0_uart.conf -DEXTRA_DTC_OVERLAY_FILE=boards/trinket_m0_uart.overlay
matrix_board_nucleo_uart := nucleo_f103rb
matrix_args_nucleo_uart :=

# One cell = one pristine build in its own tree, so make -j<N> matrix fans
# the 39 cells out without collisions.
define matrix_cell_rule
.PHONY: matrix-$(1)-$(2)
matrix-$(1)-$(2): $(DIALECT_FLAG)
	$$(WEST) build -b $$(matrix_board_$(1)) -s $$(FW_DIR) -d $$(BUILD_ROOT)/matrix/$(1)-$(2) --pristine=always -- -DCONFIG_PGM_BENCH_PROFILE=n -DCONFIG_PGM_PAYLOAD_$(2)=y $$(matrix_args_$(1))
endef
MATRIX_CELLS := $(foreach row,$(MATRIX_ROWS),$(foreach p,$(PGM_PAYLOADS),matrix-$(row)-$(p)))
$(foreach row,$(MATRIX_ROWS),$(foreach p,$(PGM_PAYLOADS),$(eval $(call matrix_cell_rule,$(row),$(p)))))

matrix: test $(MATRIX_CELLS)

clean:
	rm -rf $(BUILD_ROOT)
