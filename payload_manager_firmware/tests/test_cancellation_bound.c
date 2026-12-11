/* The CANCEL message's own contract: a response bound, a refusal at the
 * bound, and a decision that lands afterwards.
 *
 * Seam: the payload manager core. A payload table and an injected clock in,
 * inbound operation requests, cancels and ticks in, emitted messages out.
 * Every assertion is on what the core emits — message id, stage, result,
 * selector fields, cancel_time_usec, the preempting fields — never on
 * internal fields or wire byte counts. Nothing sleeps.
 *
 * The clause: deps/mavlink-military/docs/en/services/generic_payload.md
 * § Stops and § Cancellation.
 *
 * § Cancellation: "For a cancellable operation, the Payload Manager answers
 * within the `cancelResponseMsec` that the action, or the `genericOperations`
 * entry, declares, measured from its receipt of the cancel. When the device
 * has not decided by then, or the Payload Manager has lost its link to the
 * component carrying out the operation, it answers the current stage with
 * `CANCEL_REFUSED` at that bound. A later decision still takes effect and is
 * reported with `CANCELLING` or `CANCELLED`."
 *
 * The bound is therefore declared by the device, per Function and per
 * operation, not fixed by the page: the page's only numbers are the winch
 * example's 500 ms bound and its controller's 2 s decision
 * ("Cancel Not Decided in Time"). This manager has no catalogue published
 * (ADR-0005), so the declaration lives on the payload table row, next to the
 * Function's other device data: `cancel_response_usec` is the declared
 * `cancelResponseMsec`, and a Function that declares 0 declares no
 * cancellable generic operation, which step 6 answers UNSUPPORTED.
 * `cancel_decision_usec` is the simulated device's own wait before it answers
 * a stop request — the winch controller's 2 s — without which the bound is
 * never reachable and the refusal never happens. Both are scaled by the same
 * bench knob as every other device-truth wait on the row, and every test
 * below picks its own numbers on its own row.
 *
 * The pairs on the wire are the ones the generated dialect declares valid
 * (military.h PAYLOAD_OPERATION_STAGE): "RECEIVED, ACCEPTED, EXECUTING, and
 * CANCELLING carry UNKNOWN, except that a status answering a
 * PAYLOAD_OPERATION_CANCEL may carry one of the cancel refusal results
 * DENIED, EXPIRED, UNSUPPORTED, or PAYLOAD_OPERATION_RESULT_CANCEL_REFUSED",
 * and "CANCELLED carries CANCELLED or PREEMPTED, and no other stage carries
 * either result". So the refusal at the bound rides the target's CURRENT,
 * non-final stage, and CANCEL_REFUSED never rides CANCELLED.
 */
#include "pm_test_helpers.h"

/* The row these tests drive: the bomb, with a Function whose Activation
 * occupies real time (ticket 06's field) and whose cancellation declaration
 * the suite picks. The Safe separation window is closed so the arm-delay gate
 * does not shape the assertions. */
static struct pm_config cfg_local;

static void pm_setup_cancel(uint32_t duration_usec, uint32_t bound_usec,
                            uint32_t decision_usec)
{
    cfg_local = pm_config_bomb;
    cfg_local.functions[0].activation_duration_usec = duration_usec;
    cfg_local.functions[0].cancel_response_usec = bound_usec;
    cfg_local.functions[0].cancel_decision_usec = decision_usec;
    cfg_local.safe_separation_duration_usec = 0;
    payload_manager_init(&pm, &cfg_local);
}

/* ---- inbound PAYLOAD_OPERATION_CANCEL ---- */

/* A cancel for the request `request_id`, stamped `cancel_time_usec` (each
 * cancel for the same target carries a different value, which the answering
 * status echoes in cancel_time_usec). Sent from the suite's requester
 * identity at the manager time now_usec. */
