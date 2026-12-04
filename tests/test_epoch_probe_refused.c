/* The epoch probe is refused, not completed.
 *
 * Seam: the payload manager core. Configuration and an injected clock in, an
 * inbound PAYLOAD_OPERATION_REQUEST in, emitted messages out. Every assertion
 * is on what the core emits — stage, result, the status key, the epoch fields,
 * and which reports ride with the answer — never on internal fields.
 *
 * Normative clause: generic_payload.md § Processing Order step 6 — "Any other
 * structurally invalid request is rejected: `UNSUPPORTED` for operation `NONE`
 * or an unrecognised operation" — and § Instance Changes, which is why the
 * probe is sent at all: the Client "sends a request with operation `NONE`,
 * whatever it believes about its downlink, which step 6 of the Processing
 * Order rejects without effect, so that the status answering it names the
 * current epoch". The refusal is still a status, so it carries the current
 * Instance epoch and answers under the request's own key.
 */
#include "pm_test_helpers.h"

static struct pm_config cfg_local;

/* The persisted Instance epoch the suite boots on. The live epoch is this plus
 * one, so the suite can name the epoch it expects on the wire instead of
 * reading it back off the manager. */
#define PERSISTED_EPOCH 40ULL
#define LIVE_EPOCH (PERSISTED_EPOCH + 1)

/* The epoch the probe names: an older Instance the Client still believes in,
 * which is exactly the case the probe exists to settle. */
#define BELIEVED_EPOCH 12ULL

static void pm_setup(void)
{
    cfg_local = pm_config_bomb;
    cfg_local.persisted_instance_epoch = PERSISTED_EPOCH;
    payload_manager_init(&pm, &cfg_local);
}

/* The firearm: a 30-round magazine both Modes share, so a spend is visible on
 * the wire as a count that moves by exactly one. */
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

/* ---- Criteria 1, 2 and 4: the probe is answered REJECTED with UNSUPPORTED,
 * under its own status key, carrying the current Instance epoch so the Client
 * can adopt it. The reference exchange is § Instance Changes' sequence
 * diagram: a `NONE` request naming epoch 40 is answered REJECTED, UNSUPPORTED,
 * current_instance_epoch=91.
 */
