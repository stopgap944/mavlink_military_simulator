/* Safe separation inhibit and its countdown.
 *
 * Seam: the payload manager core. Configuration and an injected clock in, an
 * inbound operation request, report pull, interval rule or board link
 * observation in, emitted messages out. Every assertion is on what the core
 * emits and on what a Client would read back, never on internal fields or
 * wire byte counts.
 *
 * The vocabulary is the glossary's: an Activation, the Safe separation timer
 * as the window after a store is separated during which arming is not yet
 * permitted, and Inhibition as its own reporting axis — independent of
 * availability, health and data quality.
 *
 * The contract readings proven here:
 * - Two named inhibit records, identified by the stable ids the interface
 *   contract names because the catalogue is absent: safe separation timer =
 *   1, link loss = 2. The countdown the timer links is measurement id 1,
 *   kind DURATION_REMAINING_S, role REMAINING_UNTIL_CLEAR.
 * - Inhibit reports are current by change and by rule: open and close emit
 *   a report of their own, and an installed PAYLOAD_INHIBIT rule keeps the
 *   record fresh so a lost change report is recovered. Measurement values
 *   ride requests and rules only.
 * - A countdown reaching zero does not itself clear the inhibition: the
 *   window clears on the first tick strictly later than its end, so the
 *   record still reads ACTIVE beside a zero value, and readiness comes only
 *   from a fresh report showing CLEAR. Report freshness is computable by the
 *   Client because every report carries observation time, time basis and
 *   validity: the Payload Manager is not the only thing that knows how fresh
 *   a report is.
 * - The window's DURATION is device data in the payload configuration, not
 *   the legacy ESAD timeline's constant and not hard-coded in the core.
 * - The timing cases the ESAD-specific ESAD_STATE proved on the connector
 *   live here as the bomb's countdown cases: nothing counting before the
 *   store separates, the countdown starting at the whole window, reading
 *   half way, still holding one second before the window opens, reading zero
 *   at the end instant while the record holds, and spent and quiet after the
 *   close, with arming refused at the edges and accepted once clear.
 * - A full arm, fire and countdown cycle puts nothing ESAD-specific on the
 *   connector: the emit set the board transmits verbatim is generic payload
 *   traffic only.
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

/* Short window for scripted runs: the mechanism is the configuration field,
 * so the tests pick their own duration and the bomb table's real value is
 * only checked as data. */
#define TEST_WINDOW_USEC 1000000ULL

static struct payload_manager pm;
static struct pm_config cfg_local;

static void pm_setup_with_window(uint32_t duration_usec)
{
    cfg_local = pm_config_bomb;
    cfg_local.safe_separation_duration_usec = duration_usec;
    payload_manager_init(&pm, &cfg_local);
}

static void pm_setup(void)
{
    pm_setup_with_window(30000000u);
}

/* ---- inbound injectors, same shape as the activation suite ---- */

static void inject_operation_request(uint8_t operation, uint16_t function_id,
                                     uint32_t request_id, uint64_t now_usec,
                                     struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;
    memset(&req, 0, sizeof(req));
    req.request_time_usec = now_usec;
    req.instance_epoch = pm.instance_epoch;
    req.request_id = request_id;
    req.session_id = 1;
    req.valid_for_msec = 1000;
    req.descriptor_revision = 3;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = function_id;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = TEST_REQ_COMPONENT_ID;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.operation = operation;
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 TEST_REQ_COMPONENT_ID,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* One-shot pull: parameter 2 selects the payload, 3 the Function and 4 the
 * record (inhibit_id or measurement_id), zero wildcard at each level. */
static void inject_request_report(uint32_t message_id, uint16_t function_selector,
                                  uint16_t record_selector, uint64_t now_usec,
                                  struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm.cfg->system_id, pm.cfg->component_id,
                                  MAV_CMD_REQUEST_MESSAGE, 0,
                                  message_id,
                                  0.0f, (float)function_selector,
                                  (float)record_selector, 0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

static void inject_set_interval(uint32_t message_id, float interval,
                                uint16_t function_selector,
                                uint16_t record_selector, uint64_t now_usec,
                                struct pm_emit *out)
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

static void inject_link_observation(bool down, uint64_t now_usec,
                                    struct pm_emit *out)
{
    payload_manager_report_link(&pm, down, now_usec, out);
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

static bool find_inhibit(const struct pm_emit *out, uint16_t function_id,
                         uint16_t inhibit_id, mavlink_payload_inhibit_t *rec)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_INHIBIT) {
            continue;
        }
        mavlink_payload_inhibit_t r;
        mavlink_msg_payload_inhibit_decode(&out->msgs[i], &r);
        if (r.function_id == function_id && r.inhibit_id == inhibit_id) {
            *rec = r;
            return true;
        }
    }
    return false;
}