static void inject_cancel_from(uint8_t requester_component_id,
                               uint32_t request_id, uint16_t function_id,
                               uint64_t cancel_time_usec, uint64_t now_usec,
                               struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_cancel_t c;
    memset(&c, 0, sizeof(c));
    c.request_time_usec = cancel_time_usec;
    c.request_id = request_id;
    c.session_id = 55;
    c.valid_for_msec = 1000;
    c.payload_id = pm.cfg->payload_id;
    c.function_id = function_id;
    c.target_system = pm.cfg->system_id;
    c.target_component = pm.cfg->component_id;
    c.requester_system_id = TEST_REQ_SYSTEM_ID;
    c.requester_component_id = requester_component_id;
    c.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    mavlink_msg_payload_operation_cancel_encode(TEST_REQ_SYSTEM_ID,
                                                requester_component_id, &msg, &c);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

static void inject_cancel(uint32_t request_id, uint16_t function_id,
                          uint64_t cancel_time_usec, uint64_t now_usec,
                          struct pm_emit *out)
{
    inject_cancel_from(TEST_REQ_COMPONENT_ID, request_id, function_id,
                       cancel_time_usec, now_usec, out);
}

/* A cancel whose own freshness fields the case names: request_time_usec and
 * valid_for_msec and time_basis, so the EXPIRED judgement of § Cancellation
 * step 5 can be driven from the cancel's stamp rather than only the suite's
 * fixed 1000 ms / instance-monotonic default. */
static void inject_cancel_fresh(uint32_t request_id, uint16_t function_id,
                                uint64_t request_time_usec, uint32_t valid_for_msec,
                                uint8_t time_basis, uint64_t now_usec,
                                struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_cancel_t c;
    memset(&c, 0, sizeof(c));
    c.request_time_usec = request_time_usec;
    c.request_id = request_id;
    c.session_id = 55;
    c.valid_for_msec = valid_for_msec;
    c.payload_id = pm.cfg->payload_id;
    c.function_id = function_id;
    c.target_system = pm.cfg->system_id;
    c.target_component = pm.cfg->component_id;
    c.requester_system_id = TEST_REQ_SYSTEM_ID;
    c.requester_component_id = TEST_REQ_COMPONENT_ID;
    c.time_basis = time_basis;
    mavlink_msg_payload_operation_cancel_encode(TEST_REQ_SYSTEM_ID,
                                                TEST_REQ_COMPONENT_ID, &msg, &c);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* A cancellable CONTINUOUS Function: the bomb's first Function re-stamped as
 * the marker-light pattern, so a deactivate of the running Function is an
 * outstanding stop (DEACTIVATING, the stop's request EXECUTING) the cancel can
 * name, and the Function still declares a non-zero cancelResponseMsec so the
 * UNSUPPORTED answer is the stop's, not the "declares nothing cancellable"
 * answer. */
static void pm_setup_cancel_continuous(uint32_t start_usec, uint32_t stop_usec,
                                       uint32_t bound_usec)
{
    cfg_local = pm_config_bomb;
    cfg_local.functions[0].activation_pattern =
        PAYLOAD_ACTIVATION_PATTERN_CONTINUOUS;
    cfg_local.functions[0].activation_duration_usec = start_usec;
    cfg_local.functions[0].stop_duration_usec = stop_usec;
    cfg_local.functions[0].cancel_response_usec = bound_usec;
    cfg_local.functions[0].cancel_decision_usec = 0;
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

/* True when a status with this exact stage and result was emitted under this
 * key in this batch, whatever else came out beside it. */
static bool status_with(uint32_t request_id, uint8_t stage, uint16_t result,
                        const struct pm_emit *out)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        mavlink_payload_operation_status_t s;
        mavlink_msg_payload_operation_status_decode(&out->msgs[i], &s);
        if (s.request_id == request_id && s.stage == stage && s.result == result) {
            return true;
        }
    }
    return false;
}

/* True when any status was emitted under this key in this batch. */
static bool any_status_for(uint32_t request_id, const struct pm_emit *out)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        mavlink_payload_operation_status_t s;
        mavlink_msg_payload_operation_status_decode(&out->msgs[i], &s);
        if (s.request_id == request_id) {
            return true;
        }
    }
    return false;
}

/* ---- Acceptance: "A cancel for a running Activation is answered within the
 * declared bound", and "the cancelled stage when it lands".
 *
 * The device answers the stop request at once here (`cancel_decision_usec`
 * 0), so the answer to the cancel is CANCELLING at the manager's receipt of
 * it — no waiting for the bound, and no waiting for a tick. The cancellation
 * takes effect on the next observation of the run, which closes with
 * CANCELLED and CANCELLED, and the run never also completes.
 */
