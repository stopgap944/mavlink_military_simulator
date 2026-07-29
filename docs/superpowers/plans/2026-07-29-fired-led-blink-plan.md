# Rapid LED Blink on Fired Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make the arm-state LED blink at 5 Hz, indefinitely, once the simulated device's `ignition_status` reaches `FIRED` — on both Teensy and Nucleo.

**Architecture:** Pull LED handling out of `send_esad_state()` (which only runs at 1 Hz or on state changes — too infrequent for a 100 ms blink) into a new `update_arm_led()` function, called once per `mav_thread` loop iteration with its own elapsed-time-gated toggle.

**Tech Stack:** Zephyr GPIO driver (`gpio_pin_set_dt`, `gpio_pin_toggle_dt`), C.

## Global Constraints

- LED priority order: `ignition_status == MAVLINK_M_ESAD_IGNITION_FIRED` → blink (toggle every 100 ms, indefinitely) takes priority over `arming_status == MAVLINK_M_ESAD_ARMING_ARMED` → solid on, which takes priority over off.
- No changes to `src/esad_state.c`/`.h` — `ignition_status`/`arming_status` are already sufficient.
- LED handling has exactly one call site after this change (`update_arm_led()`), not two — the line inside `send_esad_state()` is removed, not duplicated.
- `last_led_toggle_ms` is a function-local `static` inside `update_arm_led()` itself — no new shared/global state.
- Both `west build -b teensy40 . --pristine` and `west build -b nucleo_f103rb . --pristine` must succeed.
- `tests/test_esad_state.c` must still pass unmodified (untouched by this plan).

---

## Task 1: Decouple LED handling into `update_arm_led()`, add the blink

**Files:**
- Modify: `src/main.c`

**Interfaces:**
- Produces: `update_arm_led(const struct esad_sim_state *sim, int64_t now_ms)` (new `static void` function). Called from `mav_thread`; no other file depends on it.

- [ ] **Step 1: Add the blink-period constant**

In `src/main.c`, change:

```c
#define ESAD_HEARTBEAT_INTERVAL_MS 1000
#define ESAD_TICK_TIMEOUT_MS       100
```

to:

```c
#define ESAD_HEARTBEAT_INTERVAL_MS 1000
#define ESAD_TICK_TIMEOUT_MS       100

#define ESAD_ARM_LED_BLINK_HALF_PERIOD_MS 100
```

- [ ] **Step 2: Remove the LED line from `send_esad_state()`**

Change:

```c
static void send_esad_state(const struct esad_sim_state *sim)
{
    gpio_pin_set_dt(&arm_led, sim->arming_status == MAVLINK_M_ESAD_ARMING_ARMED);

    mavlink_esad_state_t wire_state;
    esad_sim_fill_esad_state(sim, (uint64_t)k_uptime_get() * 1000ULL, &wire_state);
```

to:

```c
static void send_esad_state(const struct esad_sim_state *sim)
{
    mavlink_esad_state_t wire_state;
    esad_sim_fill_esad_state(sim, (uint64_t)k_uptime_get() * 1000ULL, &wire_state);
```

- [ ] **Step 3: Add `update_arm_led()`**

Add this function in `src/main.c`, immediately after `send_esad_state()` and before `send_heartbeat()`:

```c
static void update_arm_led(const struct esad_sim_state *sim, int64_t now_ms)
{
    static int64_t last_led_toggle_ms = 0;

    if (sim->ignition_status == MAVLINK_M_ESAD_IGNITION_FIRED) {
        if ((now_ms - last_led_toggle_ms) >= ESAD_ARM_LED_BLINK_HALF_PERIOD_MS) {
            gpio_pin_toggle_dt(&arm_led);
            last_led_toggle_ms = now_ms;
        }
    } else {
        gpio_pin_set_dt(&arm_led, sim->arming_status == MAVLINK_M_ESAD_ARMING_ARMED);
    }
}
```

- [ ] **Step 4: Call it once per loop iteration in `mav_thread`**

In `src/main.c`, change:

```c
        int64_t now_ms = k_uptime_get();
        if (esad_sim_tick(&sim, now_ms)) {
            state_changed = true;
        }

        bool heartbeat_due = (now_ms - last_heartbeat_ms) >= ESAD_HEARTBEAT_INTERVAL_MS;
```

to:

```c
        int64_t now_ms = k_uptime_get();
        if (esad_sim_tick(&sim, now_ms)) {
            state_changed = true;
        }

        update_arm_led(&sim, now_ms);

        bool heartbeat_due = (now_ms - last_heartbeat_ms) >= ESAD_HEARTBEAT_INTERVAL_MS;
```

- [ ] **Step 5: Build both boards**

```bash
source /Users/user/zephyrproject/.venv/bin/activate
export ZEPHYR_BASE=/Users/user/zephyrproject/zephyr
cd /Users/user/Documents/evan_projects/teensy_mavlink
west build -b teensy40 . --pristine
west build -b nucleo_f103rb . --pristine
```

Expected: both succeed. No undefined-reference errors for `gpio_pin_toggle_dt` (it's part of the same `<zephyr/drivers/gpio.h>` header already included for `gpio_pin_set_dt`/`gpio_pin_configure_dt`).

- [ ] **Step 6: Run the host test suite (confirm untouched)**

```bash
cc -I lib/generated/include -I src -o /tmp/test_esad_state tests/test_esad_state.c src/esad_state.c && /tmp/test_esad_state
```

Expected: `ALL TESTS PASSED`. This confirms `esad_state.c`'s behavior (which `MAVLINK_M_ESAD_IGNITION_FIRED` transitions come from) is unaffected by this plan.

- [ ] **Step 7: Commit**

```bash
git add src/main.c
git commit -m "feat: blink arm-state LED at 5Hz when ignition_status reaches FIRED"
```

---

## Final acceptance

- Both `west build` commands (Step 5) and the host test suite (Step 6)
  pass.
- `git diff <base> -- src/esad_state.c src/esad_state.h` is empty —
  confirms no changes to the state machine.
- `git diff <base> -- src/main.c` shows exactly: the new constant, the
  removed LED line in `send_esad_state()`, the new `update_arm_led()`
  function, and the one new call site in `mav_thread`. No other files
  touched.
