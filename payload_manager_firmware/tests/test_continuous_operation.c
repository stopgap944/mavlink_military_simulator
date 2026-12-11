/* A continuous Function runs and stops.
 *
 * Seam: the payload manager core. Configuration and an injected clock in,
 * inbound operation requests and ticks in, emitted messages out. Every
 * assertion is on what the core emits — message id, stage, result, selector
 * fields, report sequence, epoch fields, change_source — never on internal
 * fields or wire byte counts. Nothing sleeps: the injected clock is what
 * proves the start latency, the stop latency and the renewal cadence.
 *
 * The clause: deps/mavlink-military/docs/en/services/generic_payload.md
 * § Operations, the activation-pattern table, the CONTINUOUS row:
 *   final status — "`ACTIVATE` completes once operation has started, and
 *   `DEACTIVATE` once it has stopped";
 *   activation_state — "`ACTIVE`, then after the stop `ARMED` if the function
 *   stays armed, or otherwise `INACTIVE`";
 *   PAYLOAD_RESOURCE — "Not used; stopped measurements do not show that the
 *   function stopped".
 * § Stops gives the stop half: "A deactivate stops it, leaving it in the
 * state it is then in: `ARMED` if it stays armed, or otherwise `INACTIVE`",
 * and a deactivate of a function that is active "completes ... from the
 * device's answer", never on arrival, because the four states that answer on
 * arrival are `DISARMED`, `ARMED`, `INACTIVE` and `COMPLETED`.
 * § Lifecycle Preconditions gives the second start: "A generic `ACTIVATE` of a
 * continuous function while `ACTIVE` completes with `SUCCESS` and changes
 * nothing", and the precondition for a function that cannot report `ARMED` is
 * `INACTIVE`.
 *
 * Which row carries the pattern, and why: the dropper's second Function,
 * function id 2, `marker-light` (PAYLOAD_FUNCTION_TYPE_ILLUMINATION),
 * CONTINUOUS. Every Function already on the three rows has a captured Unit
 * story — the bomb's two SINGLE Functions spend its one store, the firearm's
 * and the dropper's MULTIPLE Modes spend rounds or items — and CONTINUOUS is
 * the pattern that draws no Unit at all, so converting any of them would
 * delete a captured semantic and weaken an existing test. The dropper is the
 * row with the fewest Functions and the fewest suites enumerating it, and a
 * light that stays lit until it is switched off is what the pattern is. Per
 * ADR-0004 it is a Function of its own with its own arming, so it arms,
 * starts and stops without touching `release`.
 *
 * The one design decision the shape turns on: for this pattern the Function's
 * `activation_duration_usec` is read as the interval the device takes to get
 * operation STARTED, not as the length of the run. The start request completes
 * at the end of it — which is what makes it a start latency rather than a run
 * length, and it is why ticket 06's per-Function duration keeps meaning what
 * it means for SINGLE, MULTIPLE and (ticket 10) INDEFINITE. `stop_duration_usec`
 * is its mirror: the interval the device takes to stop after a stop request.
 * The run itself has no length: it ends when a stop ends it.
 */
#include "pm_test_helpers.h"

#define CONTINUOUS_SESSION   55
#define CONTINUOUS_FUNCTION  2u
#define CONTINUOUS_INDEX     1u

/* The marker's reports carry valid_for_msec 1000, the same as every other
 * Function on the row, so the renewal duty is half that: one state report
 * every 500 ms for as long as the state is live. */
#define VALID_FOR_USEC 1000000ULL
#define RENEWAL_USEC   (VALID_FOR_USEC / 2ULL)

static struct pm_config cfg_local;

/* The dropper row with the continuous Function on it, the arm delay closed so
 * it does not shape these assertions (as the duration suite does), and the
 * device's start and stop intervals set to the numbers the clock below is
 * walked against. */
static void pm_setup_continuous(uint32_t start_usec, uint32_t stop_usec)
{
    cfg_local = pm_config_dropper;
    cfg_local.safe_separation_duration_usec = 0;
    cfg_local.functions[CONTINUOUS_INDEX].activation_duration_usec = start_usec;
    cfg_local.functions[CONTINUOUS_INDEX].stop_duration_usec = stop_usec;
    payload_manager_init(&pm, &cfg_local);
}

/* ---- emit-collection readers ---- */

static bool find_status(const struct pm_emit *out, uint32_t request_id,
                        mavlink_payload_operation_status_t *s)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        mavlink_msg_payload_operation_status_decode(&out->msgs[i], s);
        if (s->request_id == request_id) {
            return true;
        }
    }
    return false;
}