static void test_probe_is_refused_unsupported_with_the_current_epoch(void)
{
    struct pm_emit out;
    pm_setup();

    /* The probe names an epoch the Client still believes in, as § Instance
     * Changes has it send one "whatever it believes about its downlink". */
    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_NONE, 1,
                                195, 55, BELIEVED_EPOCH, 2000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 195, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    /* Not the completion the simulator used to answer with. */
    CHECK(!(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED &&
            s.result == PAYLOAD_OPERATION_RESULT_SUCCESS));
    /* The probe's own status key, so the Client can match the refusal. */
    CHECK(s.request_id == 195);
    CHECK(s.session_id == 55);
    CHECK(s.requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(s.requester_component_id == TEST_REQ_COMPONENT_ID);
    /* The reason the probe is sent: the refusal names the live Instance, read
     * off the configured epoch row, while echoing the epoch it was asked
     * about. Mutation check: changing PERSISTED_EPOCH moves LIVE_EPOCH and this
     * goes red with it. */
    CHECK(s.current_instance_epoch == LIVE_EPOCH);
    CHECK(s.requested_instance_epoch == BELIEVED_EPOCH);
    CHECK(s.operation == PAYLOAD_OPERATION_NONE);
}

/* ---- Criterion 3: the probe changes nothing. On the firearm, whose magazine
 * counts every spend, the refusal is the only frame it produces, the count is
 * where the Activation left it, the Function's ladder position is what the
 * report before the probe said, and the Safe separation window the Activation
 * opened still refuses an arm — so the probe neither spent a Unit nor touched
 * the Inhibit record.
 */
static void test_probe_changes_nothing(void)
{
    struct pm_emit out;
    pm_setup_firearm();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 511, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 512, 55, 2010000ULL,
                             &out);
    payload_manager_tick(&pm, 2020000ULL, &out); /* run ends, window still open */

    /* Where the Activation left the magazine and the ladder. */
    request_pool(1, 2030000ULL, &out);
    mavlink_payload_resource_t r;
    CHECK(find_resource(&out, 1, &r));
    CHECK(r.remaining_count == 29);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0, 2030000ULL, &out);
    mavlink_payload_state_t before;
    CHECK(find_payload_state(&out, 1, &before));

    /* The probe. */
    inject_operation_request(PAYLOAD_OPERATION_NONE, 1, 513, 55, 2040000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 513, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    /* A status and nothing else: no state, no pool, no Inhibit record. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);

    /* Still one round short: the probe spent no Unit. */
    request_pool(1, 2050000ULL, &out);
    CHECK(find_resource(&out, 1, &r));
    CHECK(r.remaining_count == 29);

    /* Same ladder position as the report before the probe showed it. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0, 2060000ULL, &out);
    mavlink_payload_state_t after;
    CHECK(find_payload_state(&out, 1, &after));
    CHECK(after.activation_state == before.activation_state);

    /* The window the Activation opened is untouched: an arm this side of its
     * five seconds is still refused by the record that holds it.
     * Mutation check: zeroing safe_separation_duration_usec in the table closes
     * the window at once and this arm is accepted instead. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 514, 55, 2070000ULL, &out);
    CHECK(find_status(&out, 514, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_INHIBITED);
}

/* ---- Criterion 3 again, from a quiet boot: the probe opens no window and
 * takes the Function onto no ladder rung, so the first arm after it is taken
 * exactly as it would be with no probe at all.
 */
static void test_probe_opens_no_window_and_moves_no_state(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_NONE, 1, 521, 55, 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 521, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 522, 55, 2001000ULL, &out);
    CHECK(find_status(&out, 522, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* ---- The repeated probe, which ticket 02's early record makes a live
 * question: a request is recorded as soon as it passes steps 1 to 3, and §
 * Repeated Requests and Records says a repeat under a recorded key "is never
 * executed or checked again" and is answered with "[t]he recorded stage,
 * result, and output ... or `REJECTED` with its reason". So the second probe
 * answers the same refusal, at the time the manager produced it, and still
 * names the live epoch, because the status always carries the epoch the
 * manager is on now.
 */
static void test_repeated_probe_answers_the_recorded_refusal(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_NONE, 1, 531, 55, 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 531, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    CHECK(s.result_time_usec == 2000000ULL);

    /* The identical probe again under the same key, later on the clock. */
    inject_operation_request(PAYLOAD_OPERATION_NONE, 1, 531, 55, 2500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(find_status(&out, 531, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    /* Not the duplicate pair: the refusal is a held outcome, replayed as it
     * was answered, so a Client resending a probe it did not see the answer to
     * reads the same refusal rather than an unknown one. */
    CHECK(!(s.stage == PAYLOAD_OPERATION_STAGE_UNKNOWN &&
            s.result == PAYLOAD_OPERATION_RESULT_DUPLICATE));
    /* Answered from the record: the time it was produced, not the replay's. */
    CHECK(s.result_time_usec == 2000000ULL);
    CHECK(s.result_time_usec != 2500000ULL);
    /* And it still names the live Instance for the Client to adopt. */
    CHECK(s.current_instance_epoch == LIVE_EPOCH);
}

/* ---- A probe that wants a fresh answer asks under a new key, as § Repeated
 * Requests and Records has a requester do with a rejected request: it is
 * refused again, at the new time, and after an Instance change the new refusal
 * names the new epoch — which is the adoption path § Instance Changes needs.
 */
static void test_probe_under_a_new_key_is_a_fresh_refusal(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_NONE, 1, 541, 55, 2000000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 541, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.current_instance_epoch == LIVE_EPOCH);

    payload_manager_restart_instance(&pm, 2100000ULL, &out);

    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_NONE, 1,
                                542, 55, BELIEVED_EPOCH, 2200000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(find_status(&out, 542, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    CHECK(s.current_instance_epoch == LIVE_EPOCH + 1);
    /* A fresh answer, not a replay: stamped at this request's own time. */
    CHECK(s.result_time_usec == 2200000ULL);
}

int main(void)
{
    test_probe_is_refused_unsupported_with_the_current_epoch();
    test_probe_changes_nothing();
    test_probe_opens_no_window_and_moves_no_state();
    test_repeated_probe_answers_the_recorded_refusal();
    test_probe_under_a_new_key_is_a_fresh_refusal();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
