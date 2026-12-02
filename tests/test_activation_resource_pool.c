/* Activation and the shared resource pool.
 *
 * Seam: the payload manager core. Configuration and an injected clock in, an
 * inbound operation request, report pull or interval rule in, emitted
 * messages out. Every assertion is on what the core emits and on the state a
 * client would read back, never on internal fields or wire byte counts.
 *
 * The vocabulary is the glossary's: an Activation spends a unit, a
 * Replenishment is shown only by a PAYLOAD_RESOURCE report carrying a changed
 * replenishment_epoch, and each Mode is a Function with its own arming.
 */
#include <stdio.h>
#include <string.h>

#include "payload_manager.h"

static int g_failures = 0;

#define CHECK(cond) do { \
    if (cond) { \
        printf("PASS: %s\n", #cond); \
    } else { \
        printf("FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
        g_failures++; \
    } \
} while (0)

#define TEST_REQ_SYSTEM_ID    1
#define TEST_REQ_COMPONENT_ID 7
/* A second requester, so a stop can arrive from a component other than the
 * one that asked for the activation it preempts. */
#define TEST_STOP_COMPONENT_ID 9

static struct payload_manager pm;

/* A mutable copy of the bomb table: the replenishment epoch is board-supplied
 * configuration, so a test that simulates a rearmed store raises it on the
 * configuration the manager was started with. */
static struct pm_config cfg_local;

static void pm_setup(void)
{
    cfg_local = pm_config_bomb;
    payload_manager_init(&pm, &cfg_local);
}

/* ---- inbound injectors, same shape as the arming suite ---- */

static void inject_operation_request_from(uint8_t op_req_comp, uint8_t operation,
                                          uint16_t function_id,
                                          uint32_t request_id, uint32_t session_id,
                                          uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;
    memset(&req, 0, sizeof(req));
    req.request_time_usec = now_usec;
    req.instance_epoch = 1;
    req.request_id = request_id;
    req.session_id = session_id;
    req.valid_for_msec = 1000;
    req.descriptor_revision = 3;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = function_id;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = op_req_comp;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.operation = operation;
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID, op_req_comp,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

static void inject_operation_request(uint8_t operation, uint16_t function_id,
                                     uint32_t request_id, uint32_t session_id,
                                     uint64_t now_usec, struct pm_emit *out)
{
    inject_operation_request_from(TEST_REQ_COMPONENT_ID, operation, function_id,
                                  request_id, session_id, now_usec, out);
}

static void inject_request_report(uint32_t message_id, uint16_t function_selector,
                                  uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm.cfg->system_id, pm.cfg->component_id,
                                  MAV_CMD_REQUEST_MESSAGE, 0,
                                  message_id,
                                  0.0f, (float)function_selector,
                                  0.0f, 0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

static void inject_set_interval(uint32_t message_id, float interval,
                                uint16_t function_selector, uint16_t record_selector,
                                uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm.cfg->system_id, pm.cfg->component_id,
                                  MAV_CMD_SET_MESSAGE_INTERVAL, 0,
                                  message_id, interval,
                                  0.0f, (float)function_selector,
                                  (float)record_selector, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* ---- emit-collection readers ---- */

static uint8_t emit_count(const struct pm_emit *out, uint32_t msgid)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid == msgid) {
            n++;
        }
    }
    return n;
}

static const mavlink_message_t *emit_first(const struct pm_emit *out, uint32_t msgid)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid == msgid) {
            return &out->msgs[i];
        }
    }
    return NULL;
}

static bool find_payload_state(const struct pm_emit *out, uint16_t function_id,
                               mavlink_payload_state_t *st)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_msg_payload_state_decode(&out->msgs[i], st);
        if (st->function_id == function_id) {
            return true;
        }
    }
    return false;
}

static bool find_payload_resource(const struct pm_emit *out, uint16_t function_id,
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

/* Pull one fresh pool observation for one Function, or for every Function
 * that advertises the resource capability when the selector is the wildcard. */
static void request_pool(uint16_t function_selector, uint64_t now_usec,
                         struct pm_emit *out)
{
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, function_selector,
                          now_usec, out);
}

/* ---- Acceptance: a pool is payload-scoped, identified by resource id ----
 * A wildcard query answers under every Function advertising the resource
 * capability, the reports all name the one pool so a client can deduplicate
 * on resource id, and no report files the pool under a Function selector of
 * zero, which in a report means unknown rather than payload-level.
 */
