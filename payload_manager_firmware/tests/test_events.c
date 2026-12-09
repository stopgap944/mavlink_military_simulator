/* Bound events, the sequence broadcast, and the request-for-missed exchange.
 *
 * Seam: the payload manager core. Configuration and an injected clock in,
 * inbound frames in, emitted messages out. Every assertion is on what the
 * core emits — the EVENT frames with their ids and sequences, the
 * CURRENT_EVENT_SEQUENCE broadcasts, and what a REQUEST_EVENT gets back —
 * never on internal fields.
 *
 * Normative clauses: generic_payload.md § Events — a payload's events reach
 * a Client as EVENT messages "when its profile binds them", events "use the
 * output path's reserve for change-driven traffic", the first three
 * arguments of every bound event are payload_id, function_id and
 * instance_epoch (§ Event Bindings), and the checklist sends "EVENT for
 * each bound event, and CURRENT_EVENT_SEQUENCE" and answers REQUEST_EVENT
 * "with EVENT or RESPONSE_EVENT_ERROR". The timing and shape law is the
 * Events interface (https://mavlink.io/en/services/events.html, Sending
 * Events): a new uint16 sequence per event wrapping at 65535, broadcast
 * destinations, a retransmit buffer, the CURRENT_EVENT_SEQUENCE broadcast
 * "at a regular interval (nominally every 3 seconds)" carrying the reset
 * flag after a sequence reset, and the REQUEST_EVENT answer per sequence —
 * a buffered EVENT re-sent, otherwise RESPONSE_EVENT_ERROR with reason
 * UNAVAILABLE and sequence_oldest_available the oldest buffered sequence
 * after the requested one.
 *
 * The bound events are row data (issue #33): each row's profile binds the
 * completion of the Function that carries the profile and the seeded
 * fault's landing and clearing, under event ids composing the row's
 * eventScope — its component id, 190 — with the profile eventIds 1, 2 and
 * 3. A Client that never requests events still sees them arrive; the
 * pre-existing suites prove the rest of the wire is unchanged.
 */
#include "pm_test_helpers.h"

/* The rows' component id is the eventScope every bound id composes with. */
#define EVENT_SCOPE 190u
#define EVENT_ID_ACTIVATION_COMPLETED ((uint32_t)(((EVENT_SCOPE) << 24) | 1u))
#define EVENT_ID_FAULT_RAISED ((uint32_t)(((EVENT_SCOPE) << 24) | 2u))
#define EVENT_ID_FAULT_CLEARED ((uint32_t)(((EVENT_SCOPE) << 24) | 3u))

static struct pm_config cfg_local;

static void pm_setup(void)
{
    payload_manager_init(&pm, &pm_config_bomb);
}

/* The bomb with the seeded fault timer set to strike once, exactly one
 * second after the first tick, and to clear one second after that. */
static void pm_setup_faulting(void)
{
    cfg_local = pm_config_bomb;
    cfg_local.fault_profile = PM_FAULT_PROFILE_SELF_CLEARING;
    cfg_local.fault_gap_min_usec = 1000000;
    cfg_local.fault_gap_max_usec = 1000000;
    cfg_local.fault_clear_hold_usec = 1000000;
    payload_manager_init(&pm, &cfg_local);
}

/* The firearm: a 30-round magazine, so one Function can complete activation
 * after activation and drive the sequence and the ring. */
static void pm_setup_firearm(void)
{
    payload_manager_init(&pm, &pm_config_firearm);
}

static uint16_t ev_le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint64_t ev_le64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) {
        v = (v << 8) | p[i];
    }
    return v;
}

static bool find_event(const struct pm_emit *out, mavlink_event_t *ev)
{
    const mavlink_message_t *m = emit_first(out, MAVLINK_MSG_ID_EVENT);
    if (m == NULL) {
        return false;
    }
    mavlink_msg_event_decode(m, ev);
    return true;
}

static bool find_sequence(const struct pm_emit *out,
                          mavlink_current_event_sequence_t *cs)
{
    const mavlink_message_t *m =
        emit_first(out, MAVLINK_MSG_ID_CURRENT_EVENT_SEQUENCE);
    if (m == NULL) {
        return false;
    }
    mavlink_msg_current_event_sequence_decode(m, cs);
    return true;
}

