#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/reboot.h>
#include <stdio.h>
#include <string.h>
#include <military/mavlink.h>

#include <payload_manager/payload_manager.h>

#include "transport.h"

/* The bench transport faults (issue #73) compile in only when a knob asks
 * for them, so the default bench build carries neither. */
#if CONFIG_PGM_LINK_FLAP_PERIOD_MS > 0 || CONFIG_PGM_JUNK_PERIOD_MS > 0
#include "transport_fault.h"
#endif

#define MAV_STACK_SIZE 2048
#define MAV_PRIORITY 5

#define MAV_TICK_TIMEOUT_MS         100
#define ARM_LED_BLINK_HALF_PERIOD_MS 100

static const struct gpio_dt_spec arm_led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

/* The one Payload Manager this board runs: the board owns the wire and this
 * object, and decides nothing about the protocol itself. */
static struct payload_manager pm;

/* The emit collection the core fills is twenty-four MAVLink messages — 6985
 * bytes measured against this thread's 2048-byte stack. An emit as a plain
 * local overflowed the mav thread and faulted before USB enumeration, which
 * is why it lives in static storage below: the assertion pins that
 * relationship so a change to PM_MAX_EMIT, the message size or the stack
 * fails the build loudly and the maintainer re-decides where the emit
 * lives, rather than shipping a silent overflow the way the boot defect did. */
BUILD_ASSERT(sizeof(struct pm_emit) > MAV_STACK_SIZE,
	     "emit collection no longer exceeds the mav thread stack: re-decide where it lives");

/* The board transmits what the core wants sent; it decides nothing. No
 * ESAD-specific frame is assembled here: the connector carries the core's
 * emit set and nothing else. Whether the wire is quiet while no host holds
 * the port is the transport's own business: see transport_write. */
static void transmit_emit(struct pm_emit *out)
{
    uint8_t buf[MAVLINK_MAX_PACKET_LEN];

    for (uint8_t i = 0; i < out->count; i++) {
        uint16_t len = mavlink_msg_to_send_buffer(buf, &out->msgs[i]);
        transport_write(buf, len);
    }
}

/* Device-side indication only, never protocol: the led mirrors the payload's
 * activation state the way the heartbeat's custom_mode does, taking the most
 * advanced Function on the ladder. It calls the core's one mirror rule rather
 * than re-walking the Function states here. Lit while a Function is armed,
 * blinking once an Activation has run, out while every Function is disarmed. */
static void update_arm_led(int64_t now_ms)
{
    static int64_t last_led_toggle_ms = 0;
    uint8_t advanced = payload_manager_most_advanced_activation_state(&pm);

    if (advanced >= PAYLOAD_ACTIVATION_STATE_ACTIVATING) {
        if ((now_ms - last_led_toggle_ms) >= ARM_LED_BLINK_HALF_PERIOD_MS) {
            gpio_pin_toggle_dt(&arm_led);
            last_led_toggle_ms = now_ms;
        }
    } else {
        gpio_pin_set_dt(&arm_led, advanced == PAYLOAD_ACTIVATION_STATE_ARMED);
    }
}

/* Key material stays in the board layer. No well-known bench key is
 * invented and no assignment mechanism is assumed: the integrator fills
 * this before turning the signing switch on. */
static uint8_t bench_secret_key[32];

/* Frame mechanics only: the parser asks the core's rule whether an
 * unsigned inbound frame may pass; the decision is the core's. */
static bool pm_accept_unsigned_cb(const mavlink_status_t *status, uint32_t msgid)
{
    ARG_UNUSED(status);
    return payload_manager_accept_unsigned(&pm, msgid);
}

/* The library's channel state is per translation unit: the core signed its
 * own emit path in payload_manager_init; this points the parsing unit at the
 * same state so inbound signatures are checked and the parser consults the
 * core's rule about unsigned frames. */
static void wire_signing(void)
{
    memcpy(pm.signing.secret_key, bench_secret_key, sizeof(pm.signing.secret_key));
    pm.signing.accept_unsigned_callback = pm_accept_unsigned_cb;
    mavlink_status_t *status = mavlink_get_channel_status(MAVLINK_COMM_0);
    status->signing = &pm.signing;
    status->signing_streams = &pm.signing_streams;
}

