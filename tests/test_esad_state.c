#include <stdio.h>

#include "esad_state.h"

static int g_failures = 0;

#define CHECK(cond) do { \
    if (cond) { \
        printf("PASS: %s\n", #cond); \
    } else { \
        printf("FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
        g_failures++; \
    } \
} while (0)

static void test_init_sets_boot_state(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);

    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_DISARMED);
    CHECK(s.ignition_status == MAVLINK_M_ESAD_IGNITION_OPEN);
    CHECK(s.pin_state == MAVLINK_M_ESAD_PIN_PRESENT);
    CHECK(s.arm_delay_remaining_s == -1);
}

static void test_tick_before_pin_pull_no_change(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);

    bool changed = esad_sim_tick(&s, 5000);

    CHECK(changed == false);
    CHECK(s.pin_state == MAVLINK_M_ESAD_PIN_PRESENT);
    CHECK(s.arm_delay_remaining_s == -1);
}

static void test_tick_at_pin_pull_starts_countdown(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);

    bool changed = esad_sim_tick(&s, 10000);

    CHECK(changed == true);
    CHECK(s.pin_state == MAVLINK_M_ESAD_PIN_REMOVED);
    CHECK(s.arm_delay_remaining_s == 30);
}

static void test_tick_mid_countdown(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, 10000);

    bool changed = esad_sim_tick(&s, 25000); /* 15s after pin pull */

    CHECK(changed == true);
    CHECK(s.pin_state == MAVLINK_M_ESAD_PIN_REMOVED);
    CHECK(s.arm_delay_remaining_s == 15);
}

static void test_tick_window_opens_at_40s(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);

    esad_sim_tick(&s, 40000);

    CHECK(s.pin_state == MAVLINK_M_ESAD_PIN_REMOVED);
    CHECK(s.arm_delay_remaining_s == 0);
}

static void test_tick_stays_at_zero_after_window(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, 40000);

    bool changed = esad_sim_tick(&s, 100000);

    CHECK(changed == false);
    CHECK(s.arm_delay_remaining_s == 0);
}

static void test_tick_window_not_yet_open_at_39999ms(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);

    esad_sim_tick(&s, 39999);

    CHECK(s.arm_delay_remaining_s == 1);
    CHECK(s.pin_state == MAVLINK_M_ESAD_PIN_REMOVED);
}

static void test_disarm_when_already_disarmed_is_noop(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);

    bool changed = esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_DISARM);

    CHECK(changed == false);
    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_DISARMED);
}

static void test_disarm_from_armed_reopens_ignition(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, ESAD_SIM_ARM_WINDOW_MS);
    esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_ARM);

    bool changed = esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_DISARM);

    CHECK(changed == true);
    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_DISARMED);
    CHECK(s.ignition_status == MAVLINK_M_ESAD_IGNITION_OPEN);
}

static void test_arm_before_window_faults(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, 5000); /* before pin pull */

    bool changed = esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_ARM);

    CHECK(changed == true);
    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_FAULT);
}

static void test_arm_after_window_succeeds_and_closes_ignition(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, ESAD_SIM_ARM_WINDOW_MS);

    bool changed = esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_ARM);

    CHECK(changed == true);
    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_ARMED);
    CHECK(s.ignition_status == MAVLINK_M_ESAD_IGNITION_CLOSED);
}

static void test_execute_before_window_faults(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, 20000); /* mid countdown, window not open */

    bool changed = esad_sim_handle_arming_request(&s, ESAD_LOCAL_REQUEST_EXECUTE);

    CHECK(changed == true);
    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_FAULT);
}

static void test_execute_while_disarmed_in_window_is_noop(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, ESAD_SIM_ARM_WINDOW_MS);

    bool changed = esad_sim_handle_arming_request(&s, ESAD_LOCAL_REQUEST_EXECUTE);

    CHECK(changed == false);
    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_DISARMED);
    CHECK(s.ignition_status == MAVLINK_M_ESAD_IGNITION_OPEN);
}

