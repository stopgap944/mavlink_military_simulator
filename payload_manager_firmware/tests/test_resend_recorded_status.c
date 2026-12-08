/* A resend returns the recorded status.
 *
 * Seam: the payload manager core. Configuration and an injected clock in, an
 * inbound PAYLOAD_OPERATION_REQUEST (or a tick) in, emitted messages out. Every
 * assertion is on what the core emits — stage, result, the time the status
 * carries, and which reports ride with it — never on internal fields.
 *
 * Normative clause: generic_payload.md § Repeated Requests and Records. A
 * request is recorded as soon as it passes steps 1 to 3 of the Processing
 * Order, whether or not any status has been sent for it; a repeat under a
 * recorded key is never re-run or re-checked, and is answered from the record
 * — the current stage of a request still running, the final stage and result of
 * one that has finished, carried at the time the manager originally produced
 * them. UNKNOWN with DUPLICATE is kept only for a repeat that differs from the
 * record in a field other than the key, or whose key is still recognised while
 * its outcome is no longer held.
 */
#include "pm_test_helpers.h"

/* The second Mode of the bomb, so a repeat can differ from the record in a
 * field other than the key (function_id). */
#define PROXIMITY_FUNCTION 2

static struct pm_config cfg_local;

static void pm_setup(void)
{
    cfg_local = pm_config_bomb;
    payload_manager_init(&pm, &cfg_local);
}

/* The firearm: a 30-round magazine both Modes share, so a second Activation
 * would visibly spend a second round. */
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

/* The standard helpers fix descriptor_revision at 3; this one lets a repeat
 * carry a different descriptor so the PROFILE_MISMATCH row can be shown. */
static void inject_request_with_descriptor(uint8_t operation, uint16_t function_id,
                                           uint32_t request_id, uint32_t session_id,
                                           uint32_t descriptor_revision,
                                           uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;
    memset(&req, 0, sizeof(req));
    req.request_time_usec = now_usec;
    req.instance_epoch = pm.instance_epoch;
    req.request_id = request_id;
    req.session_id = session_id;
    req.valid_for_msec = 1000;
    req.descriptor_revision = descriptor_revision;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = function_id;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.operation = operation;
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 TEST_REQ_COMPONENT_ID, &msg, &req);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* A repeat with the correlation fields the resend table compares held under
 * the test's control: instance_epoch, valid_for_msec and input beyond what the
 * shared helper pins (it fixes valid_for_msec at 1000, input_len at 0). */
static void inject_request_full(uint8_t operation, uint16_t function_id,
                                uint32_t request_id, uint32_t session_id,
                                uint64_t instance_epoch, uint32_t valid_for_msec,
                                uint8_t input_len, const uint8_t *input,
                                uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;
    memset(&req, 0, sizeof(req));
    req.request_time_usec = now_usec;
    req.instance_epoch = instance_epoch;
    req.request_id = request_id;
    req.session_id = session_id;
    req.valid_for_msec = valid_for_msec;
    req.descriptor_revision = 3;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = function_id;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.operation = operation;
    req.input_len = input_len;
    if (input != NULL && input_len > 0) {
        memcpy(req.input, input, input_len);
    }
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 TEST_REQ_COMPONENT_ID, &msg, &req);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* ---- Criterion 1: a granted and finished request, resent under the same key,
 * is answered with the recorded final stage and result, not the duplicate pair.
 */
static void test_finished_resend_returns_recorded_outcome(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 301, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 302, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2200000ULL, &out); /* run ends: COMPLETED */

    /* The Client, having lost the COMPLETED, resends the finished Activation
     * under its original key. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 302, 55, 2300000ULL, &out);

    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 302, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    /* The duplicate pair is not the universal answer any more. */
    CHECK(!(s.stage == PAYLOAD_OPERATION_STAGE_UNKNOWN &&
            s.result == PAYLOAD_OPERATION_RESULT_DUPLICATE));
}

/* ---- Criterion 2: the replay carries the recorded result time — the moment
 * the manager produced the status — not the replay's own clock value.
 *
 * The other half of the criterion ("a request for which no status has been
 * sent yet carries the replay time") is the record's no-status-sent state. In
 * this synchronous manager every recorded request produces its status within
 * the same handling, so a repeat always meets a held result time; the branch
 * that stamps the replay time is retained for faithfulness but is not
 * reachable as a separate inbound frame here.
 *
 * Mutation check: this assertion is time-shaped. Moving the completion tick
 * below (2200000 -> 2250000) turns it red while the replay time (5000000) is
 * unchanged, proving it tracks the production time and not the replay time.
 */
