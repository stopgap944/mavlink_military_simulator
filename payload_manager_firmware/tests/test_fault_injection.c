#include "pm_test_helpers.h"

/* Fault injection, proven through the one seam: configuration and an injected
 * clock in, messages out. The simulated payload misbehaves on a timer the
 * configuration seeds, so a surprising bench run replays exactly, in two
 * classes — a fault that clears itself, and a Fail-safe that holds until the
 * payload is restarted.
 *
 * Every assertion is on what the core emits: the state report's health and
 * availability axes, the inhibit record, and the result a refused operation
 * names. Nothing reaches inside the fault timer. */

/* Bench timings for the fault timer: a gap bounded enough that the walk below
 * always lands a strike, and a hold that divides the walk's step so the clear
 * time is exact whatever the seed drew. */
#define TEST_GAP_MIN_USEC   200000ULL
#define TEST_GAP_MAX_USEC   600000ULL
#define TEST_CLEAR_HOLD_USEC 400000ULL
#define TEST_STEP_USEC      100000ULL
#define TEST_FIRST_TICK_USEC 1000000ULL

static struct payload_manager pm;
static struct pm_emit out;
static struct pm_config cfg_local;

/* Non-volatile storage that outlives every simulated boot, the way the
 * settings partition outlives a power cycle: a Fail-safe is cleared by a real
 * device reboot, which is what this shim lets the test perform. */
static uint64_t stored_instance_epoch;

static bool shim_persist_instance_epoch(uint64_t epoch)
{
    stored_instance_epoch = epoch;
    return true;
}

static void fault_configure(uint8_t profile, uint32_t seed)
{
    cfg_local = pm_config_bomb;
    cfg_local.fault_profile = profile;
    cfg_local.fault_seed = seed;
    cfg_local.fault_gap_min_usec = (uint32_t)TEST_GAP_MIN_USEC;
    cfg_local.fault_gap_max_usec = (uint32_t)TEST_GAP_MAX_USEC;
    cfg_local.fault_clear_hold_usec = (uint32_t)TEST_CLEAR_HOLD_USEC;
    /* No Safe separation window here: these cases are about the fault axes,
     * not the arm delay. The scaling cases give the window back. */
    cfg_local.safe_separation_duration_usec = 0;
    cfg_local.persisted_instance_epoch = stored_instance_epoch;
    cfg_local.persist_instance_epoch = shim_persist_instance_epoch;
}

static void fault_boot(uint8_t profile, uint32_t seed)
{
    fault_configure(profile, seed);
    payload_manager_init(&pm, &cfg_local);
}



/* The first state report for one Function in the collected emit. */
static mavlink_payload_state_t first_state_for(uint16_t function_id)
{
    mavlink_payload_state_t st;
    memset(&st, 0, sizeof(st));
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_msg_payload_state_decode(&out.msgs[i], &st);
        if (st.function_id == function_id) {
            return st;
        }
    }
    return st;
}

/* The fault's inhibit record in the collected emit, if it filed one. */
static bool emit_fault_record(mavlink_payload_inhibit_t *rec)
{
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_INHIBIT) {
            continue;
        }
        mavlink_payload_inhibit_t r;
        mavlink_msg_payload_inhibit_decode(&out.msgs[i], &r);
        if (r.inhibit_id == PM_INHIBIT_ID_FAULT) {
            *rec = r;
            return true;
        }
    }
    return false;
}

static bool fault_record_is_clear(const mavlink_payload_inhibit_t *rec)
{
    return rec->inhibit_state == PAYLOAD_INHIBIT_STATE_CLEAR;
}

/* Steps the injected clock, one tick at a time and nothing else, until the
 * emit carries a fault record whose clear-or-hold state is the one asked for.
 * Returns that tick, or 0 if the bound ran out; the emit of that tick is left
 * in out for the caller to read. */
static uint64_t walk_until_fault_record(uint64_t from_usec, bool want_clear,
                                        uint64_t limit_usec)
{
    for (uint64_t t = from_usec; t <= limit_usec; t += TEST_STEP_USEC) {
        payload_manager_tick(&pm, t, &out);
        mavlink_payload_inhibit_t rec;
        if (emit_fault_record(&rec) && fault_record_is_clear(&rec) == want_clear) {
            return t;
        }
    }
    return 0;
}

/* An operation request addressed at one Function, answered as the other
 * suites answer it. */

static mavlink_payload_operation_status_t first_operation_status(void)
{
    mavlink_payload_operation_status_t s;
    memset(&s, 0, sizeof(s));
    const mavlink_message_t *m = emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS);
    if (m != NULL) {
        mavlink_msg_payload_operation_status_decode(m, &s);
    }
    return s;
}