static void test_pool_report_shared_under_every_resource_function(void)
{
    struct pm_emit out;
    pm_setup();

    request_pool(0, 5000000ULL, &out);

    /* Both Modes advertise the resource capability, so both carry a report. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 2);
    mavlink_payload_resource_t r1;
    mavlink_payload_resource_t r2;
    CHECK(find_payload_resource(&out, 1, &r1));
    CHECK(find_payload_resource(&out, 2, &r2));

    /* One pool behind both reports: same identity, same figures, so
     * deduplicating on resource id leaves exactly one pool. */
    CHECK(r1.resource_id == r2.resource_id);
    CHECK(r1.resource_id == pm_config_bomb.resource_id);
    CHECK(r1.resource_id != 0);
    CHECK(r1.remaining_count == r2.remaining_count);
    CHECK(r1.capacity == r2.capacity);
    CHECK(r1.replenishment_epoch == r2.replenishment_epoch);

    /* The report carries capacity, remaining count and replenishment epoch. */
    CHECK(r1.capacity == 1);
    CHECK(r1.remaining_count == 1);
    CHECK(r1.replenishment_epoch == 1); /* begins at 1, never 0 */
    CHECK(r1.resource_state == PAYLOAD_RESOURCE_STATE_AVAILABLE);

    /* Scoped to the payload and its instance epoch, as the stub presents it. */
    CHECK(r1.payload_id == pm_config_bomb.payload_id);
    CHECK(r1.instance_epoch == 1);
    CHECK(r1.original_system_id == pm_config_bomb.system_id);
    CHECK(r1.original_component_id == pm_config_bomb.component_id);
    CHECK(r1.time_basis == PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC);

    /* Never filed under a Function selector of zero. */
    CHECK(r1.function_id != 0 && r2.function_id != 0);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 1);
}

/* ---- Acceptance: a Function-scoped query always answers ---- */
static void test_pool_report_answers_under_a_named_function(void)
{
    struct pm_emit out;
    pm_setup();

    request_pool(2, 5000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 1);
    mavlink_payload_resource_t r;
    CHECK(find_payload_resource(&out, 2, &r));
    CHECK(r.remaining_count == 1);

    /* A selector naming no Function this payload has answers nothing. */
    request_pool(9, 5100000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
}

/* ---- Acceptance: activating spends the unit; spending the last unit
 * reports an exhausted pool with zero remaining and moves the Function to
 * completed; a later activation is refused wrong-state, naming exhaustion.
 */
static void test_activation_spends_exhausts_and_completes(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 301, 55, 2000000ULL, &out);

    /* The run starts: ACTIVATING, and the shared unit is already spent. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 302, 55, 2100000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 0);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 302, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNKNOWN);
    CHECK(s.operation == PAYLOAD_OPERATION_ACTIVATE);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING);
    mavlink_payload_resource_t r;
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.remaining_count == 0);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_EXHAUSTED);
    CHECK(r.replenishment_epoch == 1);

    /* The run ends on the next tick: the operation completes and the Function
     * reports completed. */
    payload_manager_tick(&pm, 2200000ULL, &out);
    CHECK(find_status(&out, 302, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);

    /* Reading the pool back: exhausted, zero remaining, same epoch. */
    request_pool(1, 2300000ULL, &out);
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.remaining_count == 0);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_EXHAUSTED);
    CHECK(r.capacity == 1);
    CHECK(r.replenishment_epoch == 1);

    /* An activation against the completed, spent Function is refused with a
     * wrong-state result, and the co-issued pool report names the exhausted
     * condition. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 303, 55, 2400000ULL, &out);
    CHECK(find_status(&out, 303, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_WRONG_STATE);
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_EXHAUSTED);
    CHECK(r.remaining_count == 0);
}

/* ---- Acceptance: both Modes draw on the same single unit ----
 * Firing through command-detonate leaves proximity with nothing to spend:
 * proximity stays armed but its activation is refused, naming exhaustion,
 * and after a Replenishment its own activation spends the same pool.
 */
