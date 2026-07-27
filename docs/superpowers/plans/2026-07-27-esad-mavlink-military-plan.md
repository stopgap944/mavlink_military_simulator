# ESAD MAVLink-M Bench Harness Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace the placeholder RC_CHANNELS/plaintext-status logic in this Zephyr/Teensy-4.0 project with a simulated ESAD (Electronic Safe and Arm Device) that intakes `ESAD_ARMING` MAVLink-M messages and emits `ESAD_STATE` telemetry, per `docs/superpowers/specs/2026-07-27-esad-mavlink-military-design.md`.

**Architecture:** A pure-C, host-testable state machine module (`src/esad_state.c`/`.h`, no Zephyr dependency) owns the simulated ESAD's timeline (boot → pin-pull at 10s → 30s safe-separation countdown → armable) and arm/disarm/execute/fault logic. `src/main.c`'s existing single RX thread is extended to also drive this module's clock and MAVLink TX on a 100ms tick, replacing the old `K_FOREVER` fifo wait — no new thread, no locking.

**Tech Stack:** C (C11), Zephyr RTOS, MAVLink-M (`mavlink-military` dialect, generated headers under `lib/generated/include`), Teensy 4.0 board, USB CDC-ACM.

## Global Constraints

- Single simulated ESAD instance: `esad_id = 1`, `store_id = 1` (fixed, not configurable).
- No `ESAD_CONFIG` (53032) handling in this iteration.
- No real GPIO/hardware I/O — the entire timeline is a software simulation.
- No soft-reset path — a latched fault clears only on power cycle (device reboot), which for this module means process/device restart, i.e. re-running `esad_sim_init`.
- `arming_challenge_hash` is carried on the wire but never validated on input; `ESAD_STATE` always reports it as `0`.
- `EXECUTE` (`arming_request == 2`) is a **project-local** extension not present in upstream `mavlink-military`'s `MAVLINK_M_ESAD_ARMING_REQUEST` enum. It is implemented as a local `#define`, not a submodule/library change — the generated MAVLink decode step doesn't validate against the enum, so no upstream changes are needed.
- Single thread owns all ESAD simulation state — no mutex, no second thread (Approach A from the design).
- This sandbox has no `west`/Zephyr SDK available, so Zephyr-target tasks (4 and 5) cannot be build-verified here — verification for those is manual, on a machine with the Zephyr workspace set up (`ZEPHYR_BASE` pointing at a real Zephyr checkout, `west` installed). Tasks 1-3 are plain, host-compilable C and are fully testable in any environment with a C compiler.

---

## Task 1: ESAD sim state — boot timeline (`esad_sim_init` / `esad_sim_tick`)

**Files:**
- Create: `src/esad_state.h`
- Create: `src/esad_state.c`
- Create: `tests/test_esad_state.c`

**Interfaces:**
- Produces: `struct esad_sim_state { uint8_t arming_status; uint8_t ignition_status; uint8_t pin_state; int16_t arm_delay_remaining_s; };`
- Produces: `void esad_sim_init(struct esad_sim_state *s);`
- Produces: `bool esad_sim_tick(struct esad_sim_state *s, int64_t uptime_ms);` — returns `true` if `pin_state` or `arm_delay_remaining_s` changed this call.
- Produces: `#define ESAD_SIM_PIN_PULL_MS 10000`, `#define ESAD_SIM_SST_MS 30000`, `#define ESAD_SIM_ARM_WINDOW_MS (ESAD_SIM_PIN_PULL_MS + ESAD_SIM_SST_MS)`, `#define ESAD_SIM_ESAD_ID 1`, `#define ESAD_SIM_STORE_ID 1` (all consumed by later tasks).

- [ ] **Step 1: Write the failing tests**

Create `tests/test_esad_state.c`:

```c
#include <stdio.h>

#include "esad_state.h"

static int g_failures = 0;

#define CHECK(cond) do { \
    if (cond) { \
        printf("PASS: %s\n", #cond); \
    } else { \
        printf("FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
        g_failures++; \
    } \
} while (0)

static void test_init_sets_boot_state(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);

    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_DISARMED);
    CHECK(s.ignition_status == MAVLINK_M_ESAD_IGNITION_OPEN);
    CHECK(s.pin_state == MAVLINK_M_ESAD_PIN_PRESENT);
    CHECK(s.arm_delay_remaining_s == -1);
}

static void test_tick_before_pin_pull_no_change(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);

    bool changed = esad_sim_tick(&s, 5000);

    CHECK(changed == false);
    CHECK(s.pin_state == MAVLINK_M_ESAD_PIN_PRESENT);
    CHECK(s.arm_delay_remaining_s == -1);
}

static void test_tick_at_pin_pull_starts_countdown(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);

    bool changed = esad_sim_tick(&s, 10000);

    CHECK(changed == true);
    CHECK(s.pin_state == MAVLINK_M_ESAD_PIN_REMOVED);
    CHECK(s.arm_delay_remaining_s == 30);
}

static void test_tick_mid_countdown(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, 10000);

    bool changed = esad_sim_tick(&s, 25000); /* 15s after pin pull */

    CHECK(changed == true);
    CHECK(s.pin_state == MAVLINK_M_ESAD_PIN_REMOVED);
    CHECK(s.arm_delay_remaining_s == 15);
}

static void test_tick_window_opens_at_40s(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);

    esad_sim_tick(&s, 40000);

    CHECK(s.pin_state == MAVLINK_M_ESAD_PIN_REMOVED);
    CHECK(s.arm_delay_remaining_s == 0);
}

static void test_tick_stays_at_zero_after_window(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, 40000);

    bool changed = esad_sim_tick(&s, 100000);

    CHECK(changed == false);
    CHECK(s.arm_delay_remaining_s == 0);
}

int main(void)
{
    test_init_sets_boot_state();
    test_tick_before_pin_pull_no_change();
    test_tick_at_pin_pull_starts_countdown();
    test_tick_mid_countdown();
    test_tick_window_opens_at_40s();
    test_tick_stays_at_zero_after_window();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
```

- [ ] **Step 2: Run tests to verify they fail**

Run: `cc -I lib/generated/include -I src -o /tmp/test_esad_state tests/test_esad_state.c src/esad_state.c`
Expected: FAIL — compile error, `src/esad_state.c` and `src/esad_state.h` don't exist yet.

- [ ] **Step 3: Write the minimal implementation**

Create `src/esad_state.h`:

```c
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <mavlink/v2.0/military/mavlink.h>

/* Timeline constants, milliseconds since the sim clock starts (device boot). */
#define ESAD_SIM_PIN_PULL_MS   10000
#define ESAD_SIM_SST_MS        30000
#define ESAD_SIM_ARM_WINDOW_MS (ESAD_SIM_PIN_PULL_MS + ESAD_SIM_SST_MS)

/* Fixed instance addressing for this bench harness (single simulated ESAD). */
#define ESAD_SIM_ESAD_ID  1
#define ESAD_SIM_STORE_ID 1

struct esad_sim_state {
    uint8_t arming_status;         /* MAVLINK_M_ESAD_ARMING_* */
    uint8_t ignition_status;       /* MAVLINK_M_ESAD_IGNITION_* */
    uint8_t pin_state;             /* MAVLINK_M_ESAD_PIN_* */
    int16_t arm_delay_remaining_s; /* -1 = not counting, else 30..0 */
};

/* Sets the t=0 boot state: pin present, delay not counting, disarmed,
 * ignition open. */
void esad_sim_init(struct esad_sim_state *s);

/* Advances pin_state/arm_delay_remaining_s to match uptime_ms elapsed
 * since boot. Pure function of uptime_ms - safe to call repeatedly with
 * the same or an increasing value. Returns true if this call changed
 * pin_state or arm_delay_remaining_s. */
bool esad_sim_tick(struct esad_sim_state *s, int64_t uptime_ms);
```

Create `src/esad_state.c`:

