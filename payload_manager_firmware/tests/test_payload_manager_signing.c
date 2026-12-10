/* Signing behind a default-off switch (ticket 11).
 *
 * Seam: the payload manager core (init / tick / handle_message) plus the one
 * rule query the board's parser callback needs
 * (payload_manager_accept_unsigned). The core signs its own emit path; the
 * test packs peer frames the way the board's parsing unit consumes them.
 *
 * Timestamp decision recorded here and carried into the interface contract:
 * the signing timestamp is the SAME instance-monotonic microsecond clock the
 * reports stamp (observation_time_usec). Consequence: the library compares an
 * inbound wire timestamp against the local one as
 * `inbound + MAVLINK_SIGNING_TIMESTAMP_LIMIT * 100000 < local`, so with
 * microsecond ticks the freshness window is 60 * 100000 usec = 6 seconds,
 * NOT the minute its comment claims. The window check runs only when a signing
 * stream is first seen; an established stream is guarded by the replay rule.
 *
 * A device whose counter starts near zero against a peer whose counter starts
 * at wall-clock time is rejected outright, not merely judged stale: the
 * new-stream freshness check fails forever (the stream never establishes, so
 * every later frame is re-checked as new), but the rejection is not silent —
 * last_status reads MAVLINK_SIGNING_STATUS_OLD_TIMESTAMP. The contract records
 * the consequence: a bench peer must share the instance-monotonic basis.
 */

#include "pm_test_helpers.h"

static struct pm_config cfg;

static mavlink_status_t *comm0(void)
{
    return mavlink_get_channel_status(MAVLINK_COMM_0);
}

/* Start the manager on a copy of the bomb table with the signing switch set.
 * The core wires its own translation unit's channel state in init; the key
 * is test material only — no well-known bench key is assumed anywhere. The
 * test's own unit packs peer frames with the channel state it sets here. */
static void pm_setup_signing(bool enabled)
{
    cfg = pm_config_bomb;
    cfg.signing_enabled = enabled;
    payload_manager_init(&pm, &cfg);
    for (size_t i = 0; i < sizeof(pm.signing.secret_key); i++) {
        pm.signing.secret_key[i] = (uint8_t)(i + 1);
    }
    comm0()->signing = NULL;
    comm0()->signing_streams = NULL;
}

static bool is_signed(const mavlink_message_t *m)
{
    return (m->incompat_flags & MAVLINK_IFLAG_SIGNED) != 0;
}

/* The 48-bit timestamp the peer put in the signature block, read back. */
static uint64_t wire_tstamp(const mavlink_message_t *m)
{
    uint64_t t = 0;
    for (int i = 6; i >= 1; i--) {
        t = (t << 8) | m->signature[i];
    }
    return t;
}

/* A peer frame the bench produces without signing: the channel signs
 * nothing at pack time. */