static bool find_event_error(const struct pm_emit *out,
                             mavlink_response_event_error_t *er)
{
    const mavlink_message_t *m =
        emit_first(out, MAVLINK_MSG_ID_RESPONSE_EVENT_ERROR);
    if (m == NULL) {
        return false;
    }
    mavlink_msg_response_event_error_decode(m, er);
    return true;
}

static bool find_status(const struct pm_emit *out, uint32_t request_id,
                        mavlink_payload_operation_status_t *s)
{
    for (uint8_t i = 0; i < out->count; i++) {
        if (out->msgs[i].msgid != MAVLINK_MSG_ID_PAYLOAD_OPERATION_STATUS) {
            continue;
        }
        mavlink_msg_payload_operation_status_decode(&out->msgs[i], s);
        if (s->request_id == request_id) {
            return true;
        }
    }
    return false;
}

/* A REQUEST_EVENT for one sequence, addressed at this manager from the
 * shared test Client. */
static void inject_request_event(uint16_t first, uint16_t last,
                                 uint64_t now_usec, struct pm_emit *out)
{
    mavlink_message_t msg;
    mavlink_msg_request_event_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID,
                                   &msg, pm.cfg->system_id,
                                   pm.cfg->component_id, first, last);
    payload_manager_handle_message(&pm, &msg, now_usec, out);
}

/* Arm then activate one Function on a zero-duration row: the grant answers
 * EXECUTING and the next tick closes the run. */
static void arm_then_activate(uint16_t function_id, uint32_t request_id,
                              uint64_t t_arm, uint64_t t_activate,
                              struct pm_emit *out)
{
    inject_operation_request(PAYLOAD_OPERATION_ARM, function_id, request_id,
                             77, t_arm, out);
    inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, function_id,
                             request_id + 1, 77, t_activate, out);
}

/* ---- A completion of the Function whose profile binds the events puts an
 * EVENT on the wire — from the change-driven reserve, with no REQUEST_EVENT
 * ever sent — carrying the composed id, the first sequence, the broadcast
 * destination and the identity arguments, beside the status and state
 * report that rode the completion before events existed.
 */
static void test_completion_event_from_the_reserve(void)
{
    struct pm_emit out;
    pm_setup();

    arm_then_activate(1, 700, 2000000ULL, 2100000ULL, &out);
    payload_manager_tick(&pm, 2200000ULL, &out);

    mavlink_event_t ev;
    CHECK(find_event(&out, &ev));
    CHECK(ev.id == EVENT_ID_ACTIVATION_COMPLETED);
    CHECK(ev.sequence == 1);
    CHECK(ev.destination_system == 0);
    CHECK(ev.destination_component == MAV_COMP_ID_ALL);
    /* The identity arguments first: payload_id, function_id, instance_epoch,
     * little-endian, and nothing after them — these events notify and carry
     * no data of their own. */
    CHECK(ev_le16(&ev.arguments[0]) == pm.cfg->payload_id);
    CHECK(ev_le16(&ev.arguments[2]) == 1);
    CHECK(ev_le64(&ev.arguments[4]) == pm.instance_epoch);
    CHECK(ev.log_levels == ((6u << 4) | 6u)); /* info, internal and external */

    /* The completion's own traffic is unchanged beside it: the final status
     * and the change-driven state report both rode this tick before, and
     * still do. */
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 701, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    CHECK(s.result == PAYLOAD_OPERATION_RESULT_SUCCESS);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 1, &st));
}

/* ---- The binding gates emission: the firearm's full-auto Function completes
 * its own activation and sends no EVENT, because no profile is bound to it
 * and § Events lets a payload's events through only the bindings. The rest
 * of the completion traffic is what it always was.
 */
static void test_unbound_function_completes_without_event(void)
{
    struct pm_emit out;
    pm_setup_firearm();

    arm_then_activate(2, 710, 2000000ULL, 2100000ULL, &out);
    payload_manager_tick(&pm, 2200000ULL, &out);

    CHECK(emit_count(&out, MAVLINK_MSG_ID_EVENT) == 0);
    mavlink_payload_operation_status_t s;
    CHECK(find_status(&out, 711, &s));
    CHECK(s.stage == PAYLOAD_OPERATION_STAGE_COMPLETED);
    mavlink_payload_state_t st;
    CHECK(find_payload_state(&out, 2, &st));
}

