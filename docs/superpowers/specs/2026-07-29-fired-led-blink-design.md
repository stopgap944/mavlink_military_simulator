# Arm-State LED: Rapid Blink on Fired — Design

Date: 2026-07-29
Status: Approved for planning
Revises: LED behavior added in the STM32 Nucleo multi-board plan
(`docs/superpowers/plans/2026-07-28-stm32-nucleo-multiboard-plan.md`, Task 4).

## Purpose

The arm-state LED currently shows solid-on when armed, off otherwise. There
is no distinct signal for the EXECUTE request succeeding (i.e., the
simulated device actually firing). This adds a rapid blink to make a fired
device visually unmistakable from a merely-armed one, on both Teensy and
Nucleo (the LED is already board-agnostic via the `led0` devicetree alias).

## Scope

**In scope:**
- LED state mapping, in priority order:
  1. `ignition_status == MAVLINK_M_ESAD_IGNITION_FIRED` → blink at 5 Hz
     (toggle every 100 ms), indefinitely (matches `ignition_status`'s
     existing terminal-once-fired semantics — nothing in `esad_state.c`
     ever clears `FIRED`, so nothing needs to stop this blink either).
  2. else `arming_status == MAVLINK_M_ESAD_ARMING_ARMED` → solid on
     (unchanged from current behavior).
  3. else → off (unchanged).
- A new `update_arm_led()` function in `src/main.c`, called once per
  `mav_thread` loop iteration (every ~100 ms, via the loop's existing
  `k_fifo_get(&rx_fifo, K_MSEC(ESAD_TICK_TIMEOUT_MS))` timeout), replacing
  the LED line currently inside `send_esad_state()`.
- A `last_led_toggle_ms` timestamp (mirroring the existing
  `last_heartbeat_ms`/`heartbeat_due` pattern), so the 100 ms blink
  half-period is measured in wall-clock time rather than "once per loop
  iteration" — the loop can iterate faster than 100 ms when UART traffic
  is arriving, and elapsed-time gating keeps the blink rate accurate
  regardless.

**Explicitly out of scope:**
- Any change to `esad_state.c`/`.h` — `ignition_status` and
  `arming_status` already exist and are suffient; no new state is needed.
- Any change to what triggers `ignition_status == FIRED` in the first
  place (the existing arm-window/fault-latch logic is untouched).
- A time-limited blink or any behavior that returns the LED to solid/off
  after firing — per the approved design, the blink is indefinite.

## Architecture

`send_esad_state()` currently sets the LED as its first statement,
coupling LED freshness to whenever that function is called (1 Hz heartbeat
or on `state_changed`) — too infrequent to blink at 100 ms. This design
decouples LED handling from telemetry sending:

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

`last_led_toggle_ms` is a function-local `static` inside `update_arm_led()`
itself — self-contained, no shared state with `mav_thread`'s own
`last_heartbeat_ms`, and no parameter threading needed beyond `sim` and
`now_ms` (both of which `mav_thread` already has in scope at the call
site).

`update_arm_led()` is called unconditionally once per `mav_thread` loop
iteration, right after `esad_sim_tick()` — every iteration, not gated by
`heartbeat_due` or `state_changed`. This makes LED freshness for the
solid/off cases strictly better than before (previously updated at most
once per second or on state change; now updated on every loop tick, i.e.
at least every ~100 ms), and gives the blink case its 100 ms cadence.

The line `gpio_pin_set_dt(&arm_led, sim->arming_status == MAVLINK_M_ESAD_ARMING_ARMED);`
is removed from `send_esad_state()` — LED handling has exactly one call
site now (`update_arm_led()`, called from the main loop), not two.

## Testing

- `tests/test_esad_state.c` is unaffected — `ignition_status` and
  `arming_status` are unchanged fields with unchanged semantics; no new
  test surface in `esad_state.c`.
- Build verification: `west build -b teensy40 . --pristine` and
  `west build -b nucleo_f103rb . --pristine` both succeed.
- Manual bench check (documented, not automated): drive the sim through
  pin-pull → arm → execute (as the existing `esad_state.c` tests already
  exercise in isolation) and confirm the LED transitions off → solid →
  blinking, staying in the blinking state indefinitely afterward.
