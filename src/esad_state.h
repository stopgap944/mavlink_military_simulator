#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <military/mavlink.h>

/* Timeline constants, milliseconds since the sim clock starts (device boot). */
#define ESAD_SIM_PIN_PULL_MS   10000
#define ESAD_SIM_SST_MS        30000
#define ESAD_SIM_ARM_WINDOW_MS (ESAD_SIM_PIN_PULL_MS + ESAD_SIM_SST_MS)

/* Arm-delay setting reported in ESAD_STATE.arm_delay_setting. Device data, not
 * a dialect constant: the new dialect names only which setting is selected
 * (the delay itself lives in the device ICD), so this is a local value. A later
 * ticket documents the arm-delay setting table in the interface contract. */
#define ESAD_SIM_ARM_DELAY_SETTING 3

/* Local extension: not part of the upstream MAVLINK_M_ESAD_ARMING_REQUEST
 * enum (which only defines DISARM=0, ARM=1). See design doc addendum
 * "Local extension: EXECUTE" in
 * docs/superpowers/specs/2026-07-27-esad-mavlink-military-design.md. */
#define ESAD_LOCAL_REQUEST_EXECUTE 2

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

/* Applies one ESAD_ARMING.arming_request value
 * (MAVLINK_M_ESAD_REQUEST_DISARM, MAVLINK_M_ESAD_REQUEST_ARM, or
 * ESAD_LOCAL_REQUEST_EXECUTE) to the state. Returns true if this call
 * changed any field. */
bool esad_sim_handle_arming_request(struct esad_sim_state *s, uint8_t arming_request);

/* Fills a mavlink_esad_state_t ready to pack/send, from the current
 * simulated state plus a caller-supplied wall-clock timestamp. */
void esad_sim_fill_esad_state(const struct esad_sim_state *s,
                               uint64_t time_usec,
                               mavlink_esad_state_t *out);
