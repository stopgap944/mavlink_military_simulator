# Teensy 4.1 Board Support Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add Teensy 4.1 as a third build target (`teensy41`), with identical firmware behavior to Teensy 4.0.

**Architecture:** Add `boards/teensy41.overlay` and `boards/teensy41.conf`, byte-identical to the existing `boards/teensy40.overlay`/`boards/teensy40.conf` — Zephyr's `teensy41.dts` already inherits Teensy 4.0's USB device controller label and `led0` alias, and PJRC's own USB descriptors confirm both models share the same VID:PID for Serial mode. No application code changes.

**Tech Stack:** Zephyr RTOS devicetree overlays and Kconfig fragments (`west build -b <board>`).

## Global Constraints

- `boards/teensy41.overlay` and `boards/teensy41.conf` must be byte-identical in content to `boards/teensy40.overlay` and `boards/teensy40.conf` respectively — no board-specific differences for this firmware.
- No changes to `src/main.c`, `src/esad_state.c`/`.h`, `CMakeLists.txt`, `prj.conf`, or any existing Nucleo/Teensy 4.0 board file.
- `west build -b teensy41 . --pristine` must succeed, and `west build -b teensy40 . --pristine` / `west build -b nucleo_f103rb . --pristine` must still succeed unaffected.

---

## Task 1: Add Teensy 4.1 board overlay and Kconfig

**Files:**
- Create: `boards/teensy41.overlay`
- Create: `boards/teensy41.conf`

**Interfaces:**
- Produces: a buildable `teensy41` target. No C-level interface changes — this task is devicetree/Kconfig only, and `src/main.c`'s existing `DEVICE_DT_GET(DT_ALIAS(mavlink_uart))` / `GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios)` pick up the new board's aliases automatically.

- [ ] **Step 1: Create the Teensy 4.1 overlay**

Create `boards/teensy41.overlay` with exactly this content (identical to `boards/teensy40.overlay`):

```dts
&zephyr_udc0 {
    cdc_acm_uart0: cdc_acm_uart0 {
        compatible = "zephyr,cdc-acm-uart";
    };
};

/ {
    aliases {
        mavlink-uart = &cdc_acm_uart0;
    };
};
```

- [ ] **Step 2: Create the Teensy 4.1 Kconfig fragment**

Create `boards/teensy41.conf` with exactly this content (identical to `boards/teensy40.conf`):

```conf
CONFIG_USB_DEVICE_STACK=y
CONFIG_USB_CDC_ACM=y
CONFIG_USB_DEVICE_VID=0x16c0
CONFIG_USB_DEVICE_PID=0x0483
CONFIG_USB_DEVICE_INITIALIZE_AT_BOOT=y
CONFIG_USB_CDC_ACM_RINGBUF_SIZE=1024
```

- [ ] **Step 3: Build all three boards**

```bash
source /Users/user/zephyrproject/.venv/bin/activate
export ZEPHYR_BASE=/Users/user/zephyrproject/zephyr
cd /Users/user/Documents/evan_projects/teensy_mavlink
west build -b teensy41 . --pristine
west build -b teensy40 . --pristine
west build -b nucleo_f103rb . --pristine
```

Expected: all three succeed. `teensy41`'s build output should closely match
`teensy40`'s (same SoC, same peripheral set used by this firmware) — flash/RAM
usage may differ slightly due to Teensy 4.1's larger default flash size in
its board definition, but there should be no errors.

- [ ] **Step 4: Run the host test suite (confirm untouched)**

```bash
cc -I lib/generated/include -I src -o /tmp/test_esad_state tests/test_esad_state.c src/esad_state.c && /tmp/test_esad_state
```

Expected: `ALL TESTS PASSED`.

- [ ] **Step 5: Commit**

```bash
git add boards/teensy41.overlay boards/teensy41.conf
git commit -m "feat: add Teensy 4.1 board support"
```

---

## Final acceptance

- `west build -b teensy41 . --pristine`, `west build -b teensy40 . --pristine`,
  and `west build -b nucleo_f103rb . --pristine` all succeed.
- `tests/test_esad_state.c` still passes unmodified.
- `git diff <base> -- src/ CMakeLists.txt prj.conf boards/teensy40.overlay boards/teensy40.conf boards/nucleo_f103rb.overlay boards/nucleo_f103rb.conf` is empty — confirms only the two new Teensy 4.1 files were added.