static mavlink_payload_inhibit_t first_fault_record(void)
{
    mavlink_payload_inhibit_t rec;
    memset(&rec, 0, sizeof(rec));
    (void)emit_fault_record(&rec);
    return rec;
}

static void inject_request_message(uint32_t message_id, uint64_t now_usec)
{
    inject_command_long(MAV_CMD_REQUEST_MESSAGE, (float)message_id, 0.0f, 0.0f,
                        now_usec, &out);
}

/* A fault landing while the other records are quiet still refuses with a
 * reason: the status names the inhibited result and the fault's own record is
 * filed beside it, so a Client is never told "unavailable" bare. */
static void test_fail_safe_holds_until_restart_and_refuses_operations(void)
{
    stored_instance_epoch = 0;
    fault_boot(PM_FAULT_PROFILE_FAIL_SAFE, 777u);

    uint64_t landed_at = walk_until_fault_record(TEST_FIRST_TICK_USEC, false,
                                                 TEST_FIRST_TICK_USEC +
                                                     TEST_GAP_MAX_USEC +
                                                     TEST_STEP_USEC);
    CHECK(landed_at != 0);

    mavlink_payload_state_t st = first_state_for(2);
    CHECK(st.function_id == 2);
    CHECK(st.health == PAYLOAD_HEALTH_FAULT);
    CHECK(st.availability == PAYLOAD_AVAILABILITY_UNAVAILABLE);
    mavlink_payload_inhibit_t rec = first_fault_record();
    CHECK(rec.inhibit_id == PM_INHIBIT_ID_FAULT);
    /* FAULT rather than ACTIVE: this record will not clear on a timer. */
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_FAULT);
    CHECK(rec.inhibit_reason == PAYLOAD_INHIBIT_REASON_HEALTH);

    /* The reboot the Fail-safe needs is the board's to perform: it asks. */
    CHECK(payload_manager_needs_restart(&pm));

    /* Every generic operation is refused while it holds, each naming the
     * inhibited result beside the record that is holding. */
    const uint8_t refused[] = {
        PAYLOAD_OPERATION_ARM,        PAYLOAD_OPERATION_DISARM,
        PAYLOAD_OPERATION_ACTIVATE,   PAYLOAD_OPERATION_DEACTIVATE,
        PAYLOAD_OPERATION_RESET,      PAYLOAD_OPERATION_RUN_SELF_TEST,
    };
    bool all_refused = true;
    bool all_name_the_record = true;
    for (unsigned int i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        inject_operation_request(refused[i], 1, 100u + i, 1,
                             landed_at + 10000ULL * (i + 1u), &out);
        mavlink_payload_operation_status_t s = first_operation_status();
        if (s.stage != PAYLOAD_OPERATION_STAGE_REJECTED ||
            s.result != PAYLOAD_OPERATION_RESULT_INHIBITED) {
            all_refused = false;
        }
        if (emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) != 1 ||
            first_fault_record().inhibit_state != PAYLOAD_INHIBIT_STATE_FAULT) {
            all_name_the_record = false;
        }
    }
    CHECK(all_refused);
    CHECK(all_name_the_record);

    /* Refusing did nothing to it: no operation commands a Fail-safe out, and
     * the reboot is still owed. */
    inject_request_message(MAVLINK_MSG_ID_PAYLOAD_STATE, landed_at + 700000ULL);
    mavlink_payload_state_t held = first_state_for(1);
    CHECK(held.health == PAYLOAD_HEALTH_FAULT);
    CHECK(held.availability == PAYLOAD_AVAILABILITY_UNAVAILABLE);
    CHECK(payload_manager_needs_restart(&pm));

    /* The real device reboot from the restart ticket is what clears it: the
     * board re-initialises the core, the manager epoch moves on, and the fresh
     * Instance reads nominal and takes an arm again. */
    fault_boot(PM_FAULT_PROFILE_FAIL_SAFE, 777u);
    CHECK(!payload_manager_needs_restart(&pm));
    inject_request_message(MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS, 1500000ULL);
    mavlink_payload_catalogue_status_t cs;
    mavlink_msg_payload_catalogue_status_decode(
        emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS), &cs);
    CHECK(cs.manager_epoch == 2);

    inject_request_message(MAVLINK_MSG_ID_PAYLOAD_STATE, 1520000ULL);
    mavlink_payload_state_t rebooted = first_state_for(1);
    CHECK(rebooted.health == PAYLOAD_HEALTH_NOMINAL);
    CHECK(rebooted.availability == PAYLOAD_AVAILABILITY_AVAILABLE);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 200, 1,
                             1540000ULL, &out);
    CHECK(first_operation_status().result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* The probe is unaffected by the fault gate: step 6 of the Processing Order
 * refuses operation `NONE` with `UNSUPPORTED` before the fault and inhibition
 * checks of step 13 are reached, so it answers the same under a Fail-safe as it
 * does in service, and never names the inhibited result. */
static void test_probe_is_unaffected_by_a_fail_safe(void)
{
    stored_instance_epoch = 0;
    fault_boot(PM_FAULT_PROFILE_FAIL_SAFE, 4242u);

    uint64_t landed_at = walk_until_fault_record(TEST_FIRST_TICK_USEC, false,
                                                 TEST_FIRST_TICK_USEC +
                                                     TEST_GAP_MAX_USEC +
                                                     TEST_STEP_USEC);
    CHECK(landed_at != 0);

    /* An arm really is refused here, so the fault gate is up when the probe
     * lands — the probe is refused by step 6 before that gate can speak, so it
     * reads the same refusal as in service and not the inhibited one. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 400, 1,
                             landed_at + 5000ULL, &out);
    CHECK(first_operation_status().result == PAYLOAD_OPERATION_RESULT_INHIBITED);

    inject_operation_request(PAYLOAD_OPERATION_NONE, 1, 401, 1,
                             landed_at + 10000ULL, &out);
    mavlink_payload_operation_status_t s = first_operation_status();
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_REJECTED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_UNSUPPORTED);
    CHECK(s.current_instance_epoch == pm.instance_epoch);
    /* The probe only reads: no record rides beside it, and the Fail-safe and
     * its restart demand are untouched. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);
    CHECK(payload_manager_needs_restart(&pm));
}

/* A self-clearing fault lands on the seeded timer, holds for its configured
 * time across all three axes at once, then expires on its own timer with no
 * client action, and the payload takes an arm again by itself. */
static void test_self_clearing_fault_expires_and_returns_to_service(void)
{
    stored_instance_epoch = 0;
    fault_boot(PM_FAULT_PROFILE_SELF_CLEARING, 12345u);

    uint64_t raised_at = walk_until_fault_record(TEST_FIRST_TICK_USEC, false,
                                                 TEST_FIRST_TICK_USEC +
                                                     TEST_GAP_MAX_USEC +
                                                     TEST_STEP_USEC);
    CHECK(raised_at != 0);
    /* The strike is inside the configured gap, so the seed chose a delay
     * within the range rather than a constant one. */
    CHECK(raised_at - TEST_FIRST_TICK_USEC >= TEST_GAP_MIN_USEC);
    CHECK(raised_at - TEST_FIRST_TICK_USEC <= TEST_GAP_MAX_USEC + TEST_STEP_USEC);

    /* The three axes move together: health, availability and the record. */
    mavlink_payload_state_t st = first_state_for(1);
    CHECK(st.function_id == 1);
    CHECK(st.health == PAYLOAD_HEALTH_DEGRADED);
    CHECK(st.availability == PAYLOAD_AVAILABILITY_UNAVAILABLE);
    CHECK(st.activation_state == PAYLOAD_ACTIVATION_STATE_DISARMED);
    mavlink_payload_inhibit_t rec = first_fault_record();
    CHECK(rec.inhibit_id == PM_INHIBIT_ID_FAULT);
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);
    CHECK(rec.inhibit_reason == PAYLOAD_INHIBIT_REASON_HEALTH);
    CHECK(rec.measurement_id == 0); /* a fault has nothing to count down to */

    /* It expires on its own timer — only ticks were injected, no request —
     * and holds for exactly the configured time. */
    uint64_t cleared_at = walk_until_fault_record(raised_at + TEST_STEP_USEC, true,
                                                  raised_at + TEST_CLEAR_HOLD_USEC +
                                                      TEST_STEP_USEC);
    CHECK(cleared_at - raised_at == TEST_CLEAR_HOLD_USEC);

    mavlink_payload_state_t back = first_state_for(1);
    CHECK(back.health == PAYLOAD_HEALTH_NOMINAL);
    CHECK(back.availability == PAYLOAD_AVAILABILITY_AVAILABLE);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 2);

    /* Back in service: the payload takes an arm again with nothing done to it. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 21, 1,
                             cleared_at + TEST_STEP_USEC, &out);
    CHECK(first_operation_status().result == PAYLOAD_OPERATION_RESULT_SUCCESS);
}

/* The scripted-run mode the configuration option selects restarts the
 * device-side Instance instead of the device, so a run keeps its log and its
 * rules — and that restart clears the Fail-safe too: the demand goes, the axes
 * read nominal again, and the fault's record is reset with the Instance the way
 * the other two records are. */
static void test_instance_only_restart_clears_the_fail_safe_and_its_demand(void)
{
    stored_instance_epoch = 0;
    fault_boot(PM_FAULT_PROFILE_FAIL_SAFE, 4242u);

    uint64_t landed_at = walk_until_fault_record(TEST_FIRST_TICK_USEC, false,
                                                 TEST_FIRST_TICK_USEC +
                                                     TEST_GAP_MAX_USEC +
                                                     TEST_STEP_USEC);
    CHECK(landed_at != 0);
    CHECK(payload_manager_needs_restart(&pm));

    payload_manager_restart_instance(&pm, landed_at + 20000ULL, &out);
    CHECK(out.count == 0); /* startup reports stay the renewal duty's */
    CHECK(!payload_manager_needs_restart(&pm));

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 300, 1,
                             landed_at + 30000ULL, &out);
    CHECK(first_operation_status().result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    mavlink_payload_state_t st = first_state_for(1);
    CHECK(st.health == PAYLOAD_HEALTH_NOMINAL);
    CHECK(st.availability == PAYLOAD_AVAILABILITY_AVAILABLE);
    CHECK(st.instance_epoch == 2);

    /* The fault's record belongs to the Instance that raised it: a pull on the
     * new one says nothing about it. */
    inject_request_message(MAVLINK_MSG_ID_PAYLOAD_INHIBIT, landed_at + 40000ULL);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 0);
}