static bool find_measurement(const struct pm_emit *out, uint16_t function_id,
                             mavlink_payload_measurement_t *m)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) {
            continue;
        }
        mavlink_payload_measurement_t d;
        mavlink_msg_payload_measurement_decode(&out->msgs[i], &d);
        if (d.function_id == function_id) {
            *m = d;
            return true;
        }
    }
    return false;
}

static bool decode_operation_status(const struct pm_emit *out, uint8_t *stage,
                                    uint16_t *result)
{
    const mavlink_message_t *m = emit_first(out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS);
    if (m == NULL) {
        return false;
    }
    mavlink_payload_operation_status_t s;
    mavlink_msg_payload_operation_status_decode(m, &s);
    *stage = s.stage;
    *result = s.result;
    return true;
}

static uint8_t stage;
static uint16_t result;

static bool find_payload_state(const struct pm_emit *out, uint16_t function_id,
                               mavlink_payload_state_t *st)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_payload_state_t s;
        mavlink_msg_payload_state_decode(&out->msgs[i], &s);
        if (s.function_id == function_id) {
            *st = s;
            return true;
        }
    }
    return false;
}

static bool near(float a, float b)
{
    float d = a - b;
    if (d < 0.0f) {
        d = -d;
    }
    return d < 1e-5f;
}

static const mavlink_message_t *ack_message(const struct pm_emit *out)
{
    return emit_first(out, MAVLINK_MSG_ID_COMMAND_ACK);
}

static uint8_t ack_result(const struct pm_emit *out)
{
    const mavlink_message_t *m = ack_message(out);
    if (m == NULL) {
        return 255;
    }
    mavlink_command_ack_t ack;
    mavlink_msg_command_ack_decode(m, &ack);
    return ack.result;
}

/* ---- the safe separation window opens on an Activation ---- */

/* The Activation is the separation: the accepted request opens the window
 * and its inhibit record goes out as a change, filed under every Function
 * that advertises the inhibit capability, linked to the countdown by
 * measurement id and the remaining-until-clear role. The contract ids are
 * literals here: the interface contract names these exact values. */
static void test_activation_opens_safe_separation_inhibit(void)
{
    struct pm_emit out;
    pm_setup_with_window(30000000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 1000000ULL, &out);
    decode_operation_status(&out, &stage, &result);
    CHECK(stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);

    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 1100000ULL, &out);
    decode_operation_status(&out, &stage, &result);
    CHECK(stage == PAYLOAD_OPERATION_STAGE_EXECUTING);

    /* The window opened: one inhibit report per advertising Function. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 2);

    mavlink_payload_inhibit_t rec;
    CHECK(find_inhibit(&out, 1, 1, &rec));
    CHECK(rec.inhibit_id == PM_INHIBIT_ID_SAFE_SEPARATION_TIMER);
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);
    CHECK(rec.inhibit_reason == PAYLOAD_INHIBIT_REASON_LOCKOUT);
    CHECK(rec.measurement_id == PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING);
    CHECK(rec.measurement_role == PAYLOAD_INHIBIT_MEASUREMENT_ROLE_REMAINING_UNTIL_CLEAR);
    CHECK(rec.payload_id == 11);
    CHECK(rec.instance_epoch == 1);
    CHECK(rec.time_basis == PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC);
    CHECK(rec.observation_time_usec == 1100000ULL);
    /* Every report states how long it stays valid, so the Client — not only
     * the Payload Manager — can tell how fresh it is. */
    CHECK(rec.valid_for_msec == cfg_local.functions[0].valid_for_msec);
    CHECK(rec.original_system_id == 2);
    CHECK(rec.original_component_id == 190);

    /* The same record, filed under the other advertising Function; a Client
     * deduplicates on inhibit_id. */
    CHECK(find_inhibit(&out, 2, 1, &rec));
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);

    /* No measurement value rides the change: values go on request or on
     * schedule only. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 0);
}

/* The window's duration is device data in the payload configuration: a test
 * table with a short window proves the core follows the configuration, and
 * the bomb's own 30 s lives in the table as data, not in the core. */