static void inject_unsigned_command_long(uint16_t command, float p1, uint64_t now_usec,
                                struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_signing_t *saved = comm0()->signing;
    comm0()->signing = NULL;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm_config_bomb.system_id, pm_config_bomb.component_id,
                                  command, 0, p1, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    comm0()->signing = saved;
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* The frame the peer signs for the manager, exactly as the manager signs its
 * own outbound frames: through the channel's signing state at pack time. */
static void inject_signed_command_long(uint16_t command, float p1,
                                       mavlink_signing_t *peer,
                                       uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_signing_t *saved = comm0()->signing;
    comm0()->signing = peer;
    mavlink_msg_command_long_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                                  pm_config_bomb.system_id, pm_config_bomb.component_id,
                                  command, 0, p1, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    comm0()->signing = saved;
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* A receiver that shares the device's key. The check is what a bench peer
 * really does: the frame goes out through mavlink_msg_to_send_buffer and
 * back in through the receiver's own parser — the same shape as the board's
 * receive path — because the library's signature check hashes the checksum
 * bytes as the parser collects them. peer->last_status carries the reason
 * for a refusal, so a rejection is never silent. */
static void peer_make(mavlink_signing_t *peer, uint64_t timestamp_usec)
{
    memset(peer, 0, sizeof(*peer));
    memcpy(peer->secret_key, pm.signing.secret_key, sizeof(peer->secret_key));
    peer->link_id = pm.signing.link_id;
    peer->timestamp = timestamp_usec;
}

static bool peer_accepts(const mavlink_message_t *m, mavlink_signing_t *peer,
                         mavlink_signing_streams_t *streams)
{
    uint8_t buf[MAVLINK_MAX_PACKET_LEN];
    uint16_t n = mavlink_msg_to_send_buffer(buf, m);

    mavlink_status_t rx;
    memset(&rx, 0, sizeof(rx));
    rx.signing = peer;
    rx.signing_streams = streams;

    mavlink_message_t rxmsg;
    mavlink_message_t out_msg;
    mavlink_status_t out_status;
    uint8_t framing = 0;
    for (uint16_t i = 0; i < n; i++) {
        framing = mavlink_frame_char_buffer(&rxmsg, &rx, buf[i],
                                            &out_msg, &out_status);
    }
    return framing == MAVLINK_FRAMING_OK;
}

static void teardown(void)
{
    comm0()->signing = NULL;
    comm0()->signing_streams = NULL;
}

/* --- Switch defaults off: the device speaks unsigned, exactly as before --- */

static void test_signing_defaults_off_and_outbound_is_unsigned(void)
{
    struct pm_emit out;
    CHECK(pm_config_bomb.signing_enabled == false);

    pm_setup_signing(false);
    payload_manager_tick(&pm, 1000000ULL, &out);

    const mavlink_message_t *hb = emit_first(&out, MAVLINK_MSG_ID_HEARTBEAT);
    CHECK(hb != NULL);
    if (hb != NULL) {
        CHECK(!is_signed(hb));
        mavlink_heartbeat_t h;
        mavlink_msg_heartbeat_decode(hb, &h);
        CHECK(h.type == MAV_TYPE_GENERIC);
    }
    teardown();
}

static void test_unsigned_inbound_is_accepted_while_switch_is_off(void)
{
    struct pm_emit out;
    pm_setup_signing(false);

    /* The only traffic the bench produces is unsigned; the manager must
     * answer it, never silently discard it. */
    inject_unsigned_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_INFO,
                        5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 1);
    teardown();
}

/* --- Enabling signs outbound dialect traffic on the connector --- */

static void test_enabling_signs_outbound_and_the_peer_can_verify(void)
{
    struct pm_emit out;
    pm_setup_signing(true);

    payload_manager_tick(&pm, 2000000ULL, &out);
    const mavlink_message_t *hb = emit_first(&out, MAVLINK_MSG_ID_HEARTBEAT);
    CHECK(hb != NULL);
    if (hb == NULL) {
        teardown();
        return;
    }
    CHECK(is_signed(hb));

    mavlink_heartbeat_t h;
    mavlink_msg_heartbeat_decode(hb, &h);
    CHECK(h.type == MAV_TYPE_GENERIC);
    CHECK(h.custom_mode == PAYLOAD_ACTIVATION_STATE_DISARMED);

    /* A peer holding the same key verifies the frame. */
    mavlink_signing_t peer;
    peer_make(&peer, wire_tstamp(hb));
    mavlink_signing_streams_t streams;
    memset(&streams, 0, sizeof(streams));
    CHECK(peer_accepts(hb, &peer, &streams));
    CHECK(peer.last_status == MAVLINK_SIGNING_STATUS_OK);
    teardown();
}

/* --- The drop rule is tied to the same switch --- */

static void test_unsigned_inbound_is_dropped_when_switch_is_on(void)
{
    struct pm_emit out;
    pm_setup_signing(true);

    /* Unsigned, and not the signing setup: dropped without an answer. */
    inject_unsigned_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_INFO,
                        5000000ULL, &out);
    CHECK(out.count == 0);
    teardown();
}

static void test_signed_inbound_is_answered_when_switch_is_on(void)
{
    struct pm_emit out;
    pm_setup_signing(true);

    mavlink_signing_t peer;
    memset(&peer, 0, sizeof(peer));
    memcpy(peer.secret_key, pm.signing.secret_key, sizeof(peer.secret_key));
    peer.flags = MAVLINK_SIGNING_FLAG_SIGN_OUTGOING;
    peer.timestamp = 5000000ULL;

    inject_signed_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_INFO,
                               &peer, 5000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 1);

    /* The answers leave signed too. */
    const mavlink_message_t *ack = emit_first(&out, MAVLINK_MSG_ID_COMMAND_ACK);
    CHECK(ack != NULL && is_signed(ack));
    teardown();
}

/* --- Every unit that packs signs, not just the core's ---
 *
 * The signing state is per translation unit, so a pm_<file>_wire_channel()
 * call that payload_manager_init stops making leaves that one file's frames
 * unsigned while every other frame still verifies. The guard is therefore
 * every frame in the emit set, never one message picked by id — and one
 * message per emitting unit has to be named as due, or a unit that emits
 * nothing passes the loop without signing anything. */
static void check_every_frame_signed(const struct pm_emit *out)
{
    for (uint8_t i = 0; i < out->count; i++) {
        CHECK(is_signed(&out->msgs[i]));
    }
}