```c
#include "esad_state.h"

void esad_sim_init(struct esad_sim_state *s)
{
    s->arming_status = MAVLINK_M_ESAD_ARMING_DISARMED;
    s->ignition_status = MAVLINK_M_ESAD_IGNITION_OPEN;
    s->pin_state = MAVLINK_M_ESAD_PIN_PRESENT;
    s->arm_delay_remaining_s = -1;
}

bool esad_sim_tick(struct esad_sim_state *s, int64_t uptime_ms)
{
    uint8_t new_pin_state = s->pin_state;
    int16_t new_delay = s->arm_delay_remaining_s;

    if (uptime_ms >= ESAD_SIM_PIN_PULL_MS) {
        new_pin_state = MAVLINK_M_ESAD_PIN_REMOVED;

        int64_t since_pull_ms = uptime_ms - ESAD_SIM_PIN_PULL_MS;
        int64_t remaining_ms = ESAD_SIM_SST_MS - since_pull_ms;
        if (remaining_ms < 0) {
            remaining_ms = 0;
        }
        new_delay = (int16_t)(remaining_ms / 1000);
    }

    bool changed = (new_pin_state != s->pin_state) ||
                   (new_delay != s->arm_delay_remaining_s);

    s->pin_state = new_pin_state;
    s->arm_delay_remaining_s = new_delay;

    return changed;
}
```

- [ ] **Step 4: Run tests to verify they pass**

Run: `cc -I lib/generated/include -I src -o /tmp/test_esad_state tests/test_esad_state.c src/esad_state.c && /tmp/test_esad_state`
Expected: `ALL TESTS PASSED`, exit code 0.

- [ ] **Step 5: Commit**

```bash
git add src/esad_state.h src/esad_state.c tests/test_esad_state.c
git commit -m "feat: add ESAD sim boot timeline (pin-pull, SST countdown)"
```

---

## Task 2: ESAD sim state — arming/execute/disarm handling + fault latch

**Files:**
- Modify: `src/esad_state.h`
- Modify: `src/esad_state.c`
- Modify: `tests/test_esad_state.c`

**Interfaces:**
- Consumes: `struct esad_sim_state` (Task 1), `esad_sim_init`/`esad_sim_tick` (Task 1).
- Produces: `#define ESAD_LOCAL_REQUEST_EXECUTE 2` — project-local, not in upstream `MAVLINK_M_ESAD_ARMING_REQUEST`.
- Produces: `bool esad_sim_handle_arming_request(struct esad_sim_state *s, uint8_t arming_request);` — returns `true` if any field changed. Consumed by Task 5 (`main.c` RX dispatch).

- [ ] **Step 1: Write the failing tests**