static void test_window_duration_is_configuration_data(void)
{
    struct pm_emit out;
    pm_setup_with_window(250000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 1100000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 2);

    /* First tick strictly later than the configured end closes it: 1.1 s +
     * 250 ms + 1 ms, and the clear is a change report like the open. */
    payload_manager_tick(&pm, 1351001ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 2);
    mavlink_payload_inhibit_t rec;
    CHECK(find_inhibit(&out, 1, 1, &rec));
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_CLEAR);

    /* The shipped bomb table carries the thirty seconds as data. */
    CHECK(pm_config_bomb.safe_separation_duration_usec == 30000000u);
}

/* ---- the countdown rides requests and rules, nothing else ---- */

/* A measurement value is sent only on request or on schedule: with the
 * window open and no rule installed, ticks stay quiet about the countdown
 * even though the inhibit record says the payload is holding. */
static void test_countdown_stays_quiet_without_a_rule(void)
{
    struct pm_emit out;
    pm_setup_with_window(1000000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 1100000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 2);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 0);

    payload_manager_tick(&pm, 1300000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 0);
    payload_manager_tick(&pm, 1700000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 0);
    payload_manager_tick(&pm, 2000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 0);
}

/* The Client installs a PAYLOAD_MEASUREMENT rule and the countdown starts
 * to flow: remaining seconds, kind DURATION_REMAINING_S, one stream whose
 * copies a Client deduplicates on measurement_id and report_sequence. */
static void test_countdown_streams_once_a_rule_exists(void)
{
    struct pm_emit out;
    pm_setup_with_window(1000000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 1100000ULL, &out);

    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 300000.0f,
                        0, PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                        1200000ULL, &out);
    CHECK(ack_result(&out) == MAV_RESULT_ACCEPTED);

    /* First scheduled copy one interval after the install: 600 ms left. */
    payload_manager_tick(&pm, 1500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 2);
    mavlink_payload_measurement_t m;
    CHECK(find_measurement(&out, 1, &m));
    CHECK(m.measurement_id == PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING);
    CHECK(m.measurement_kind == PAYLOAD_MEASUREMENT_KIND_DURATION_REMAINING_S);
    CHECK(m.measurement_validity == PAYLOAD_MEASUREMENT_VALIDITY_VALID);
    CHECK(near(m.value, 0.6f));
    CHECK(m.payload_id == 11);
    CHECK(m.instance_epoch == 1);
    CHECK(m.time_basis == PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC);
    CHECK(m.observation_time_usec == 1500000ULL);
    CHECK(m.valid_for_msec == cfg_local.functions[0].valid_for_msec);
    mavlink_payload_measurement_t m2;
    CHECK(find_measurement(&out, 2, &m2));
    CHECK(near(m2.value, 0.6f));
    CHECK(m2.report_sequence == m.report_sequence); /* one stream, dedup key */

    payload_manager_tick(&pm, 1800000ULL, &out);
    CHECK(find_measurement(&out, 1, &m));
    CHECK(near(m.value, 0.3f));

    /* At the window's end instant the value reads exactly zero and the
     * record still holds — the zero value grants nothing by itself. */
    payload_manager_tick(&pm, 2100000ULL, &out);
    CHECK(find_measurement(&out, 1, &m));
    CHECK(near(m.value, 0.0f));

    /* Closed on the first tick strictly later than the end: nothing left to
     * count, so the countdown stream goes quiet. */
    payload_manager_tick(&pm, 2400000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 0);
}

