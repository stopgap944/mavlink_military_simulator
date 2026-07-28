# STM32 Nucleo-F103RB Multi-Board Support Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add STM32 Nucleo-F103RB as a second board target for this firmware, sustaining Teensy 4.0 behavior unchanged, plus a MAVLink `HEARTBEAT` and an arm-state LED on both boards.

**Architecture:** Zephyr's native per-board devicetree overlay (`boards/<BOARD>.overlay`) and Kconfig fragment (`boards/<BOARD>.conf`) mechanism, auto-merged over `prj.conf` at `west build -b <board>` time. Application code becomes board-agnostic via one new devicetree alias (`mavlink-uart`), resolved differently per board; no `#ifdef`s in `src/main.c`.

**Tech Stack:** Zephyr RTOS (west build system, devicetree, Kconfig), C, MAVLink-M (military dialect + minimal dialect for `HEARTBEAT`).

## Global Constraints

- No `CMakeLists.txt` changes — both boards build the same
  `target_sources(app PRIVATE src/main.c src/esad_state.c)`; board selection
  is purely the `west build -b <board>` argument.
- `esad_state.c`'s state machine (fault latch, arm-delay window, timeline)
  is out of scope and must not change.
- New devicetree alias name: `mavlink-uart` (maps to `DT_ALIAS(mavlink_uart)`
  in C).
- Nucleo's MAVLink UART is `usart1` at `57600` baud (matching the
  `Dronecode/nucleo-mavlink-m-demo` reference); its console stays on
  `usart2` (ST-Link VCP), untouched.
- MAVLink identity for this device: `SYS_ID = 2`, `COMP_ID = 190` (matches
  the same reference), used for **both** `HEARTBEAT` and `ESAD_STATE`.
- LED devicetree alias: `led0` (already defined on both boards' base
  `.dts` files — no new per-board alias needed).
- Build verification command (both boards must succeed after every task
  from Task 2 onward):
  ```bash
  source /Users/user/zephyrproject/.venv/bin/activate
  export ZEPHYR_BASE=/Users/user/zephyrproject/zephyr
  cd /Users/user/Documents/evan_projects/teensy_mavlink
  west build -b teensy40 . --pristine
  west build -b nucleo_f103rb . --pristine
  ```

---

## Task 1: Portable `mavlink-uart` devicetree alias (Teensy)

**Files:**
- Modify: `boards/teensy40.overlay`
- Modify: `src/main.c:27`

**Interfaces:**
- Produces: `mav_uart` (existing `static const struct device *const`, now
  resolved via `DT_ALIAS(mavlink_uart)` instead of
  `DT_NODELABEL(cdc_acm_uart0)`). No signature change — later tasks keep
  using `mav_uart` exactly as before.

- [ ] **Step 1: Add the `mavlink-uart` alias to the Teensy overlay**

Edit `boards/teensy40.overlay` to:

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

- [ ] **Step 2: Point `main.c`'s device lookup at the alias**

In `src/main.c`, change:

```c
static const struct device *const mav_uart = DEVICE_DT_GET(DT_NODELABEL(cdc_acm_uart0));
```

to:

```c
static const struct device *const mav_uart = DEVICE_DT_GET(DT_ALIAS(mavlink_uart));
```

- [ ] **Step 3: Build for Teensy and confirm no behavior change**

```bash
source /Users/user/zephyrproject/.venv/bin/activate
export ZEPHYR_BASE=/Users/user/zephyrproject/zephyr
cd /Users/user/Documents/evan_projects/teensy_mavlink
west build -b teensy40 . --pristine
```

Expected: build succeeds, identical to the pre-existing baseline build (this
task only changes which devicetree lookup resolves the same physical
device — `cdc_acm_uart0` — so firmware behavior is unchanged).

- [ ] **Step 4: Commit**

```bash
git add boards/teensy40.overlay src/main.c
git commit -m "refactor: resolve MAVLink UART via a mavlink-uart devicetree alias"
```

---

## Task 2: Nucleo-F103RB board support (overlay + Kconfig split)

**Files:**
- Create: `boards/nucleo_f103rb.overlay`
- Create: `boards/teensy40.conf`
- Modify: `prj.conf`

**Interfaces:**
- Consumes: `mavlink-uart` alias convention from Task 1.
- Produces: a buildable `nucleo_f103rb` target. No C-level interface
  changes — this task is devicetree/Kconfig only.

- [ ] **Step 1: Add the Nucleo board overlay**

Create `boards/nucleo_f103rb.overlay`:

```dts
&usart1 {
    current-speed = <57600>;
};

/ {
    aliases {
        mavlink-uart = &usart1;
    };
};
```

(`usart1` is already enabled with PA9/PA10 pin control by
`nucleo_f103rb.dts` itself — this overlay only overrides the baud rate and
adds the alias. `usart2`, the board's default `zephyr,console`, is
untouched.)

- [ ] **Step 2: Move Teensy's USB Kconfig out of the shared `prj.conf`**

Create `boards/teensy40.conf`:

