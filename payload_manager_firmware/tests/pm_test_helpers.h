/* Shared harness for the host suites (ticket: shared helpers).
 *
 * Every suite drives the same seam — the payload manager core, configuration
 * and an injected clock in, inbound messages in, emitted messages out — with
 * the same client identity and the same inbound frames. The check macro, the
 * requester's ids, the injectors and the emit-collection readers used to be
 * copied into each suite; they live here once. Each suite includes this
 * header exactly once (one test translation unit per binary) and keeps only
 * what is specific to it: its own configuration variants, its own
 * clock-walking and record readers.
 *
 * The requester identity is one shared pair: a component id of 0 is invalid
 * for an operation, so the test Client is (1, 7) everywhere. The injectors
 * address the manager's own active configuration (pm.cfg), so a suite that
 * swaps the payload table — the firearm, the dropper, an arm-only row —
 * injects against what it actually started.
 */
#ifndef PM_TEST_HELPERS_H
#define PM_TEST_HELPERS_H

#include <stdio.h>
#include <string.h>

#include "payload_manager.h"

static int g_failures = 0;

#define CHECK(cond) do { \
    if (cond) { \
        printf("PASS: %s\n", #cond); \
    } else { \
        printf("FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
        g_failures++; \
    } \
} while (0)

#define TEST_REQ_SYSTEM_ID    1
#define TEST_REQ_COMPONENT_ID 7

/* The dialect's unused-parameter marker: a client may leave a command
 * parameter at NaN and the receiver reads it as 0, the wildcard. The
 * standard NaN literal avoids a math.h dependency. */
#define NAN_PARAM (0.0f / 0.0f)

/* The manager under test: one per test binary, re-initialised by the
 * suite's own pm_setup. */
static struct payload_manager pm;

/* ---- inbound frames from the Client ---- */

/* A COMMAND_LONG addressed at this manager: parameters 1..3 as given, the
 * rest zero. */
static void inject_command_long(uint16_t command, float p1, float p2, float p3,
                                uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm.cfg->system_id, pm.cfg->component_id,
                                  command, 0, p1, p2, p3, 0.0f, 0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* A PAYLOAD_OPERATION_REQUEST with every correlation field the suites
 * agree on: plausible values the core echoes back unchanged, sent from
 * requester_component_id, addressed at one Function of the active
 * configuration, carrying instance_epoch. */
static void inject_operation_request_as(uint8_t requester_component_id,
                                        uint8_t operation, uint16_t function_id,
                                        uint32_t request_id, uint32_t session_id,
                                        uint64_t instance_epoch,
                                        uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_payload_operation_request_t req;
    memset(&req, 0, sizeof(req));
    req.request_time_usec = now_usec;
    req.instance_epoch = instance_epoch;
    req.request_id = request_id;
    req.session_id = session_id;
    req.valid_for_msec = 1000;
    req.descriptor_revision = 3;
    req.payload_id = pm.cfg->payload_id;
    req.function_id = function_id;
    req.requester_system_id = TEST_REQ_SYSTEM_ID;
    req.requester_component_id = requester_component_id;
    req.target_system = pm.cfg->system_id;
    req.target_component = pm.cfg->component_id;
    req.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    req.operation = operation;
    mavlink_msg_payload_operation_request_encode(TEST_REQ_SYSTEM_ID,
                                                 requester_component_id,
                                                 &msg, &req);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* The same from the suite's own requester, aimed at the current Instance. */
static void inject_operation_request(uint8_t operation, uint16_t function_id,
                                     uint32_t request_id, uint32_t session_id,
                                     uint64_t now_usec, struct pm_emit *out)
{
    inject_operation_request_as(TEST_REQ_COMPONENT_ID, operation, function_id,
                                request_id, session_id, pm.instance_epoch,
                                now_usec, out);
}

/* One-shot pull: parameter 2 selects the payload, 3 the Function and 4 the
 * record (resource_id, inhibit_id or measurement_id), zero wildcard at each
 * level. */
static void inject_request_report(uint32_t message_id, uint16_t function_selector,
                                  uint16_t record_selector, uint64_t now_usec,
                                  struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm.cfg->system_id, pm.cfg->component_id,
                                  MAV_CMD_REQUEST_MESSAGE, 0,
                                  message_id, 0.0f, (float)function_selector,
                                  (float)record_selector, 0.0f, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* MAV_CMD_SET_MESSAGE_INTERVAL at the payload and Function and record the
 * selectors name, zero wildcard at each level. */
static void inject_set_interval(uint32_t message_id, float interval_usec,
                                uint16_t function_selector,
                                uint16_t record_selector, uint64_t now_usec,
                                struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm.cfg->system_id, pm.cfg->component_id,
                                  MAV_CMD_SET_MESSAGE_INTERVAL, 0,
                                  (float)message_id, interval_usec,
                                  0.0f, (float)function_selector,
                                  (float)record_selector, 0.0f, 0.0f);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* ---- emit-collection readers ---- */

/* Count emitted messages of one kind. */
static uint8_t emit_count(const struct pm_emit *out, uint32_t msgid)
{
    uint8_t n = 0;
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid == msgid) {
            n++;
        }
    }
    return n;
}

/* First emitted message of one kind, or NULL. */
static const mavlink_message_t *emit_first(const struct pm_emit *out, uint32_t msgid)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid == msgid) {
            return &out->msgs[i];
        }
    }
    return NULL;
}

static bool find_payload_info(const struct pm_emit *out, uint16_t function_id,
                              mavlink_payload_info_t *info)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_INFO) {
            continue;
        }
        mavlink_msg_payload_info_decode(&out->msgs[i], info);
        if (info->function_id == function_id) {
            return true;
        }
    }
    return false;
}

static bool find_payload_state(const struct pm_emit *out, uint16_t function_id,
                               mavlink_payload_state_t *st)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_STATE) {
            continue;
        }
        mavlink_msg_payload_state_decode(&out->msgs[i], st);
        if (st->function_id == function_id) {
            return true;
        }
    }
    return false;
}

#endif /* PM_TEST_HELPERS_H */
