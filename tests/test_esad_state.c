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

int main(void)
{
    test_init_sets_boot_state();
    test_tick_before_pin_pull_no_change();
    test_tick_at_pin_pull_starts_countdown();
    test_tick_mid_countdown();
    test_tick_window_opens_at_40s();
    test_tick_stays_at_zero_after_window();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
