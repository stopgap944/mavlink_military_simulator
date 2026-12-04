/* A stale Instance is refused.
 *
 * Seam: the payload manager core. Configuration and an injected clock in,
 * inbound PAYLOAD_OPERATION_REQUESTs in, emitted messages out. Every
 * assertion is on what the core emits — stage, result, the status key, the
 * epoch fields, and which reports ride with the answer — never on internal
 * fields.
 *
 * Normative clauses: generic_payload.md § Processing Order step 8 —
 * "`STALE_INSTANCE` when `instance_epoch` is 0 or does not match the current
 * instance" — and § Instance Changes: "A request that the old instance
 * accepted ... ends with `FAILED` and `STALE_INSTANCE` when the payload was
 * replaced or removed, and is never carried out on the replacement" and
 * "A status still answers its request, whatever epoch it names."
 */
#include "pm_test_helpers.h"

static struct pm_config cfg_local;

/* The persisted Instance epoch the suite boots on. The live epoch is this
 * plus one, so the suite names the epoch it expects on the wire instead of
 * reading it back off the manager. */
#define PERSISTED_EPOCH 40ULL
#define LIVE_EPOCH (PERSISTED_EPOCH + 1)

/* An older Instance the Client still believes in: not 0, not current. */
#define BELIEVED_EPOCH 12ULL

static void pm_setup(void)
{
    cfg_local = pm_config_bomb;
    cfg_local.persisted_instance_epoch = PERSISTED_EPOCH;
    payload_manager_init(&pm, &cfg_local);
}

/* The firearm: a 30-round magazine both Modes share, so a spend is visible
 * on the wire as a count that moves by exactly one. */
static void pm_setup_firearm(void)
{
    cfg_local = pm_config_firearm;
    payload_manager_init(&pm, &cfg_local);
}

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

static bool find_resource(const struct pm_emit *out, uint16_t function_id,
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

static void request_pool(uint16_t function_selector, uint64_t now_usec,
                         struct pm_emit *out)
{
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, function_selector, 0,
                          now_usec, out);
}

/* ---- Criterion 1: a new request naming Instance epoch 0 is refused with
 * STALE_INSTANCE (Processing Order step 8: epoch 0 counts as stale), and
 * criterion 5: the status still answers its own request — the full status
 * key comes back echoed.
 */