/* A one-shot pull answers with a fresh countdown reading — the request half
 * of "on request or on schedule" — and a selector naming nothing is still
 * answered accepted. */
static void test_request_message_pulls_a_fresh_countdown(void)
{
    struct pm_emit out;
    pm_setup_with_window(1000000u);

    /* Nothing has opened a window yet: accepted, and quiet. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 0,
                          PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                          1000000ULL, &out);
    CHECK(ack_result(&out) == MAV_RESULT_ACCEPTED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 0);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 1100000ULL, &out);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 0,
                          PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                          1500000ULL, &out);
    CHECK(ack_result(&out) == MAV_RESULT_ACCEPTED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 2);
    mavlink_payload_measurement_t m;
    CHECK(find_measurement(&out, 1, &m));
    CHECK(near(m.value, 0.6f));
    CHECK(m.observation_time_usec == 1500000ULL);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 0, 9,
                          1600000ULL, &out);
    CHECK(ack_result(&out) == MAV_RESULT_ACCEPTED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 0);
}

/* A one-shot pull of the inhibit records answers with the raised records
 * and nothing else: a record that has never been raised is absent until it
 * is, and a fresh pull shows the current state with a fresh sequence. */
static void test_request_message_pulls_inhibit_records(void)
{
    struct pm_emit out;
    pm_setup_with_window(1000000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 1100000ULL, &out);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 0, 0, 1200000ULL, &out);
    CHECK(ack_result(&out) == MAV_RESULT_ACCEPTED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 2);
    mavlink_payload_inhibit_t rec;
    CHECK(find_inhibit(&out, 1, 1, &rec));
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);
    CHECK(rec.observation_time_usec == 1200000ULL);
    /* Link loss has never been observed, so its record is absent. */

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 0,
                          PM_INHIBIT_ID_LINK_LOSS, 1210000ULL, &out);
    CHECK(ack_result(&out) == MAV_RESULT_ACCEPTED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);
}

/* ---- arming inside the window is refused, and the refusal carries why ---- */

/* Arming before the window closes is refused with the inhibited result, not
 * a bare unavailability, and the co-issued record names what is holding.
 * The hold is payload-level: the Mode that did not activate is held too. */
