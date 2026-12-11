/* Firearm and dropper land as data.
 *
 * The proof that the payload configuration table is genuinely data: the two
 * remaining simulated payload types are rows, not new protocol logic, driven
 * through the SAME seam the bomb uses. Configuration and an injected clock in,
 * an inbound operation request or report pull in, emitted messages out. Every
 * assertion is on what the core emits and on the state a client reads back,
 * never on internal fields or wire byte counts.
 *
 * The vocabulary is the glossary's: a Function, a Mode is a Function of its
 * own, an Activation spends a unit, and a Replenishment is shown only by a
 * PAYLOAD_RESOURCE report carrying a changed replenishment_epoch.
 */
#include "pm_test_helpers.h"

/* A mutable copy of the row under test, so a case can give the magazine an
 * item count that exercises a branch (a partial burst, an exact exhaustion)
 * without changing the production row. */
static struct pm_config cfg_local;

static void pm_setup(const struct pm_config *row)
{
    cfg_local = *row;
    payload_manager_init(&pm, &cfg_local);
}

/* ---- inbound injectors, same shape as the activation suite ---- */

/* ---- emit-collection readers ---- */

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

static bool label_is(const char *field, const char *want)
{
    return strncmp(field, want,
                   MAVLINK_MSG_PAYLOAD_INFO_FIELD_FUNCTION_LABEL_LEN) == 0;
}

static bool payload_label_is(const char *field, const char *want)
{
    return strncmp(field, want,
                   MAVLINK_MSG_PAYLOAD_INFO_FIELD_PAYLOAD_LABEL_LEN) == 0;
}

/* The capability set both Modes of the firearm and the dropper's release
 * advertise is the same set the bomb's command-detonate Function advertises:
 * arm, disarm, activate, deactivate, reset, self-test, resource, inhibit,
 * measurement — with no self-activating and no protective flag. */
#define BOMB_BASE_CAPABILITIES (pm_config_bomb.functions[0].capability_flags)

/* ============================ FIREARM ============================ */

/* Two Functions — semi-auto and full-auto — both cargo dispensing and
 * multiple-use, both advertising the bomb's capability set; and a payload
 * identity of its own. */
static void test_firearm_enumeration(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_firearm);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_INFO, 0, 0, 5000000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);
    mavlink_payload_info_t semi;
    mavlink_payload_info_t full;
    CHECK(find_payload_info(&out, 1, &semi));
    CHECK(find_payload_info(&out, 2, &full));

    /* Both cargo dispensing, both multiple-use. */
    CHECK(semi.function_type == PAYLOAD_FUNCTION_TYPE_CARGO_DISPENSING);
    CHECK(full.function_type == PAYLOAD_FUNCTION_TYPE_CARGO_DISPENSING);
    CHECK(semi.activation_pattern == PAYLOAD_ACTIVATION_PATTERN_MULTIPLE);
    CHECK(full.activation_pattern == PAYLOAD_ACTIVATION_PATTERN_MULTIPLE);

    /* Both advertise the same capability set as the bomb's Functions, and
     * each other: the same flags, no self-activating, no protective. */
    CHECK(semi.capability_flags == BOMB_BASE_CAPABILITIES);
    CHECK(full.capability_flags == BOMB_BASE_CAPABILITIES);

    CHECK(label_is(semi.function_label, "semi-auto"));
    CHECK(label_is(full.function_label, "full-auto"));

    /* A log says which payload produced it: the firearm's own identity. */
    CHECK(semi.payload_id == 10 && full.payload_id == 10);
    CHECK(payload_label_is(semi.payload_label, "firearm"));
    CHECK(semi.payload_id != pm_config_bomb.payload_id);
    CHECK(semi.payload_id != pm_config_dropper.payload_id);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS, 0, 0, 5100000ULL, &out);
    mavlink_payload_catalogue_status_t cs;
    memset(&cs, 0, sizeof(cs));
    const mavlink_message_t *csm =
        emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS);
    if (csm != NULL) {
        mavlink_msg_payload_catalogue_status_decode(csm, &cs);
    }
    CHECK(cs.payload_count == 1);
    CHECK(cs.function_count == 2);
}

