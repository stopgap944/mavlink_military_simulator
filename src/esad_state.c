#include "esad_state.h"

void esad_sim_init(struct esad_sim_state *s)
{
    s->arming_status = MAVLINK_M_ESAD_ARMING_DISARMED;
    s->ignition_status = MAVLINK_M_ESAD_IGNITION_OPEN;
    s->pin_state = MAVLINK_M_ESAD_PIN_PRESENT;
    s->arm_delay_remaining_s = -1;
}

bool esad_sim_tick(struct esad_sim_state *s, int64_t uptime_ms)
{
    uint8_t new_pin_state = s->pin_state;
    int16_t new_delay = s->arm_delay_remaining_s;

    if (uptime_ms >= ESAD_SIM_PIN_PULL_MS) {
        new_pin_state = MAVLINK_M_ESAD_PIN_REMOVED;

        int64_t since_pull_ms = uptime_ms - ESAD_SIM_PIN_PULL_MS;
        int64_t remaining_ms = ESAD_SIM_SST_MS - since_pull_ms;
        if (remaining_ms < 0) {
            remaining_ms = 0;
        }
        new_delay = (int16_t)(remaining_ms / 1000);
    }

    bool changed = (new_pin_state != s->pin_state) ||
                   (new_delay != s->arm_delay_remaining_s);

    s->pin_state = new_pin_state;
    s->arm_delay_remaining_s = new_delay;

    return changed;
}