Add to `tests/test_esad_state.c` (new `#include <string.h>` not needed; insert these functions above `main`, and add their calls into `main`'s call list):

```c
static void test_disarm_when_already_disarmed_is_noop(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);

    bool changed = esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_DISARM);

    CHECK(changed == false);
    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_DISARMED);
}

static void test_disarm_from_armed_reopens_ignition(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, ESAD_SIM_ARM_WINDOW_MS);
    esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_ARM);

    bool changed = esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_DISARM);

    CHECK(changed == true);
    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_DISARMED);
    CHECK(s.ignition_status == MAVLINK_M_ESAD_IGNITION_OPEN);
}

static void test_arm_before_window_faults(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, 5000); /* before pin pull */

    bool changed = esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_ARM);

    CHECK(changed == true);
    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_FAULT);
}

static void test_arm_after_window_succeeds_and_closes_ignition(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, ESAD_SIM_ARM_WINDOW_MS);

    bool changed = esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_ARM);

    CHECK(changed == true);
    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_ARMED);
    CHECK(s.ignition_status == MAVLINK_M_ESAD_IGNITION_CLOSED);
}

static void test_execute_before_window_faults(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, 20000); /* mid countdown, window not open */

    bool changed = esad_sim_handle_arming_request(&s, ESAD_LOCAL_REQUEST_EXECUTE);

    CHECK(changed == true);
    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_FAULT);
}

static void test_execute_while_disarmed_in_window_is_noop(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, ESAD_SIM_ARM_WINDOW_MS);

    bool changed = esad_sim_handle_arming_request(&s, ESAD_LOCAL_REQUEST_EXECUTE);

    CHECK(changed == false);
    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_DISARMED);
    CHECK(s.ignition_status == MAVLINK_M_ESAD_IGNITION_OPEN);
}

static void test_execute_while_armed_fires(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, ESAD_SIM_ARM_WINDOW_MS);
    esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_ARM);

    bool changed = esad_sim_handle_arming_request(&s, ESAD_LOCAL_REQUEST_EXECUTE);

    CHECK(changed == true);
    CHECK(s.ignition_status == MAVLINK_M_ESAD_IGNITION_FIRED);
}

static void test_fault_latches_and_ignores_further_requests(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, 5000);
    esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_ARM); /* faults */

    bool changed = esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_DISARM);

    CHECK(changed == false);
    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_FAULT);
}

static void test_fire_is_terminal_disarm_does_not_reopen(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, ESAD_SIM_ARM_WINDOW_MS);
    esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_ARM);
    esad_sim_handle_arming_request(&s, ESAD_LOCAL_REQUEST_EXECUTE); /* fires */

    esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_DISARM);

    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_DISARMED);
    CHECK(s.ignition_status == MAVLINK_M_ESAD_IGNITION_FIRED);
}
```

Add all nine calls (`test_disarm_when_already_disarmed_is_noop();` ... `test_fire_is_terminal_disarm_does_not_reopen();`) into `main`, before the `if (g_failures == 0)` check.

- [ ] **Step 2: Run tests to verify they fail**

Run: `cc -I lib/generated/include -I src -o /tmp/test_esad_state tests/test_esad_state.c src/esad_state.c`
Expected: FAIL — compile error, `esad_sim_handle_arming_request` and `ESAD_LOCAL_REQUEST_EXECUTE` undeclared.

- [ ] **Step 3: Write the minimal implementation**

Add to `src/esad_state.h`, after the `ESAD_SIM_ARM_WINDOW_MS` block:

```c
/* Local extension: not part of the upstream MAVLINK_M_ESAD_ARMING_REQUEST
 * enum (which only defines DISARM=0, ARM=1). See design doc addendum
 * "Local extension: EXECUTE" in
 * docs/superpowers/specs/2026-07-27-esad-mavlink-military-design.md. */
#define ESAD_LOCAL_REQUEST_EXECUTE 2
```

Add to `src/esad_state.h`, after the `esad_sim_tick` declaration:

```c
/* Applies one ESAD_ARMING.arming_request value
 * (MAVLINK_M_ESAD_REQUEST_DISARM, MAVLINK_M_ESAD_REQUEST_ARM, or
 * ESAD_LOCAL_REQUEST_EXECUTE) to the state. Returns true if this call
 * changed any field. */
bool esad_sim_handle_arming_request(struct esad_sim_state *s, uint8_t arming_request);
```

Add to `src/esad_state.c`, at the end of the file:

```c
static bool esad_sim_window_open(const struct esad_sim_state *s)
{
    return s->pin_state == MAVLINK_M_ESAD_PIN_REMOVED &&
           s->arm_delay_remaining_s == 0;
}

bool esad_sim_handle_arming_request(struct esad_sim_state *s, uint8_t arming_request)
{
    if (s->arming_status == MAVLINK_M_ESAD_ARMING_FAULT) {
        return false;
    }

    if (arming_request == MAVLINK_M_ESAD_REQUEST_DISARM) {
        bool changed = false;
        if (s->arming_status != MAVLINK_M_ESAD_ARMING_DISARMED) {
            s->arming_status = MAVLINK_M_ESAD_ARMING_DISARMED;
            changed = true;
        }
        if (s->ignition_status == MAVLINK_M_ESAD_IGNITION_CLOSED) {
            s->ignition_status = MAVLINK_M_ESAD_IGNITION_OPEN;
            changed = true;
        }
        return changed;
    }

    if (arming_request == MAVLINK_M_ESAD_REQUEST_ARM) {
        if (!esad_sim_window_open(s)) {
            s->arming_status = MAVLINK_M_ESAD_ARMING_FAULT;
            return true;
        }
        bool changed = false;
        if (s->arming_status != MAVLINK_M_ESAD_ARMING_ARMED) {
            s->arming_status = MAVLINK_M_ESAD_ARMING_ARMED;
            changed = true;
        }
        if (s->ignition_status == MAVLINK_M_ESAD_IGNITION_OPEN) {
            s->ignition_status = MAVLINK_M_ESAD_IGNITION_CLOSED;
            changed = true;
        }
        return changed;
    }

    if (arming_request == ESAD_LOCAL_REQUEST_EXECUTE) {
        if (!esad_sim_window_open(s)) {
            s->arming_status = MAVLINK_M_ESAD_ARMING_FAULT;
            return true;
        }
        if (s->arming_status == MAVLINK_M_ESAD_ARMING_ARMED &&
            s->ignition_status == MAVLINK_M_ESAD_IGNITION_CLOSED) {
            s->ignition_status = MAVLINK_M_ESAD_IGNITION_FIRED;
            return true;
        }
        return false;
    }

    return false; /* unrecognized request value: no-op */
}
```

- [ ] **Step 4: Run tests to verify they pass**

Run: `cc -I lib/generated/include -I src -o /tmp/test_esad_state tests/test_esad_state.c src/esad_state.c && /tmp/test_esad_state`
Expected: `ALL TESTS PASSED`, exit code 0.

- [ ] **Step 5: Commit**

```bash
git add src/esad_state.h src/esad_state.c tests/test_esad_state.c
git commit -m "feat: add ESAD arm/disarm/execute handling and fault latch"
```

---

## Task 3: ESAD sim state — `ESAD_STATE` message fill

**Files:**
- Modify: `src/esad_state.h`
- Modify: `src/esad_state.c`
- Modify: `tests/test_esad_state.c`

**Interfaces:**
- Consumes: `struct esad_sim_state` (Task 1), `mavlink_esad_state_t` (generated, `lib/generated/include/mavlink/v2.0/military/mavlink_msg_esad_state.h`).
- Produces: `void esad_sim_fill_esad_state(const struct esad_sim_state *s, uint64_t time_usec, mavlink_esad_state_t *out);` — consumed by Task 5 (`main.c` TX path).

- [ ] **Step 1: Write the failing test**

Add to `tests/test_esad_state.c`, above `main`:

```c
static void test_fill_esad_state_maps_fields(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, ESAD_SIM_ARM_WINDOW_MS);
    esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_ARM);

    mavlink_esad_state_t out;
    esad_sim_fill_esad_state(&s, 123456789ULL, &out);

    CHECK(out.time_usec == 123456789ULL);
    CHECK(out.esad_id == ESAD_SIM_ESAD_ID);
    CHECK(out.store_id == ESAD_SIM_STORE_ID);
    CHECK(out.arming_status == MAVLINK_M_ESAD_ARMING_ARMED);
    CHECK(out.ignition_status == MAVLINK_M_ESAD_IGNITION_CLOSED);
    CHECK(out.munition_status == MAVLINK_M_ESAD_MUNITION_READY);
    CHECK(out.pin_state == MAVLINK_M_ESAD_PIN_REMOVED);
    CHECK(out.arm_delay_setting == MAVLINK_M_ESAD_ARM_DELAY_30S);
    CHECK(out.arm_delay_remaining_s == 0);
    CHECK(out.trigger_distance_mode == MAVLINK_M_ESAD_TRIG_DIST_MANUAL);
    CHECK(out.arming_challenge_hash == 0);
    CHECK(out.fault_flags == 0);
    CHECK(out.munition_type == 0);
    CHECK(out.input_1 == 0.0f);
    CHECK(out.input_2 == 0.0f);

    bool all_zero_sw = true;
    for (int i = 0; i < 8; i++) {
        if (out.sw_version_hash[i] != 0) {
            all_zero_sw = false;
        }
    }
    CHECK(all_zero_sw);

    bool all_zero_track = true;
    for (int i = 0; i < 16; i++) {
        if (out.track_uid[i] != 0) {
            all_zero_track = false;
        }
    }
    CHECK(all_zero_track);
}
```

Add `test_fill_esad_state_maps_fields();` to `main`'s call list.

- [ ] **Step 2: Run test to verify it fails**

Run: `cc -I lib/generated/include -I src -o /tmp/test_esad_state tests/test_esad_state.c src/esad_state.c`
Expected: FAIL — compile error, `esad_sim_fill_esad_state` undeclared.

- [ ] **Step 3: Write the minimal implementation**

Add to `src/esad_state.h`, after the `esad_sim_handle_arming_request` declaration:

```c
/* Fills a mavlink_esad_state_t ready to pack/send, from the current
 * simulated state plus a caller-supplied wall-clock timestamp. */
void esad_sim_fill_esad_state(const struct esad_sim_state *s,
                               uint64_t time_usec,
                               mavlink_esad_state_t *out);
```

Add `#include <string.h>` to the top of `src/esad_state.c`, then add this function at the end of the file:

```c
void esad_sim_fill_esad_state(const struct esad_sim_state *s,
                               uint64_t time_usec,
                               mavlink_esad_state_t *out)
{
    memset(out, 0, sizeof(*out));
    out->time_usec = time_usec;
    out->esad_id = ESAD_SIM_ESAD_ID;
    out->store_id = ESAD_SIM_STORE_ID;
    out->arming_challenge_hash = 0;
    out->fault_flags = 0;
    out->input_1 = 0.0f;
    out->input_2 = 0.0f;
    out->arming_status = s->arming_status;
    out->munition_status = MAVLINK_M_ESAD_MUNITION_READY;
    out->ignition_status = s->ignition_status;
    out->munition_type = 0;
    out->pin_state = s->pin_state;
    out->arm_delay_setting = MAVLINK_M_ESAD_ARM_DELAY_30S;
    out->arm_delay_remaining_s = s->arm_delay_remaining_s;
    out->trigger_distance_mode = MAVLINK_M_ESAD_TRIG_DIST_MANUAL;
    /* sw_version_hash and track_uid already zeroed by memset above. */
}
```

- [ ] **Step 4: Run test to verify it passes**

Run: `cc -I lib/generated/include -I src -o /tmp/test_esad_state tests/test_esad_state.c src/esad_state.c && /tmp/test_esad_state`
Expected: `ALL TESTS PASSED`, exit code 0.

- [ ] **Step 5: Commit**

```bash
git add src/esad_state.h src/esad_state.c tests/test_esad_state.c
git commit -m "feat: add ESAD_STATE message fill from sim state"
```

---

## Task 4: Fix the broken build (mavlink-military include path)

The submodule was swapped from `c_library_v2` to `mavlink-military`, but the build config and `main.c` still reference the old library — the project currently does not compile. This task fixes only that, with **no functional change**: `main.c`'s existing `RC_CHANNELS`/plaintext-status logic keeps working exactly as before (the military dialect includes `common.xml`, which is where `RC_CHANNELS` is defined, so it stays available through the new include path).

**Files:**
- Modify: `CMakeLists.txt`
- Modify: `src/main.c:4`

**Interfaces:**
- Consumes: nothing new.
- Produces: nothing new — pure build-config fix.

- [ ] **Step 1: Fix the include path in `CMakeLists.txt`**

Change line 5 from:

```cmake
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/lib/c_library_v2)
```

to:

```cmake
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/lib/generated/include)
```

- [ ] **Step 2: Swap the MAVLink include in `main.c`**

Change line 4 from:

```c
#include <common/mavlink.h>
```

to:

```c
#include <mavlink/v2.0/military/mavlink.h>
```

- [ ] **Step 3: Verify the build (manual — requires a Zephyr workspace)**

This sandbox has no `west`/Zephyr SDK installed, so this step must be run on a machine with a working Zephyr workspace (`ZEPHYR_BASE` set, `west` installed, Teensy 4.0 board support present).

Run: `west build -b teensy40 . --pristine`
Expected: build succeeds with no errors about `c_library_v2`, `common/mavlink.h`, or undefined `RC_CHANNELS` symbols. The resulting firmware behaves identically to before this task (same RC-channel-driven `PLD: ...` text output) — this task changes only which copy of the MAVLink headers is used.

If you don't have a Zephyr workspace available, skip running the build but still make the two edits above exactly as shown — Task 5 depends on this include path being correct.

- [ ] **Step 4: Commit**

```bash
git add CMakeLists.txt src/main.c
git commit -m "fix: point build at mavlink-military headers instead of removed c_library_v2"
```

---

## Task 5: Wire ESAD_ARMING intake and ESAD_STATE telemetry into `main.c`

Replaces the `RC_CHANNELS`/plaintext-status placeholder with the real ESAD simulation: parse `ESAD_ARMING`, drive the timeline, and transmit `ESAD_STATE` on a 1Hz heartbeat plus immediately on any state change.

**Files:**
- Modify: `src/main.c` (full-file replacement shown below, given the structural change to the thread loop)

**Interfaces:**
- Consumes: everything from `src/esad_state.h` (Tasks 1-3): `struct esad_sim_state`, `esad_sim_init`, `esad_sim_tick`, `esad_sim_handle_arming_request`, `esad_sim_fill_esad_state`.
- Consumes: generated MAVLink functions `mavlink_parse_char`, `mavlink_msg_esad_arming_decode`, `mavlink_msg_esad_state_pack`, `mavlink_msg_to_send_buffer` (all from `lib/generated/include/mavlink/v2.0/military/`, pulled in transitively via `<mavlink/v2.0/military/mavlink.h>`).
- Produces: nothing consumed by later tasks — this is the last task in the plan.

- [ ] **Step 1: Replace `src/main.c`**

There is no host-runnable test for this step (it depends on Zephyr's UART/thread APIs, unavailable outside a Zephyr build). Replace the full contents of `src/main.c` with:

```c
#include <zephyr/kernel.h>
#include <zephyr/drivers/uart.h>
#include <stdio.h>
#include <mavlink/v2.0/military/mavlink.h>

#include "esad_state.h"

#define CHUNK 64
#define MAV_STACK_SIZE 2048
#define MAV_PRIORITY 5

#define ESAD_MAV_SYSTEM_ID    1
#define ESAD_MAV_COMPONENT_ID 1

#define ESAD_HEARTBEAT_INTERVAL_MS 1000
#define ESAD_TICK_TIMEOUT_MS       100

struct rx_block {
    void *fifo_reserved;
    size_t len;
    uint8_t data[CHUNK];
};

K_MEM_SLAB_DEFINE(rx_slab, sizeof(struct rx_block), 32, 4);
K_FIFO_DEFINE(rx_fifo);

static const struct device *const mav_uart = DEVICE_DT_GET(DT_NODELABEL(cdc_acm_uart0));

void uart_cb(const struct device *dev, void *user_data) {
    uart_irq_update(dev);
    while (uart_irq_rx_ready(dev)) {
        struct rx_block *block;
        if (k_mem_slab_alloc(&rx_slab, (void **)&block, K_NO_WAIT) != 0) {
            uint8_t scratch[64];
            int n = uart_fifo_read(dev, scratch, sizeof(scratch));
            if (n <= 0) break;
            continue;
        }

        block->len = uart_fifo_read(dev, block->data, CHUNK);
        if (block->len > 0) {
            k_fifo_put(&rx_fifo, block);
        } else {
            k_mem_slab_free(&rx_slab, block);
            break;
        }
    }
}

static void send_esad_state(const struct esad_sim_state *sim)
{
    mavlink_esad_state_t wire_state;
    esad_sim_fill_esad_state(sim, (uint64_t)k_uptime_get() * 1000ULL, &wire_state);

    mavlink_message_t msg;
    mavlink_msg_esad_state_pack(ESAD_MAV_SYSTEM_ID, ESAD_MAV_COMPONENT_ID, &msg,
                                wire_state.time_usec, wire_state.esad_id,
                                wire_state.arming_challenge_hash, wire_state.fault_flags,
                                wire_state.input_1, wire_state.input_2,
                                wire_state.sw_version_hash, wire_state.arming_status,
                                wire_state.munition_status, wire_state.ignition_status,
                                wire_state.munition_type, wire_state.store_id,
                                wire_state.pin_state, wire_state.arm_delay_setting,
                                wire_state.arm_delay_remaining_s, wire_state.trigger_distance_mode,
                                wire_state.track_uid);

    uint8_t buf[MAVLINK_MAX_PACKET_LEN];
    uint16_t len = mavlink_msg_to_send_buffer(buf, &msg);
    for (uint16_t i = 0; i < len; i++) {
        uart_poll_out(mav_uart, buf[i]);
    }
}

void mav_thread(void *p1, void *p2, void *p3) {
    static mavlink_message_t msg;
    static mavlink_status_t status;
    struct esad_sim_state sim;
    esad_sim_init(&sim);

    int64_t last_heartbeat_ms = 0;

    while (1) {
        struct rx_block *blk = k_fifo_get(&rx_fifo, K_MSEC(ESAD_TICK_TIMEOUT_MS));
        bool state_changed = false;

        if (blk != NULL) {
            for (size_t i = 0; i < blk->len; i++) {
                if (mavlink_parse_char(MAVLINK_COMM_0, blk->data[i], &msg, &status)) {
                    if (msg.msgid == MAVLINK_MSG_ID_ESAD_ARMING) {
                        mavlink_esad_arming_t arming;
                        mavlink_msg_esad_arming_decode(&msg, &arming);
                        if (esad_sim_handle_arming_request(&sim, arming.arming_request)) {
                            state_changed = true;
                        }
                    }
                }
            }
            k_mem_slab_free(&rx_slab, blk);
        }

        int64_t now_ms = k_uptime_get();
        if (esad_sim_tick(&sim, now_ms)) {
            state_changed = true;
        }

        bool heartbeat_due = (now_ms - last_heartbeat_ms) >= ESAD_HEARTBEAT_INTERVAL_MS;
        if (heartbeat_due || state_changed) {
            send_esad_state(&sim);
            last_heartbeat_ms = now_ms;
        }
    }
}

K_THREAD_DEFINE(mav_thread_id, MAV_STACK_SIZE, mav_thread,
                NULL, NULL, NULL,
                MAV_PRIORITY, 0, 0);

int main(void) {
    while (!device_is_ready(mav_uart)) {
        k_sleep(K_MSEC(100));
    }
    uart_irq_callback_set(mav_uart, uart_cb);
    uart_irq_rx_enable(mav_uart);
    return 0;
}
```

- [ ] **Step 2: Add the new source file to the build**

Modify `CMakeLists.txt` line 7 from:

```cmake
target_sources(app PRIVATE src/main.c)
```

to:

```cmake
target_sources(app PRIVATE src/main.c src/esad_state.c)
```

- [ ] **Step 3: Verify the build (manual — requires a Zephyr workspace)**

Same limitation as Task 4 — no `west`/Zephyr SDK in this sandbox.

Run: `west build -b teensy40 . --pristine`
Expected: build succeeds. On real hardware (or by inspecting UART output with a host-side MAVLink listener), you should observe: no `ESAD_STATE` messages with `arming_status = ARMED` until ~40 seconds after boot, one `ESAD_STATE` message per second (heartbeat) plus extra ones immediately after sending `ESAD_ARMING`, and a latched `arming_status = FAULT` that never clears if `ESAD_ARMING(ARM)` is sent before the 40-second mark (only a fresh flash/reboot clears it).

- [ ] **Step 4: Commit**

```bash
git add src/main.c CMakeLists.txt
git commit -m "feat: replace RC_CHANNELS placeholder with ESAD_ARMING intake and ESAD_STATE telemetry"
```