/* True when a COMPLETED status has been emitted under this key in this batch.
 * Inside an interval the manager legitimately reports EXECUTING once, so what
 * a "not yet" assertion wants to say is "no completion yet", not "no status
 * at all" (same reading the duration suite uses). */
static bool completed_for(const struct pm_emit *out, uint32_t request_id)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        mavlink_payload_operation_status_t s;
        mavlink_msg_payload_operation_status_decode(&out->msgs[i], &s);
        if (s.request_id == request_id &&
            s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED) {
            return true;
        }
    }
    return false;
}

static uint8_t count_state_for(const struct pm_emit *out, uint16_t function_id)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_payload_state_t st;
        mavlink_msg_payload_state_decode(&out->msgs[i], &st);
        if (st.function_id == function_id) {
            n++;
        }
    }
    return n;
}

static bool find_payload_resource_for(const struct pm_emit *out,
                                      uint16_t function_id,
                                      mavlink_payload_resource_t *r)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_RESOURCE) {
            continue;
        }
        mavlink_msg_payload_resource_decode(&out->msgs[i], r);
        if (r->function_id == function_id) {
            return true;
        }
    }
    return false;
}

static bool label_is(const char *field, const char *want)
{
    return strncmp(field, want,
                   MAVLINK_MSG_PAYLOAD_INFO_FIELD_FUNCTION_LABEL_LEN) == 0;
}

/* ---- The row: the pattern is on the dropper's second Function ---- */

/* The dropper now carries three Functions: the multiple-use `release` the row
 * always had, the continuous marker light, and — since ticket 10 — the
 * indefinitely repeatable grapple. The marker is armable in its
 * own right (ADR-0004: a Function of its own with its own arming) and does
 * not advertise the resource capability, which is what the pattern's resource
 * column — "Not used" — asks for. */
static void test_the_dropper_row_carries_the_continuous_pattern(void)
{
    struct pm_emit out;
    pm_setup_continuous(2000000u, 1500000u);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_INFO, 0, 0, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 3);
    mavlink_payload_info_t release;
    mavlink_payload_info_t marker;
    CHECK(find_payload_info(&out, 1, &release));
    CHECK(find_payload_info(&out, CONTINUOUS_FUNCTION, &marker));

    CHECK(marker.activation_pattern == PAYLOAD_ACTIVATION_PATTERN_CONTINUOUS);
    CHECK(marker.function_type == PAYLOAD_FUNCTION_TYPE_ILLUMINATION);
    CHECK(label_is(marker.function_label, "marker-light"));
    /* Its own arming, and both generic operations the pattern names. */
    CHECK((marker.capability_flags & PAYLOAD_CAPABILITY_FLAGS_ARM) != 0);
    CHECK((marker.capability_flags & PAYLOAD_CAPABILITY_FLAGS_DISARM) != 0);
    CHECK((marker.capability_flags & PAYLOAD_CAPABILITY_FLAGS_ACTIVATE) != 0);
    CHECK((marker.capability_flags & PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE) != 0);
    /* No resource capability: a finite Unit pool does not describe a
     * continuously operating Function. */
    CHECK((marker.capability_flags & PAYLOAD_CAPABILITY_FLAGS_RESOURCE) == 0);

    /* The row's captured semantics are untouched: `release` is still the
     * multiple-use Function that draws on the shared pool. */
    CHECK(release.activation_pattern == PAYLOAD_ACTIVATION_PATTERN_MULTIPLE);
    CHECK((release.capability_flags & PAYLOAD_CAPABILITY_FLAGS_RESOURCE) != 0);
}

/* ---- Acceptance: ACTIVATE completes once operation has started ---- */

/* The start request is answered at the moment the device reports operation
 * under way, not when the whole run is over: ACCEPTED at the grant, EXECUTING
 * while the start is in progress, then COMPLETED with SUCCESS at the end of
 * the start latency with the Function reporting ACTIVE. The tick times are
 * the suite's own and are hard-coded to the 2 s start latency above, which is
 * the mutation check on a time-shaped assertion: change the row's number and
 * this test goes red. */