static void test_execute_while_armed_fires(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, ESAD_SIM_ARM_WINDOW_MS);
    esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_ARM);

    bool changed = esad_sim_handle_arming_request(&s, ESAD_LOCAL_REQUEST_EXECUTE);

    CHECK(changed == true);
    CHECK(s.ignition_status == MAVLINK_M_ESAD_IGNITION_FIRED);
}

static void test_fault_latches_and_ignores_further_requests(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, 5000);
    esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_ARM); /* faults */

    bool changed = esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_DISARM);

    CHECK(changed == false);
    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_FAULT);
}

static void test_fire_is_terminal_disarm_does_not_reopen(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, ESAD_SIM_ARM_WINDOW_MS);
    esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_ARM);
    esad_sim_handle_arming_request(&s, ESAD_LOCAL_REQUEST_EXECUTE); /* fires */

    esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_DISARM);

    CHECK(s.arming_status == MAVLINK_M_ESAD_ARMING_DISARMED);
    CHECK(s.ignition_status == MAVLINK_M_ESAD_IGNITION_FIRED);
}

static void test_fill_esad_state_maps_fields(void)
{
    struct esad_sim_state s;
    esad_sim_init(&s);
    esad_sim_tick(&s, ESAD_SIM_ARM_WINDOW_MS);
    esad_sim_handle_arming_request(&s, MAVLINK_M_ESAD_REQUEST_ARM);

    mavlink_esad_state_t out;
    esad_sim_fill_esad_state(&s, 123456789ULL, &out);

    CHECK(out.time_usec == 123456789ULL);
    CHECK(out.esad_id == ESAD_SIM_ESAD_ID);
    CHECK(out.store_id == ESAD_SIM_STORE_ID);
    CHECK(out.arming_status == MAVLINK_M_ESAD_ARMING_ARMED);
    CHECK(out.ignition_status == MAVLINK_M_ESAD_IGNITION_CLOSED);
    CHECK(out.munition_status == MAVLINK_M_ESAD_MUNITION_READY);
    CHECK(out.pin_state == MAVLINK_M_ESAD_PIN_REMOVED);
    CHECK(out.arm_delay_setting == MAVLINK_M_ESAD_ARM_DELAY_30S);
    CHECK(out.arm_delay_remaining_s == 0);
    CHECK(out.trigger_distance_mode == MAVLINK_M_ESAD_TRIG_DIST_MANUAL);
    CHECK(out.arming_challenge_hash == 0);
    CHECK(out.fault_flags == 0);
    CHECK(out.munition_type == 0);
    CHECK(out.input_1 == 0.0f);
    CHECK(out.input_2 == 0.0f);

    bool all_zero_sw = true;
    for (int i = 0; i < 8; i++) {
        if (out.sw_version_hash[i] != 0) {
            all_zero_sw = false;
        }
    }
    CHECK(all_zero_sw);

    bool all_zero_track = true;
    for (int i = 0; i < 16; i++) {
        if (out.track_uid[i] != 0) {
            all_zero_track = false;
        }
    }
    CHECK(all_zero_track);
}

int main(void)
{
    test_init_sets_boot_state();
    test_tick_before_pin_pull_no_change();
    test_tick_at_pin_pull_starts_countdown();
    test_tick_mid_countdown();
    test_tick_window_opens_at_40s();
    test_tick_stays_at_zero_after_window();
    test_tick_window_not_yet_open_at_39999ms();
    test_disarm_when_already_disarmed_is_noop();
    test_disarm_from_armed_reopens_ignition();
    test_arm_before_window_faults();
    test_arm_after_window_succeeds_and_closes_ignition();
    test_execute_before_window_faults();
    test_execute_while_disarmed_in_window_is_noop();
    test_execute_while_armed_fires();
    test_fault_latches_and_ignores_further_requests();
    test_fire_is_terminal_disarm_does_not_reopen();
    test_fill_esad_state_maps_fields();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