static void test_arming_during_window_refused_inhibited(void)
{
    struct pm_emit out;
    pm_setup_with_window(1000000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 1100000ULL, &out);
    payload_manager_tick(&pm, 1200000ULL, &out);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 20, 1300000ULL, &out);
    decode_operation_status(&out, &stage, &result);
    CHECK(stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(result == PAYLOAD_OPERATION_RESULT_INHIBITED);
    CHECK(result != PAYLOAD_OPERATION_RESULT_UNAVAILABLE);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 1);
    mavlink_payload_inhibit_t rec;
    CHECK(find_inhibit(&out, 1, 1, &rec));
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);

    /* The other Mode is held by the same window: one payload-level reason,
     * named beside its own refusal. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 21, 1400000ULL, &out);
    decode_operation_status(&out, &stage, &result);
    CHECK(stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(result == PAYLOAD_OPERATION_RESULT_INHIBITED);
    CHECK(find_inhibit(&out, 2, 1, &rec));
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);

    /* The window closes on the first tick strictly later than its end, and
     * arming becomes available again. */
    payload_manager_tick(&pm, 2100001ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 2);
    CHECK(find_inhibit(&out, 1, 1, &rec));
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_CLEAR);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 22, 2200000ULL, &out);
    decode_operation_status(&out, &stage, &result);
    CHECK(stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* A countdown reaching zero does not by itself clear the inhibition: at the
 * end instant the value reads exactly 0.0 beside an ACTIVE record and a
 * refused arm; only the close — a fresh report showing CLEAR — lets arming
 * through. */
static void test_zero_grants_nothing(void)
{
    struct pm_emit out;
    pm_setup_with_window(1000000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 1100000ULL, &out);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 1,
                          PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                          2100000ULL, &out);
    mavlink_payload_measurement_t m;
    CHECK(find_measurement(&out, 1, &m));
    CHECK(near(m.value, 0.0f));

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 20, 2100000ULL, &out);
    decode_operation_status(&out, &stage, &result);
    CHECK(stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(result == PAYLOAD_OPERATION_RESULT_INHIBITED);

    payload_manager_tick(&pm, 2100001ULL, &out);
    mavlink_payload_inhibit_t rec;
    CHECK(find_inhibit(&out, 1, 1, &rec));
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_CLEAR);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 21, 2100002ULL, &out);
    decode_operation_status(&out, &stage, &result);
    CHECK(stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* Only a current report showing CLEAR signals readiness. Every inhibit
 * report carries its observation time and validity, so the Client — not
 * only the Payload Manager — can age it: a stale ACTIVE reading holds, it
 * never decodes as ready. A rule keeps the record current, recovering the
 * CLEAR the Client missed. */
static void test_only_a_current_clear_report_signals_ready(void)
{
    struct pm_emit out;
    pm_setup_with_window(1000000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 1100000ULL, &out);
    payload_manager_tick(&pm, 1200000ULL, &out);

    /* The only record report this Client holds was observed at 1210000 and
     * is valid for its stated period. By its own numbers it is stale long
     * before 2800000 — stale and ACTIVE, so the Client holds; a stale or
     * lost report cannot falsely signal readiness. */
    mavlink_payload_inhibit_t opened;
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 1,
                          PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, 1210000ULL, &out);
    CHECK(find_inhibit(&out, 1, 1, &opened));
    CHECK(opened.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);
    CHECK(opened.observation_time_usec +
              (uint64_t)opened.valid_for_msec * 1000ULL < 2800000ULL);

    /* The window has passed on the clock, but the record only closes when
     * a tick can report it, and until then the arm is refused exactly as
     * the Client's last report says. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 20, 2800000ULL, &out);
    decode_operation_status(&out, &stage, &result);
    CHECK(stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(result == PAYLOAD_OPERATION_RESULT_INHIBITED);

    /* The Client installs an inhibit rule; the next scheduled copy is a
     * fresh observation showing CLEAR — the recovery of a report the
     * Client would have lost. */
    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 400000.0f,
                        0, 0, 2850000ULL, &out);
    CHECK(ack_result(&out) == MAV_RESULT_ACCEPTED);
    payload_manager_tick(&pm, 3250000ULL, &out);
    mavlink_payload_inhibit_t fresh_clear;
    CHECK(find_inhibit(&out, 1, 1, &fresh_clear));
    CHECK(fresh_clear.inhibit_state == PAYLOAD_INHIBIT_STATE_CLEAR);
    CHECK(fresh_clear.observation_time_usec == 3250000ULL);
    CHECK(fresh_clear.observation_time_usec +
              (uint64_t)fresh_clear.valid_for_msec * 1000ULL >= 3250000ULL);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 21, 3300000ULL, &out);
    decode_operation_status(&out, &stage, &result);
    CHECK(stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* ---- the bomb's countdown cases, handed over from the ESAD suite ----
 *
 * The ESAD-specific messages leave the connector, so the timing assertions
 * that proved the safe separation window on ESAD_STATE.arm_delay_remaining_s
 * move here rather than being repaired in place. The numbers are the legacy
 * timeline's, kept so the handover is checkable case by case: the store
 * separates ten seconds into the run and arming is not yet permitted for
 * thirty more, so the window ends at forty. What the old suite read as pin
 * removal, a countdown in seconds and a window opening on the timeline is
 * read here as the Activation opening the inhibit record and its linked
 * countdown measurement answered on a pull. */

/* Before the store separates nothing counts and no record exists: the old
 * suite proved this as pin present with the delay not counting. */
static void test_no_countdown_before_the_store_separates(void)
{
    struct pm_emit out;
    pm_setup();

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 0, 0, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 0,
                          PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                          5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 0);
}

