# Build entry point for teensy_mavlink.
#
#   make dialect   generate the MAVLink-M headers from the pinned definition
#   make test      compile and run the host test binary (needs the headers)
#   make teensy40  cross-build for the Teensy 4.0
#   make boards    cross-build for the other supported boards (teensy41, nucleo)
#   make all       dialect + test + teensy40 + boards
#
# Override the build tree location with BUILD_ROOT=<dir>.

PYMAVLINK_PYTHON ?= /opt/homebrew/Caskroom/miniconda/base/bin/python
WEST             ?= $(HOME)/zephyrproject/.venv/bin/west
export ZEPHYR_BASE              ?= $(HOME)/zephyrproject/zephyr
export ZEPHYR_TOOLCHAIN_VARIANT ?= zephyr
export ZEPHYR_SDK_INSTALL_DIR   ?= $(HOME)/zephyr-sdk-1.0.1

BUILD_ROOT ?= $(CURDIR)/build
DIALECT_FLAG := deps/generated/include/mavlink/v2.0/military/mavlink.h

.PHONY: all dialect test teensy40 teensy41 nucleo boards clean

all: dialect test teensy40 boards

dialect:
	PYMAVLINK_PYTHON=$(PYMAVLINK_PYTHON) ./scripts/generate_dialect.sh

# Regenerate when the headers are absent; the script is the single source of truth.
$(DIALECT_FLAG):
	PYMAVLINK_PYTHON=$(PYMAVLINK_PYTHON) ./scripts/generate_dialect.sh

test: $(DIALECT_FLAG)
	cmake -S tests -B $(BUILD_ROOT)/host-test
	cmake --build $(BUILD_ROOT)/host-test
	ctest --test-dir $(BUILD_ROOT)/host-test --output-on-failure

teensy40: $(DIALECT_FLAG)
	$(WEST) build -b teensy40 -d $(BUILD_ROOT)/teensy40 --pristine=always

teensy41: $(DIALECT_FLAG)
	$(WEST) build -b teensy41 -d $(BUILD_ROOT)/teensy41 --pristine=always

nucleo: $(DIALECT_FLAG)
	$(WEST) build -b nucleo_f103rb -d $(BUILD_ROOT)/nucleo_f103rb --pristine=always

boards: teensy41 nucleo

clean:
	rm -rf $(BUILD_ROOT)