static void test_every_unit_that_packs_signs_its_frames(void)
{
    struct pm_emit out;
    pm_setup_signing(true);

    mavlink_signing_t peer;
    memset(&peer, 0, sizeof(peer));
    memcpy(peer.secret_key, pm.signing.secret_key, sizeof(peer.secret_key));
    peer.flags = MAVLINK_SIGNING_FLAG_SIGN_OUTGOING;

    /* payload_manager.c's heartbeat and pm_events.c's sequence broadcast. */
    payload_manager_tick(&pm, 4000000ULL, &out);
    check_every_frame_signed(&out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_HEARTBEAT) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_CURRENT_EVENT_SEQUENCE) == 1);

    /* pm_reports.c's record and pm_streaming.c's answer to the command. */
    peer.timestamp = 5000000ULL;
    inject_signed_command_long(MAV_CMD_REQUEST_MESSAGE, MAVLINK_MSG_ID_PAYLOAD_INFO,
                               &peer, 5000000ULL, &out);
    check_every_frame_signed(&out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_INFO) == 2);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_COMMAND_ACK) == 1);

    /* pm_catalogue.c's served-document status. */
    peer.timestamp = 6000000ULL;
    inject_signed_command_long(MAV_CMD_REQUEST_MESSAGE,
                               MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS,
                               &peer, 6000000ULL, &out);
    check_every_frame_signed(&out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS) == 1);

    /* pm_operations.c's answer to an operation request, packed on this unit's
     * channel by the shared injector: sign it with the peer here. */
    peer.timestamp = 7000000ULL;
    mavlink_signing_t *saved = comm0()->signing;
    comm0()->signing = &peer;
    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 1, 77, 7000000ULL, &out);
    comm0()->signing = saved;
    check_every_frame_signed(&out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) == 1);
    teardown();
}

static void test_setup_signing_is_the_drop_rules_exception(void)
{
    pm_setup_signing(true);
    CHECK(payload_manager_accept_unsigned(&pm, MAVLINK_MSG_ID_SETUP_SIGNING));
    CHECK(!payload_manager_accept_unsigned(&pm, MAVLINK_MSG_ID_COMMAND_LONG));
    teardown();

    pm_setup_signing(false);
    CHECK(payload_manager_accept_unsigned(&pm, MAVLINK_MSG_ID_SETUP_SIGNING));
    CHECK(payload_manager_accept_unsigned(&pm, MAVLINK_MSG_ID_COMMAND_LONG));
    teardown();
}

/* --- The signing timestamp is the report clock --- */

static void test_signing_timestamp_shares_the_report_clock(void)
{
    struct pm_emit out;
    pm_setup_signing(true);

    /* A stale value in the signing state must not survive a tick: the board
     * drives every core entry point with the same uptime clock. */
    pm.signing.timestamp = 1000ULL;
    payload_manager_tick(&pm, 1234567890ULL, &out);
    const mavlink_message_t *hb = emit_first(&out, MAVLINK_MSG_ID_HEARTBEAT);
    CHECK(hb != NULL);
    if (hb != NULL) {
        CHECK(wire_tstamp(hb) == 1234567890ULL);
    }

    /* One clock for both: the report stamps now_usec and the signature
     * timestamp is the same clock, within the packets emitted by one call. */
    mavlink_signing_t peer;
    memset(&peer, 0, sizeof(peer));
    memcpy(peer.secret_key, pm.signing.secret_key, sizeof(peer.secret_key));
    peer.flags = MAVLINK_SIGNING_FLAG_SIGN_OUTGOING;
    peer.timestamp = 1234567891ULL;

    inject_signed_command_long(MAV_CMD_REQUEST_MESSAGE,
                               MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS,
                               &peer, 1234600000ULL, &out);
    const mavlink_message_t *cs =
        emit_first(&out, MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS);
    CHECK(cs != NULL);
    if (cs != NULL) {
        mavlink_payload_catalogue_status_t c;
        mavlink_msg_payload_catalogue_status_decode(cs, &c);
        CHECK(c.observation_time_usec == 1234600000ULL);
        CHECK(wire_tstamp(cs) == 1234600000ULL);
    }
    teardown();
}

static void test_wire_timestamps_never_repeat_within_one_clock(void)
{
    struct pm_emit out;
    pm_setup_signing(true);

    payload_manager_tick(&pm, 10000000ULL, &out);
    uint64_t first = wire_tstamp(emit_first(&out, MAVLINK_MSG_ID_HEARTBEAT));

    /* The board polls again before the millisecond clock moves; the
     * per-packet increment must keep the wire timestamp rising, or a peer
     * judges the next frame a replay. */
    payload_manager_tick(&pm, 10000000ULL, &out);
    const mavlink_message_t *hb = emit_first(&out, MAVLINK_MSG_ID_HEARTBEAT);
    CHECK(hb == NULL); /* heartbeat not due again after 0 ms */

    payload_manager_tick(&pm, 11000000ULL, &out);
    hb = emit_first(&out, MAVLINK_MSG_ID_HEARTBEAT);
    CHECK(hb != NULL);
    if (hb != NULL) {
        CHECK(wire_tstamp(hb) > first);
    }
    teardown();
}