/* ---- The seeded fault is a bound occurrence too: landing puts
 * fault_raised on the wire and its self-clearing expiry puts
 * fault_cleared, each a fresh sequence number, under the identity of the
 * Function whose profile binds them.
 */
static void test_fault_raise_and_clear_are_events(void)
{
    struct pm_emit out;
    pm_setup_faulting();

    payload_manager_tick(&pm, 500000ULL, &out); /* arms the strike timer */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_EVENT) == 0);

    payload_manager_tick(&pm, 1600000ULL, &out); /* the fault lands */
    mavlink_event_t ev;
    CHECK(find_event(&out, &ev));
    CHECK(ev.id == EVENT_ID_FAULT_RAISED);
    CHECK(ev.sequence == 1);
    CHECK(ev_le16(&ev.arguments[2]) == 1); /* filed under the bound Function */
    CHECK(ev.log_levels == ((4u << 4) | 4u)); /* warning */

    payload_manager_tick(&pm, 2700000ULL, &out); /* and clears on its timer */
    CHECK(find_event(&out, &ev));
    CHECK(ev.id == EVENT_ID_FAULT_CLEARED);
    CHECK(ev.sequence == 2);
    CHECK(ev.log_levels == ((5u << 4) | 5u)); /* notice */
}

/* ---- CURRENT_EVENT_SEQUENCE per the law: a regular broadcast (nominally
 * every 3 seconds) of the latest sequence, not before the interval; the
 * first broadcast after the component reboot carries the reset flag and no
 * later one does; and the broadcast carries the latest sequence, including
 * one no Client ever received.
 */
static void test_current_event_sequence_periodic(void)
{
    struct pm_emit out;
    pm_setup();

    payload_manager_tick(&pm, 1000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_CURRENT_EVENT_SEQUENCE) == 0);
    payload_manager_tick(&pm, 2000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_CURRENT_EVENT_SEQUENCE) == 0);

    payload_manager_tick(&pm, 3000000ULL, &out);
    mavlink_current_event_sequence_t cs;
    CHECK(find_sequence(&out, &cs));
    CHECK(cs.sequence == 0); /* nothing sent yet: the latest is none */
    CHECK((cs.flags & MAV_EVENT_CURRENT_SEQUENCE_FLAGS_RESET) != 0);

    arm_then_activate(1, 720, 3100000ULL, 3200000ULL, &out);
    payload_manager_tick(&pm, 3300000ULL, &out); /* EVENT 1, no broadcast yet */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_EVENT) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_CURRENT_EVENT_SEQUENCE) == 0);

    payload_manager_tick(&pm, 6400000ULL, &out);
    CHECK(find_sequence(&out, &cs));
    CHECK(cs.sequence == 1); /* the Client never asked; the number says so */
    CHECK(cs.flags == 0);    /* the reset flag rode the first one only */

    payload_manager_tick(&pm, 7000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_CURRENT_EVENT_SEQUENCE) == 0);
}

/* ---- REQUEST_EVENT for a sequence still buffered re-sends that EVENT —
 * the same frame the Client missed — and nothing else answers.
 */
static void test_request_of_buffered_event_resends_it(void)
{
    struct pm_emit out;
    pm_setup();

    arm_then_activate(1, 730, 2000000ULL, 2100000ULL, &out);
    payload_manager_tick(&pm, 2200000ULL, &out);

    inject_request_event(1, 1, 2300000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_EVENT) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_RESPONSE_EVENT_ERROR) == 0);
    mavlink_event_t ev;
    CHECK(find_event(&out, &ev));
    CHECK(ev.sequence == 1);
    CHECK(ev.id == EVENT_ID_ACTIVATION_COMPLETED);
    CHECK(ev_le64(&ev.arguments[4]) == pm.instance_epoch);
}

/* ---- REQUEST_EVENT for a sequence the manager never sent gets
 * RESPONSE_EVENT_ERROR addressed to the requester: the requested sequence,
 * reason UNAVAILABLE, and sequence_oldest_available the next sequence that
 * exists to be had — with nothing buffered, the next one to be issued.
 */