static void test_cancel_of_a_running_activation_is_answered_cancelling(void)
{
    const uint32_t duration_usec = 4000000u;
    const uint32_t bound_usec = 500000u;
    struct pm_emit out;
    /* Device decides immediately, so the bound is not what shapes this test;
     * it is set to the doc example's 500 ms so the row is a real one. */
    pm_setup_cancel(duration_usec, bound_usec, 0u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 201, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 202, 55, 2100000ULL, &out);
    /* One second into a four second run: the run is genuinely in progress. */
    payload_manager_tick(&pm, 2600000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 202, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);

    /* The cancel, stamped T = 3000000. § Cancellation: "Otherwise the Payload
     * Manager answers CANCELLING, and later CANCELLED once the cancellation
     * has taken effect." Dialect: CANCELLING carries UNKNOWN. */
    inject_cancel(202, 1, 3000000ULL, 3000000ULL, &out);
    CHECK(find_status(&out, 202, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_CANCELLING);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN);
    /* The answer echoes the cancel's own stamp, so a Client can match it:
     * § Cancellation, "applies CANCELLING, CANCELLED, and final stages
     * whatever cancel_time_usec they carry". */
    CHECK(s.cancel_time_usec == 3000000ULL);

    /* The next observation: the cancellation has taken effect. § Cancellation
     * reports it with CANCELLED; dialect: CANCELLED carries CANCELLED. */
    payload_manager_tick(&pm, 3100000ULL, &out);
    CHECK(find_status(&out, 202, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_CANCELLED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_CANCELLED);

    /* The Function leaves ACTIVATING on the cancel like any other ending of a
     * run: the SINGLE pattern on a spent pool lands COMPLETED. */
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
}

/* ---- An Instance-only restart that lands on a request still in CANCELLING.
 *
 * § Instance Changes: an accepted-but-unfinished request "ends with `FAILED`
 * and `STALE_INSTANCE` when the payload was replaced or removed, and is never
 * carried out on the replacement". A request the old Instance had put to
 * CANCELLING (the device had not yet landed the cancellation) is one of those
 * in-flight stages, so the restart answers it FAILED + STALE_INSTANCE on its own
 * status key and names the replacement epoch, and the new Instance owes no
 * CANCELLED for a run that no longer exists. This drives the CANCELLING arm of
 * the restart loop, which no other test reaches.
 */
static void test_restart_over_a_cancelling_request_fails_it_stale(void)
{
    struct pm_emit out;
    /* A four second run, decided at once by the device, but with no tick after
     * the cancel: the request sits at CANCELLING, the run still in flight. */
    pm_setup_cancel(4000000u, 500000u, 0u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 221, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 222, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2600000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 222, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);

    /* Cancel: the request now reads CANCELLING, the run not yet closed. */
    inject_cancel(222, 1, 3000000ULL, 3000000ULL, &out);
    CHECK(find_status(&out, 222, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_CANCELLING);

    /* The Instance restarts before the next observation would have closed the
     * run. out is reset at entry to the restart. */
    uint64_t epoch_before_restart = pm.instance_epoch;
    payload_manager_restart_instance(&pm, 3100000ULL, &out);
    CHECK(pm.instance_epoch == epoch_before_restart + 1);

    /* The in-flight (CANCELLING) request is answered FAILED + STALE_INSTANCE on
     * its own key, naming the replacement epoch. */
    CHECK(status_with(222, PAYLOAD_OPERATION_STAGE_FAILED,
                      PAYLOAD_OPERATION_RESULT_STALE_INSTANCE, &out));
    CHECK(find_status(&out, 222, &s));
    CHECK(s.current_instance_epoch == epoch_before_restart + 1);
    CHECK(s.requested_instance_epoch == epoch_before_restart);

    /* The new Instance owes no CANCELLED for the run that no longer exists:
     * a later tick reports no CANCELLED and no status under the old key. */
    memset(&out, 0, sizeof(out));
    payload_manager_tick(&pm, 3500000ULL, &out);
    CHECK(!status_with(222, PAYLOAD_OPERATION_STAGE_CANCELLED,
                       PAYLOAD_OPERATION_RESULT_CANCELLED, &out));
    CHECK(!any_status_for(222, &out));
}


/* ---- Acceptance: "after a cancelled run, no COMPLETED ever appears under
 * that key". The interval the Activation was granted is still open when the
 * cancel lands, and later than the cancel; the run must not also complete
 * under the same key once its own time is up. */
static void test_a_cancelled_run_never_also_completes(void)
{
    const uint32_t duration_usec = 4000000u;
    struct pm_emit out;
    pm_setup_cancel(duration_usec, 500000u, 0u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 211, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 212, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2600000ULL, &out);

    inject_cancel(212, 1, 3000000ULL, 3000000ULL, &out);
    payload_manager_tick(&pm, 3100000ULL, &out);

    /* Walk well past the end of the four second interval the grant opened.
     * Nothing at all is reported under the cancelled key. */
    const uint64_t ticks[] = {4000000ULL, 6100000ULL, 6100001ULL, 8000000ULL};
    for (size_t k = 0; k < sizeof(ticks) / sizeof(ticks[0]); k++) {
        payload_manager_tick(&pm, ticks[k], &out);
        CHECK(!any_status_for(212, &out));
    }
}

/* ---- Acceptance: "When the device has not decided by the bound, the answer
 * reports the current stage with the cancel-refused result", "while a decision
 * is pending the cancelling stage is reported, and the cancelled stage when it
 * lands", and "a decision after the bound still takes effect and is reported,
 * and the Activation does not also complete".
 *
 * This is the page's own worked example, *Cancel Not Decided in Time*: the
 * device needs two seconds to decide, the row promises an answer in 500 ms.
 * The numbers below are the test's own and are hard-coded against the row's
 * numbers, so the refusal, the CANCELLING and the CANCELLED each land on the
 * tick the declared numbers say they must.
 */
static void test_cancel_not_decided_at_the_bound_is_refused_then_lands(void)
{
    struct pm_emit out;
    pm_setup_cancel(8000000u, 500000u, 2000000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 301, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 302, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2600000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 302, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);

    /* The cancel at T = 3000000. The device is deciding and the bound has not
     * arrived, so nothing is answered yet: the manager holds the answer to the
     * earlier of the two, as the diagram does. */
    inject_cancel(302, 1, 3000000ULL, 3000000ULL, &out);
    CHECK(!any_status_for(302, &out));

    /* A tick inside the bound: still nothing to say. */
    payload_manager_tick(&pm, 3400000ULL, &out);
    CHECK(!any_status_for(302, &out));

    /* The bound: receipt plus the declared 500 ms. The answer is the target's
     * current stage with CANCEL_REFUSED, echoing this cancel's stamp. Dialect:
     * a status answering a cancel may carry CANCEL_REFUSED on a stage that
     * otherwise carries UNKNOWN, and CANCELLED carries only CANCELLED or
     * PREEMPTED — so the refusal must not arrive on a final stage. */
    payload_manager_tick(&pm, 3500000ULL, &out);
    CHECK(status_with(302, PAYLOAD_OPERATION_STAGE_EXECUTING,
                      PAYLOAD_OPERATION_RESULT_CANCEL_REFUSED, &out));
    CHECK(find_status(&out, 302, &s));
    CHECK(s.cancel_time_usec == 3000000ULL);

    /* Refusing a cancellation changes nothing: "refusing a cancellation cannot
     * turn a running request into a rejected one, and the operation
     * continues". The run is still ACTIVATING on the wire, so no state report
     * rode with the refusal either — pull the state to read it. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0, 3500000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);

    /* A later tick, the device still deciding: the bound was answered once and
     * the manager does not repeat the refusal for the same cancel. */
    payload_manager_tick(&pm, 4000000ULL, &out);
    CHECK(!any_status_for(302, &out));

    /* The device decides at receipt plus 2 s: the cancelling stage, while the
     * stop is being applied. Not yet the final one. */
    payload_manager_tick(&pm, 5000000ULL, &out);
    CHECK(status_with(302, PAYLOAD_OPERATION_STAGE_CANCELLING,
                      PAYLOAD_OPERATION_RESULT_UNKNOWN, &out));
    CHECK(!status_with(302, PAYLOAD_OPERATION_STAGE_CANCELLED,
                       PAYLOAD_OPERATION_RESULT_CANCELLED, &out));

    /* The next observation: the cancellation has taken effect. */
    payload_manager_tick(&pm, 5000001ULL, &out);
    CHECK(status_with(302, PAYLOAD_OPERATION_STAGE_CANCELLED,
                      PAYLOAD_OPERATION_RESULT_CANCELLED, &out));
    /* The Function leaves ACTIVATING with the cancellation, and its post-run
     * ladder position rides with it: COMPLETED, the SINGLE pattern on a pool
     * the run spent. */
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);

    /* The decision arrived after the bound and still took effect: the run's
     * own 8 s interval is nowhere near spent, and when it is, nothing at all
     * arrives under this key. No COMPLETED ever follows a CANCELLED. */
    payload_manager_tick(&pm, 10100001ULL, &out);
    CHECK(!any_status_for(302, &out));
}

/* ---- Mutation check on the bound: the refusal happens when the number on
 * the row says, not on a wait the manager invented. The same cancel, at the
 * same instant, with a longer declared bound: at the tick where the 500 ms row
 * refused, this row has nothing to say, because its bound has not arrived.
 * The bound is a configured number read off the Function's own row. */
static void test_the_refusal_reads_the_bound_declared_on_its_own_row(void)
{
    struct pm_emit out;
    struct pm_config other;

    /* Bound 1500 ms instead of 500 ms, same 2 s device, same cancel at
     * T = 3000000. */
    other = pm_config_bomb;
    other.functions[0].activation_duration_usec = 8000000u;
    other.functions[0].cancel_response_usec = 1500000u;
    other.functions[0].cancel_decision_usec = 2000000u;
    other.safe_separation_duration_usec = 0;
    payload_manager_init(&pm, &other);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 311, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 312, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2600000ULL, &out);

    inject_cancel(312, 1, 3000000ULL, 3000000ULL, &out);
    /* T + 500 ms: the 500 ms row refused here, this one has not. */
    payload_manager_tick(&pm, 3500000ULL, &out);
    CHECK(!status_with(312, PAYLOAD_OPERATION_STAGE_EXECUTING,
                       PAYLOAD_OPERATION_RESULT_CANCEL_REFUSED, &out));
    /* T + 1500 ms: this row's own bound. */
    payload_manager_tick(&pm, 4500000ULL, &out);
    CHECK(status_with(312, PAYLOAD_OPERATION_STAGE_EXECUTING,
                      PAYLOAD_OPERATION_RESULT_CANCEL_REFUSED, &out));
}

