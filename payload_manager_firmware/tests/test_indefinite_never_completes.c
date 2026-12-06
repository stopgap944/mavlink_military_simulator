/* An indefinitely repeatable Function never completes.
 *
 * Seam: the payload manager core. Configuration and an injected clock in,
 * inbound operation requests and ticks in, emitted messages out. Every
 * assertion is on what the core emits — message id, stage, result, selector
 * fields, report sequence, epoch fields, change_source — never on internal
 * fields or wire byte counts. Nothing sleeps: the injected clock is what
 * proves the run timing and the back-to-back repetition.
 *
 * The clause: deps/mavlink-military/docs/en/services/generic_payload.md
 * § Operations, the activation-pattern table, the INDEFINITE row:
 *   final status — "`COMPLETED` with `SUCCESS` after each action";
 *   activation_state — "The state the function is then in, `ARMED`,
 *   `DISARMED` or `INACTIVE`; never `COMPLETED`";
 *   PAYLOAD_RESOURCE — "Not used".
 * The point a Client reads off the wire: an indefinitely repeatable Function
 * never looks spent. PAYLOAD_ACTIVATION_STATE (military.h, COMPLETED) says it
 * outright: "An INDEFINITE function therefore never reports COMPLETED." And
 * PAYLOAD_ACTIVATION_PATTERN (military.h, INDEFINITE): "Discrete actions may
 * be repeated without a protocol-defined exhaustion count."
 *
 * Which row carries the pattern, and why: the dropper's third Function,
 * function id 3, `grapple` (PAYLOAD_FUNCTION_TYPE_CARGO_GRIPPER), INDEFINITE.
 * This follows ticket 09's reasoning: every Function already on the three
 * rows has a captured Unit story — the bomb's two SINGLE Functions spend its
 * one store, the firearm's and the dropper's MULTIPLE Modes spend rounds or
 * items — so converting any of them would delete a captured semantic and
 * weaken an existing test, and the dropper is the row with the fewest
 * Functions and the fewest suites enumerating it. It adds one the dialect
 * itself supplies: the CARGO_GRIPPER entry names this pattern — "Use the
 * INDEFINITE activation pattern because grasp and release actions can
 * normally be repeated without a protocol-defined limit" — so the row is the
 * type's own recommendation, not an invention. A reusable grab hook on a
 * delivery payload grabs, holds nothing finite, and grabs again. Per
 * ADR-0004 it is a Function of its own with its own arming, so grabbing
 * neither arms nor spends `release`, and it is armable in its own right like
 * every other shipped Function, which is why its post-action state is
 * `ARMED` — the first state the pattern row lists — where the docs' own
 * diagram, an unarmable example, shows `INACTIVE`.
 *
 * The cost, recorded: a third Function on the shipped dropper table moves
 * the row-enumeration counts again — two in test_firearm_and_dropper.c
 * (ticket 09 already moved the same two from 1 to 2) and one in
 * test_continuous_operation.c — every other dropper assertion is filtered by
 * function id and does not move.
 *
 * The reading the timing turns on: for this pattern `activation_duration_usec`
 * is the length of the action, exactly as ticket 06 gave it for SINGLE and
 * MULTIPLE — unlike the CONTINUOUS row, which reads the same field as a start
 * latency. The action ends, the run ends with it, and the next request starts
 * a whole new action.
 */
#include "pm_test_helpers.h"

#define INDEF_SESSION  77
#define INDEF_FUNCTION 3u
#define INDEF_INDEX    2u

static struct pm_config cfg_local;

/* The dropper row with the indefinitely repeatable Function on it and the
 * arm delay closed so it does not shape these assertions (as the continuous
 * suite does). The action length is the shipped row's own 750 ms and the
 * clock below is walked against that one number: this is the mutation check
 * on the time-shaped assertions — change the row's activation_duration_usec
 * and these walks go red. */