/* The countdown the Client pulls, in the seconds the measurement carries: what
 * the arm delay looks like from the bench, which is what the factor scales. */
static float pull_countdown_seconds(uint64_t now_usec)
{
    inject_request_message(MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT, now_usec);
    const mavlink_message_t *m = emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT);
    if (m == NULL) {
        return -1.0f;
    }
    mavlink_payload_measurement_t ms;
    mavlink_msg_payload_measurement_decode(m, &ms);
    return ms.value;
}

/* Pulls one named inhibit record the way a Client does — REQUEST_MESSAGE with
 * the record selector at parameter 4 — and hands back what the manager
 * answered, so a check reads the record rather than the tick's emit. */
static bool pull_inhibit_record(uint16_t inhibit_id, uint64_t now_usec,
                                mavlink_payload_inhibit_t *rec)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm.cfg->system_id, pm.cfg->component_id,
                                  MAV_CMD_REQUEST_MESSAGE, 0,
                                  (float)MAVLINK_MSG_ID_PAYLOAD_INHIBIT,
                                  0.0f, 0.0f, (float)inhibit_id,
                                  0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, &out);
    memset(rec, 0, sizeof(*rec));
    for (uint8_t i = 0; i < out.count; i++) {
        if (out.msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_INHIBIT) {
            continue;
        }
        mavlink_payload_inhibit_t r;
        mavlink_msg_payload_inhibit_decode(&out.msgs[i], &r);
        if (r.inhibit_id == inhibit_id) {
            *rec = r;
            return true;
        }
    }
    return false;
}