static void test_epoch_zero_request_refused_stale(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                601, 77, 0, 2000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 601, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE);
    /* A stale refusal is not an excuse to go silent: the answer carries the
     * request's own key so the Client can match it. */
    CHECK(s.request_id == 601);
    CHECK(s.session_id == 77);
    CHECK(s.requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(s.requester_component_id == TEST_REQ_COMPONENT_ID);
    CHECK(s.operation == PAYLOAD_OPERATION_ARM);
    /* The epoch it named comes back echoed, the current one is named beside
     * it, and this refusal executes nothing: no state change to report. */
    CHECK(s.requested_instance_epoch == 0);
    CHECK(s.current_instance_epoch == LIVE_EPOCH);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* ---- Criterion 2: a request naming an epoch that is not current is refused
 * with STALE_INSTANCE and names the current epoch, so the Client adopts it in
 * one round trip. Mutation check: changing PERSISTED_EPOCH moves LIVE_EPOCH
 * and this goes red with it.
 */
static void test_non_current_epoch_names_the_current_one(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                602, 77, BELIEVED_EPOCH, 2000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 602, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE);
    CHECK(s.requested_instance_epoch == BELIEVED_EPOCH);
    CHECK(s.current_instance_epoch == LIVE_EPOCH);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* The guard against over-refusal: the request naming the current epoch is
 * still served. */
static void test_current_epoch_still_accepted(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                603, 77, LIVE_EPOCH, 2000000ULL, &out);

    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 603, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(s.requested_instance_epoch == LIVE_EPOCH);
    CHECK(s.current_instance_epoch == LIVE_EPOCH);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* ---- The probe with epoch 0 gets its step-6 UNSUPPORTED, not swallowed by
 * step 8. § Instance Changes: the Client "sends a request with operation
 * `NONE`, whatever it believes about its downlink, which step 6 of the
 * Processing Order rejects without effect, so that the status answering it
 * names the current epoch" — and step 8 runs after step 6. A Client that
 * knows no epoch yet sends its probe with 0; if step 8 caught the probe, no
 * answer with the current epoch would ever come and no Client could
 * bootstrap from epoch 0. This test pins the step order.
 */
static void test_probe_with_epoch_zero_is_unsupported_not_stale(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_NONE, 1,
                                604, 77, 0, 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 604, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    CHECK(!(s.result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE));
    /* Still names the current epoch — the probe's whole purpose. */
    CHECK(s.requested_instance_epoch == 0);
    CHECK(s.current_instance_epoch == LIVE_EPOCH);

    /* Same probe naming a stale nonzero epoch: step 6 answers first. */
    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_NONE, 1,
                                605, 77, BELIEVED_EPOCH, 2001000ULL, &out);
    CHECK(find_status(&out, 605, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    CHECK(s.current_instance_epoch == LIVE_EPOCH);
}

/* ---- Criterion 3: the refused-stale request executes nothing — no Unit
 * spent, no state change, no Safe separation window opened — on the firearm,
 * whose magazine and window make each of those visible on the wire.
 */
static void test_stale_activate_executes_nothing(void)
{
    struct pm_emit out;
    pm_setup_firearm();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 611, 77, 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 611, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);

    /* The stale Activation: epoch 0 on a row whose live epoch is 1. */
    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ACTIVATE,
                                1, 612, 77, 0, 2001000ULL, &out);
    CHECK(find_status(&out, 612, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE);
    /* A status and nothing else: no state, no pool, no Inhibit record. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);

    /* Still a full magazine: the refused Activation spent no Unit. */
    request_pool(1, 2002000ULL, &out);
    mavlink_payload_resource_t r;
    CHECK(find_resource(&out, 1, &r));
    CHECK(r.remaining_count == 30);

    /* The Function stayed where the arm left it. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0, 2003000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);

    /* No window was opened: an arm this side of the Safe separation timer is
     * accepted, not refused by a record the refused Activation would have
     * raised. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 613, 77, 2004000ULL, &out);
    CHECK(find_status(&out, 613, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* ---- The repeat of a stale-epoch request, which ticket 02's early record
 * makes a live question: the request is recorded as soon as it passes steps
 * 1 to 3, the staleness refusal lands at step 8 after that, and § Repeated
 * Requests and Records says a repeat under a recorded key "is never executed
 * or checked again" and gets "`REJECTED` with its reason". So the repeat of
 * the stale refusal answers the recorded refusal, at the recorded time —
 * re-checking it against a now-current epoch would contradict the recorded
 * request. A requester that wants a fresh decision retries under a new
 * request_id.
 */
static void test_repeat_of_stale_request_answers_recorded_refusal(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                621, 77, BELIEVED_EPOCH, 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 621, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE);
    CHECK(s.result_time_usec == 2000000ULL);

    /* The identical request again under the same key, later on the clock. */
    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                621, 77, BELIEVED_EPOCH, 2500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(find_status(&out, 621, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE);
    /* Not the duplicate pair: the recorded refusal is replayed as it was
     * answered, at the time it was produced. */
    CHECK(!(s.stage == PAYLOAD_OPERATION_STAGE_UNKNOWN &&
            s.result == PAYLOAD_OPERATION_RESULT_DUPLICATE));
    CHECK(s.result_time_usec == 2000000ULL);
    CHECK(s.result_time_usec != 2500000ULL);
    /* And the replay still names the live Instance for the Client to adopt. */
    CHECK(s.current_instance_epoch == LIVE_EPOCH);
    /* Answered from the record executes nothing either. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* ---- Criterion 4: a request the current Instance had accepted ends FAILED
 * with STALE_INSTANCE when the Instance goes away beneath it, on its own
 * status key, naming the replacement epoch — and is never carried out on the
 * replacement: no tick afterwards completes it, and the new Instance boots
 * its Function disarmed with no run in flight.
 */
static void test_accepted_request_ends_stale_when_instance_goes_away(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                631, 77, LIVE_EPOCH, 2000000ULL, &out);
    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ACTIVATE,
                                1, 632, 77, LIVE_EPOCH, 2100000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 632, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);

    /* The Instance goes away with the run still in flight. */
    payload_manager_restart_instance(&pm, 2500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(find_status(&out, 632, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_FAILED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE);
    CHECK(s.requested_instance_epoch == LIVE_EPOCH);
    /* The replacement epoch, named so the Client can adopt it. */
    CHECK(s.current_instance_epoch == LIVE_EPOCH + 1);
    CHECK(s.session_id == 77);
    CHECK(s.requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(s.requester_component_id == TEST_REQ_COMPONENT_ID);
    CHECK(s.operation == PAYLOAD_OPERATION_ACTIVATE);
    /* Answered to the requester the recorded request came from. */
    CHECK(s.target_system == TEST_REQ_SYSTEM_ID);
    CHECK(s.target_component == TEST_REQ_COMPONENT_ID);

    /* Never carried out on the replacement: well past the run's end, no
     * COMPLETED follows the FAILED on that key. */
    payload_manager_tick(&pm, 3000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);

    /* The replacement booted the Function disarmed: it did not inherit the
     * old Instance's run. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0, 3050000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
    CHECK(st.instance_epoch == LIVE_EPOCH + 1);
}

/* ---- § Stops step 8: a generic stop "acts on the current instance whatever
 * `instance_epoch` it carries", and "a stop that carries epoch 0 acts on the
 * current instance". A stale ACTIVATE is still refused (the guard's other
 * direction), so a fix that only widens the guard for a stop does not widen
 * it for every operation. The arm-delayed or epoch-lost Client's recovery
 * DISARM must act; if it lands on the same stale-epoch guard as an ACTIVATE
 * it is refused and the Function stays armed. */
static void test_stale_generic_disarm_still_acts(void)
{
    struct pm_emit out;
    pm_setup();

    /* Arm under the live epoch so there is something to disarm. */
    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                651, 77, LIVE_EPOCH, 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 651, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);

    /* The recovery DISARM, stamped epoch 0: § Stops says it acts. */
    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_DISARM, 1,
                                652, 77, 0, 2001000ULL, &out);
    CHECK(find_status(&out, 652, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);

    /* A stale DEACTIVATE is a stop too: rearm, then DEACTIVATE with an epoch
     * the manager has not issued. */
    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                653, 77, LIVE_EPOCH, 2002000ULL, &out);
    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_DEACTIVATE, 1,
                                654, 77, BELIEVED_EPOCH, 2003000ULL, &out);
    CHECK(find_status(&out, 654, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(!(s.result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE));
}

/* ---- The other direction: an ACTIVATE with a stale epoch is still refused
 * STALE_INSTANCE, because § Stops exempts only a stop. Without this half the
 * fix would widen the guard to every operation. */
static void test_stale_activate_still_refused_when_disarm_acts(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                661, 77, LIVE_EPOCH, 2000000ULL, &out);

    /* A stale ACTIVATE: still refused. */
    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ACTIVATE, 1,
                                662, 77, BELIEVED_EPOCH, 2001000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 662, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
}

/* After the Instance goes away with nothing accepted in flight, the restart
 * owes no status, and a fresh request naming the new epoch is served — the
 * epoch check reads the risen instance_epoch, it does not latch stale. */
static void test_replacement_instance_serves_a_request_under_the_new_epoch(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ACTIVATE,
                                1, 641, 77, BELIEVED_EPOCH, 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 641, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_STALE_INSTANCE);

    payload_manager_restart_instance(&pm, 2100000ULL, &out);
    /* Nothing outstanding: the restart emits no status. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);

    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                642, 77, LIVE_EPOCH + 1, 2200000ULL, &out);
    CHECK(find_status(&out, 642, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

int main(void)
{
    test_epoch_zero_request_refused_stale();
    test_non_current_epoch_names_the_current_one();
    test_current_epoch_still_accepted();
    test_probe_with_epoch_zero_is_unsupported_not_stale();
    test_stale_activate_executes_nothing();
    test_repeat_of_stale_request_answers_recorded_refusal();
    test_accepted_request_ends_stale_when_instance_goes_away();
    test_stale_generic_disarm_still_acts();
    test_stale_activate_still_refused_when_disarm_acts();
    test_replacement_instance_serves_a_request_under_the_new_epoch();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