static void test_activate_completes_once_operation_has_started(void)
{
    struct pm_emit out;
    pm_setup_continuous(2000000u, 1500000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, CONTINUOUS_FUNCTION, 401,
                             CONTINUOUS_SESSION, 2000000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);

    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             402, CONTINUOUS_SESSION, 2100000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 402, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_ACCEPTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);

    /* Half a second into the 2 s start: the start is in progress, so
     * EXECUTING, and the Function still reads ACTIVATING. */
    payload_manager_tick(&pm, 2600000ULL, &out);
    CHECK(find_status(&out, 402, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(completed_for(&out, 402) == false);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);

    /* The tick that lands on the end instant of the start latency is still
     * inside it: the device's "started" is observed on the first tick
     * strictly later, the same discipline the run interval uses. */
    payload_manager_tick(&pm, 4100000ULL, &out);
    CHECK(completed_for(&out, 402) == false);

    /* One microsecond later: operation has begun, so the start request
     * completes — COMPLETED carries SUCCESS, a pair the dialect declares
     * valid (military.xml PAYLOAD_OPERATION_STAGE). The Function reports
     * ACTIVE, and the report still names the request that started it, because
     * the change was made in carrying that request out (§ Operations,
     * PAYLOAD_CHANGE_SOURCE_REQUEST). */
    payload_manager_tick(&pm, 4100001ULL, &out);
    CHECK(find_status(&out, 402, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(count_state_for(&out, CONTINUOUS_FUNCTION) == 1);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVE);
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(st.change_requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(st.change_requester_component_id == TEST_REQ_COMPONENT_ID);
}

/* ---- Acceptance: the run does not end by itself ---- */

/* Nothing about the configured interval closes the run: with no stop the
 * Function keeps reporting ACTIVE and no further status arrives under the
 * start's key. This is the assertion ticket 06's duration mechanism must not
 * imply — for this pattern the interval is a start latency, not a run length. */
static void test_the_run_does_not_end_by_itself(void)
{
    struct pm_emit out;
    pm_setup_continuous(2000000u, 1500000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, CONTINUOUS_FUNCTION, 411,
                             CONTINUOUS_SESSION, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             412, CONTINUOUS_SESSION, 2100000ULL, &out);
    payload_manager_tick(&pm, 4100001ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 412, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);

    /* A minute of ticks, well past the start latency and past the three
     * validity periods a changed state renews for: the run is still running,
     * so no status at all, and the state a Client reads is still ACTIVE. */
    bool quiet_and_active = true;
    for (uint64_t t = 4600001ULL; t <= 64100001ULL; t += 500000ULL) {
        payload_manager_tick(&pm, t, &out);
        if (emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) != 0) {
            quiet_and_active = false;
        }
        struct pm_emit pull;
        inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, CONTINUOUS_FUNCTION,
                              0, t, &pull);
        mavlink_payload_state_t st;
        if (!find_payload_state(&pull, CONTINUOUS_FUNCTION, &st) ||
            st.activation_state != PAYLOAD_ACTIVATION_STATE_ACTIVE) {
            quiet_and_active = false;
        }
    }
    CHECK(quiet_and_active);
}

/* ---- Acceptance: DEACTIVATE completes once operation has stopped ---- */

/* § Stops: a deactivate "stops it, leaving it in the state it is then in:
 * ARMED if it stays armed, or otherwise INACTIVE", and it answers on arrival
 * only from DISARMED, ARMED, INACTIVE or COMPLETED — never from ACTIVE, so the
 * answer comes from the device instead. The marker keeps its own arming
 * (ADR-0004), so a stop leaves it ARMED and it can be lit again.
 *
 * The stop latency is the row's own number (1.5 s above) and the tick times
 * are the suite's, so this is the mutation check on the stop half: change the
 * row's stop_duration_usec and these assertions go red. */