static void test_request_of_unknown_sequence_errors(void)
{
    struct pm_emit out;
    pm_setup();

    inject_request_event(0, 0, 2000000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_RESPONSE_EVENT_ERROR) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_EVENT) == 0);
    mavlink_response_event_error_t er;
    CHECK(find_event_error(&out, &er));
    CHECK(er.sequence == 0);
    CHECK(er.reason == MAV_EVENT_ERROR_REASON_UNAVAILABLE);
    CHECK(er.sequence_oldest_available == 1);
    CHECK(er.target_system == TEST_REQ_SYSTEM_ID);
    CHECK(er.target_component == TEST_REQ_COMPONENT_ID);
}

/* ---- A wrapped-range request is answered per sequence: first through
 * last, each with its buffered EVENT.
 */
static void test_range_request_answers_each_sequence(void)
{
    struct pm_emit out;
    pm_setup_firearm();

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 739, 77, 1900000ULL,
                             &out);
    for (uint8_t i = 0; i < 3; i++) {
        inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1,
                                 (uint32_t)(740 + 2 * i), 77,
                                 2000000ULL + 100000ULL * i, &out);
        payload_manager_tick(&pm, 2050000ULL + 100000ULL * i, &out);
        /* Each completion puts exactly its one EVENT on the wire. */
        CHECK(emit_count(&out, MAVLINK_MSG_ID_EVENT) == 1);
    }

    inject_request_event(1, 2, 2500000ULL, &out);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_EVENT) == 2);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_RESPONSE_EVENT_ERROR) == 0);
}

/* ---- The ring is the retransmit buffer the law names, and its wrap the
 * loss it warns of: ten completions fill and roll the ring past its
 * PM_EVENT_RING slots, so the first sequences are gone — an error with
 * the oldest buffered sequence, while the held ones still re-send.
 */
static void test_ring_eviction_answers_unavailable(void)
{
    struct pm_emit out;
    pm_setup_firearm();

    /* The ring keeps the last PM_EVENT_RING of the ten, so the first
     * 10 - PM_EVENT_RING are evicted and every error from there names
     * the oldest still held. Read from the macro rather than spelled
     * out, the expectations hold at the default 8 and at the Nucleo's
     * 4 (PR #65), which the variant run compiles (#67). */
    const uint16_t oldest_held = (uint16_t)(10u - PM_EVENT_RING + 1u);

    inject_operation_request(PAYLOAD_OPERATION_ARM, 1, 759, 77, 900000ULL,
                             &out);
    for (uint8_t i = 0; i < 10; i++) {
        inject_operation_request(PAYLOAD_OPERATION_ACTIVATE, 1,
                                 (uint32_t)(760 + 2 * i), 77,
                                 1000000ULL + 100000ULL * i, &out);
        payload_manager_tick(&pm, 1050000ULL + 100000ULL * i, &out);
    }

    inject_request_event(1, 1, 2100000ULL, &out); /* evicted */
    mavlink_response_event_error_t er;
    CHECK(find_event_error(&out, &er));
    CHECK(er.sequence == 1);
    CHECK(er.reason == MAV_EVENT_ERROR_REASON_UNAVAILABLE);
    CHECK(er.sequence_oldest_available == oldest_held);

    inject_request_event(2, 2, 2200000ULL, &out); /* evicted too */
    CHECK(find_event_error(&out, &er));
    CHECK(er.sequence_oldest_available == oldest_held);

    inject_request_event(oldest_held, oldest_held, 2300000ULL,
                         &out); /* the oldest held */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_EVENT) == 1);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_RESPONSE_EVENT_ERROR) == 0);

    inject_request_event(10, 10, 2400000ULL, &out); /* the newest */
    CHECK(emit_count(&out, MAVLINK_MSG_ID_EVENT) == 1);

    /* The wrap the range request is named for: first > last walks forward
     * from 9 past the top of the uint16 space and around to 2, each
     * sequence answered in turn. The held 9 and 10 re-send verbatim; from
     * 11 the walk answers sequences that were never issued, each with an
     * error naming the oldest held sequence, and the full range is longer
     * than one emit set, so the answer stops at PM_MAX_EMIT frames with
     * the rest left for the Client to re-ask (the handler's shortcut).
     * A walk that read first..last as ascending would answer none of this. */
    inject_request_event(9, 2, 2500000ULL, &out);
    mavlink_event_t ev;
    CHECK(out.count == PM_MAX_EMIT);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_EVENT) == 2);
    CHECK(emit_count(&out, MAVLINK_MSG_ID_RESPONSE_EVENT_ERROR) ==
          PM_MAX_EMIT - 2);
    for (uint8_t i = 0; i < out.count; i++) {
        if (i < 2) {
            CHECK(out.msgs[i].msgid == MAVLINK_MSG_ID_EVENT);
            mavlink_msg_event_decode(&out.msgs[i], &ev);
            CHECK(ev.sequence == (uint16_t)(9u + i));
            CHECK(ev.id == EVENT_ID_ACTIVATION_COMPLETED);
        } else {
            CHECK(out.msgs[i].msgid == MAVLINK_MSG_ID_RESPONSE_EVENT_ERROR);
            mavlink_msg_response_event_error_decode(&out.msgs[i], &er);
            CHECK(er.sequence == (uint16_t)(9u + i));
            CHECK(er.reason == MAV_EVENT_ERROR_REASON_UNAVAILABLE);
            CHECK(er.sequence_oldest_available == oldest_held);
        }
    }
}