```conf
CONFIG_USB_DEVICE_STACK=y
CONFIG_USB_CDC_ACM=y
CONFIG_USB_DEVICE_VID=0x16c0
CONFIG_USB_DEVICE_PID=0x0483
CONFIG_USB_DEVICE_INITIALIZE_AT_BOOT=y
CONFIG_USB_CDC_ACM_RINGBUF_SIZE=1024
```

Replace the full contents of `prj.conf` with:

```conf
CONFIG_UART_INTERRUPT_DRIVEN=y
```

- [ ] **Step 3: Build both boards**

```bash
source /Users/user/zephyrproject/.venv/bin/activate
export ZEPHYR_BASE=/Users/user/zephyrproject/zephyr
cd /Users/user/Documents/evan_projects/teensy_mavlink
west build -b teensy40 . --pristine
west build -b nucleo_f103rb . --pristine
```

Expected: both succeed. Teensy's effective Kconfig is unchanged (the lines
moved from `prj.conf` to `boards/teensy40.conf`, which Zephyr auto-merges
back in for that board), so its build output is identical to Task 1.
Nucleo now builds for the first time — `DT_ALIAS(mavlink_uart)` resolves to
`usart1`, and its default console on `usart2` is untouched.

- [ ] **Step 4: Commit**

```bash
git add boards/nucleo_f103rb.overlay boards/teensy40.conf prj.conf
git commit -m "feat: add Nucleo-F103RB board support (usart1 MAVLink link, split Kconfig)"
```

---

## Task 3: MAVLink `HEARTBEAT` at 1 Hz, shared system identity

**Files:**
- Modify: `src/main.c`

**Interfaces:**
- Consumes: `mav_uart` (Task 1), `ESAD_MAV_SYSTEM_ID`/`ESAD_MAV_COMPONENT_ID`
  constants (already defined in `main.c`, values change here).
- Produces: `send_heartbeat(void)` (new `static void` helper), called once
  per second from `mav_thread`.