static void test_deactivate_completes_once_operation_has_stopped(void)
{
    struct pm_emit out;
    pm_setup_continuous(2000000u, 1500000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, CONTINUOUS_FUNCTION, 421,
                             CONTINUOUS_SESSION, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             422, CONTINUOUS_SESSION, 2100000ULL, &out);
    payload_manager_tick(&pm, 4100001ULL, &out);

    /* The stop request: not answered on arrival, because the Function is
     * active, so the manager attempts it on the device and says EXECUTING
     * while that is in progress — and the Function reports it is on its way
     * out of ACTIVE, which is what DEACTIVATING is for. */
    inject_operation_request(PAYLOAD_OPERATION_DEACTIVATE, CONTINUOUS_FUNCTION,
                             423, CONTINUOUS_SESSION, 10000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 423, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN);
    CHECK(completed_for(&out, 423) == false);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DEACTIVATING);
    /* The stop is the change now, and it names its own requester. */
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(st.change_requester_component_id == TEST_REQ_COMPONENT_ID);

    /* The tick on the stop latency's end instant: still stopping. */
    payload_manager_tick(&pm, 11500000ULL, &out);
    CHECK(completed_for(&out, 423) == false);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, CONTINUOUS_FUNCTION, 0,
                          11500000ULL, &out);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DEACTIVATING);

    /* One microsecond later the device has answered that it stopped: the stop
     * request completes and the Function reports the state a deactivate leaves
     * an armed function in. COMPLETED carries SUCCESS. */
    payload_manager_tick(&pm, 11500001ULL, &out);
    CHECK(find_status(&out, 423, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(count_state_for(&out, CONTINUOUS_FUNCTION) == 1);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);

    /* Nothing further arrives under either key, and the Function sits armed. */
    payload_manager_tick(&pm, 13000001ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, CONTINUOUS_FUNCTION, 0,
                          13000001ULL, &out);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* The other half of the pattern's post-stop state: § Operations says "ARMED if
 * the function stays armed, or otherwise INACTIVE", and
 * PAYLOAD_ACTIVATION_STATE.INACTIVE is the state of "a non-armable function
 * that is waiting to operate ... or for a continuous function after it has
 * stopped". A row with no arming to keep therefore rests INACTIVE — which is
 * also how the dialect's own Continuous Operation diagram opens.
 *
 * Same seam, same core, one row edited: the marker with its ARM and DISARM
 * capabilities taken off. A non-armable Function meets the ACTIVATE
 * precondition from INACTIVE (§ Lifecycle Preconditions: "Generic ACTIVATE ...
 * on a function that cannot report ARMED | INACTIVE"), so it starts without
 * ever being armed and goes back to INACTIVE when it stops. */
static void pm_setup_continuous_unarmable(uint32_t start_usec,
                                          uint32_t stop_usec)
{
    cfg_local = pm_config_dropper;
    cfg_local.safe_separation_duration_usec = 0;
    cfg_local.functions[CONTINUOUS_INDEX].activation_duration_usec = start_usec;
    cfg_local.functions[CONTINUOUS_INDEX].stop_duration_usec = stop_usec;
    cfg_local.functions[CONTINUOUS_INDEX].capability_flags &=
        (uint32_t)~(PAYLOAD_CAPABILITY_FLAGS_ARM |
                    PAYLOAD_CAPABILITY_FLAGS_DISARM);
    payload_manager_init(&pm, &cfg_local);
}

static void test_a_function_that_cannot_be_armed_rests_inactive(void)
{
    struct pm_emit out;
    pm_setup_continuous_unarmable(2000000u, 1500000u);

    /* It boots where a thing with no arming waits to operate, not DISARMED. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, CONTINUOUS_FUNCTION, 0,
                          2000000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_INACTIVE);

    /* Arming is not one of its operations. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, CONTINUOUS_FUNCTION, 441,
                             CONTINUOUS_SESSION, 2050000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 441, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);

    /* It starts from INACTIVE, and the start still completes at ACTIVE. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             442, CONTINUOUS_SESSION, 2100000ULL, &out);
    CHECK(find_status(&out, 442, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_ACCEPTED);
    payload_manager_tick(&pm, 4100001ULL, &out);
    CHECK(find_status(&out, 442, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVE);

    /* The stop leaves it where a thing with no arming rests: INACTIVE, which
     * is the "otherwise" of "ARMED if the function stays armed, or otherwise
     * INACTIVE". */
    inject_operation_request(PAYLOAD_OPERATION_DEACTIVATE, CONTINUOUS_FUNCTION,
                             443, CONTINUOUS_SESSION, 10000000ULL, &out);
    CHECK(find_status(&out, 443, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    payload_manager_tick(&pm, 11500001ULL, &out);
    CHECK(find_status(&out, 443, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_INACTIVE);
}

/* ---- Ticket 06's shape survives on the continuous row ---- */

/* A stop that lands while the start is still in progress ends the pending
 * start as any other stop ends an outstanding operation: CANCELLED with
 * PREEMPTED under the start's own key, naming the stopper, and the deactivate
 * itself completes on arrival because the Function is not active. The start
 * never completes afterwards: there is no run left to begin. */
static void test_stop_during_the_start_latency_preempts_the_pending_start(void)
{
    struct pm_emit out;
    pm_setup_continuous(4000000u, 1500000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, CONTINUOUS_FUNCTION, 431,
                             CONTINUOUS_SESSION, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             432, CONTINUOUS_SESSION, 2100000ULL, &out);

    /* One second into a 4 s start latency. */
    inject_operation_request(PAYLOAD_OPERATION_DEACTIVATE, CONTINUOUS_FUNCTION,
                             433, CONTINUOUS_SESSION, 3100000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 432, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_CANCELLED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_PREEMPTED);
    CHECK(s.preempting_change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(find_status(&out, 433, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);

    /* Well past where the start latency would have ended: nothing arrives
     * under the preempted key and the Function is still armed. */
    payload_manager_tick(&pm, 6100001ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, CONTINUOUS_FUNCTION, 0,
                          6100001ULL, &out);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* ---- Acceptance: no resource report, and no Unit from the shared pool ---- */

/* § Operations' CONTINUOUS row gives PAYLOAD_RESOURCE as "Not used", and the
 * pattern's point is that a finite Unit pool does not describe a thing that
 * runs. Three consequences, all on the wire: no resource report rides the
 * marker's arming, start, stop or a pull addressed at it; the count in the pool
 * report for `release` does not move across a whole continuous run; and a spent
 * pool, which refuses a discrete Activation with WRONG_STATE, does not refuse a
 * continuous one. */
static void test_continuous_operation_reports_no_resource_and_draws_no_unit(void)
{
    struct pm_emit out;
    pm_setup_continuous(2000000u, 1500000u);
    cfg_local.resource_capacity = 3;
    payload_manager_init(&pm, &cfg_local);
    mavlink_payload_resource_t r;

    /* Spend one Unit with the discrete Function, so there is a count on the
     * wire to watch hold still. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 501, CONTINUOUS_SESSION,
                             2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 502,
                             CONTINUOUS_SESSION, 2100000ULL, &out);
    payload_manager_tick(&pm, 2200000ULL, &out);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 1, 0, 2300000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 1);
    CHECK(find_payload_resource_for(&out, 1, &r));
    CHECK(r.remaining_count == 2);

    /* The marker's arming, start, stop: not one resource report among them. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, CONTINUOUS_FUNCTION, 511,
                             CONTINUOUS_SESSION, 3000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             512, CONTINUOUS_SESSION, 3100000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    payload_manager_tick(&pm, 5100001ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    inject_operation_request(PAYLOAD_OPERATION_DEACTIVATE, CONTINUOUS_FUNCTION,
                             513, CONTINUOUS_SESSION, 6000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    payload_manager_tick(&pm, 7500001ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);

    /* The pool still reads what it read before the run: nothing was drawn. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 1, 0, 7600000ULL, &out);
    CHECK(find_payload_resource_for(&out, 1, &r));
    CHECK(r.remaining_count == 2);

    /* A pull addressed at the marker is answered and silent: it does not
     * advertise the resource capability, so it has no pool report to give. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, CONTINUOUS_FUNCTION, 0,
                          7700000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    const mavlink_message_t *ack = emit_first(&out, MAVLINK_MSG_ID_COMMAND_ACK);
    CHECK(ack != NULL);
    if (ack != NULL) {
        mavlink_command_ack_t a;
        mavlink_msg_command_ack_decode(ack, &a);
        CHECK(a.result == MAV_RESULT_ACCEPTED);
    }

    /* Now spend the pool to nothing. The discrete Function is refused
     * wrong-state; a continuous start is granted, because a finite Unit pool
     * says nothing about it. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 521,
                             CONTINUOUS_SESSION, 8000000ULL, &out);
    payload_manager_tick(&pm, 8100000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 522,
                             CONTINUOUS_SESSION, 8200000ULL, &out);
    payload_manager_tick(&pm, 8300000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 523,
                             CONTINUOUS_SESSION, 8400000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 523, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_WRONG_STATE);
    CHECK(find_payload_resource_for(&out, 1, &r));
    CHECK(r.remaining_count == 0);

    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             524, CONTINUOUS_SESSION, 8500000ULL, &out);
    CHECK(find_status(&out, 524, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_ACCEPTED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
}

/* ---- Acceptance: a second start while running begins no second run ---- */

/* § Lifecycle Preconditions: "A generic `ACTIVATE` of a continuous function
 * while `ACTIVE` completes with `SUCCESS` and changes nothing." The proof that
 * it began nothing is that one stop ends the whole thing and nothing arrives
 * afterwards: there was one run, not two waiting to be stopped. */
static void test_second_activate_while_running_begins_no_second_run(void)
{
    struct pm_emit out;
    pm_setup_continuous(2000000u, 1500000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, CONTINUOUS_FUNCTION, 531,
                             CONTINUOUS_SESSION, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             532, CONTINUOUS_SESSION, 2100000ULL, &out);
    payload_manager_tick(&pm, 4100001ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 532, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);

    /* The repeat while ACTIVE: SUCCESS, and no state report, because nothing
     * changed. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             533, CONTINUOUS_SESSION, 5000000ULL, &out);
    CHECK(find_status(&out, 533, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(count_state_for(&out, CONTINUOUS_FUNCTION) == 0);

    /* One stop ends the run — the one run — and after it nothing further
     * arrives under any key. */
    inject_operation_request(PAYLOAD_OPERATION_DEACTIVATE, CONTINUOUS_FUNCTION,
                             534, CONTINUOUS_SESSION, 6000000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DEACTIVATING);
    payload_manager_tick(&pm, 7500001ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(find_status(&out, 534, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    payload_manager_tick(&pm, 9500001ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);
}

/* While the start is still in progress the Function is busy and not yet
 * ACTIVE, so the "already running" answer does not apply: § Lifecycle
 * Preconditions gives that answer only "while no other operation is
 * outstanding", and ACTIVATING does not meet the precondition, so the repeat is
 * refused wrong-state — and the first start still completes on its own
 * schedule, once. */
static void test_activate_while_the_start_is_in_progress_is_refused(void)
{
    struct pm_emit out;
    pm_setup_continuous(4000000u, 1500000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, CONTINUOUS_FUNCTION, 541,
                             CONTINUOUS_SESSION, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             542, CONTINUOUS_SESSION, 2100000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             543, CONTINUOUS_SESSION, 3000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 543, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_WRONG_STATE);

    /* The refusal did not disturb the pending start: the first tick after the
     * grant still reports the start in progress rather than finished, and the
     * start completes once, at the end of its own 4 s latency. */
    payload_manager_tick(&pm, 4100001ULL, &out);
    CHECK(completed_for(&out, 542) == false);
    mavlink_payload_state_t st;
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, CONTINUOUS_FUNCTION, 0,
                          4100001ULL, &out);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);

    payload_manager_tick(&pm, 6100001ULL, &out);
    CHECK(find_status(&out, 542, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVE);

    /* Nothing further arrives under the refused key, and the Function is still
     * running. */
    payload_manager_tick(&pm, 8100001ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, CONTINUOUS_FUNCTION, 0,
                          8100001ULL, &out);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVE);
}

/* ---- Acceptance: ACTIVE is kept renewed, rule or no rule ---- */

/* The renewal duty is the safety reserve's own: a Function in a live state —
 * and ACTIVE is one — renews at no more than half the validity period its
 * reports carry, for as long as that state lasts. The marker's reports carry
 * valid_for_msec 1000, so the cadence is 500 ms, and nothing about the
 * three-period tail applies to a state that has never been left. */
static void test_active_state_is_renewed_without_a_rule(void)
{
    struct pm_emit out;
    pm_setup_continuous(2000000u, 1500000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, CONTINUOUS_FUNCTION, 551,
                             CONTINUOUS_SESSION, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             552, CONTINUOUS_SESSION, 2100000ULL, &out);
    payload_manager_tick(&pm, 4100001ULL, &out);

    /* Not due yet, one microsecond before the half-validity interval. */
    payload_manager_tick(&pm, 4100001ULL + RENEWAL_USEC - 1ULL, &out);
    CHECK(count_state_for(&out, CONTINUOUS_FUNCTION) == 0);

    bool cadence_holds = true;
    for (uint8_t k = 1; k <= 12; k++) {
        payload_manager_tick(&pm, 4100001ULL + (uint64_t)k * RENEWAL_USEC, &out);
        mavlink_payload_state_t st;
        if (count_state_for(&out, CONTINUOUS_FUNCTION) != 1 ||
            !find_payload_state(&out, CONTINUOUS_FUNCTION, &st) ||
            st.activation_state != PAYLOAD_ACTIVATION_STATE_ACTIVE) {
            cadence_holds = false;
        }
    }
    CHECK(cadence_holds);

    /* Half a minute later, far past the three validity periods a changed state
     * renews for, the running state is still being kept fresh. */
    payload_manager_tick(&pm, 4100001ULL + 60000000ULL, &out);
    CHECK(count_state_for(&out, CONTINUOUS_FUNCTION) == 1);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVE);
}

/* With a Stream rule installed on the same report the renewal still comes at
 * its own cadence — it is not the rule's periodicity and does not take it — and
 * where the two fall due on one tick the Client gets one copy, not two: the
 * rule takes the renewal's report as its scheduled observation. */
static void test_active_renewal_survives_a_stream_rule_on_the_same_report(void)
{
    struct pm_emit out;
    pm_setup_continuous(2000000u, 1500000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, CONTINUOUS_FUNCTION, 561,
                             CONTINUOUS_SESSION, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             562, CONTINUOUS_SESSION, 2100000ULL, &out);
    payload_manager_tick(&pm, 4100001ULL, &out);

    /* A PAYLOAD_STATE rule for the marker alone, at four times the renewal's
     * interval: it can neither speed the renewals up nor slow them down. */
    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_STATE, 2000000.0f,
                        CONTINUOUS_FUNCTION, 0, 4200000ULL, &out);

    bool cadence_holds = true;
    for (uint8_t k = 1; k <= 10; k++) {
        uint64_t t = 4100001ULL + (uint64_t)k * RENEWAL_USEC;
        payload_manager_tick(&pm, t, &out);
        mavlink_payload_state_t st;
        if (count_state_for(&out, CONTINUOUS_FUNCTION) != 1 ||
            !find_payload_state(&out, CONTINUOUS_FUNCTION, &st) ||
            st.activation_state != PAYLOAD_ACTIVATION_STATE_ACTIVE) {
            cadence_holds = false;
        }
    }
    CHECK(cadence_holds);

    /* The tick the rule is due on as well (last emitted 4.2 s, interval 2 s):
     * still exactly one report for the marker. */
    payload_manager_tick(&pm, 6600001ULL, &out);
    CHECK(count_state_for(&out, CONTINUOUS_FUNCTION) == 1);
}

/* ---- Mutation check: the two intervals are the row's own numbers ---- */

/* The same clock walk as the tests above, on a row with a 6 s start latency
 * and a 3 s stop latency: where the 2 s / 1.5 s row reported ACTIVE and then
 * stopped, this one is still working. A row that changes moves these
 * expectations, which is what makes them about the row and not about a wait
 * invented inside the manager. */
static void test_the_intervals_read_the_numbers_on_their_own_row(void)
{
    struct pm_emit out;
    pm_setup_continuous(6000000u, 3000000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, CONTINUOUS_FUNCTION, 571,
                             CONTINUOUS_SESSION, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             572, CONTINUOUS_SESSION, 2100000ULL, &out);

    /* Where the 2 s row reported ACTIVE, this one is still starting. */
    payload_manager_tick(&pm, 4100001ULL, &out);
    CHECK(completed_for(&out, 572) == false);
    mavlink_payload_state_t st;
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, CONTINUOUS_FUNCTION, 0,
                          4100001ULL, &out);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);

    /* 6 s and one microsecond after the grant: operation has begun. */
    payload_manager_tick(&pm, 8100001ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 572, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVE);

    /* And the stop takes the row's 3 s, not the 1.5 s the other row carries. */
    inject_operation_request(PAYLOAD_OPERATION_DEACTIVATE, CONTINUOUS_FUNCTION,
                             573, CONTINUOUS_SESSION, 9000000ULL, &out);
    payload_manager_tick(&pm, 10500001ULL, &out);
    CHECK(completed_for(&out, 573) == false);
    payload_manager_tick(&pm, 12000001ULL, &out);
    CHECK(find_status(&out, 573, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(find_payload_state(&out, CONTINUOUS_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* ---- Every stage-and-result pair this exchange emits is one the dialect
 * declares valid: "A receiver discards a status with any other pair and treats
 * the outcome as unknown" (military.xml PAYLOAD_OPERATION_STAGE). */
static bool stage_result_pair_is_valid(uint8_t stage, uint16_t result)
{
    switch (stage) {
    case PAYLOAD_OPERATION_STAGE_RECEIVED:
    case PAYLOAD_OPERATION_STAGE_ACCEPTED:
    case PAYLOAD_OPERATION_STAGE_EXECUTING:
    case PAYLOAD_OPERATION_STAGE_CANCELLING:
        return result == PAYLOAD_OPERATION_RESULT_UNKNOWN;
    case PAYLOAD_OPERATION_STAGE_COMPLETED:
        return result == PAYLOAD_OPERATION_RESULT_SUCCESS ||
               result == PAYLOAD_OPERATION_RESULT_OUTPUT_TOO_LARGE ||
               result == PAYLOAD_OPERATION_RESULT_FAILED;
    case PAYLOAD_OPERATION_STAGE_FAILED:
        return result == PAYLOAD_OPERATION_RESULT_UNKNOWN ||
               result == PAYLOAD_OPERATION_RESULT_FAULT ||
               result == PAYLOAD_OPERATION_RESULT_FAILED ||
               result == PAYLOAD_OPERATION_RESULT_UNAVAILABLE ||
               result == PAYLOAD_OPERATION_RESULT_INHIBITED ||
               result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE;
    case PAYLOAD_OPERATION_STAGE_REJECTED:
        return result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED ||
               result == PAYLOAD_OPERATION_RESULT_INVALID_TARGET ||
               result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE ||
               result == PAYLOAD_OPERATION_RESULT_EXPIRED ||
               result == PAYLOAD_OPERATION_RESULT_INHIBITED ||
               result == PAYLOAD_OPERATION_RESULT_UNAVAILABLE ||
               result == PAYLOAD_OPERATION_RESULT_FAULT ||
               result == PAYLOAD_OPERATION_RESULT_DENIED ||
               result == PAYLOAD_OPERATION_RESULT_INVALID_INPUT ||
               result == PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION ||
               result == PAYLOAD_OPERATION_RESULT_PROFILE_MISMATCH ||
               result == PAYLOAD_OPERATION_RESULT_WRONG_STATE ||
               result == PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL ||
               result == PAYLOAD_OPERATION_RESULT_TEMPORARILY_REJECTED;
    case PAYLOAD_OPERATION_STAGE_CANCELLED:
        return result == PAYLOAD_OPERATION_RESULT_CANCELLED ||
               result == PAYLOAD_OPERATION_RESULT_PREEMPTED;
    case PAYLOAD_OPERATION_STAGE_UNKNOWN:
        return result == PAYLOAD_OPERATION_RESULT_UNKNOWN ||
               result == PAYLOAD_OPERATION_RESULT_DUPLICATE;
    default:
        return false;
    }
}

static bool every_pair_in_batch_is_valid(const struct pm_emit *out)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        mavlink_payload_operation_status_t s;
        mavlink_msg_payload_operation_status_decode(&out->msgs[i], &s);
        if (!stage_result_pair_is_valid(s.stage, s.result)) {
            return false;
        }
    }
    return true;
}

static void test_every_stage_and_result_pair_is_one_the_dialect_allows(void)
{
    struct pm_emit out;
    pm_setup_continuous(2000000u, 1500000u);

    bool pairs_valid = true;
    inject_operation_request(PAYLOAD_OPERATION_ARM, CONTINUOUS_FUNCTION, 581,
                             CONTINUOUS_SESSION, 2000000ULL, &out);
    pairs_valid = pairs_valid && every_pair_in_batch_is_valid(&out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             582, CONTINUOUS_SESSION, 2100000ULL, &out);
    pairs_valid = pairs_valid && every_pair_in_batch_is_valid(&out);
    payload_manager_tick(&pm, 2600000ULL, &out);
    pairs_valid = pairs_valid && every_pair_in_batch_is_valid(&out);
    payload_manager_tick(&pm, 4100001ULL, &out);
    pairs_valid = pairs_valid && every_pair_in_batch_is_valid(&out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, CONTINUOUS_FUNCTION,
                             583, CONTINUOUS_SESSION, 4500000ULL, &out);
    pairs_valid = pairs_valid && every_pair_in_batch_is_valid(&out);
    inject_operation_request(PAYLOAD_OPERATION_DEACTIVATE, CONTINUOUS_FUNCTION,
                             584, CONTINUOUS_SESSION, 6000000ULL, &out);
    pairs_valid = pairs_valid && every_pair_in_batch_is_valid(&out);
    payload_manager_tick(&pm, 7500001ULL, &out);
    pairs_valid = pairs_valid && every_pair_in_batch_is_valid(&out);
    CHECK(pairs_valid);
}

int main(void)
{
    test_the_dropper_row_carries_the_continuous_pattern();
    test_activate_completes_once_operation_has_started();
    test_the_run_does_not_end_by_itself();
    test_deactivate_completes_once_operation_has_stopped();
    test_a_function_that_cannot_be_armed_rests_inactive();
    test_stop_during_the_start_latency_preempts_the_pending_start();
    test_continuous_operation_reports_no_resource_and_draws_no_unit();
    test_second_activate_while_running_begins_no_second_run();
    test_activate_while_the_start_is_in_progress_is_refused();
    test_active_state_is_renewed_without_a_rule();
    test_active_renewal_survives_a_stream_rule_on_the_same_report();
    test_the_intervals_read_the_numbers_on_their_own_row();
    test_every_stage_and_result_pair_is_one_the_dialect_allows();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