/* --- The freshness window is chosen: microseconds, so 6 seconds --- */

static mavlink_message_t signed_heartbeat_at(uint64_t wire_timestamp_usec)
{
    mavlink_signing_t tx;
    memset(&tx, 0, sizeof(tx));
    memcpy(tx.secret_key, pm.signing.secret_key, sizeof(tx.secret_key));
    tx.flags = MAVLINK_SIGNING_FLAG_SIGN_OUTGOING;
    tx.timestamp = wire_timestamp_usec;

    mavlink_signing_t *saved = comm0()->signing;
    comm0()->signing = &tx;
    mavlink_message_t msg;
    mavlink_msg_heartbeat_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID, &msg,
                               MAV_TYPE_GENERIC, MAV_AUTOPILOT_INVALID, 0, 0,
                               MAV_STATE_ACTIVE);
    comm0()->signing = saved;
    return msg;
}

static void test_freshness_window_is_six_seconds_of_microseconds(void)
{
    pm_setup_signing(true);

    /* Receiver at 10 s uptime. A frame 7 s old already fails: if the window
     * were the minute the library comment claims, it would pass. */
    mavlink_signing_t peer;
    peer_make(&peer, 10000000ULL);
    mavlink_signing_streams_t streams;
    memset(&streams, 0, sizeof(streams));
    mavlink_message_t old = signed_heartbeat_at(3000000ULL);
    CHECK(!peer_accepts(&old, &peer, &streams));
    CHECK(peer.last_status == MAVLINK_SIGNING_STATUS_OLD_TIMESTAMP);

    /* Exactly 6 s old still passes: the window is 60 * 100000 usec. */
    peer_make(&peer, 10000000ULL);
    memset(&streams, 0, sizeof(streams));
    mavlink_message_t edge = signed_heartbeat_at(4000000ULL);
    CHECK(peer_accepts(&edge, &peer, &streams));
    CHECK(peer.last_status == MAVLINK_SIGNING_STATUS_OK);
    teardown();
}

/* --- Near-zero device counter against a wall-clock peer --- */

/* 2026-01-01T00:00:00Z in microseconds. */
#define WALL_CLOCK_USEC 1767225600000000ULL

static void test_near_zero_counter_is_rejected_by_wall_clock_peer_visibly(void)
{
    pm_setup_signing(true);

    /* The device signs with uptime microseconds: near zero after boot. */
    mavlink_message_t device_frame = signed_heartbeat_at(1000000ULL);

    mavlink_signing_t peer;
    peer_make(&peer, WALL_CLOCK_USEC);
    mavlink_signing_streams_t peer_streams;
    memset(&peer_streams, 0, sizeof(peer_streams));

    /* A peer whose counter starts at wall-clock time rejects it outright —
     * and not silently: the reason is recorded for the diagnosis. */
    CHECK(!peer_accepts(&device_frame, &peer, &peer_streams));
    CHECK(peer.last_status == MAVLINK_SIGNING_STATUS_OLD_TIMESTAMP);
    /* The stream never establishes, so every later frame meets the same
     * new-stream rejection: the link is closed until the bases agree. */
    CHECK(peer_streams.num_signing_streams == 0);

    /* The device itself is not stranded in the other direction: a
     * wall-clock-signed frame (truncated to 48 bits on the wire) passes the
     * device's uptime-based check. */
    mavlink_message_t peer_frame = signed_heartbeat_at(WALL_CLOCK_USEC);
    mavlink_signing_t device_peer;
    peer_make(&device_peer, 1000000ULL);
    mavlink_signing_streams_t device_streams;
    memset(&device_streams, 0, sizeof(device_streams));
    CHECK(peer_accepts(&peer_frame, &device_peer, &device_streams));
    CHECK(device_peer.last_status == MAVLINK_SIGNING_STATUS_OK);
    teardown();
}

int main(void)
{
    test_signing_defaults_off_and_outbound_is_unsigned();
    test_unsigned_inbound_is_accepted_while_switch_is_off();
    test_enabling_signs_outbound_and_the_peer_can_verify();
    test_unsigned_inbound_is_dropped_when_switch_is_on();
    test_signed_inbound_is_answered_when_switch_is_on();
    test_every_unit_that_packs_signs_its_frames();
    test_setup_signing_is_the_drop_rules_exception();
    test_signing_timestamp_shares_the_report_clock();
    test_wire_timestamps_never_repeat_within_one_clock();
    test_freshness_window_is_six_seconds_of_microseconds();
    test_near_zero_counter_is_rejected_by_wall_clock_peer_visibly();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