static void test_replay_carries_recorded_result_time(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 301, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 302, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2200000ULL, &out); /* COMPLETED produced here */

    /* Resent long after the outcome was produced. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 302, 55, 5000000ULL, &out);

    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 302, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result_time_usec == 2200000ULL); /* the time it was produced */
    CHECK(s.result_time_usec != 5000000ULL); /* not the replay time */
}

/* ---- Criterion 3: a repeat of a request that is still running answers its
 * current stage.
 */
static void test_running_resend_answers_current_stage(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 301, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 302, 55, 2100000ULL, &out);

    /* Resend before the run's completion tick: the request is still EXECUTING. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 302, 55, 2120000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 302, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);

    /* The in-flight run still completes normally afterwards. */
    payload_manager_tick(&pm, 2200000ULL, &out);
    CHECK(find_status(&out, 302, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* ---- Criterion 4: a repeat whose outcome is no longer held — the key is
 * still recognised but the round-robin store overwrote the record to make room
 * — is answered UNKNOWN with DUPLICATE, and not re-run.
 */
static void test_repeat_of_released_outcome_is_unknown_duplicate(void)
{
    struct pm_emit out;
    pm_setup();

    /* Fill the whole record set with distinct finished requests, then one more
     * to force the oldest key out of the held store. */
    const uint32_t base = 1000;
    for (uint8_t i = 0; i < PM_MAX_OPERATION_RECORDS; i++) {
        inject_operation_request(PAYLOAD_OPERATION_ARM, 1, base + i, 55,
                                 2000000ULL + i * 10ULL, &out);
    }
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, base + PM_MAX_OPERATION_RECORDS,
                             55, 2010000ULL, &out);

    /* The first key is still recognised, but its outcome is gone. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, base, 55, 2020000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, base, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_UNKNOWN);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_DUPLICATE);
}

/* ---- Criterion 5: a repeat that differs from the record in a field other
 * than the key (and other than the descriptor fields) is answered UNKNOWN with
 * DUPLICATE.
 */
static void test_repeat_differing_in_a_field_is_unknown_duplicate(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 141, 55, 2000000ULL, &out);

    /* Same key, same descriptor, but the repeat names the other Function. */
    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ARM,
                                PROXIMITY_FUNCTION, 141, 55, pm.instance_epoch,
                                2000050ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 141, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_UNKNOWN);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_DUPLICATE);
}

/* ---- The descriptor row of the same table: a repeat whose descriptor_revision
 * or profile_version differs is rejected PROFILE_MISMATCH under its own status
 * key, rather than UNKNOWN with DUPLICATE. (Not one of this ticket's bullets,
 * but the clause the resend rules come from requires it.)
 */
static void test_repeat_with_descriptor_difference_is_profile_mismatch(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 141, 55, 2000000ULL, &out);

    /* Same key and fields, but a descriptor_revision that is not the recorded
     * one (the standard request carries 3). */
    inject_request_with_descriptor(PAYLOAD_OPERATION_ARM, 1, 141, 55, 9,
                                   2000050ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 141, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_PROFILE_MISMATCH);
}

/* ---- Criterion 6: a repeat neither re-executes the operation nor re-runs its
 * checks — no second Unit spent, no second Safe separation window opened. The
 * firearm's 30-round magazine makes a second spend visible.
 */
static void test_repeat_does_not_respend_or_reopen_window(void)
{
    struct pm_emit out;
    pm_setup_firearm();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 311, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 312, 55, 2100000ULL, &out);

    /* The Activation spent one round: 30 -> 29, and opened the window. */
    request_pool(1, 2110000ULL, &out);
    mavlink_payload_resource_t r;
    CHECK(find_resource(&out, 1, &r));
    CHECK(r.remaining_count == 29);

    /* Resend the running Activation under its own key. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 312, 55, 2120000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 312, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    /* The replay is only a status: no new state, pool, or inhibit report. A
     * re-execution would spend and report; a re-opened window would report. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);

    /* Still 29 after the resend: no second Unit was spent. */
    request_pool(1, 2130000ULL, &out);
    CHECK(find_resource(&out, 1, &r));
    CHECK(r.remaining_count == 29);
}

/* ---- Criterion 7: the operation-record capacity holds outcomes for more than
 * a handful of requests, so a resending link's earlier outcomes are still
 * replayable. This fails if the capacity were still 4: the first outcome would
 * have been evicted by the sixth.
 */