/* One bench factor on the device-truth waits — the arm delay, which is this
 * payload's Safe separation timer — so a fault-and-rearm cycle is not thirty
 * seconds of waiting. One shows the truth; a table that never set the field is
 * read as one, so it still shows the truth. */
static void test_time_scale_one_shows_the_truth_and_a_smaller_factor_shrinks_it(void)
{
    const uint32_t truth_window_usec = 30000000u;

    /* The factor the payload table carries is one: nothing is compressed, and
     * the countdown leaves the seam as the device data says. */
    CHECK(pm_config_bomb.bench_time_scale == 1.0f);
    stored_instance_epoch = 0;
    fault_configure(PM_FAULT_PROFILE_OFF, 0u);
    cfg_local.safe_separation_duration_usec = truth_window_usec;
    payload_manager_init(&pm, &cfg_local);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 400, 1,
                             2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 401, 1,
                             2100000ULL, &out);
    CHECK(pull_countdown_seconds(2100000ULL) == 30.0f);

    /* A table that never heard of the factor is read as one, not as "no arm
     * delay at all", so an untouched configuration still shows the truth. */
    fault_configure(PM_FAULT_PROFILE_OFF, 0u);
    cfg_local.safe_separation_duration_usec = truth_window_usec;
    cfg_local.bench_time_scale = 0.0f;
    payload_manager_init(&pm, &cfg_local);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 410, 1,
                             2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 411, 1,
                             2100000ULL, &out);
    CHECK(pull_countdown_seconds(2100000ULL) == 30.0f);

    /* A thirty-seconds-per-cycle bench run divides the wait by the factor
     * instead of waiting for the device. */
    const float by = 32.0f;
    const uint64_t scaled_window_usec = truth_window_usec / (uint64_t)by;
    fault_configure(PM_FAULT_PROFILE_OFF, 0u);
    cfg_local.safe_separation_duration_usec = truth_window_usec;
    cfg_local.bench_time_scale = 1.0f / by;
    payload_manager_init(&pm, &cfg_local);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 420, 1,
                             2000000ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 421, 1,
                             2100000ULL, &out);
    CHECK(pull_countdown_seconds(2100000ULL) ==
          (float)scaled_window_usec / 1000000.0f);
    /* Still held through the scaled end instant, closed one tick later — the
     * factor moves the window, it does not skip the guard rail that a zero
     * reading grants nothing. */
    uint64_t scaled_end = 2100000ULL + scaled_window_usec;
    payload_manager_tick(&pm, scaled_end, &out);
    mavlink_payload_inhibit_t at_end;
    CHECK(pull_inhibit_record(PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, scaled_end, &at_end));
    CHECK(at_end.inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);

    payload_manager_tick(&pm, scaled_end + 1ULL, &out);
    /* The close was announced on that tick, as any change is: a CLEAR report
     * for the record, one per Function advertising the capability. Read the
     * tick's emit before the pull that re-reads the record. */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 2);
    mavlink_payload_inhibit_t closed;
    CHECK(pull_inhibit_record(PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, scaled_end + 1ULL,
                              &closed));
    CHECK(closed.inhibit_state == PAYLOAD_INHIBIT_STATE_CLEAR);
}