/* Arming is per Function: arming one Mode does not arm the other. */
static void test_firearm_arming_is_per_function(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_firearm);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 101, 40, 2000000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);

    /* Nothing fans out: the other Mode is untouched, so its state is read by
     * pulling it rather than assuming it was reported. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_STATE) == 1);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 2, 0, 2000100ULL, &out);
    CHECK(find_payload_state(&out, 2, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
}

/* A burst spends N in one Activation and one control action, and the
 * multiple-use Function stays usable after a spend: it returns to armed, not
 * completed, because the magazine still has rounds. */
static void test_firearm_burst_spends_one_activation_one_action(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_firearm);
    cfg_local.resource_capacity = 30;
    payload_manager_init(&pm, &cfg_local);

    /* Arm both Modes before any Activation, so no separation window is open. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 111, 40, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 112, 40, 2000100ULL, &out);

    /* Full-auto: one request, one pool report, the magazine down by a burst. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 2, 113, 40, 2100000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 113, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    mavlink_payload_resource_t r;
    CHECK(find_payload_resource(&out, 2, &r));
    CHECK(r.remaining_count == 30 - cfg_local.functions[1].burst_size);

    /* The run ends on the next tick back to ARMED, not COMPLETED: this is the
     * multiple-use path the single-use bomb never exercised. */
    payload_manager_tick(&pm, 2200000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 2, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);

    /* Semi-auto spends exactly one round in its own Activation. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 114, 40, 2300000ULL, &out);
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.remaining_count == 30 - cfg_local.functions[1].burst_size - 1);
    payload_manager_tick(&pm, 2400000ULL, &out);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
}

/* A burst against a partially-filled magazine spends what is left — not the
 * full burst, not a refusal — and the Function completes as the last rounds
 * leave. The chosen reading is: spend what is left. */
static void test_firearm_partial_magazine_spends_what_is_left(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_firearm);
    cfg_local.resource_capacity = 2; /* below the full-auto burst */
    payload_manager_init(&pm, &cfg_local);
    uint32_t burst = pm_config_firearm.functions[1].burst_size;
    CHECK(burst > 2); /* so the magazine is genuinely short of a burst */

    inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 121, 40, 2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 2, 122, 40, 2100000ULL, &out);

    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 122, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_EXECUTING);
    mavlink_payload_resource_t r;
    CHECK(find_payload_resource(&out, 2, &r));
    /* Spends the 2 rounds present, not a refusal and not a phantom full burst:
     * the count lands at zero. */
    CHECK(r.remaining_count == 0);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_EXHAUSTED);

    payload_manager_tick(&pm, 2200000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 2, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
}

/* Exhaustion and Replenishment behave as the bomb's pool already does, with no
 * new state machine: an empty magazine completes, an over-full activation is
 * refused wrong-state, and only a changed replenishment epoch refills it. */