static void pm_setup_indefinite(void)
{
    cfg_local = pm_config_dropper;
    cfg_local.safe_separation_duration_usec = 0;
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
 * at all" (same reading the duration and continuous suites use). */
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

/* Any state report for this Function in this batch reading COMPLETED — the
 * spent-looking state the pattern forbids. Every frame is scanned, not just
 * the first for the Function, so a batch that reported the state twice cannot
 * hide one reading. */
static bool any_state_completed(const struct pm_emit *out, uint16_t function_id)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_payload_state_t st;
        mavlink_msg_payload_state_decode(&out->msgs[i], &st);
        if (st.function_id == function_id &&
            st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED) {
            return true;
        }
    }
    return false;
}

static bool find_resource_for(const struct pm_emit *out, uint16_t function_id,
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

/* ---- The row: the pattern is on the dropper's third Function ---- */

/* The dropper now carries three Functions: the multiple-use `release` the row
 * always had and the continuous marker light, both unchanged, and the
 * indefinitely repeatable grapple. The grapple is armable in its own right
 * (ADR-0004: a Function of its own with its own arming) and does not
 * advertise the resource capability, which is what the pattern's resource
 * column — "Not used" — asks for. */
static void test_the_dropper_row_carries_the_indefinite_pattern(void)
{
    struct pm_emit out;
    pm_setup_indefinite();

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_INFO, 0, 0, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 3);
    mavlink_payload_info_t release;
    mavlink_payload_info_t marker;
    mavlink_payload_info_t grapple;
    CHECK(find_payload_info(&out, 1, &release));
    CHECK(find_payload_info(&out, 2, &marker));
    CHECK(find_payload_info(&out, INDEF_FUNCTION, &grapple));

    CHECK(grapple.activation_pattern == PAYLOAD_ACTIVATION_PATTERN_INDEFINITE);
    CHECK(grapple.function_type == PAYLOAD_FUNCTION_TYPE_CARGO_GRIPPER);
    CHECK(label_is(grapple.function_label, "grapple"));
    /* Its own arming, and both generic operations the pattern names. */
    CHECK((grapple.capability_flags & PAYLOAD_CAPABILITY_FLAGS_ARM) != 0);
    CHECK((grapple.capability_flags & PAYLOAD_CAPABILITY_FLAGS_DISARM) != 0);
    CHECK((grapple.capability_flags & PAYLOAD_CAPABILITY_FLAGS_ACTIVATE) != 0);
    CHECK((grapple.capability_flags & PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE) != 0);
    /* No resource capability: the pattern's resource column reads "Not
     * used", so the row advertises no PAYLOAD_RESOURCE at all. */
    CHECK((grapple.capability_flags & PAYLOAD_CAPABILITY_FLAGS_RESOURCE) == 0);

    /* The row's captured semantics are untouched: `release` is still the
     * multiple-use Function that draws on the shared pool, and the marker
     * light is still the continuous Function. */
    CHECK(release.activation_pattern == PAYLOAD_ACTIVATION_PATTERN_MULTIPLE);
    CHECK((release.capability_flags & PAYLOAD_CAPABILITY_FLAGS_RESOURCE) != 0);
    CHECK(marker.activation_pattern == PAYLOAD_ACTIVATION_PATTERN_CONTINUOUS);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS, 0, 0,
                          5100000ULL, &out);
    mavlink_payload_catalogue_status_t cs;
    memset(&cs, 0, sizeof(cs));
    const mavlink_message_t *csm =
        emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS);
    if (csm != NULL) {
        mavlink_msg_payload_catalogue_status_decode(csm, &cs);
    }
    CHECK(cs.payload_count == 1);
    CHECK(cs.function_count == 3);
}

/* ---- Acceptance: each Activation completes with SUCCESS, never COMPLETED ---- */