/* One log, both classes: the self-clearing fault lands and expires, the Client
 * arms again, and the next strike is a Fail-safe that holds. */
static void test_both_fault_classes_in_one_log(void)
{
    stored_instance_epoch = 0;
    fault_boot(PM_FAULT_PROFILE_BOTH_IN_ONE_LOG, 20261202u);

    uint64_t first_at = walk_until_fault_record(TEST_FIRST_TICK_USEC, false,
                                                TEST_FIRST_TICK_USEC +
                                                    TEST_GAP_MAX_USEC +
                                                    TEST_STEP_USEC);
    CHECK(first_at != 0);
    CHECK(first_fault_record().inhibit_state == PAYLOAD_INHIBIT_STATE_ACTIVE);
    CHECK(first_state_for(1).health == PAYLOAD_HEALTH_DEGRADED);

    uint64_t first_cleared_at = walk_until_fault_record(first_at + TEST_STEP_USEC,
                                                        true,
                                                        first_at +
                                                            TEST_CLEAR_HOLD_USEC +
                                                            TEST_STEP_USEC);
    CHECK(first_cleared_at - first_at == TEST_CLEAR_HOLD_USEC);

    /* The Client recovers from the first one inside the same log. */
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 500, 1,
                             first_cleared_at + TEST_STEP_USEC, &out);
    CHECK(first_operation_status().result == PAYLOAD_OPERATION_RESULT_SUCCESS);

    /* The next strike is the Fail-safe, and it holds. */
    uint64_t second_at = walk_until_fault_record(first_cleared_at + 2ULL * TEST_STEP_USEC,
                                                 false,
                                                 first_cleared_at +
                                                     TEST_GAP_MAX_USEC +
                                                     10ULL * TEST_STEP_USEC);
    CHECK(second_at != 0);
    CHECK(first_fault_record().inhibit_state == PAYLOAD_INHIBIT_STATE_FAULT);
    mavlink_payload_state_t held = first_state_for(1);
    CHECK(held.health == PAYLOAD_HEALTH_FAULT);
    /* A Fail-safe is not a lifecycle state of its own: the Function stays where
     * its own ladder left it and simply refuses. */
    CHECK(held.activation_state == PAYLOAD_ACTIVATION_STATE_ARMED);
    CHECK(payload_manager_needs_restart(&pm));

    /* It holds through time the self-clearing fault would have survived, and
     * the next operation is still refused with the reason. */
    uint64_t much_later = second_at + 3ULL * TEST_CLEAR_HOLD_USEC;
    for (uint64_t t = second_at + TEST_STEP_USEC; t <= much_later;
         t += TEST_STEP_USEC) {
        payload_manager_tick(&pm, t, &out);
    }
    CHECK(payload_manager_needs_restart(&pm));
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 510, 1,
                             much_later + 1000ULL, &out);
    CHECK(first_operation_status().result == PAYLOAD_OPERATION_RESULT_INHIBITED);
}