/* The separation starts the countdown at the whole configured window: the old
 * suite read 30 at the pin pull, thirty seconds being the device's own
 * duration for the bomb. */
static void test_separation_starts_the_countdown_at_the_full_window(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 6000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 10000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 2);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 1,
                          PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                          10000000ULL, &out);
    mavlink_payload_measurement_t m;
    CHECK(find_measurement(&out, 1, &m));
    CHECK(m.measurement_kind == PAYLOAD_MEASUREMENT_KIND_DURATION_REMAINING_S);
    CHECK(near(m.value, 30.0f));
}

/* Half way through the window the countdown reads half the duration: the old
 * suite read 15 fifteen seconds after the pin pull. */
static void test_countdown_reads_half_the_window_half_way(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 6000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 10000000ULL, &out);
    payload_manager_tick(&pm, 10000001ULL, &out); /* the run ends on this tick */

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 1,
                          PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                          25000000ULL, &out);
    mavlink_payload_measurement_t m;
    CHECK(find_measurement(&out, 1, &m));
    CHECK(near(m.value, 15.0f));
}

/* One second before the window opens the countdown still reads a full second,
 * the record still holds, and arming is refused — the old suite's 39 999 ms
 * case, which proved the window was not yet open at the edge. */
static void test_countdown_holds_one_second_before_the_window_opens(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 6000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 10000000ULL, &out);
    payload_manager_tick(&pm, 10000001ULL, &out);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 1,
                          PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                          39000000ULL, &out);
    mavlink_payload_measurement_t m;
    CHECK(find_measurement(&out, 1, &m));
    CHECK(near(m.value, 1.0f));

    /* The other Mode is still held at the edge, refused with the reason. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 20, 39000000ULL, &out);
    decode_operation_status(&out, &stage, &result);
    CHECK(stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(result == PAYLOAD_OPERATION_RESULT_INHIBITED);
}

/* At the window's end the countdown reads zero and the record still holds:
 * zero grants nothing, so the window has not opened yet on the old suite's
 * own forty-second reading. */
static void test_window_not_open_at_the_end_instant_with_a_zero_countdown(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 6000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 10000000ULL, &out);
    payload_manager_tick(&pm, 10000001ULL, &out);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 1,
                          PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                          40000000ULL, &out);
    mavlink_payload_measurement_t m;
    CHECK(find_measurement(&out, 1, &m));
    CHECK(near(m.value, 0.0f));

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 1,
                          PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, 40000000ULL, &out);
    mavlink_payload_inhibit_t rec;
    CHECK(find_inhibit(&out, 1, 1, &rec));
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 20, 40000000ULL, &out);
    decode_operation_status(&out, &stage, &result);
    CHECK(stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(result == PAYLOAD_OPERATION_RESULT_INHIBITED);
}

/* Once the window has closed the countdown is spent and stays spent: nothing
 * is left to count, so a pull answers with no value at all, and arming goes
 * through — the old suite's stay-at-zero-after-the-window case together with
 * its arm-after-the-window acceptance. */