/* ---- REQUEST_EVENT aimed at another component is silence: the sequence
 * belongs to this component and someone else's events are not ours.
 */
static void test_request_for_another_component_is_quiet(void)
{
    struct pm_emit out;
    pm_setup();

    mavlink_message_t msg;
    mavlink_msg_request_event_pack(TEST_REQ_SYSTEM_ID, TEST_REQ_COMPONENT_ID,
                                   &msg, pm.cfg->system_id, 99, 1, 1);
    payload_manager_handle_message(&pm, &msg, 2000000ULL, &out);
    CHECK(out.count == 0);
}

/* ---- The sequence belongs to the sending component, not the Instance:
 * an instance-only restart keeps counting and raises no second reset, and
 * the events after it carry the new instance_epoch in their identity
 * arguments, which is how a Client sets them aside.
 */
static void test_sequence_survives_instance_restart(void)
{
    struct pm_emit out;
    pm_setup();

    payload_manager_tick(&pm, 3000000ULL, &out); /* consumes the boot reset */
    mavlink_current_event_sequence_t cs;
    CHECK(find_sequence(&out, &cs));
    CHECK((cs.flags & MAV_EVENT_CURRENT_SEQUENCE_FLAGS_RESET) != 0);

    arm_then_activate(1, 770, 3100000ULL, 3200000ULL, &out);
    payload_manager_tick(&pm, 3300000ULL, &out);
    mavlink_event_t ev;
    CHECK(find_event(&out, &ev));
    CHECK(ev.sequence == 1);
    CHECK(ev_le64(&ev.arguments[4]) == pm.instance_epoch);
    uint64_t epoch_before = pm.instance_epoch;

    payload_manager_restart_instance(&pm, 3500000ULL, &out);

    arm_then_activate(1, 780, 3600000ULL, 3700000ULL, &out);
    payload_manager_tick(&pm, 3800000ULL, &out);
    CHECK(find_event(&out, &ev));
    CHECK(ev.sequence == 2); /* counting, not restarted */
    CHECK(ev_le64(&ev.arguments[4]) != epoch_before); /* the new Instance */
    CHECK(ev_le64(&ev.arguments[4]) == pm.instance_epoch);

    payload_manager_tick(&pm, 6100000ULL, &out); /* next scheduled broadcast */
    CHECK(find_sequence(&out, &cs));
    CHECK(cs.sequence == 2);
    CHECK(cs.flags == 0); /* the restart was not a component reset */
}

int main(void)
{
    test_completion_event_from_the_reserve();
    test_unbound_function_completes_without_event();
    test_fault_raise_and_clear_are_events();
    test_current_event_sequence_periodic();
    test_request_of_buffered_event_resends_it();
    test_request_of_unknown_sequence_errors();
    test_range_request_answers_each_sequence();
    test_ring_eviction_answers_unavailable();
    test_request_for_another_component_is_quiet();
    test_sequence_survives_instance_restart();

    if (g_failures == 0) {
        printf("ALL TESTS PASSED\n");
        return 0;
    }
    printf("%d TEST(S) FAILED\n", g_failures);
    return 1;
}