static void inject_set_interval_rule(uint32_t message_id, float interval_usec,
                                     uint64_t now_usec)
{
    inject_set_interval(message_id, interval_usec, 0, 0, now_usec, &out);
}

/* ---- Replayability ----
 *
 * The claim a surprising bench run can be replayed exactly rests on this: the
 * same seed, the same injected clock sequence and the same inbound traffic
 * emit the same messages. One scripted session, captured message for message,
 * run twice and compared. */
#define REPLAY_LOG_MAX 400

struct replay_log {
    mavlink_message_t msgs[REPLAY_LOG_MAX];
    unsigned count;
    bool overflowed;
};

static struct replay_log log_a;
static struct replay_log log_b;
static struct replay_log log_c;

static void replay_capture(struct replay_log *log)
{
    for (uint8_t i = 0; i < out.count; i++) {
        if (log->count == REPLAY_LOG_MAX) {
            log->overflowed = true;
            return;
        }
        log->msgs[log->count++] = out.msgs[i];
    }
}

/* The scripted session: one clock sequence, one client, nothing random left to
 * the runtime. */
static void run_replay_session(struct replay_log *log, uint8_t profile,
                               uint32_t seed)
{
    memset(log, 0, sizeof(*log));
    stored_instance_epoch = 0;
    fault_boot(profile, seed);

    for (unsigned int step = 0; step < 40u; step++) {
        uint64_t t = TEST_FIRST_TICK_USEC + (uint64_t)step * TEST_STEP_USEC;

        payload_manager_tick(&pm, t, &out);
        replay_capture(log);

        switch (step) {
        case 2:
            inject_set_interval_rule(MAVLINK_MSG_ID_PAYLOAD_STATE, 200000.0f, t);
            replay_capture(log);
            break;
        case 5:
            inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 11, 1,
                             t, &out);
            replay_capture(log);
            break;
        case 8:
            payload_manager_report_link(&pm, true, t, &out);
            replay_capture(log);
            break;
        case 11:
            inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 12, 1,
                             t, &out);
            replay_capture(log);
            break;
        case 14:
            payload_manager_report_link(&pm, false, t, &out);
            replay_capture(log);
            break;
        case 17:
            inject_request_message(MAVLINK_MSG_ID_PAYLOAD_STATE, t);
            replay_capture(log);
            break;
        case 21:
            inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 13, 1,
                             t, &out);
            replay_capture(log);
            break;
        default:
            break;
        }
    }
}

/* Same messages, in the same order, each carrying the same fields. Compared on
 * message content — kind and payload — not on the whole frame: the library
 * counts packet sequence numbers per channel for the life of the process, so
 * the counter keeps running across a restart and says where the frame sat in
 * the log rather than what the Payload Manager decided to emit. The checksum is
 * derived from the content, so equal payloads mean equal frames apart from it. */
static bool replay_logs_equal(const struct replay_log *a, const struct replay_log *b)
{
    if (a->count != b->count || a->overflowed || b->overflowed || a->count == 0) {
        return false;
    }
    for (unsigned int i = 0; i < a->count; i++) {
        const mavlink_message_t *ma = &a->msgs[i];
        const mavlink_message_t *mb = &b->msgs[i];
        if (ma->msgid != mb->msgid || ma->len != mb->len) {
            return false;
        }
        if (memcmp(_MAV_PAYLOAD(ma), _MAV_PAYLOAD(mb), ma->len) != 0) {
            return false;
        }
    }
    return true;
}

/* The observation time of the first state report in the log that shows the
 * payload not healthy: when the fault landed. */