static void test_countdown_stays_spent_after_the_window_closes(void)
{
    struct pm_emit out;
    pm_setup();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 6000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 10000000ULL, &out);
    payload_manager_tick(&pm, 10000001ULL, &out);

    /* The close is a change report on the first tick strictly later. */
    payload_manager_tick(&pm, 40000001ULL, &out);
    mavlink_payload_inhibit_t rec;
    CHECK(find_inhibit(&out, 1, 1, &rec));
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_CLEAR);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 1,
                          PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                          100000000ULL, &out);
    CHECK(ack_result(&out) == MAV_RESULT_ACCEPTED);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) == 0);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 21, 100000002ULL, &out);
    decode_operation_status(&out, &stage, &result);
    CHECK(stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* ---- nothing ESAD-specific reaches the connector ---- */

/* The board transmits exactly what the core emits and adds nothing, so the
 * emit set of a full arm, fire and countdown cycle is what a capture of the
 * bench link holds. The ESAD-specific messages — ESAD_STATE out, ESAD_ARMING
 * in — are the legacy track below the connector and must not appear; every
 * message on the link is generic payload traffic. */
#define WIRE_LOG_MAX 96
static mavlink_message_t wire_log[WIRE_LOG_MAX];
static uint8_t wire_log_count;

static void wire_log_reset(void)
{
    wire_log_count = 0;
}

static void wire_log_add(const struct pm_emit *out)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (wire_log_count < WIRE_LOG_MAX) {
            wire_log[wire_log_count++] = out->msgs[i];
        } else {
            g_failures++;
            printf("FAIL: wire log overflow (%s:%d)\n", __FILE__, __LINE__);
        }
    }
}

static uint8_t wire_log_count_of(uint32_t msgid)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < wire_log_count; i++) {
        if (wire_log[i].msgid == msgid) {
            n++;
        }
    }
    return n;
}

/* The whole surface this manager is allowed to put on the connector: the
 * generic payload reports, the operation status that answers a request, the
 * command acknowledgement, the heartbeat and time synchronisation. */
static bool wire_message_is_generic(uint32_t msgid)
{
    switch (msgid) {
    case MAVLINK_MSG_ID_HEARTBEAT:
    case MAVLINK_MSG_ID_TIMESYNC:
    case MAVLINK_MSG_ID_COMMAND_ACK:
    case MAVLINK_MSG_ID_PAYLOAD_INFO:
    case MAVLINK_MSG_ID_PAYLOAD_STATE:
    case MAVLINK_MSG_ID_PAYLOAD_RESOURCE:
    case MAVLINK_MSG_ID_PAYLOAD_INHIBIT:
    case MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT:
    case MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS:
    case MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS:
        return true;
    default:
        return false;
    }
}

static bool wire_log_is_generic_only(void)
{
    for (uint8_t i = 0; i < wire_log_count; i++) {
        if (!wire_message_is_generic(wire_log[i].msgid)) {
            return false;
        }
    }
    return true;
}