/* ---- Instance epoch persistence (a board concern) ----
 *
 * The core receives the epoch as configuration and asks the board to keep
 * it; this board keeps it in the settings backend on the reserved partition
 * of the quad-SPI NOR (see boards/teensy40.overlay). The FlexSPI NOR driver
 * suspends execute-in-place around every erase and program, so writing from
 * this thread is safe; the settings hooks must never run from an ISR.
 */
#if IS_ENABLED(CONFIG_SETTINGS)
#define PM_INSTANCE_EPOCH_SETTING "pm/instance_epoch"

static uint64_t board_load_instance_epoch(void)
{
    uint64_t stored = 0;
    if (settings_load_one(PM_INSTANCE_EPOCH_SETTING, &stored, sizeof(stored)) !=
        (ssize_t)sizeof(stored)) {
        return 0; /* nothing stored yet: the core starts the epochs at one */
    }
    return stored;
}

static bool board_persist_instance_epoch(uint64_t epoch)
{
    return settings_save_one(PM_INSTANCE_EPOCH_SETTING, &epoch, sizeof(epoch)) == 0;
}
#else
/* A board compiled without a settings backend keeps the epoch in RAM only,
 * so it resets every boot. The core does not care where it came from. */
static uint64_t board_load_instance_epoch(void)
{
    return 0;
}

static bool board_persist_instance_epoch(uint64_t epoch)
{
    ARG_UNUSED(epoch);
    return false;
}
#endif

/* A restart is a real device reboot by default: sys_reboot drops the USB
 * bench link, the host re-enumerates, and the log shows the gap — what an
 * integrator meets first. The PGM_RESTART_INSTANCE_ONLY option restarts the
 * device-side Instance alone instead: the instance epoch rises and the
 * installed stream rules stay, so scripted runs keep their log and their
 * rules. The Fail-safe the fault injection raises is what triggers a restart,
 * through the poll below. */
static void board_restart(void)
{
#if IS_ENABLED(CONFIG_PGM_RESTART_INSTANCE_ONLY)
    /* Static like the mav thread's emit: this runs on that same 2048-byte
     * stack, and mav_thread's own emit is still live when it is called. */
    static struct pm_emit emit;

    payload_manager_restart_instance(&pm, (uint64_t)k_uptime_get() * 1000ULL,
                                     &emit);
    transmit_emit(&emit);
#else
    sys_reboot(SYS_REBOOT_WARM);
#endif
}

/* The board's link observation, reported so the core's link-loss record can
 * raise and clear in reality and not only in the host test. Presence comes
 * from the transport's hardware alone — the host data-terminal signal on
 * CDC, always-present on a wire with no line state (ADR-0008) — and repeats
 * of the state already recorded emit nothing. */
static void report_link_observation(uint64_t now_usec, struct pm_emit *emit)
{
    bool down = !transport_link_present();

#if CONFIG_PGM_LINK_FLAP_PERIOD_MS > 0
    /* The injected flap (issue #73): the link is away for the first
     * PGM_LINK_FLAP_DOWN_MS of every PGM_LINK_FLAP_PERIOD_MS of uptime —
     * the observation a DTR drop or carrier loss would produce, ANDed with
     * the hardware so a Client that really let go stays down. Bytes keep
     * flowing while the flap holds: the fault is the observation, which is
     * what the link-loss Inhibit record reads. */
    down = down || !transport_fault_flap_present((int64_t)(now_usec / 1000ULL),
                                                 CONFIG_PGM_LINK_FLAP_PERIOD_MS,
                                                 CONFIG_PGM_LINK_FLAP_DOWN_MS);
#endif
    payload_manager_report_link(&pm, down, now_usec, emit);
    transmit_emit(emit);
}