static uint64_t replay_first_unhealthy_time(const struct replay_log *log)
{
    for (unsigned int i = 0; i < log->count; i++) {
        if (log->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_payload_state_t st;
        mavlink_msg_payload_state_decode(&log->msgs[i], &st);
        if (st.health != PAYLOAD_HEALTH_NOMINAL) {
            return st.observation_time_usec;
        }
    }
    return 0;
}

/* Does this log hold both a fault landing and a fault clearing? A replay test
 * that compared two empty runs would prove nothing. */
static bool replay_log_holds_a_fault_and_a_clear(const struct replay_log *log)
{
    bool raised = false;
    bool cleared = false;
    for (unsigned int i = 0; i < log->count; i++) {
        if (log->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_INHIBIT) {
            continue;
        }
        mavlink_payload_inhibit_t r;
        mavlink_msg_payload_inhibit_decode(&log->msgs[i], &r);
        if (r.inhibit_id != PM_INHIBIT_ID_FAULT) {
            continue;
        }
        if (r.inhibit_state == PAYLOAD_INHIBIT_STATE_CLEAR) {
            cleared = true;
        } else {
            raised = true;
        }
    }
    return raised && cleared;
}

static void test_the_same_seed_replays_the_same_emitted_messages(void)
{
    const uint32_t seed = 0x5eed1234u;

    run_replay_session(&log_a, PM_FAULT_PROFILE_SELF_CLEARING, seed);
    run_replay_session(&log_b, PM_FAULT_PROFILE_SELF_CLEARING, seed);
    run_replay_session(&log_c, PM_FAULT_PROFILE_SELF_CLEARING, seed ^ 0x1u);

    CHECK(!log_a.overflowed && !log_b.overflowed && !log_c.overflowed);
    /* A session worth replaying, not two empty runs agreeing. */
    CHECK(log_a.count > 50u);
    CHECK(replay_log_holds_a_fault_and_a_clear(&log_a));
    CHECK(replay_logs_equal(&log_a, &log_b));
    CHECK(replay_first_unhealthy_time(&log_a) == replay_first_unhealthy_time(&log_b));

    /* A different seed draws a different run, so the equality above is the
     * seed's doing rather than a timer that never varies. */
    CHECK(replay_first_unhealthy_time(&log_c) != 0);
    CHECK(replay_first_unhealthy_time(&log_a) != replay_first_unhealthy_time(&log_c));
}

/* A fault is expressed with an inhibit record, so the record carries the same
 * currency the other two do: a one-shot pull answers it while it holds, and an
 * installed rule keeps it fresh so a Client that missed the change report
 * recovers it on the next scheduled copy. */
static void test_the_fault_record_keeps_currency_by_pull_and_by_rule(void)
{
    stored_instance_epoch = 0;
    fault_boot(PM_FAULT_PROFILE_FAIL_SAFE, 31337u);

    uint64_t landed_at = walk_until_fault_record(TEST_FIRST_TICK_USEC, false,
                                                 TEST_FIRST_TICK_USEC +
                                                     TEST_GAP_MAX_USEC +
                                                     TEST_STEP_USEC);
    CHECK(landed_at != 0);

    mavlink_payload_inhibit_t rec;
    CHECK(pull_inhibit_record(PM_INHIBIT_ID_FAULT, landed_at + 10000ULL, &rec));
    CHECK(rec.inhibit_state == PAYLOAD_INHIBIT_STATE_FAULT);
    CHECK(rec.inhibit_reason == PAYLOAD_INHIBIT_REASON_HEALTH);
    CHECK(rec.payload_id == pm_config_bomb.payload_id);

    /* A Client that never saw the change report installs a rule and recovers
     * the record on the next scheduled copy, one per advertising Function. */
    inject_set_interval_rule(MAVLINK_MSG_ID_PAYLOAD_INHIBIT, 200000.0f,
                        landed_at + 20000ULL);
    mavlink_command_ack_t ack;
    memset(&ack, 0, sizeof(ack));
    mavlink_msg_command_ack_decode(emit_first(&out, MAVLINK_MSG_ID_COMMAND_ACK), &ack);
    CHECK(ack.result == MAV_RESULT_ACCEPTED);

    payload_manager_tick(&pm, landed_at + 220000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INHIBIT) == 2);
    CHECK(first_fault_record().inhibit_state == PAYLOAD_INHIBIT_STATE_FAULT);
}

/* What the factor is for: a fault lands, clears itself, the payload is armed
 * and activated, and the arm delay that follows is the scaled one — a full
 * fault-and-rearm cycle inside a second of the run's injected clock instead of
 * thirty seconds of the device's truth. */