static void test_both_modes_draw_on_one_unit(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 401, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 402, 55, 2000100ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 403, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2200000ULL, &out);

    /* Proximity is untouched on the ladder but the pool it draws on is empty. */
    request_pool(2, 2300000ULL, &out);
    mavlink_payload_resource_t r;
    CHECK(find_payload_resource(&out, 2, &r));
    CHECK(r.remaining_count == 0);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_EXHAUSTED);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 2, 2350000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 2, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);

    /* Proximity has nothing to spend: refused wrong-state, exhaustion named. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 2, 404, 55, 2400000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 404, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_WRONG_STATE);
    CHECK(find_payload_resource(&out, 2, &r));
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_EXHAUSTED);

    /* The store is rearmed: a changed replenishment epoch refills the pool. */
    cfg_local.resource_replenishment_epoch = 2;
    payload_manager_tick(&pm, 2500000ULL, &out);
    request_pool(2, 2550000ULL, &out);
    CHECK(find_payload_resource(&out, 2, &r));
    CHECK(r.remaining_count == 1);
    CHECK(r.replenishment_epoch == 2);

    /* Proximity's own activation spends that same single unit. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 2, 405, 55, 2600000ULL, &out);
    CHECK(find_status(&out, 405, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(find_payload_resource(&out, 2, &r));
    CHECK(r.remaining_count == 0);
    CHECK(r.resource_id == pm_config_bomb.resource_id); /* the one pool */
    payload_manager_tick(&pm, 2700000ULL, &out);
    CHECK(find_status(&out, 405, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(find_payload_state(&out, 2, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
}

/* ---- Acceptance: neither a reset nor a state change replenishes a spent
 * unit, and neither stop reverses an activation that has completed.
 */
static void test_reset_and_stops_do_not_replenish_or_undo(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 501, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 502, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2200000ULL, &out);

    /* A reset leaves the unit spent and the Function completed. */
    inject_operation_request(PAYLOAD_OPERATION_RESET, 1, 503, 55, 2300000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 503, &s));
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    request_pool(1, 2350000ULL, &out);
    mavlink_payload_resource_t r;
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.remaining_count == 0);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_EXHAUSTED);
    CHECK(r.replenishment_epoch == 1);

    /* A deactivate against the completed Function succeeds, changes no state
     * and returns nothing to the pool. */
    inject_operation_request(PAYLOAD_OPERATION_DEACTIVATE, 1, 504, 55, 2400000ULL, &out);
    CHECK(find_status(&out, 504, &s));
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);

    /* A disarm against the completed Function likewise. */
    inject_operation_request(PAYLOAD_OPERATION_DISARM, 1, 505, 55, 2500000ULL, &out);
    CHECK(find_status(&out, 505, &s));
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);

    request_pool(1, 2550000ULL, &out);
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.remaining_count == 0);
    CHECK(r.replenishment_epoch == 1);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 2600000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
}

/* ---- Acceptance: only a changed replenishment epoch replenishes, and the
 * new epoch travels in the pool report; the Function leaves completed.
 */
static void test_replenishment_epoch_refills_and_carries_epoch(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 601, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 602, 55, 2100000ULL, &out);
    payload_manager_tick(&pm, 2200000ULL, &out);

    /* A rearmed store: the board raises the replenishment epoch it supplies. */
    cfg_local.resource_replenishment_epoch = 2;
    payload_manager_tick(&pm, 2300000ULL, &out);

    request_pool(1, 2400000ULL, &out);
    mavlink_payload_resource_t r;
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.remaining_count == 1);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_AVAILABLE);
    CHECK(r.replenishment_epoch == 2); /* the new epoch travels in the report */

    /* Completed is left when the resource is replenished. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 2500000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);

    /* And the Function is usable again — once the Safe separation window the
     * Activation opened has closed: the tick past 2100000 + 30000000 lets
     * the record clear, and arming is available from there (ticket 06). */
    payload_manager_tick(&pm, 32200000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 603, 55, 32300000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 604, 55, 32400000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 604, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.remaining_count == 0);
    CHECK(r.replenishment_epoch == 2);
}

/* ---- Acceptance: a stop arriving while activating ends the operation as
 * preempted, naming the cause and, over the link, identifying who sent it;
 * a deactivate leaves the Function armed.
 */