static void test_full_cycle_carries_no_esad_traffic(void)
{
    struct pm_emit out;
    pm_setup();
    wire_log_reset();

    /* Arm, fire, and count the whole safe separation window down. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 1000000ULL, &out);
    wire_log_add(&out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 10000000ULL, &out);
    wire_log_add(&out);
    inject_set_interval(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, 5000000.0f,
                        0, PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING,
                        10000001ULL, &out);
    wire_log_add(&out);
    for (uint64_t t = 15000000ULL; t <= 45000000ULL; t += 5000000ULL) {
        payload_manager_tick(&pm, t, &out);
        wire_log_add(&out);
    }

    /* The cycle really happened on the generic axis and on the countdown: an
     * answer for the arm, the activation's EXECUTING answer, and the answer
     * when the run ends. */
    CHECK(wire_log_count > 0);
    CHECK(wire_log_count_of(MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 3);
    CHECK(wire_log_count_of(MAVLINK_MSG_ID_PAYLOAD_INHIBIT) >= 4);
    CHECK(wire_log_count_of(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT) >= 1);

    /* Nothing ESAD-specific, and nothing but generic payload traffic. */
    CHECK(wire_log_count_of(MAVLINK_MSG_ID_ESAD_STATE) == 0);
    CHECK(wire_log_count_of(MAVLINK_MSG_ID_ESAD_ARMING) == 0);
    CHECK(wire_log_is_generic_only());
}

/* ---- link loss is its own inhibit record ---- */

static void test_link_loss_raises_and_clears_its_own_inhibit(void)
{
    struct pm_emit out;
    pm_setup_with_window(1000000u);

    /* The board observes the bench link go down. */
    inject_link_observation(true, 1000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 2);
    mavlink_payload_inhibit_t rec;
    CHECK(find_inhibit(&out, 1, 2, &rec));
    CHECK(rec.inhibit_id == PM_INHIBIT_ID_LINK_LOSS);
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);
    CHECK(rec.inhibit_reason == PAYLOAD_INHIBIT_REASON_COMMUNICATION);
    CHECK(rec.measurement_id == 0); /* link loss runs no countdown */
    CHECK(rec.measurement_role == 0);
    CHECK(rec.payload_id == 11);
    CHECK(rec.time_basis == PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC);
    CHECK(rec.valid_for_msec == cfg_local.functions[0].valid_for_msec);

    /* A repeat observation of the state already recorded changes nothing
     * and emits nothing. */
    inject_link_observation(true, 1100000ULL, &out);
    CHECK(out.count == 0);

    /* Arming during the loss is refused as inhibited, and the co-issued
     * record names link loss. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 30, 1200000ULL, &out);
    decode_operation_status(&out, &stage, &result);
    CHECK(stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(result == PAYLOAD_OPERATION_RESULT_INHIBITED);
    CHECK(find_inhibit(&out, 1, 2, &rec));
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);

    /* The link returns: the record clears as a change, and arming gets
     * through. */
    inject_link_observation(false, 1300000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 2);
    CHECK(find_inhibit(&out, 1, 2, &rec));
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_CLEAR);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 31, 1400000ULL, &out);
    decode_operation_status(&out, &stage, &result);
    CHECK(stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* ---- the axes stay independent ---- */

/* An inhibited payload still reports its own state on the other axes: with
 * both inhibit records active, PAYLOAD_STATE keeps carrying availability,
 * health and data quality untouched, each Function its own ladder
 * position. */
static void test_inhibition_leaves_the_other_axes_alone(void)
{
    struct pm_emit out;
    pm_setup_with_window(1000000u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 10, 1000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 11, 1100000ULL, &out);
    inject_link_observation(true, 1200000ULL, &out);
    payload_manager_tick(&pm, 1300000ULL, &out); /* ends the run: completed */

    mavlink_payload_state_t st;
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 1, 0, 1400000ULL, &out);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
    CHECK(st.availability == PAYLOAD_AVAILABILITY_AVAILABLE);
    CHECK(st.health == PAYLOAD_HEALTH_NOMINAL);
    CHECK(st.data_quality == PAYLOAD_DATA_QUALITY_NOMINAL);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 2, 0, 1400000ULL, &out);
    CHECK(find_payload_state(&out, 2, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
    CHECK(st.availability == PAYLOAD_AVAILABILITY_AVAILABLE);
    CHECK(st.health == PAYLOAD_HEALTH_NOMINAL);

    /* Both holds report side by side with those untouched axes. */
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 1, 0, 1410000ULL, &out);
    mavlink_payload_inhibit_t rec;
    CHECK(find_inhibit(&out, 1, 1, &rec));
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);
    CHECK(find_inhibit(&out, 1, 2, &rec));
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);
}

int main(void)
{
    test_activation_opens_safe_separation_inhibit();
    test_window_duration_is_configuration_data();
    test_countdown_stays_quiet_without_a_rule();
    test_countdown_streams_once_a_rule_exists();
    test_request_message_pulls_a_fresh_countdown();
    test_request_message_pulls_inhibit_records();
    test_arming_during_window_refused_inhibited();
    test_zero_grants_nothing();
    test_only_a_current_clear_report_signals_ready();
    test_no_countdown_before_the_store_separates();
    test_separation_starts_the_countdown_at_the_full_window();
    test_countdown_reads_half_the_window_half_way();
    test_countdown_holds_one_second_before_the_window_opens();
    test_window_not_open_at_the_end_instant_with_a_zero_countdown();
    test_countdown_stays_spent_after_the_window_closes();
    test_full_cycle_carries_no_esad_traffic();
    test_link_loss_raises_and_clears_its_own_inhibit();
    test_inhibition_leaves_the_other_axes_alone();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d FAILURES\n", g_failures);
    return 1;
}
