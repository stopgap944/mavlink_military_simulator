#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <mavlink/v2.0/military/mavlink.h>

/* Timeline constants, milliseconds since the sim clock starts (device boot). */
#define ESAD_SIM_PIN_PULL_MS   10000
#define ESAD_SIM_SST_MS        30000
#define ESAD_SIM_ARM_WINDOW_MS (ESAD_SIM_PIN_PULL_MS + ESAD_SIM_SST_MS)

/* Fixed instance addressing for this bench harness (single simulated ESAD). */
#define ESAD_SIM_ESAD_ID  1
#define ESAD_SIM_STORE_ID 1

struct esad_sim_state {
    uint8_t arming_status;         /* MAVLINK_M_ESAD_ARMING_* */
    uint8_t ignition_status;       /* MAVLINK_M_ESAD_IGNITION_* */
    uint8_t pin_state;             /* MAVLINK_M_ESAD_PIN_* */
    int16_t arm_delay_remaining_s; /* -1 = not counting, else 30..0 */
};

/* Sets the t=0 boot state: pin present, delay not counting, disarmed,
 * ignition open. */
void esad_sim_init(struct esad_sim_state *s);

/* Advances pin_state/arm_delay_remaining_s to match uptime_ms elapsed
 * since boot. Pure function of uptime_ms - safe to call repeatedly with
 * the same or an increasing value. Returns true if this call changed
 * pin_state or arm_delay_remaining_s. */
bool esad_sim_tick(struct esad_sim_state *s, int64_t uptime_ms);