/* ---- Mutation check the other way, on the device's wait: with a device that
 * answers inside the declared bound there is no refusal at all, and the same
 * ticks that produced one above produce the cancelling stage and the
 * cancellation. The bound and the decision are two independent numbers on the
 * row, and which one wins is what they decide. */
static void test_the_device_wait_decides_whether_the_bound_is_crossed(void)
{
    struct pm_emit out;
    struct pm_config other;

    other = pm_config_bomb;
    other.functions[0].activation_duration_usec = 8000000u;
    other.functions[0].cancel_response_usec = 500000u;
    other.functions[0].cancel_decision_usec = 400000u; /* inside the bound */
    other.safe_separation_duration_usec = 0;
    payload_manager_init(&pm, &other);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 321, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 322, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2600000ULL, &out);

    inject_cancel(322, 1, 3000000ULL, 3000000ULL, &out);
    payload_manager_tick(&pm, 3500000ULL, &out);
    /* The device decided at T + 400 ms, before the bound, so CANCEL_REFUSED
     * never appears on this exchange and the run ends cancelled. */
    CHECK(!status_with(322, PAYLOAD_OPERATION_STAGE_EXECUTING,
                       PAYLOAD_OPERATION_RESULT_CANCEL_REFUSED, &out));
    CHECK(status_with(322, PAYLOAD_OPERATION_STAGE_CANCELLING,
                      PAYLOAD_OPERATION_RESULT_UNKNOWN, &out));
    CHECK(status_with(322, PAYLOAD_OPERATION_STAGE_CANCELLED,
                      PAYLOAD_OPERATION_RESULT_CANCELLED, &out));
    payload_manager_tick(&pm, 10100001ULL, &out);
    CHECK(!any_status_for(322, &out));
}