static void test_deactivate_preempts_activation_and_leaves_armed(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 701, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 702, 55, 2100000ULL, &out);

    /* The stop comes over the link from another component. */
    inject_operation_request_from(TEST_STOP_COMPONENT_ID, PAYLOAD_OPERATION_DEACTIVATE,
                                  1, 703, 66, 2150000ULL, &out);

    /* The activation's own status key carries the preemption. */
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 702, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_CANCELLED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_PREEMPTED);
    CHECK(s.operation == PAYLOAD_OPERATION_ACTIVATE);
    CHECK(s.requester_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(s.requester_component_id == TEST_REQ_COMPONENT_ID);
    /* The cause is named: a request. And the stop's sender is identified. */
    CHECK(s.preempting_change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(s.preempting_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(s.preempting_component_id == TEST_STOP_COMPONENT_ID);

    /* The stop itself is answered under its own key. */
    CHECK(find_status(&out, 703, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(s.operation == PAYLOAD_OPERATION_DEACTIVATE);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 0);

    /* A deactivate leaves the Function armed. */
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);

    /* Nothing completes later: the operation already ended preempted. */
    payload_manager_tick(&pm, 2250000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 0);

    /* The spent unit stays spent, and re-activating is refused naming it. */
    request_pool(1, 2300000ULL, &out);
    mavlink_payload_resource_t r;
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.remaining_count == 0);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_EXHAUSTED);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 704, 55, 2400000ULL, &out);
    CHECK(find_status(&out, 704, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_WRONG_STATE);
}

/* ---- Acceptance: a disarm arriving while activating also preempts, and
 * takes the Function to disarmed.
 */
static void test_disarm_preempts_activation_and_takes_disarmed(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 801, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 802, 55, 2100000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_DISARM, 1, 803, 55, 2150000ULL, &out);

    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 802, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_CANCELLED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_PREEMPTED);
    CHECK(s.preempting_change_source == PAYLOAD_CHANGE_SOURCE_REQUEST);
    CHECK(s.preempting_system_id == TEST_REQ_SYSTEM_ID);
    CHECK(s.preempting_component_id == TEST_REQ_COMPONENT_ID);

    CHECK(find_status(&out, 803, &s));
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);

    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
}

/* ---- A resend of the activation key while the run is in flight is a
 * duplicate and does not spend a second unit or re-run the operation.
 */
static void test_duplicate_activate_while_executing_is_answered_duplicate(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 901, 55, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 902, 55, 2100000ULL, &out);

    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 902, 55, 2120000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 902, &s));
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_DUPLICATE);
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_UNKNOWN);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 0);

    /* The in-flight run still completes normally afterwards. */
    payload_manager_tick(&pm, 2200000ULL, &out);
    CHECK(find_status(&out, 902, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* ---- A scheduled pool report: the resource branch of the rule emit path.
 * A wildcard rule emits under both advertising Functions; a record selector
 * naming another pool answers nothing.
 */
static void test_streamed_pool_reports_under_installed_rule(void)
{
    struct pm_emit out;
    pm_setup();

    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 500000.0f, 0, 0,
                        2000000ULL, &out);
    payload_manager_tick(&pm, 2500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 2);
    mavlink_payload_resource_t r_first;
    CHECK(find_payload_resource(&out, 1, &r_first));

    payload_manager_tick(&pm, 2750000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);

    payload_manager_tick(&pm, 3000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 2);
    mavlink_payload_resource_t r_next;
    CHECK(find_payload_resource(&out, 1, &r_next));
    CHECK(r_next.report_sequence == r_first.report_sequence + 1);

    /* A rule for a resource id this payload does not have answers nothing. */
    payload_manager_init(&pm, &cfg_local);
    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 500000.0f, 0, 7,
                        2000000ULL, &out);
    payload_manager_tick(&pm, 2500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_RESOURCE) == 0);
}

int main(void)
{
    test_pool_report_shared_under_every_resource_function();
    test_pool_report_answers_under_a_named_function();
    test_activation_spends_exhausts_and_completes();
    test_both_modes_draw_on_one_unit();
    test_reset_and_stops_do_not_replenish_or_undo();
    test_replenishment_epoch_refills_and_carries_epoch();
    test_deactivate_preempts_activation_and_leaves_armed();
    test_disarm_preempts_activation_and_takes_disarmed();
    test_duplicate_activate_while_executing_is_answered_duplicate();
    test_streamed_pool_reports_under_installed_rule();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