static void test_capacity_holds_outcomes_for_a_resending_link(void)
{
    struct pm_emit out;
    pm_setup();

    const uint32_t base = 700;
    for (uint8_t i = 0; i < 8; i++) {
        inject_operation_request(PAYLOAD_OPERATION_ARM, 1, base + i, 55,
                                 2000000ULL + i * 10ULL, &out);
    }

    /* The very first outcome is still held and replays, not a duplicate. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, base, 55, 2010000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, base, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* ---- § Repeated Requests and Records replays only when EVERY field equals the
 * recorded request (comparing input_len as a field and input over its first
 * input_len bytes), descriptor fields excepted; any other field that differs
 * answers UNKNOWN with DUPLICATE. The manager's match previously compared only
 * the selector fields (operation, payload, function, action, property, binding),
 * so a resend that differed in instance_epoch, valid_for_msec or input replayed
 * the recorded outcome as if it were the identical request. These four cases
 * drive each omitted field past the match and assert DUPLICATE; each keeps an
 * identical-resend control that still replays, so the fix narrows the match
 * without breaking a true repeat.
 */
static void test_repeat_with_different_instance_epoch_is_unknown_duplicate(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 141, 55, 2000000ULL, &out);

    /* Control: an identical resend under the current epoch still replays. */
    memset(&out, 0, sizeof(out));
    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                141, 55, pm.instance_epoch, 2000050ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 141, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);

    /* A repeat naming a different instance epoch is not the recorded request. */
    memset(&out, 0, sizeof(out));
    inject_operation_request_as(TEST_REQ_COMPONENT_ID, PAYLOAD_OPERATION_ARM, 1,
                                141, 55, pm.instance_epoch + 1, 2000060ULL, &out);
    CHECK(find_status(&out, 141, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_UNKNOWN);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_DUPLICATE);
}

static void test_repeat_with_different_valid_for_msec_is_unknown_duplicate(void)
{
    struct pm_emit out;
    pm_setup();

    inject_request_full(PAYLOAD_OPERATION_ARM, 1, 142, 55, pm.instance_epoch,
                        1000, 0, NULL, 2000000ULL, &out);

    memset(&out, 0, sizeof(out));
    inject_request_full(PAYLOAD_OPERATION_ARM, 1, 142, 55, pm.instance_epoch,
                        1000, 0, NULL, 2000050ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 142, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);

    memset(&out, 0, sizeof(out));
    inject_request_full(PAYLOAD_OPERATION_ARM, 1, 142, 55, pm.instance_epoch,
                        2000, 0, NULL, 2000060ULL, &out);
    CHECK(find_status(&out, 142, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_UNKNOWN);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_DUPLICATE);
}

static void test_repeat_with_different_input_is_unknown_duplicate(void)
{
    struct pm_emit out;
    pm_setup();

    /* A generic operation carrying input is refused INVALID_INPUT at step 6
     * (issue #48), but the record still keeps the input it carried: a resend
     * with the same input replays the recorded refusal, a resend with
     * different input is the duplicate. */
    inject_request_full(PAYLOAD_OPERATION_ARM, 1, 143, 55, pm.instance_epoch,
                        1000, 2, (const uint8_t *) "{}", 2000000ULL, &out);

    memset(&out, 0, sizeof(out));
    inject_request_full(PAYLOAD_OPERATION_ARM, 1, 143, 55, pm.instance_epoch,
                        1000, 2, (const uint8_t *) "{}", 2000050ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 143, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_INVALID_INPUT);

    memset(&out, 0, sizeof(out));
    inject_request_full(PAYLOAD_OPERATION_ARM, 1, 143, 55, pm.instance_epoch,
                        1000, 2, (const uint8_t *) "{x", 2000060ULL, &out);
    CHECK(find_status(&out, 143, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_UNKNOWN);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_DUPLICATE);
}

static void test_repeat_with_different_input_len_is_unknown_duplicate(void)
{
    struct pm_emit out;
    pm_setup();

    inject_request_full(PAYLOAD_OPERATION_ARM, 1, 144, 55, pm.instance_epoch,
                        1000, 2, (const uint8_t *) "{}", 2000000ULL, &out);

    /* input_len is a field: a repeat declaring three bytes is not the recorded
     * two-byte request, even though the first two bytes are unchanged. */
    memset(&out, 0, sizeof(out));
    inject_request_full(PAYLOAD_OPERATION_ARM, 1, 144, 55, pm.instance_epoch,
                        1000, 3, (const uint8_t *) "{}", 2000050ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 144, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_UNKNOWN);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_DUPLICATE);
}

int main(void)
{
    test_finished_resend_returns_recorded_outcome();
    test_replay_carries_recorded_result_time();
    test_running_resend_answers_current_stage();
    test_repeat_of_released_outcome_is_unknown_duplicate();
    test_repeat_differing_in_a_field_is_unknown_duplicate();
    test_repeat_with_different_instance_epoch_is_unknown_duplicate();
    test_repeat_with_different_valid_for_msec_is_unknown_duplicate();
    test_repeat_with_different_input_is_unknown_duplicate();
    test_repeat_with_different_input_len_is_unknown_duplicate();
    test_repeat_with_descriptor_difference_is_profile_mismatch();
    test_repeat_does_not_respend_or_reopen_window();
    test_capacity_holds_outcomes_for_a_resending_link();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