void mav_thread(void *p1, void *p2, void *p3) {
    static mavlink_message_t msg;
    static mavlink_status_t status;
    static struct pm_config active_cfg;
#if IS_ENABLED(CONFIG_SETTINGS)
    settings_subsys_init();
    settings_load();
#endif
    /* This boot's payload table, chosen at compile time: one image simulates
     * any of the three types and nothing else changes. The row carries the
     * identity, Functions, patterns, capability flags, magazine or item count,
     * burst size, labels, arm delay, default intervals and fault profile; the
     * board only layers on the epoch and the bench knobs. */
#if IS_ENABLED(CONFIG_PGM_PAYLOAD_FIREARM)
    active_cfg = pm_config_firearm;
#elif IS_ENABLED(CONFIG_PGM_PAYLOAD_DROPPER)
    active_cfg = pm_config_dropper;
#else
    active_cfg = pm_config_bomb;
#endif
    active_cfg.persisted_instance_epoch = board_load_instance_epoch();
    active_cfg.persist_instance_epoch = board_persist_instance_epoch;
#if IS_ENABLED(CONFIG_PGM_BENCH_PROFILE)
    /* The bench knobs: which class of misbehaviour the payload produces, the
     * seed that makes a surprising run replayable, and the factor on the
     * device-truth waits. All default to the truth — no faults, and the arm
     * delay neither shortened nor lengthened. */
    active_cfg.fault_profile = CONFIG_PGM_FAULT_PROFILE;
    active_cfg.fault_seed = CONFIG_PGM_FAULT_SEED;
    active_cfg.bench_time_scale =
        (float)CONFIG_PGM_ARM_DELAY_SCALE_PERCENT / 100.0f;
#endif
    /* Signing, off by default: one build flag, not a table edit. The flag
     * raises the table's signing_enabled for this image; a table that asks
     * for signing keeps it either way, and the core turns the one field into
     * both directions of the switch (see ADR-0006). */
    active_cfg.signing_enabled = IS_ENABLED(CONFIG_PGM_SIGNING_ENABLED) ||
                                 active_cfg.signing_enabled;
    payload_manager_init(&pm, &active_cfg);
    wire_signing();

    /* Static like the message, status and configuration above: an emit is
     * several times this thread's stack (see the build assertion), so a
     * local here was what kept the board from ever enumerating. */
    static struct pm_emit emit;

    /* The startup announcement: one PAYLOAD_CATALOGUE_STATUS and each
     * function's PAYLOAD_INFO, so a Client that never asks still learns of
     * the payload. Signed like every other emit when signing is on. */
    payload_manager_announce_startup(&pm, (uint64_t)k_uptime_get() * 1000ULL,
                                     &emit);
    transmit_emit(&emit);

    while (1) {
        /* Holds one whole queued block — the Ethernet transport queues a
         * datagram up to MAVLINK_MAX_PACKET_LEN and the read drops what
         * the buffer cannot take. Static like the message and the emit:
         * the mav thread stack is 2 KB. */
        static uint8_t chunk[MAVLINK_MAX_PACKET_LEN];

        transport_poll(MAV_TICK_TIMEOUT_MS);
        size_t n = transport_read(chunk, sizeof(chunk));

        int64_t now_ms = k_uptime_get();
        uint64_t now_usec = (uint64_t)now_ms * 1000ULL;

#if CONFIG_PGM_JUNK_PERIOD_MS > 0
        /* The injected junk mid-stream (issue #73): four fixed bytes
         * stamped over the middle of the block just read, once per
         * period, tearing a frame in progress so the parser on the device
         * must resync — the #38 finding generalized past the open. */
        transport_fault_junk_inject(chunk, n, now_ms, CONFIG_PGM_JUNK_PERIOD_MS);
#endif

        for (size_t i = 0; i < n; i++) {
            if (mavlink_parse_char(MAVLINK_COMM_0, chunk[i], &msg, &status)) {
                /* The board decodes no frame of its own: every inbound
                 * message goes to the core as it came off the wire. */
                payload_manager_handle_message(&pm, &msg, now_usec, &emit);
                transmit_emit(&emit);
            }
        }

        /* Report the link before the periodic duty, so a record that opened
         * or closed on this observation is current for everything the tick
         * emits. Repeats of the state already recorded emit nothing. */
        report_link_observation(now_usec, &emit);

        payload_manager_tick(&pm, now_usec, &emit);
        transmit_emit(&emit);

        update_arm_led(now_ms);

        /* A Fail-safe holds until the payload restarts, and rebooting is the
         * board's act rather than the core's: transmit first, so the record
         * and the state reports that say so reach the log, then perform the
         * restart this configuration selects — the real reboot, which drops
         * the bench link, or the instance-only one. This is the poll's last
         * act, so nothing else on the connector is owed before the link drops. */
        if (payload_manager_needs_restart(&pm)) {
            board_restart();
        }
    }
}

K_THREAD_DEFINE(mav_thread_id, MAV_STACK_SIZE, mav_thread,
                NULL, NULL, NULL,
                MAV_PRIORITY, 0, 0);

int main(void) {
    gpio_pin_configure_dt(&arm_led, GPIO_OUTPUT_INACTIVE);
    transport_open();
    return 0;
}