static void test_a_full_fault_and_rearm_cycle_fits_the_scaled_wait(void)
{
    const uint64_t scaled_window_usec = 30000000ULL / 32ULL;
    const uint64_t fixed_gap_usec = 5000000ULL;

    stored_instance_epoch = 0;
    fault_configure(PM_FAULT_PROFILE_SELF_CLEARING, 90210u);
    cfg_local.fault_gap_min_usec = (uint32_t)fixed_gap_usec;
    cfg_local.fault_gap_max_usec = (uint32_t)fixed_gap_usec;
    cfg_local.safe_separation_duration_usec = 30000000;
    cfg_local.bench_time_scale = 1.0f / 32.0f;
    payload_manager_init(&pm, &cfg_local);

    uint64_t landed_at = walk_until_fault_record(TEST_FIRST_TICK_USEC, false,
                                                 TEST_FIRST_TICK_USEC +
                                                     fixed_gap_usec +
                                                     TEST_STEP_USEC);
    CHECK(landed_at != 0);
    uint64_t cleared_at = walk_until_fault_record(landed_at + TEST_STEP_USEC, true,
                                                  landed_at + TEST_CLEAR_HOLD_USEC +
                                                      TEST_STEP_USEC);
    CHECK(cleared_at - landed_at == TEST_CLEAR_HOLD_USEC);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 600, 1,
                             cleared_at + TEST_STEP_USEC, &out);
    CHECK(first_operation_status().result == PAYLOAD_OPERATION_RESULT_SUCCESS);

    uint64_t activated_at = cleared_at + 2ULL * TEST_STEP_USEC;
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1, 601, 1,
                             activated_at, &out);
    CHECK(first_operation_status().stage == PAYLOAD_OPERATION_STAGE_EXECUTING);

    /* The arm delay after that Activation is the scaled one: refused up to the
     * end instant, taken one tick later, and all of it under a second. */
    uint64_t scaled_end = activated_at + scaled_window_usec;
    payload_manager_tick(&pm, scaled_end, &out);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 602, 1,
                             scaled_end, &out);
    CHECK(first_operation_status().result == PAYLOAD_OPERATION_RESULT_INHIBITED);

    payload_manager_tick(&pm, scaled_end + 1ULL, &out);
    inject_operation_request(PAYLOAD_OPERATION_ARM, 2, 603, 1,
                             scaled_end + 1ULL, &out);
    CHECK(first_operation_status().result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    CHECK(scaled_end + 1ULL - activated_at < 1000000ULL);
}

/* The fault timings belong to the row rather than to the manager. Every other
 * case in this file copies the bomb row and overwrites those fields with bench
 * values, which would hide a manager that read the bomb's numbers whatever row
 * it was given. Here the firearm's row is taken as it stands, fault profile
 * raised and nothing else touched, so the strike has to land inside the
 * firearm's own gap bounds and clear on the firearm's own hold. */
static void test_the_fault_timer_reads_the_numbers_on_its_own_row(void)
{
    cfg_local = pm_config_firearm;
    cfg_local.fault_profile = PM_FAULT_PROFILE_SELF_CLEARING;
    cfg_local.safe_separation_duration_usec = 0;
    cfg_local.persisted_instance_epoch = stored_instance_epoch;
    cfg_local.persist_instance_epoch = shim_persist_instance_epoch;
    payload_manager_init(&pm, &cfg_local);

    const uint64_t gap_min = (uint64_t)pm_config_firearm.fault_gap_min_usec;
    const uint64_t gap_max = (uint64_t)pm_config_firearm.fault_gap_max_usec;
    const uint64_t hold = (uint64_t)pm_config_firearm.fault_clear_hold_usec;

    /* Whatever the seed drew, nothing may strike before this row's own minimum. */
    uint64_t quiet_until = TEST_FIRST_TICK_USEC + gap_min - TEST_STEP_USEC;
    for (uint64_t t = TEST_FIRST_TICK_USEC; t <= quiet_until;
         t += TEST_STEP_USEC) {
        payload_manager_tick(&pm, t, &out);
        mavlink_payload_inhibit_t rec;
        CHECK(!emit_fault_record(&rec));
    }

    uint64_t raised = walk_until_fault_record(
        quiet_until + TEST_STEP_USEC, false,
        TEST_FIRST_TICK_USEC + gap_max + TEST_STEP_USEC);
    CHECK(raised != 0);

    uint64_t cleared = walk_until_fault_record(
        raised + TEST_STEP_USEC, true, raised + hold * 2);
    CHECK(cleared != 0);
    /* The row's three-second hold, not the bomb's five. */
    CHECK(cleared - raised == hold);

    /* And the record that came out is the firearm's, not a bomb's. */
    mavlink_payload_inhibit_t rec = first_fault_record();
    CHECK(rec.payload_id == pm_config_firearm.payload_id);
}

int main(void)
{
    test_self_clearing_fault_expires_and_returns_to_service();
    test_fail_safe_holds_until_restart_and_refuses_operations();
    test_probe_is_unaffected_by_a_fail_safe();
    test_instance_only_restart_clears_the_fail_safe_and_its_demand();
    test_time_scale_one_shows_the_truth_and_a_smaller_factor_shrinks_it();
    test_both_fault_classes_in_one_log();
    test_the_same_seed_replays_the_same_emitted_messages();
    test_the_fault_record_keeps_currency_by_pull_and_by_rule();
    test_a_full_fault_and_rearm_cycle_fits_the_scaled_wait();
    test_the_fault_timer_reads_the_numbers_on_its_own_row();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