static void test_firearm_exhaustion_and_replenishment(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_firearm);
    cfg_local.resource_capacity = 10; /* exactly two full-auto bursts */
    payload_manager_init(&pm, &cfg_local);
    uint32_t burst = pm_config_firearm.functions[1].burst_size;

    inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 131, 40, 2000000ULL, &out);

    /* First burst: still rounds left, back to armed. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 2, 132, 40, 2100000ULL, &out);
    payload_manager_tick(&pm, 2200000ULL, &out);
    mavlink_payload_resource_t r;
    {
        struct pm_emit po;
        inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 2, 0, 2250000ULL, &po);
        CHECK(find_payload_resource(&po, 2, &r));
        CHECK(r.remaining_count == 10 - burst);
    }

    /* Second burst: the magazine is emptied, the Function completes. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 2, 133, 40, 2300000ULL, &out);
    payload_manager_tick(&pm, 2400000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 2, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);

    {
        struct pm_emit po;
        inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 2, 0, 2450000ULL, &po);
        CHECK(find_payload_resource(&po, 2, &r));
        CHECK(r.remaining_count == 0);
        CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_EXHAUSTED);
    }

    /* An activation against the completed, spent Function is refused
     * wrong-state, naming exhaustion — the same shape as the bomb. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 2, 134, 40, 2500000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 134, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_WRONG_STATE);

    /* Replenishment: a changed replenishment epoch refills the magazine and
     * lifts the completed Function out of completion. */
    cfg_local.resource_replenishment_epoch = 2;
    payload_manager_tick(&pm, 2600000ULL, &out);
    {
        struct pm_emit po;
        inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 2, 0, 2650000ULL, &po);
        CHECK(find_payload_resource(&po, 2, &r));
        CHECK(r.remaining_count == 10);
        CHECK(r.replenishment_epoch == 2);
    }
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_STATE, 2, 0, 2700000ULL, &out);
    CHECK(find_payload_state(&out, 2, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
}

/* ============================ DROPPER ============================ */

/* Three Functions — the multiple-use cargo release, the continuous marker
 * light the dropper row carries for ticket 09, and the indefinitely
 * repeatable grab hook ticket 10 adds — with their own item count and a
 * payload identity distinct from the bomb and the firearm. The release
 * Function's captured semantics are unchanged; the pattern-carrying extra
 * Functions are what moves the two counts below, first from 1 to 2 and now
 * from 2 to 3. */
static void test_dropper_enumeration(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_dropper);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_INFO, 0, 0, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 3);
    mavlink_payload_info_t rel;
    mavlink_payload_info_t marker;
    CHECK(find_payload_info(&out, 1, &rel));
    CHECK(find_payload_info(&out, 2, &marker));
    CHECK(rel.function_type == PAYLOAD_FUNCTION_TYPE_CARGO_RELEASE);
    CHECK(rel.activation_pattern == PAYLOAD_ACTIVATION_PATTERN_MULTIPLE);
    CHECK(rel.capability_flags == BOMB_BASE_CAPABILITIES);
    CHECK(label_is(rel.function_label, "release"));
    /* The marker light is the row's continuous Function and draws no unit,
     * which is why it is the one Function here that does not advertise the
     * resource capability. */
    CHECK(marker.activation_pattern == PAYLOAD_ACTIVATION_PATTERN_CONTINUOUS);
    CHECK((marker.capability_flags & PAYLOAD_CAPABILITY_FLAGS_RESOURCE) == 0);
    CHECK(rel.payload_id == 12);
    CHECK(payload_label_is(rel.payload_label, "dropper"));
    CHECK(rel.payload_id != pm_config_bomb.payload_id);
    CHECK(rel.payload_id != pm_config_firearm.payload_id);

    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS, 0, 0, 5100000ULL, &out);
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

/* Multiple-use: the dropper does not complete after the first release, only
 * when its items run out, then replenishes on a changed epoch. */
static void test_dropper_multiple_use_exhaustion_replenishment(void)
{
    struct pm_emit out;
    pm_setup(&pm_config_dropper);
    cfg_local.resource_capacity = 2; /* two releases */
    payload_manager_init(&pm, &cfg_local);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 201, 41, 2000000ULL, &out);

    /* First release: one item spent, still usable — armed, not completed. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 202, 41, 2100000ULL, &out);
    mavlink_payload_resource_t r;
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.remaining_count == 1);
    payload_manager_tick(&pm, 2200000ULL, &out);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);

    /* Second release: the last item, the dropper completes. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 203, 41, 2300000ULL, &out);
    payload_manager_tick(&pm, 2400000ULL, &out);
    CHECK(find_payload_state(&out, 1, &st));
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_COMPLETED);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 1, 0, 2450000ULL, &out);
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.remaining_count == 0);
    CHECK(r.resource_state == PAYLOAD_RESOURCE_STATE_EXHAUSTED);

    /* A third release is refused wrong-state. */
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 204, 41, 2500000ULL, &out);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 204, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_WRONG_STATE);

    /* Replenishment by a changed epoch refills and lifts completion. */
    cfg_local.resource_replenishment_epoch = 2;
    payload_manager_tick(&pm, 2600000ULL, &out);
    inject_request_report(MAVLINK_MSG_ID_PAYLOAD_RESOURCE, 1, 0, 2650000ULL, &out);
    CHECK(find_payload_resource(&out, 1, &r));
    CHECK(r.remaining_count == 2);
    CHECK(r.replenishment_epoch == 2);
}

int main(void)
{
    test_firearm_enumeration();
    test_firearm_arming_is_per_function();
    test_firearm_burst_spends_one_activation_one_action();
    test_firearm_partial_magazine_spends_what_is_left();
    test_firearm_exhaustion_and_replenishment();
    test_dropper_enumeration();
    test_dropper_multiple_use_exhaustion_replenishment();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
