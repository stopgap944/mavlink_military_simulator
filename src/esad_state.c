#include <string.h>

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
        new_delay = (int16_t)((remaining_ms + 999) / 1000);
    }

    bool changed = (new_pin_state != s->pin_state) ||
                   (new_delay != s->arm_delay_remaining_s);

    s->pin_state = new_pin_state;
    s->arm_delay_remaining_s = new_delay;

    return changed;
}

static bool esad_sim_window_open(const struct esad_sim_state *s)
{
    return s->pin_state == MAVLINK_M_ESAD_PIN_REMOVED &&
           s->arm_delay_remaining_s == 0;
}

bool esad_sim_handle_arming_request(struct esad_sim_state *s, uint8_t arming_request)
{
    if (s->arming_status == MAVLINK_M_ESAD_ARMING_FAULT) {
        return false;
    }

    if (arming_request == MAVLINK_M_ESAD_REQUEST_DISARM) {
        bool changed = false;
        if (s->arming_status != MAVLINK_M_ESAD_ARMING_DISARMED) {
            s->arming_status = MAVLINK_M_ESAD_ARMING_DISARMED;
            changed = true;
        }
        if (s->ignition_status == MAVLINK_M_ESAD_IGNITION_CLOSED) {
            s->ignition_status = MAVLINK_M_ESAD_IGNITION_OPEN;
            changed = true;
        }
        return changed;
    }

    if (arming_request == MAVLINK_M_ESAD_REQUEST_ARM) {
        if (!esad_sim_window_open(s)) {
            s->arming_status = MAVLINK_M_ESAD_ARMING_FAULT;
            return true;
        }
        bool changed = false;
        if (s->arming_status != MAVLINK_M_ESAD_ARMING_ARMED) {
            s->arming_status = MAVLINK_M_ESAD_ARMING_ARMED;
            changed = true;
        }
        if (s->ignition_status == MAVLINK_M_ESAD_IGNITION_OPEN) {
            s->ignition_status = MAVLINK_M_ESAD_IGNITION_CLOSED;
            changed = true;
        }
        return changed;
    }

    if (arming_request == ESAD_LOCAL_REQUEST_EXECUTE) {
        if (!esad_sim_window_open(s)) {
            s->arming_status = MAVLINK_M_ESAD_ARMING_FAULT;
            return true;
        }
        if (s->arming_status == MAVLINK_M_ESAD_ARMING_ARMED &&
            s->ignition_status == MAVLINK_M_ESAD_IGNITION_CLOSED) {
            s->ignition_status = MAVLINK_M_ESAD_IGNITION_FIRED;
            return true;
        }
        return false;
    }

    return false; /* unrecognized request value: no-op */
}

void esad_sim_fill_esad_state(const struct esad_sim_state *s,
                               uint64_t time_usec,
                               mavlink_esad_state_t *out)
{
    memset(out, 0, sizeof(*out));
    out->time_usec = time_usec;
    out->esad_id = ESAD_SIM_ESAD_ID;
    out->store_id = ESAD_SIM_STORE_ID;
    out->arming_challenge_hash = 0;
    out->fault_flags = 0;
    out->input_1 = 0.0f;
    out->input_2 = 0.0f;
    out->arming_status = s->arming_status;
    out->munition_status = MAVLINK_M_ESAD_MUNITION_READY;
    out->ignition_status = s->ignition_status;
    out->munition_type = 0;
    out->pin_state = s->pin_state;
    out->arm_delay_setting = MAVLINK_M_ESAD_ARM_DELAY_30S;
    out->arm_delay_remaining_s = s->arm_delay_remaining_s;
    out->trigger_distance_mode = MAVLINK_M_ESAD_TRIG_DIST_MANUAL;
    /* sw_version_hash and track_uid already zeroed by memset above. */
}