/* ---- The state report that ends a cancelled run names the cancel as the
 * cause: a REQUEST, with the cancel's own requester pair, not the arming or
 * the activation that opened the run. § Operations, PAYLOAD_CHANGE_SOURCE:
 * "A PAYLOAD_OPERATION_REQUEST caused the change, or the change was made in
 * carrying it out. The change requester fields identify its original
 * requester." */
static void test_the_cancel_ending_names_the_cancel_as_the_change_source(void)
{
    struct pm_emit out;
    pm_setup_cancel(4000000u, 500000u, 0u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 331, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 332, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2600000ULL, &out);
    inject_cancel(332, 1, 3000000ULL, 3000000ULL, &out);
    payload_manager_tick(&pm, 3100000ULL, &out);

    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
    CHECK(st.change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(st.change_requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(st.change_requester_component_id == TEST_REQ_COMPONENT_ID);
}

/* ---- Acceptance: "A stop that ends an outstanding Activation still reports
 * CANCELLED with PREEMPTED, naming who sent the stop and the cause of the
 * change". § Stops: "a stop ends every outstanding operation it conflicts
 * with, whether or not that operation is declared cancellable and whoever sent
 * the stop. The operation ends with stage CANCELLED and result PREEMPTED,
 * reported to its own requester." The cancel work above must not have moved
 * this shape.
 *
 * The stop comes from a different station than the one that asked for the run,
 * which is the case the naming exists for: the answer goes to the requester of
 * the cancelled operation and says who stopped it. */
static void test_stop_still_preempts_an_outstanding_activation(void)
{
    struct pm_emit out;
    pm_setup_cancel(4000000u, 500000u, 2000000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 401, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 402, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2600000ULL, &out);

    /* A deactivate from component 9, one second into the run. Even though the
     * Function declares a cancellable operation with a 2 s device, a stop does
     * not ask the device nicely: it ends the run. */
    inject_operation_request_as(9, PAYLOAD_OPERATION_DEACTIVATE, 1, 403, 55,
                                pm.instance_epoch, 3000000ULL, &out);

    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 402, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_CANCELLED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_PREEMPTED);
    /* Named: who sent the stop, and that a request caused the change. */
    CHECK(s.preempting_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(s.preempting_component_id == 9);
    CHECK(s.preempting_change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);

    /* The stop itself completes under its own key, and the run never also
     * completes later. */
    CHECK(find_status(&out, 403, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    payload_manager_tick(&pm, 6100001ULL, &out);
    CHECK(!any_status_for(402, &out));
}

/* ---- Acceptance: "A cancel for a request that is not outstanding is refused
 * without disturbing the outstanding one".
 *
 * § Cancellation step 3 is what governs a target that has an outcome already:
 * "A cancel whose target has reached a final stage is answered exactly as a
 * repeat of the target request would be, with its recorded stage, result, and
 * output." So the cancel gets the target's recorded answer and cancels
 * nothing — no CANCELLED is invented for a request that already finished — and
 * the operation that is genuinely outstanding is untouched by it: it keeps
 * running and still completes on its own time. */
static void test_cancel_of_a_finished_request_leaves_the_run_alone(void)
{
    struct pm_emit out;
    pm_setup_cancel(4000000u, 500000u, 2000000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 501, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 502, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2600000ULL, &out);

    /* A cancel aimed at the ARM, which completed two thirds of a second ago. */
    inject_cancel(501, 1, 2600000ULL, 2600000ULL, &out);

    mavlink_payload_operation_status_t s;
    /* Answered from the record, under the target's own key, with the cancel's
     * stamp echoed. */
    CHECK(find_status(&out, 501, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(s.cancel_time_usec == 2600000ULL);
    /* The outstanding Activation is not disturbed: no answer under its key. */
    CHECK(!any_status_for(502, &out));

    /* And it does go on to finish. */
    payload_manager_tick(&pm, 6100000ULL, &out);
    payload_manager_tick(&pm, 6100001ULL, &out);
    CHECK(status_with(502, PAYLOAD_OPERATION_STAGE_COMPLETED,
                      PAYLOAD_OPERATION_RESULT_SUCCESS, &out));
}

/* ---- Acceptance: "A cancel for a request that never existed is answered
 * from the record rules, not treated as a success".
 *
 * § Cancellation step 2 says what the record rules give here: "A cancel for
 * which the _Payload Manager_ holds no record of the target request ... also
 * gets no status, since no status could be matched to it." Silence, on the
 * wire — not COMPLETED with SUCCESS, and not a FAILED either: FAILED is a
 * COMMAND_ACK result for a command that names something absent, and a cancel
 * has no acknowledgement, only a status keyed to a target that is not there.
 * The outstanding run is not disturbed by it. */
static void test_cancel_of_a_request_never_seen_gets_no_status(void)
{
    struct pm_emit out;
    pm_setup_cancel(4000000u, 500000u, 2000000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 511, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 512, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2600000ULL, &out);

    /* A cancel naming a request id this manager has never heard of. */
    inject_cancel(9999, 1, 2600000ULL, 2600000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);

    /* Nothing was disturbed: the outstanding Activation still completes. */
    payload_manager_tick(&pm, 6100001ULL, &out);
    CHECK(status_with(512, PAYLOAD_OPERATION_STAGE_COMPLETED,
                      PAYLOAD_OPERATION_RESULT_SUCCESS, &out));
}

/* ---- Step 6 of § Cancellation, on the same "not disturbed" shape: a cancel
 * for a Function that declares no cancellable generic operation is answered
 * with the target's current stage and UNSUPPORTED — not with a refusal that
 * rejects the request — and the run goes on to its own outcome.
 * "UNSUPPORTED instead reports a request that can never be cancelled." */
static void test_cancel_of_a_function_that_declares_no_bound_is_unsupported(void)
{
    struct pm_emit out;
    /* The same row, with the declaration taken away. */
    pm_setup_cancel(4000000u, 0u, 0u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 521, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 522, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2600000ULL, &out);

    inject_cancel(522, 1, 2600000ULL, 2600000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 522, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    CHECK(s.cancel_time_usec == 2600000ULL);

    /* The run continues and completes as if the cancel had never arrived. */
    payload_manager_tick(&pm, 6100001ULL, &out);
    CHECK(status_with(522, PAYLOAD_OPERATION_STAGE_COMPLETED,
                      PAYLOAD_OPERATION_RESULT_SUCCESS, &out));
}

/* ---- § Cancellation step 6 lists a stop under UNSUPPORTED: "a stop is never
 * cancellable, whatever is declared". A cancel naming an outstanding stop — a
 * deactivate of a running CONTINUOUS Function, the Function on DEACTIVATING
 * and the stop's own request EXECUTING — answers the target's current stage
 * with UNSUPPORTED, not CANCEL_REFUSED. The current code reaches the step-7
 * branch (state is not ACTIVATING) and answers CANCEL_REFUSED: that is the
 * bug. A stop is not "cancellable but the device cannot stop it now"; it is
 * never cancellable.
 */
static void test_cancel_naming_an_outstanding_stop_is_unsupported(void)
{
    struct pm_emit out;
    pm_setup_cancel_continuous(1000000u, 4000000u, 500000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 701, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 702, 55, 2100000ULL, &out);
    /* The start completes on the first tick past the 1 s start latency: the
     * Function is ACTIVE and running. */
    payload_manager_tick(&pm, 3100001ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVE);

    /* A deactivate of the running Function: an outstanding stop, DEACTIVATING,
     * its own request EXECUTING (the device has not answered yet). */
    inject_operation_request(PAYLOAD_OPERATION_DEACTIVATE, 1, 703, 55, 3200000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 703, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DEACTIVATING);

    /* A cancel naming the outstanding stop answers UNSUPPORTED, not
     * CANCEL_REFUSED, on the target's current (EXECUTING) stage, and changes
     * nothing. */
    inject_cancel(703, 1, 3300000ULL, 3300000ULL, &out);
    CHECK(find_status(&out, 703, &s));
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    CHECK(!(s.result == PAYLOAD_OPERATION_RESULT_CANCEL_REFUSED));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    /* The refused cancel changes nothing: pull the state, still DEACTIVATING,
     * the stop undisturbed by an UNSUPPORTED answer to its cancel. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0, 3300000ULL, &out);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DEACTIVATING);
}

/* ---- § Cancellation step 5: "EXPIRED when the cancel is not fresh, judged by
 * its own request_time_usec, time_basis, and valid_for_msec as step 9 judges a
 * request." A cancel that arrives with its own lifetime already spent answers
 * the target's current stage with EXPIRED, not the CANCELLING/UNSUPPORTED it
 * would otherwise get. Mutation-shaped: the same cancel within its window is
 * not refused EXPIRED. */
static void test_cancel_that_arrives_past_its_lifetime_is_expired(void)
{
    struct pm_emit out;
    /* The device decides at once, so without a freshness check a cancel of the
     * ACTIVATING run answers CANCELLING; the freshness rule must instead refuse
     * a stale cancel with EXPIRED first. */
    pm_setup_cancel(4000000u, 500000u, 0u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 711, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 712, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2600000ULL, &out);

    /* A cancel stamped 2 s ago with a 100 ms lifetime: its own age is already
     * past its lifetime when it reaches the manager at 2 600 000. */
    inject_cancel_fresh(712, 1, 600000ULL, 100u,
                        PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, 2600000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 712, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_EXPIRED);
}

/* The other side of the freshness judgement: the same cancel stamped now, with
 * a 1 s lifetime, is fresh and is not refused EXPIRED — it proceeds to the
 * CANCELLING an at-once device gives. */
static void test_cancel_within_its_lifetime_is_not_expired(void)
{
    struct pm_emit out;
    pm_setup_cancel(4000000u, 500000u, 0u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 721, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 722, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2600000ULL, &out);

    inject_cancel_fresh(722, 1, 2600000ULL, 1000u,
                        PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC, 2600000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 722, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_CANCELLING);
    CHECK(!(s.result == PAYLOAD_OPERATION_RESULT_EXPIRED));
}

/* ---- Every stage-and-result pair this exchange puts on the wire is one the
 * generated dialect declares valid, including the two the cancel path adds.
 * military.h PAYLOAD_OPERATION_STAGE: "RECEIVED, ACCEPTED, EXECUTING, and
 * CANCELLING carry UNKNOWN, except that a status answering a
 * PAYLOAD_OPERATION_CANCEL may carry one of the cancel refusal results DENIED,
 * EXPIRED, UNSUPPORTED, or PAYLOAD_OPERATION_RESULT_CANCEL_REFUSED ...
 * CANCELLED carries CANCELLED or PREEMPTED, and no other stage carries either
 * result ... A receiver discards a status with any other pair and treats the
 * outcome as unknown."
 *
 * The status frames answering a cancel are the ones carrying a nonzero
 * cancel_time_usec, which is what makes the exception checkable from the wire
 * alone. */
static bool status_pair_is_valid(const mavlink_message_t *m)
{
    mavlink_payload_operation_status_t s;
    mavlink_msg_payload_operation_status_decode(m, &s);
    bool answering_cancel = s.cancel_time_usec != 0;
    switch (s.stage) {
    case PAYLOAD_OPERATION_STAGE_RECEIVED:
    case PAYLOAD_OPERATION_STAGE_ACCEPTED:
    case PAYLOAD_OPERATION_STAGE_EXECUTING:
    case PAYLOAD_OPERATION_STAGE_CANCELLING:
        if (s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN) {
            return true;
        }
        return answering_cancel &&
               (s.result == PAYLOAD_OPERATION_RESULT_DENIED ||
                s.result == PAYLOAD_OPERATION_RESULT_EXPIRED ||
                s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED ||
                s.result == PAYLOAD_OPERATION_RESULT_CANCEL_REFUSED);
    case PAYLOAD_OPERATION_STAGE_COMPLETED:
        return s.result == PAYLOAD_OPERATION_RESULT_SUCCESS ||
               s.result == PAYLOAD_OPERATION_RESULT_OUTPUT_TOO_LARGE ||
               s.result == PAYLOAD_OPERATION_RESULT_FAILED;
    case PAYLOAD_OPERATION_STAGE_CANCELLED:
        return s.result == PAYLOAD_OPERATION_RESULT_CANCELLED ||
               s.result == PAYLOAD_OPERATION_RESULT_PREEMPTED;
    default:
        return false;
    }
}

/* Check every operation status in one batch, and say how many were seen. */
static uint8_t check_batch_pairs(const struct pm_emit *out)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        CHECK(status_pair_is_valid(&out->msgs[i]));
        n++;
    }
    return n;
}

static void test_every_pair_of_the_cancel_exchange_is_dialect_valid(void)
{
    struct pm_emit out;
    pm_setup_cancel(8000000u, 500000u, 2000000u);
    uint8_t seen = 0;

    /* The grant (ACCEPTED), the run (EXECUTING), the refusal at the bound
     * (EXECUTING + CANCEL_REFUSED), the decision (CANCELLING) and the ending
     * (CANCELLED + CANCELLED), then the record replaying the final stage to a
     * repeat of the target request. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 601, 55, 2000000ULL, &out);
    seen += check_batch_pairs(&out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 602, 55, 2100000ULL, &out);
    seen += check_batch_pairs(&out);
    payload_manager_tick(&pm, 2600000ULL, &out);
    seen += check_batch_pairs(&out);
    inject_cancel(602, 1, 3000000ULL, 3000000ULL, &out);
    seen += check_batch_pairs(&out);
    payload_manager_tick(&pm, 3500000ULL, &out);
    seen += check_batch_pairs(&out);
    payload_manager_tick(&pm, 5000000ULL, &out);
    seen += check_batch_pairs(&out);
    payload_manager_tick(&pm, 5000001ULL, &out);
    seen += check_batch_pairs(&out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 602, 55, 5000002ULL, &out);
    seen += check_batch_pairs(&out);

    /* The exchange really did put statuses on the wire: the walk is not
     * vacuously checking an empty set. */
    CHECK(seen >= 6u);
}

int main(void)
{
    test_cancel_of_a_running_activation_is_answered_cancelling();
    test_restart_over_a_cancelling_request_fails_it_stale();
    test_a_cancelled_run_never_also_completes();
    test_cancel_not_decided_at_the_bound_is_refused_then_lands();
    test_the_refusal_reads_the_bound_declared_on_its_own_row();
    test_the_device_wait_decides_whether_the_bound_is_crossed();
    test_the_cancel_ending_names_the_cancel_as_the_change_source();
    test_stop_still_preempts_an_outstanding_activation();
    test_cancel_of_a_finished_request_leaves_the_run_alone();
    test_cancel_of_a_request_never_seen_gets_no_status();
    test_cancel_of_a_function_that_declares_no_bound_is_unsupported();
    test_cancel_naming_an_outstanding_stop_is_unsupported();
    test_cancel_that_arrives_past_its_lifetime_is_expired();
    test_cancel_within_its_lifetime_is_not_expired();
    test_every_pair_of_the_cancel_exchange_is_dialect_valid();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
