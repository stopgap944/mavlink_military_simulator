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

int main(void)
{
    test_init_sets_boot_state();
    test_tick_before_pin_pull_no_change();
    test_tick_at_pin_pull_starts_countdown();
    test_tick_mid_countdown();
    test_tick_window_opens_at_40s();
    test_tick_stays_at_zero_after_window();
    test_disarm_when_already_disarmed_is_noop();
    test_disarm_from_armed_reopens_ignition();
    test_arm_before_window_faults();
    test_arm_after_window_succeeds_and_closes_ignition();
    test_execute_before_window_faults();
    test_execute_while_disarmed_in_window_is_noop();
    test_execute_while_armed_fires();
    test_fault_latches_and_ignores_further_requests();
    test_fire_is_terminal_disarm_does_not_reopen();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