**Important build note discovered during planning:** this project's
generated MAVLink headers (`lib/generated/include/mavlink/v2.0/`) build
`military.h` on top of `common.h`, but `common.h` here does **not** pull in
`minimal.h` — so `mavlink_msg_heartbeat_pack()` and the `MAV_TYPE`/
`MAV_AUTOPILOT`/`MAV_STATE` enums are undefined if you only include
`mavlink/v2.0/military/mavlink.h`. They live in
`mavlink/v2.0/minimal/minimal.h`, which is safe to include afterward (it
only requires `MAVLINK_H` to already be defined, which `military/mavlink.h`
does, and its length/CRC table entry for msgid 0 is `#ifndef`-guarded so it
doesn't conflict with the one `common.h` already defined). This was
verified by compiling a standalone `mavlink_msg_heartbeat_pack()` call
against these exact headers before writing this task.

- [ ] **Step 1: Add the `minimal` dialect include**

In `src/main.c`, change:

```c
#include <mavlink/v2.0/military/mavlink.h>
```

to:

```c
#include <mavlink/v2.0/military/mavlink.h>
#include <mavlink/v2.0/minimal/minimal.h>
```

- [ ] **Step 2: Update the MAVLink system/component identity**

Change:

```c
#define ESAD_MAV_SYSTEM_ID    1
#define ESAD_MAV_COMPONENT_ID 1
```

to:

```c
#define ESAD_MAV_SYSTEM_ID    2
#define ESAD_MAV_COMPONENT_ID 190
```

(This also changes the identity `send_esad_state()` already packs
`ESAD_STATE` with — intentional: both messages must report the same
MAVLink system/component, since both come from this one device.)

- [ ] **Step 3: Add the `send_heartbeat()` helper**

Add this function above `mav_thread` in `src/main.c` (immediately after the
existing `send_esad_state()` function):

```c
static void send_heartbeat(void)
{
    mavlink_message_t msg;
    mavlink_msg_heartbeat_pack(ESAD_MAV_SYSTEM_ID, ESAD_MAV_COMPONENT_ID, &msg,
                                MAV_TYPE_GENERIC, MAV_AUTOPILOT_INVALID,
                                0, 0, MAV_STATE_ACTIVE);

    uint8_t buf[MAVLINK_MAX_PACKET_LEN];
    uint16_t len = mavlink_msg_to_send_buffer(buf, &msg);
    for (uint16_t i = 0; i < len; i++) {
        uart_poll_out(mav_uart, buf[i]);
    }
}
```

- [ ] **Step 4: Call it once per second from `mav_thread`**

In `mav_thread`, change:

```c
        bool heartbeat_due = (now_ms - last_heartbeat_ms) >= ESAD_HEARTBEAT_INTERVAL_MS;
        if (heartbeat_due || state_changed) {
            send_esad_state(&sim);
            last_heartbeat_ms = now_ms;
        }
```

to:

```c
        bool heartbeat_due = (now_ms - last_heartbeat_ms) >= ESAD_HEARTBEAT_INTERVAL_MS;
        if (heartbeat_due) {
            send_heartbeat();
        }
        if (heartbeat_due || state_changed) {
            send_esad_state(&sim);
            last_heartbeat_ms = now_ms;
        }
```

(`HEARTBEAT` now fires exactly once per second, on the same 1 Hz boundary
`ESAD_STATE`'s periodic re-send already uses, but as a distinct message —
`ESAD_STATE` still also fires immediately on `state_changed`, independent
of `HEARTBEAT`.)

- [ ] **Step 5: Build both boards**

```bash
source /Users/user/zephyrproject/.venv/bin/activate
export ZEPHYR_BASE=/Users/user/zephyrproject/zephyr
cd /Users/user/Documents/evan_projects/teensy_mavlink
west build -b teensy40 . --pristine
west build -b nucleo_f103rb . --pristine
```

Expected: both succeed, with no undefined-reference or undeclared-enum
errors for `MAV_TYPE_GENERIC`, `MAV_AUTOPILOT_INVALID`, `MAV_STATE_ACTIVE`,
or `mavlink_msg_heartbeat_pack`.

- [ ] **Step 6: Commit**

```bash
git add src/main.c
git commit -m "feat: emit MAVLink HEARTBEAT at 1 Hz, adopt sysid=2/compid=190"
```

---

## Task 4: Arm-state LED

**Files:**
- Modify: `prj.conf`
- Modify: `src/main.c`

**Interfaces:**
- Consumes: `esad_sim_state.arming_status` (existing field, from
  `esad_state.h`, unchanged).
- Produces: no new external interface — `arm_led` is a file-local
  `static const struct gpio_dt_spec` in `main.c`.

- [ ] **Step 1: Enable the GPIO driver**

Add to `prj.conf` (now two lines total):

```conf
CONFIG_UART_INTERRUPT_DRIVEN=y
CONFIG_GPIO=y
```

- [ ] **Step 2: Add the GPIO include and the LED device spec**

In `src/main.c`, add to the includes at the top:

```c
#include <zephyr/drivers/gpio.h>
```

Add this alongside the existing `mav_uart` definition:

```c
static const struct gpio_dt_spec arm_led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);
```

- [ ] **Step 3: Drive the LED from `send_esad_state()`**

In `src/main.c`, change `send_esad_state()` from:

```c
static void send_esad_state(const struct esad_sim_state *sim)
{
    mavlink_esad_state_t wire_state;
    esad_sim_fill_esad_state(sim, (uint64_t)k_uptime_get() * 1000ULL, &wire_state);
```

to:

```c
static void send_esad_state(const struct esad_sim_state *sim)
{
    gpio_pin_set_dt(&arm_led, sim->arming_status == MAVLINK_M_ESAD_ARMING_ARMED);

    mavlink_esad_state_t wire_state;
    esad_sim_fill_esad_state(sim, (uint64_t)k_uptime_get() * 1000ULL, &wire_state);
```

(The LED update and the `ESAD_STATE` telemetry it mirrors now happen in the
same function call, so they can never drift out of sync.)

- [ ] **Step 4: Configure the LED GPIO at boot**

In `src/main.c`'s `main()`, change:

```c
int main(void) {
    while (!device_is_ready(mav_uart)) {
        k_sleep(K_MSEC(100));
    }
    uart_irq_callback_set(mav_uart, uart_cb);
    uart_irq_rx_enable(mav_uart);
    return 0;
}
```

to:

```c
int main(void) {
    while (!device_is_ready(mav_uart)) {
        k_sleep(K_MSEC(100));
    }
    uart_irq_callback_set(mav_uart, uart_cb);
    uart_irq_rx_enable(mav_uart);

    gpio_pin_configure_dt(&arm_led, GPIO_OUTPUT_INACTIVE);
    return 0;
}
```

- [ ] **Step 5: Build both boards**

```bash
source /Users/user/zephyrproject/.venv/bin/activate
export ZEPHYR_BASE=/Users/user/zephyrproject/zephyr
cd /Users/user/Documents/evan_projects/teensy_mavlink
west build -b teensy40 . --pristine
west build -b nucleo_f103rb . --pristine
```

Expected: both succeed. `DT_ALIAS(led0)` resolves to `board_led` (Teensy,
GPIO2 pin 3) and `green_led_2` (Nucleo, PA5) respectively — both already
`gpio-leds`/`GPIO_ACTIVE_HIGH` nodes in their base `.dts`, so
`gpio_pin_set_dt`'s polarity handling needs no per-board special-casing.

- [ ] **Step 6: Commit**

```bash
git add prj.conf src/main.c
git commit -m "feat: add arm-state LED indicator on led0"
```

---

## Final acceptance

After Task 4, from a clean checkout:
- `tests/test_esad_state.c` still passes unmodified:
  ```bash
  cc -I lib/generated/include -I src -o /tmp/test_esad_state tests/test_esad_state.c src/esad_state.c && /tmp/test_esad_state
  ```
  Expected: `ALL TESTS PASSED`.
- Both `west build -b teensy40 . --pristine` and
  `west build -b nucleo_f103rb . --pristine` succeed.
- `src/esad_state.c`/`.h` are untouched (`git diff main -- src/esad_state.c src/esad_state.h` empty) — confirming the arming/fault-latch/arm-delay-window state machine was never touched.