/* The action's whole life on the wire: ACCEPTED at the grant, EXECUTING while
 * the hook closes, COMPLETED with SUCCESS on the first tick strictly later
 * than the row's 750 ms action — and the state the completion reports is
 * ARMED, the first state the INDEFINITE row lists, never COMPLETED. A second
 * Activation follows the first back to back and repeats the shape exactly,
 * because the pattern's final-status column reads "COMPLETED with SUCCESS
 * after each action". No PAYLOAD_RESOURCE rides anywhere near it: the
 * pattern's resource column reads "Not used". The tick times are the suite's
 * own and are hard-coded to the row's number, which is the mutation check. */
static void test_each_activation_completes_success_never_completed(void)
{
    struct pm_emit out;
    pm_setup_indefinite();
    mavlink_payload_operation_status_t s;
    mavlink_payload_state_t st;

    inject_operation_request(PAYLOAD_OPERATION_ARM, INDEF_FUNCTION, 501,
                             INDEF_SESSION, 2000000ULL, &out);
    CHECK(find_payload_state(&out, INDEF_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);

    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, INDEF_FUNCTION, 502,
                             INDEF_SESSION, 2100000ULL, &out);
    CHECK(find_status(&out, 502, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_ACCEPTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN);
    CHECK(find_payload_state(&out, INDEF_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);

    /* Half the action in: EXECUTING under the same key, still ACTIVATING. */
    payload_manager_tick(&pm, 2600000ULL, &out);
    CHECK(find_status(&out, 502, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(completed_for(&out, 502) == false);
    CHECK(find_payload_state(&out, INDEF_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);

    /* The tick that lands on the action's end instant is still inside it:
     * the close is observed on the first tick strictly later, the same
     * discipline the Safe separation window uses. */
    payload_manager_tick(&pm, 2850000ULL, &out);
    CHECK(completed_for(&out, 502) == false);

    /* One microsecond later the action has finished: COMPLETED carries
     * SUCCESS, a pair the dialect declares valid, and the Function reports
     * ARMED — its own arming kept (ADR-0004), nothing spent. */
    payload_manager_tick(&pm, 2850001ULL, &out);
    CHECK(find_status(&out, 502, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(find_payload_state(&out, INDEF_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    CHECK(any_state_completed(&out, INDEF_FUNCTION) == false);
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);

    /* Back to back: the second grab takes the same shape, because the hook
     * returned to ARMED and not to the spent-looking state. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, INDEF_FUNCTION, 503,
                             INDEF_SESSION, 3000000ULL, &out);
    CHECK(find_status(&out, 503, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_ACCEPTED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    payload_manager_tick(&pm, 3750001ULL, &out);
    CHECK(find_status(&out, 503, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(find_payload_state(&out, INDEF_FUNCTION, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    CHECK(any_state_completed(&out, INDEF_FUNCTION) == false);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
}

/* ---- Acceptance: no resource report between two Activations ---- */

/* The hook reports no resource and draws nothing on the shared pool. A
 * PAYLOAD_RESOURCE pull naming its Function answers with no frame at all —
 * the routing files the pool report only under Functions that advertise the
 * capability — and the pool the release Function reports on reads its full
 * capacity before and after two grabs, which is the draw shown absent rather
 * than asserted from the inside. Between the two Activations — grant batch,
 * completion batches, second grant batch — no resource frame goes out. */
static void test_reports_no_resource_and_draws_nothing_from_the_pool(void)
{
    struct pm_emit out;
    pm_setup_indefinite();
    mavlink_payload_resource_t r;

    /* Baseline on the Function that does report: the pool is full. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 1, 0, 2000000ULL,
                          &out);
    CHECK(find_resource_for(&out, 1, &r));
    CHECK(r.remaining_count == 8);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_AVAILABLE);

    /* The hook reports no resource: the same pull aimed at it answers with
     * nothing. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, INDEF_FUNCTION, 0,
                          2050000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);

    inject_operation_request(PAYLOAD_OPERATION_ARM, INDEF_FUNCTION, 511,
                             INDEF_SESSION, 2100000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);

    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, INDEF_FUNCTION, 512,
                             INDEF_SESSION, 2200000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    payload_manager_tick(&pm, 2950000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    payload_manager_tick(&pm, 2950001ULL, &out);
    CHECK(completed_for(&out, 512) == true);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);

    /* Second Activation, back to back: still nothing between it and the
     * first, and still nothing after it. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, INDEF_FUNCTION, 513,
                             INDEF_SESSION, 3100000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    payload_manager_tick(&pm, 3850001ULL, &out);
    CHECK(completed_for(&out, 513) == true);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);

    /* The pool the release Function draws on has not moved: two grabs spent
     * none of its eight items. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 1, 0, 3900000ULL,
                          &out);
    CHECK(find_resource_for(&out, 1, &r));
    CHECK(r.remaining_count == 8);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_AVAILABLE);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 1);
}

/* ---- Acceptance: no exhaustion at any count ---- */

/* Twelve grabs back to back on a payload whose pool holds eight: if the hook
 * drew a Unit each time, the ninth would be the first the pool could not
 * pay for and would read refused. It does not: every one of the twelve is
 * granted, runs and completes with SUCCESS, no state report for the Function
 * ever reads COMPLETED, and the pool still reports its full count at the
 * end. Twelve is the count that makes "no exhaustion" an observation and not
 * an example. */
#define INDEF_ROUNDS 12

static void test_twelve_back_to_back_grabs_all_complete(void)
{
    struct pm_emit out;
    pm_setup_indefinite();

    inject_operation_request(PAYLOAD_OPERATION_ARM, INDEF_FUNCTION, 520,
                             INDEF_SESSION, 2000000ULL, &out);
    CHECK(any_state_completed(&out, INDEF_FUNCTION) == false);

    bool all_success = true;
    bool never_completed = true;
    uint64_t t = 2100000ULL;
    for (int round = 0; round < INDEF_ROUNDS; round++) {
        uint32_t request_id = (uint32_t)(521 + round);
        inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, INDEF_FUNCTION,
                                 request_id, INDEF_SESSION, t, &out);
        never_completed &= !any_state_completed(&out, INDEF_FUNCTION);
        mavlink_payload_operation_status_t s;
        CHECK(find_status(&out, request_id, &s));
        CHECK(s.stage == PAYLOAD_OPERATION_STAGE_ACCEPTED);

        /* Walk the action: 100 ms ticks past the row's 750 ms, scanning
         * every batch for the two things the pattern forbids — a refusal
         * and a COMPLETED state — until this round's key completes. */
        bool done = false;
        for (int walk = 0; walk < 12 && !done; walk++) {
            t += 100000ULL;
            payload_manager_tick(&pm, t, &out);
            never_completed &= !any_state_completed(&out, INDEF_FUNCTION);
            if (find_status(&out, request_id, &s)) {
                if (s.stage == PAYLOAD_OPERATION_STAGE_REJECTED) {
                    all_success = false;
                    done = true;
                } else if (s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED) {
                    done = (s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
                    if (!done) {
                        all_success = false;
                    }
                }
            }
        }
        if (!done) {
            all_success = false;
        }
        t += 150000ULL; /* a short gap before the next grab */
    }
    CHECK(all_success);
    CHECK(never_completed);

    /* Twelve grabs, eight items: the pool never noticed. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 1, 0, t, &out);
    mavlink_payload_resource_t r;
    CHECK(find_resource_for(&out, 1, &r));
    CHECK(r.remaining_count == 8);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_AVAILABLE);
}

int main(void)
{
    test_the_dropper_row_carries_the_indefinite_pattern();
    test_each_activation_completes_success_never_completed();
    test_reports_no_resource_and_draws_nothing_from_the_pool();
    test_twelve_back_to_back_grabs_all_complete();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
