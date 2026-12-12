/* Payload Manager operations: the operation request and cancellation
 * exchange, its records, PROFILE requests and the advancement of runs. */

#include "payload_manager_priv.h"

#include <stdio.h>
#include <string.h>

void pm_operations_wire_channel(struct payload_manager *pm)
{
    pm_channel_attach_signing(pm);
}

/* The capability a generic operation requires, 0 for an operation that is not
 * one of the generic set (PROFILE, an unrecognised value). The probe (NONE)
 * is answered before this lookup: step 6 refuses it, so no capability applies
 * to it. Never compare an operation value against a state or another
 * enum: the codewords collide. */
static uint32_t capability_for_operation(uint8_t operation)
{
    switch (operation) {
    case PAYLOAD_OPERATION_ARM:
        return PAYLOAD_CAPABILITY_FLAGS_ARM;
    case PAYLOAD_OPERATION_DISARM:
        return PAYLOAD_CAPABILITY_FLAGS_DISARM;
    case PAYLOAD_OPERATION_ACTIVATE:
        return PAYLOAD_CAPABILITY_FLAGS_ACTIVATE;
    case PAYLOAD_OPERATION_DEACTIVATE:
        return PAYLOAD_CAPABILITY_FLAGS_DEACTIVATE;
    case PAYLOAD_OPERATION_RESET:
        return PAYLOAD_CAPABILITY_FLAGS_RESET;
    case PAYLOAD_OPERATION_RUN_SELF_TEST:
        return PAYLOAD_CAPABILITY_FLAGS_SELF_TEST;
    default:
        return 0;
    }
}

/* Whether ACTIVATE's lifecycle precondition is met (§ Lifecycle
 * Preconditions, checked at step 13): "Generic ACTIVATE ... on a function that
 * can report ARMED" is accepted while ARMED — "so no request arms and activates
 * it in one step" — and "on a function that cannot report ARMED" while
 * INACTIVE. A continuous Function that is already ACTIVE is not answered here:
 * that request is not a precondition failure but the "already in the state the
 * operation leads to" answer, handled with the request below. */
static bool activate_precondition_met(const struct pm_function_config *fn,
                                      uint8_t activation_state)
{
    if (activation_state == PAYLOAD_ACTIVATION_STATE_ARMED) {
        return true;
    }
    return activation_state == PAYLOAD_ACTIVATION_STATE_INACTIVE &&
           !pm_function_can_be_armed(fn);
}

/* A generic stop is a DISARM or DEACTIVATE of a Function that does not
 * advertise PROTECTIVE (§ Stops): "A stop is a generic `DISARM` or
 * `DEACTIVATE`, or a `PROFILE` action whose `lifecycleEffect` is `disarm` or
 * `deactivate`, of a function that does not advertise `PROTECTIVE`." A
 * protective Function's DISARM/DEACTIVATE removes a protection and gets none
 * of the stop's exceptions, so it keeps the usual step-8 epoch check. This
 * helper stays the generic pair; the PROFILE stop beside it is the
 * classification's p.is_stop (issue #36), which carries the same PROTECTIVE
 * exclusion. */
static bool is_generic_stop(uint8_t operation, const struct pm_function_config *fn)
{
    if (operation != PAYLOAD_OPERATION_DISARM &&
        operation != PAYLOAD_OPERATION_DEACTIVATE) {
        return false;
    }
    return (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE) == 0;
}

/* ---- PROFILE requests: resolution and the typed payload (issue #36) ----
 *
 * The stance on RFC 8785: the dialect demands the input be the canonical
 * serialisation of a value that conforms to the declared schema, and the
 * output be one the manager reports. The output side is canonical by
 * construction here — the manager serialises every value itself. The input
 * side is checked by the grammar the bound schemas make possible (below). */

/* The profile entry that declares the action_id or property_id the request
 * names — action requests look among the action entries, property requests
 * among the property entries. Step 10 uses this as "finds the profile that
 * declares action_id or property_id" (one profile is bound per Function, so
 * the declaring profile is the bound one), and step 11 to check the binding
 * against the entry. NULL when nothing declares it. */
static const struct pm_profile_entry *profile_declaring(
    const struct pm_function_config *fn, bool property_request, uint16_t id)
{
    if (fn == NULL || fn->profile_id == NULL) {
        return NULL;
    }
    for (uint8_t i = 0; i < fn->profile_entry_count; i++) {
        const struct pm_profile_entry *pe = &fn->profile_entries[i];
        if (pe->item == PM_PROFILE_ITEM_EVENT) {
            continue; /* a bound eventId is no PROFILE request id (issue #33) */
        }
        if ((pe->item == PM_PROFILE_ITEM_ACTION) == property_request) {
            continue; /* an action id cannot name a property, nor the reverse */
        }
        if (pe->id == id) {
            return pe;
        }
    }
    return NULL;
}

/* Whether the input bytes are the RFC 8785 serialisation of one integer
 * within the declared range — the whole of step 12 for the properties bound
 * here, whose effective value schema is `integer` with minimum and maximum.
 * A canonical integer is '-'? digits, no leading zero (and not "-0", whose
 * canonical form is "0"): no whitespace, no '+', no fraction or exponent —
 * "1.0" decodes to the value but is not its canonical form, so it gets
 * INVALID_INPUT like anything else that is not the serialisation.
 * shortcut: complete only for the integer scalars bound; binding a string,
 * number, enum or object property, or any action inputSchema, needs a full
 * RFC 8785 canonical-input validator, when upgrade this grammar. */
static bool canonical_int_value(const uint8_t *input, uint8_t len,
                                int32_t minimum, int32_t maximum,
                                int32_t *value)
{
    if (len == 0 || len > 11) {
        return false;
    }
    uint8_t i = 0;
    const bool negative = (input[0] == '-');
    if (negative) {
        i = 1;
    }
    if (i == len || input[i] < '0' || input[i] > '9') {
        return false;
    }
    if (input[i] == '0' && len - i > 1) {
        return false;
    }
    int64_t v = 0;
    for (; i < len; i++) {
        if (input[i] < '0' || input[i] > '9') {
            return false;
        }
        v = v * 10 + (input[i] - '0');
        if (v > 2147483648LL) {
            return false; /* beyond any int32 range, so beyond any bound */
        }
    }
    if (negative) {
        v = -v;
        if (v == 0) {
            return false; /* "-0": the canonical form is "0" */
        }
    }
    if (v < minimum || v > maximum) {
        return false;
    }
    *value = (int32_t)v;
    return true;
}

/* The RFC 8785 serialisation of an integer, which for these values is the
 * plain digits. Returns the byte count (an int32 needs at most 11). */
static uint8_t canonical_json_int(int32_t value, uint8_t *out)
{
    int n = snprintf((char *)out, 12, "%ld", (long)value);
    return (n > 0 && n <= 11) ? (uint8_t)n : 0;
}

/* The RFC 8785 serialisation of a string: quoted, with only the escapes the
 * RFC requires — the quotation mark, the reverse solidus, and the control
 * characters below 0x20. Returns the byte count, or 0 when the form does
 * not fit the 64-byte field: "reading one is reported as OUTPUT_TOO_LARGE",
 * not truncated. shortcut: valid UTF-8 in, as every row value is; a row
 * that carries bytes needing UTF-8 validation would upgrade this. */
static uint8_t canonical_json_str(const char *s, uint8_t *out)
{
    static const char hex[] = "0123456789abcdef";
    uint8_t scratch[70];
    size_t o = 0;
    scratch[o++] = '"';
    for (; *s != '\0'; s++) {
        const unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            scratch[o++] = '\\';
            scratch[o++] = c;
        } else if (c == '\b' || c == '\f' || c == '\n' || c == '\r' ||
                   c == '\t') {
            scratch[o++] = '\\';
            scratch[o++] = (c == '\b') ? 'b' : (c == '\f') ? 'f'
                            : (c == '\n') ? 'n'
                            : (c == '\r') ? 'r'
                                          : 't';
        } else if (c < 0x20) {
            scratch[o++] = '\\';
            scratch[o++] = 'u';
            scratch[o++] = '0';
            scratch[o++] = '0';
            scratch[o++] = hex[c >> 4];
            scratch[o++] = hex[c & 0xf];
        } else {
            scratch[o++] = c;
        }
        if (o > 63) {
            return 0; /* with the closing quote it passes 64 bytes */
        }
    }
    scratch[o++] = '"';
    memcpy(out, scratch, o);
    return (uint8_t)o;
}

/* Everything § Processing Order has to say about one PROFILE request, as
 * verdicts the chain in pm_handle_operation_request fires at each step's place
 * — "answers at the first check that fails" is what that placement is for.
 * A request that survives them all carries the resolved entry and its role:
 * read, write, or action, the action's effect then runs the chain's generic
 * branches exactly as its generic twin would. */
struct pm_profile_request {
    bool is_profile;
    bool bad_structure;    /* step 6; structure_result names the result */
    uint16_t structure_result;
    bool mismatch;         /* step 10: PROFILE_MISMATCH */
    bool unresolved;       /* step 11: UNKNOWN_ACTION */
    bool bad_input;        /* step 12: INVALID_INPUT */
    bool read;             /* a property read: nonzero property_id, no input */
    bool write;            /* a property write, with the validated value */
    bool action;
    bool is_stop;          /* § Stops: a disarm/deactivate effect under the
                            * current descriptor — the step-9 exception, and
                            * the step-8 check stays usual for it */
    uint8_t effect;        /* the generic operation the action mirrors, 0 none */
    int32_t write_value;
    const struct pm_profile_entry *entry;
};

static void profile_request_classify(
    const struct payload_manager *pm, const struct pm_function_config *fn,
    const mavlink_payload_operation_request_t *req,
    struct pm_profile_request *p)
{
    memset(p, 0, sizeof(*p));
    p->is_profile = (req->operation == PAYLOAD_OPERATION_PROFILE);
    if (!p->is_profile) {
        return;
    }
    /* Step 6: "For PROFILE, UNKNOWN_ACTION when action_id and property_id
     * are both zero or both nonzero or binding_id is 0, and INVALID_INPUT
     * when input_len exceeds 64." */
    if ((req->action_id == 0) == (req->property_id == 0) ||
        req->binding_id == 0) {
        p->bad_structure = true;
        p->structure_result = PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION;
        return;
    }
    if (req->input_len > 64) {
        p->bad_structure = true;
        p->structure_result = PAYLOAD_OPERATION_RESULT_INVALID_INPUT;
        return;
    }
    const bool property_request = (req->property_id != 0);
    p->entry = profile_declaring(fn, property_request,
                                 property_request ? req->property_id
                                                  : req->action_id);
    /* Step 10: "PROFILE_MISMATCH when descriptor_revision is 0 or does not
     * match the function's current descriptor, or, for PROFILE, when
     * profile_version does not match" — the version of the profile that
     * declares the identifier. No bound profile declares it: there is no
     * profileVersion to compare, so step 10 passes and step 11 rejects. */
    const bool descriptor_named = (req->descriptor_revision != 0 &&
                                   req->descriptor_revision ==
                                       pm->descriptor_revision);
    p->mismatch = !descriptor_named ||
                  (p->entry != NULL && fn->profile_version != req->profile_version);
    if (p->entry == NULL) {
        p->unresolved = true;
        return;
    }
    if (!property_request) {
        /* Step 11 for an action: the matched action must declare the
         * requested binding_id as its payload-operation binding. */
        if (req->binding_id != p->entry->binding_id) {
            p->unresolved = true;
            return;
        }
        p->action = true;
        p->effect = p->entry->lifecycle_effect;
        /* § Stops again: a stop is a disarm or deactivate "of a function
         * that does not advertise PROTECTIVE" — the exclusion holds of the
         * profile form too, so a protective row's deactivate-effect action
         * gets none of the stop exceptions. Latent today: no bound Function
         * advertises PROTECTIVE. */
        p->is_stop =
            descriptor_named &&
            (p->entry->lifecycle_effect == PAYLOAD_OPERATION_DISARM ||
             p->entry->lifecycle_effect == PAYLOAD_OPERATION_DEACTIVATE) &&
            (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE) == 0;
        /* Step 12: no action on the rows declares an inputSchema, so a
         * carried input "does not validate". */
        p->bad_input = (req->input_len != 0);
        return;
    }
    if (req->input_len == 0) {
        /* A property read: "a write always carries at least one byte of
         * input". The binding named must be the property's read-role one —
         * a binding whose role does not match the request is step 11's
         * UNKNOWN_ACTION. */
        p->read = (req->binding_id == p->entry->binding_id);
        p->unresolved = !p->read;
        return;
    }
    /* A property write: one asked of a read-only property, or on a binding
     * that is not the property's write-role one, "is a binding whose role
     * the property does not declare" — step 11 again. */
    if (p->entry->item == PM_PROFILE_ITEM_STR_READ ||
        req->binding_id != p->entry->write_binding_id) {
        p->unresolved = true;
        return;
    }
    p->write = true;
    p->bad_input = !canonical_int_value(req->input, req->input_len,
                                        p->entry->minimum, p->entry->maximum,
                                        &p->write_value);
}

/* The step-5 control exemption for a stop, classified as § Processing Order
 * defines before step 4: "A generic DISARM or DEACTIVATE is a stop, unless the
 * function exists and advertises PROTECTIVE." § Operator Control keeps a stop,
 * a cancel and a property read out of control: "Stops, cancels, and profile
 * property reads ... are never rejected for control." A cancel is a separate
 * message this step does not reach; the PROFILE forms of a stop and a property
 * read are exempted beside this one, from the classification p carries
 * (issue #36) — this helper stays the generic pair it was.
 * A DISARM or DEACTIVATE naming no function is a stop on this reading too — the
 * function does not exist, so it cannot advertise PROTECTIVE. */
static bool is_control_exempt_stop(uint8_t operation,
                                   const struct pm_function_config *fn)
{
    if (operation != PAYLOAD_OPERATION_DISARM &&
        operation != PAYLOAD_OPERATION_DEACTIVATE) {
        return false;
    }
    return fn == NULL ||
           (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE) == 0;
}

/* The special controlled operations § Operator Control reserves to gcs_main in
 * multi-owner mode: "a generic ARM or ACTIVATE, an action that arms or
 * activates, and a disarm or deactivate of a protective function, generic or
 * by an action." This helper decides the generic half; the action half rides on
 * the classification (issue #36) beside the call in request_not_in_control. */
static bool is_special_controlled_operation(uint8_t operation,
                                            const struct pm_function_config *fn)
{
    if (operation == PAYLOAD_OPERATION_ARM ||
        operation == PAYLOAD_OPERATION_ACTIVATE) {
        return true;
    }
    return (operation == PAYLOAD_OPERATION_DISARM ||
            operation == PAYLOAD_OPERATION_DEACTIVATE) &&
           fn != NULL &&
           (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE) != 0;
}

/* Whether step 5 refuses the request NOT_IN_CONTROL (§ Operator Control). The
 * manager applies the protocol only once the system manager's CONTROL_STATUS
 * arrives, so while none has (control_active false) it is permissive and never
 * refuses — the behaviour a bench that sends no CONTROL_STATUS depends on. A
 * requester in the manager's own system is never refused for control. A stop —
 * generic or by an action — and a profile property read are never refused,
 * exactly as the classification p classifies them. While gcs_main is 0 "no GCS
 * is in control, and only stops, cancels, and property reads are accepted from
 * other systems," so every other request is refused. Otherwise the requester
 * must be named by gcs_main, or by
 * gcs_secondary for an operation that is not special: "only gcs_main may
 * perform special controlled operations." */
static bool request_not_in_control(const struct payload_manager *pm,
                                   uint8_t requester_system_id,
                                   uint8_t operation,
                                   const struct pm_function_config *fn,
                                   const struct pm_profile_request *p)
{
    if (!pm->control_active ||
        requester_system_id == pm->cfg->system_id ||
        is_control_exempt_stop(operation, fn) ||
        p->is_stop || p->read) {
        return false;
    }
    if (pm->control_gcs_main == 0) {
        return true;
    }
    if (requester_system_id == pm->control_gcs_main) {
        return false;
    }
    bool in_secondary = false;
    for (uint8_t i = 0; i < PM_CONTROL_STATUS_SECONDARY; i++) {
        if (pm->control_gcs_secondary[i] == requester_system_id) {
            in_secondary = true;
            break;
        }
    }
    if (!in_secondary) {
        return true;
    }
    if (is_special_controlled_operation(operation, fn)) {
        return true;
    }
    /* The action half of the special-controlled set (issue #36): "an action
     * that arms or activates, and a disarm or deactivate of a protective
     * function, generic or by an action" — a resolved PROFILE action is
     * reserved to gcs_main exactly as the generic operation its
     * lifecycleEffect names would be. */
    return p->action &&
           (p->effect == PAYLOAD_OPERATION_ARM ||
            p->effect == PAYLOAD_OPERATION_ACTIVATE ||
            ((p->effect == PAYLOAD_OPERATION_DISARM ||
              p->effect == PAYLOAD_OPERATION_DEACTIVATE) &&
             fn != NULL &&
             (fn->capability_flags & PAYLOAD_CAPABILITY_FLAGS_PROTECTIVE) != 0));
}

/* Whether a request's own freshness fields condemn it as EXPIRED (§ Processing
 * Order step 9: "EXPIRED when `request_time_usec` is 0, `time_basis` is
 * `UNKNOWN`, `valid_for_msec` is 0 or greater than 60000, or the request has
 * expired, is stamped later than the _Payload Manager_'s current time by more
 * than its tolerance for clock error, or its age cannot be evaluated", and §
 * Cancellation judges a cancel "as step 9 judges a request"). A generic stop
 * takes the step-9 exception § Stops gives it — "Rejected only when its
 * lifetime has demonstrably ended" — so a 0 stamp and an `UNKNOWN` basis, the
 * pair a requester with no clock estimate sends, leave its age unevaluated
 * rather than expired, and a lifetime over 60000 ms is clamped to 60000 rather
 * than refused; it must still be nonzero. This manager keeps no separate
 * clock-error tolerance, so a stamp in the future is not refused (a request
 * stamped at receipt, as the bench always sends, is never in the future
 * beyond zero). */
static bool request_is_expired(uint64_t request_time_usec, uint8_t time_basis,
                               uint32_t valid_for_msec, uint64_t now_usec,
                               bool is_stop)
{
    uint32_t lifetime_msec =
        is_stop && valid_for_msec > 60000u ? 60000u : valid_for_msec;
    if (lifetime_msec == 0 || lifetime_msec > 60000u) {
        return true;
    }
    if (request_time_usec == 0 || time_basis == PAYLOAD_TIME_BASIS_UNKNOWN) {
        return !is_stop;
    }
    return request_time_usec <= now_usec &&
           now_usec - request_time_usec >= (uint64_t)lifetime_msec * 1000ULL;
}

/* Index of a recorded request matching the duplicate key, or -1. */
static int8_t find_operation_record(const struct payload_manager *pm,
                                    uint8_t req_sys, uint8_t req_comp,
                                    uint32_t session, uint32_t request_id)
{
    for (uint8_t i = 0; i < PM_MAX_OPERATION_RECORDS; i++) {
        const struct pm_operation_record *r = &pm->operation_records[i];
        if (r->used && r->requester_system_id == req_sys &&
            r->requester_component_id == req_comp && r->session_id == session &&
            r->request_id == request_id) {
            return (int8_t)i;
        }
    }
    return -1;
}

/* Index of the record of this Function's Activation run in flight — the one
 * recorded ACCEPTED at the grant, EXECUTING inside the interval, or
 * CANCELLING while a cancellation the device has agreed to is being applied,
 * and not yet answered — or -1. One run at a time per Function: ACTIVATE is
 * refused while the Function is already ACTIVATING. CANCELLING is not final
 * (§ Cancellation: "A cancellation was accepted and is being applied. The
 * operation has not yet reached a final stage"), so the run it describes is
 * still the run in flight and the cancel duty, a later stop and an Instance
 * restart all have to find it. */
static int8_t find_running_activation(const struct payload_manager *pm,
                                      uint16_t function_id)
{
    for (uint8_t i = 0; i < PM_MAX_OPERATION_RECORDS; i++) {
        const struct pm_operation_record *r = &pm->operation_records[i];
        if (r->used && r->payload_id == pm->cfg->payload_id &&
            r->function_id == function_id &&
            (r->stage == PAYLOAD_OPERATION_STAGE_EXECUTING ||
             r->stage == PAYLOAD_OPERATION_STAGE_ACCEPTED ||
             r->stage == PAYLOAD_OPERATION_STAGE_CANCELLING)) {
            return (int8_t)i;
        }
    }
    return -1;
}

/* Whether the request's key is one the round-robin store dropped its outcome
 * for: still recognised, so a repeat is not run as a new request, but the
 * outcome is no longer held (Repeated Requests and Records). */
static bool released_key_known(const struct payload_manager *pm,
                               const mavlink_payload_operation_request_t *req)
{
    for (uint8_t i = 0; i < PM_MAX_RELEASED_KEYS; i++) {
        const struct pm_released_key *k = &pm->released_keys[i];
        if (k->used && k->requester_system_id == req->requester_system_id &&
            k->requester_component_id == req->requester_component_id &&
            k->session_id == req->session_id && k->request_id == req->request_id) {
            return true;
        }
    }
    return false;
}

/* Move a record's key to the released store so a later repeat is recognised
 * but finds no held outcome, when the round-robin reuses its slot. */
static void release_record_key(struct payload_manager *pm,
                               const struct pm_operation_record *rec)
{
    uint8_t slot = pm->next_released_key;
    struct pm_released_key *k = &pm->released_keys[slot];
    k->used = true;
    k->requester_system_id = rec->requester_system_id;
    k->requester_component_id = rec->requester_component_id;
    k->session_id = rec->session_id;
    k->request_id = rec->request_id;
    pm->next_released_key = (uint8_t)((slot + 1) % PM_MAX_RELEASED_KEYS);
}

/* Every field but the key and the descriptor fields the repeat must match for
 * the recorded outcome to be replayed: a descriptor_revision or
 * profile_version difference answers PROFILE_MISMATCH instead (checked before
 * this), and any difference here answers UNKNOWN + DUPLICATE (Repeated Requests
 * and Records). request_time_usec and time_basis are not compared — a resend
 * re-stamps when it left, so they differ on every genuine repeat (ICD §10) —
 * and input is compared only over its first input_len bytes (all 64 when
 * input_len exceeds 64), exactly as the clause reads. */
static bool request_matches_record(const mavlink_payload_operation_request_t *req,
                                   const struct pm_operation_record *rec)
{
    uint8_t input_bytes = req->input_len > 64u ? 64u : req->input_len;
    return req->operation == rec->operation &&
           req->payload_id == rec->payload_id &&
           req->function_id == rec->function_id &&
           req->action_id == rec->action_id &&
           req->property_id == rec->property_id &&
           req->binding_id == rec->binding_id &&
           req->instance_epoch == rec->requested_instance_epoch &&
           req->valid_for_msec == rec->valid_for_msec &&
           req->input_len == rec->input_len &&
           memcmp(req->input, rec->input, input_bytes) == 0;
}

/* Emit a PAYLOAD_OPERATION_STATUS echoing the record's correlation keys. The
 * stage and result are passed so the same record answers a fresh request, a
 * duplicate (UNKNOWN/DUPLICATE) and a cancel (recorded outcome, cancel time).
 * The preemption fields ride with the recorded outcome: the message carries
 * preempting_system_id and preempting_component_id in its base block (wire
 * offsets 69 and 70, who sent the stop) and preempting_change_source as its
 * single extension (offset 135, the cause — REQUEST for a stop); left zero
 * they trim off the wire and a receiver reads them back as 0. */
void pm_emit_operation_status(const struct payload_manager *pm,
                           const struct pm_operation_record *rec,
                           uint8_t target_sys, uint8_t target_comp,
                           uint64_t now_usec, uint64_t cancel_time_usec,
                           uint8_t stage, uint16_t result,
                           struct pm_emit *out)
{
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    mavlink_payload_operation_status_t s;
    memset(&s, 0, sizeof(s));
    s.result_time_usec = now_usec;
    s.requested_instance_epoch = rec->requested_instance_epoch;
    s.current_instance_epoch = pm->instance_epoch;
    s.cancel_time_usec = cancel_time_usec;
    s.request_id = rec->request_id;
    s.session_id = rec->session_id;
    s.descriptor_revision = rec->descriptor_revision;
    s.payload_id = rec->payload_id;
    s.function_id = rec->function_id;
    s.profile_version = rec->profile_version;
    s.action_id = rec->action_id;
    s.property_id = rec->property_id;
    s.binding_id = rec->binding_id;
    s.result = result;
    s.responder_system_id = pm->cfg->system_id;
    s.responder_component_id = pm->cfg->component_id;
    s.time_basis = PAYLOAD_TIME_BASIS_INSTANCE_MONOTONIC;
    s.operation = rec->operation;
    s.stage = stage;
    s.progress_pct = 255; /* unknown / not applicable */
    /* The recorded canonical-JSON output rides only the stage/result pair
     * that defines it — a PROFILE request's COMPLETED with SUCCESS (the
     * field is "defined only" there) — so a replay of a finished read returns
     * the output as recorded, even after the property has been written again,
     * and OUTPUT_TOO_LARGE carries none. */
    if (stage == PAYLOAD_OPERATION_STAGE_COMPLETED &&
        result == PAYLOAD_OPERATION_RESULT_SUCCESS) {
        s.output_len = rec->output_len;
        memcpy(s.output, rec->output, rec->output_len);
    } else {
        s.output_len = 0;
    }
    s.target_system = target_sys;
    s.target_component = target_comp;
    s.requester_system_id = rec->requester_system_id;
    s.requester_component_id = rec->requester_component_id;
    s.preempting_system_id = rec->preempting_system_id;
    s.preempting_component_id = rec->preempting_component_id;
    s.preempting_change_source = rec->preempting_change_source;
    mavlink_msg_payload_operation_status_encode(pm->cfg->system_id,
                                                pm->cfg->component_id,
                                                &out->msgs[out->count++], &s);
}

void pm_handle_operation_request(struct payload_manager *pm,
                              const mavlink_message_t *msg,
                              uint64_t now_usec, struct pm_emit *out)
{
    mavlink_payload_operation_request_t req;
    mavlink_msg_payload_operation_request_decode(msg, &req);

    if (req.target_system != 0 && req.target_system != pm->cfg->system_id) {
        return;
    }
    if (req.target_component != 0 && req.target_component != pm->cfg->component_id) {
        return;
    }

    /* Processing Order step 3: "A request whose requester_system_id,
     * requester_component_id, or session_id is 0 gets no status, because no
     * status could be matched to it." The silence is deliberate and it outranks
     * every rejection below — a zero-keyed request is not even recorded, since
     * a request is recorded only once it passes steps 1 to 3 — so a Client
     * that sends one hears nothing whatever target or operation it names.
     * Step 2 (authentication) asks nothing of this device: one Client on the
     * Bench link, no Gateway, and the packet source is taken as the requester. */
    if (req.requester_system_id == 0 || req.requester_component_id == 0 ||
        req.session_id == 0) {
        return;
    }

    /* Which configured Function the request names, or -1 when none does. The
     * lookup answers here and the answer is spent below, at the steps 6/7
     * rejection: a Function that does not exist is a rejected request, not an
     * ignored one, and the rejection sits behind steps 1 to 5 (the repeat
     * rules first, so a repeat of a rejected unknown target is answered from
     * its record), not at the lookup. */
    int8_t fn_index = -1;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        if (pm->cfg->functions[i].function_id == req.function_id) {
            fn_index = i;
            break;
        }
    }

    /* Copy the correlation fields up front; a fresh request stores them and any
     * answer echoes them back unchanged. */
    struct pm_operation_record rec;
    memset(&rec, 0, sizeof(rec));
    rec.used = true;
    rec.requester_system_id = req.requester_system_id;
    rec.requester_component_id = req.requester_component_id;
    rec.session_id = req.session_id;
    rec.request_id = req.request_id;
    rec.operation = req.operation;
    rec.payload_id = req.payload_id;
    rec.function_id = req.function_id;
    rec.profile_version = req.profile_version;
    rec.action_id = req.action_id;
    rec.property_id = req.property_id;
    rec.binding_id = req.binding_id;
    rec.requested_instance_epoch = req.instance_epoch;
    rec.descriptor_revision = req.descriptor_revision;
    rec.valid_for_msec = req.valid_for_msec;
    rec.input_len = req.input_len;
    memcpy(rec.input, req.input, req.input_len > 64u ? 64u : req.input_len);

    /* Step 4: a request under the key of a request already recorded is answered
     * from the record and neither re-run nor re-checked (Repeated Requests and
     * Records), so the answer never contradicts the recorded request. */
    int8_t prior = find_operation_record(pm, req.requester_system_id,
                                         req.requester_component_id, req.session_id,
                                         req.request_id);
    if (prior >= 0) {
        const struct pm_operation_record *found = &pm->operation_records[prior];
        if (req.descriptor_revision != found->descriptor_revision ||
            req.profile_version != found->profile_version) {
            /* descriptor_revision or profile_version differs: REJECTED with
             * PROFILE_MISMATCH, under the repeat's own status key so it does
             * not match the recorded request's status. */
            pm_emit_operation_status(pm, &rec, msg->sysid, msg->compid, now_usec, 0,
                                  PAYLOAD_OPERATION_STAGE_REJECTED,
                                  PAYLOAD_OPERATION_RESULT_PROFILE_MISMATCH, out);
        } else if (!request_matches_record(&req, found)) {
            /* A field other than the key and the descriptor differs. */
            pm_emit_operation_status(pm, found, msg->sysid, msg->compid, now_usec, 0,
                                  PAYLOAD_OPERATION_STAGE_UNKNOWN,
                                  PAYLOAD_OPERATION_RESULT_DUPLICATE, out);
        } else if (found->result_time_usec == 0) {
            /* Every field matches but no status has been sent for the request
             * yet: replay its current (not yet final) stage at the replay time,
             * there being no recorded result time to age it with. */
            pm_emit_operation_status(pm, found, msg->sysid, msg->compid, now_usec, 0,
                                  found->stage, found->result, out);
        } else {
            /* The recorded outcome — the current stage of a request still
             * running, the final stage and result of one that has finished —
             * carried at the time the manager originally produced it, so a
             * resend after a lost final status recovers the outcome without
             * re-running the operation. */
            pm_emit_operation_status(pm, found, msg->sysid, msg->compid,
                                  found->result_time_usec, 0,
                                  found->stage, found->result, out);
        }
        return;
    }
    if (released_key_known(pm, &req)) {
        /* The key is still recognised but its outcome is no longer held:
         * UNKNOWN with DUPLICATE, and the repeat is not executed. */
        pm_emit_operation_status(pm, &rec, msg->sysid, msg->compid, now_usec, 0,
                              PAYLOAD_OPERATION_STAGE_UNKNOWN,
                              PAYLOAD_OPERATION_RESULT_DUPLICATE, out);
        return;
    }

    /* st and fn name the addressed Function; when there is none they stay
     * NULL, and the steps 6/7 rejection below answers before either is
     * reached. */
    struct pm_function_state *st =
        fn_index >= 0 ? &pm->functions[fn_index] : NULL;
    const struct pm_function_config *fn =
        fn_index >= 0 ? &pm->cfg->functions[fn_index] : NULL;
    rec.target_system_id = msg->sysid;
    rec.target_component_id = msg->compid;

    /* The PROFILE verdicts, computed once and fired below at each step's
     * place in the chain (issue #36). */
    struct pm_profile_request p;
    profile_request_classify(pm, fn, &req, &p);

    /* Claim the record slot before the checks run and before anything is
     * executed, so the request is recorded as soon as it passes steps 1 to 3
     * whether or not a status ends up being sent for it (Processing Order step
     * 4). The key the round-robin reuses moves to the released store. */
    uint8_t record_slot = pm->next_operation_record;
    if (pm->operation_records[record_slot].used) {
        release_record_key(pm, &pm->operation_records[record_slot]);
    }
    rec.result_time_usec = 0; /* recorded, but no status sent yet */
    pm->operation_records[record_slot] = rec;
    pm->next_operation_record =
        (uint8_t)((record_slot + 1) % PM_MAX_OPERATION_RECORDS);

    /* A Function that draws on the pool cannot start an Activation run with
     * nothing to spend, whoever armed it and whatever the other Modes did.
     * With no Function named the steps 6/7 rejection below answers first and
     * there is nothing to read the pool for. */
    bool pool_dry = fn_index >= 0 && pm_function_advertises_resource(fn) &&
                    pm->pool.remaining_count == 0;

    uint32_t needed = capability_for_operation(req.operation);
    /* A resolved profile action runs the same state machine as its generic
     * twin: "an action with lifecycleEffect activate, arm, disarm or
     * deactivate is reported exactly as the generic ACTIVATE, ARM, DISARM,
     * or DEACTIVATE operation would be for the advertised activation
     * pattern" (PAYLOAD_STATE). The chain below branches on this, not on the
     * request's own operation; the status still echoes PROFILE and the
     * request's ids. */
    const uint8_t eff_op = p.action ? p.effect : req.operation;
    uint8_t stage;
    uint16_t result;
    bool report_state = false;
    bool report_pool = false;
    bool report_inhibit = false;
    bool window_opened = false;

    if (request_not_in_control(pm, req.requester_system_id, req.operation, fn,
                               &p)) {
        /* Processing Order step 5: NOT_IN_CONTROL "when Operator Control does
         * not let it request the operation." The manager applies the
         * development.xml operator-control protocol only once the system
         * manager's CONTROL_STATUS has arrived, so a bench that never sends one
         * never sees this refusal (see request_not_in_control). The refusal
         * executes nothing — no state change, no Unit, no report — and the
         * record claimed at step 4 holds it, so a repeat of the refused request
         * answers the recorded refusal like any other. § Operator Control makes
         * a stop, a cancel and a property read exempt, and a requester in the
         * manager's own system is never refused. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_NOT_IN_CONTROL;
    } else if (req.operation == PAYLOAD_OPERATION_NONE) {
        /* The probe is a refusal, not a completion: § Processing Order step 6
         * — "Any other structurally invalid request is rejected: `UNSUPPORTED`
         * for operation `NONE` or an unrecognised operation" — and "Steps 5 to
         * 13 ... report stage `REJECTED`". § Instance Changes is why the Client
         * sends one anyway: the request "rejects without effect, so that the
         * status answering it names the current epoch". So nothing runs here:
         * no capability lookup, no state change, no Unit spent, no Inhibit
         * record touched, no window opened, and the status still carries
         * current_instance_epoch under the request's own key. One answer per
         * key: the record claimed above holds the refusal, so a repeat of the
         * probe is answered from it rather than re-checked. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_UNSUPPORTED;
    } else if (p.bad_structure) {
        /* Processing Order step 6 for PROFILE: a malformed profile request
         * is condemned by its shape — both or neither of action_id and
         * property_id, a zero binding_id, or input past 64 bytes — before
         * the target half of step 6 or step 7 reads whether the Function
         * exists at all. The refusal executes nothing. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = p.structure_result;
    } else if (needed != 0 && (req.profile_version != 0 || req.action_id != 0 ||
                               req.property_id != 0 || req.binding_id != 0)) {
        /* Processing Order step 6 for a generic operation (issue #48): "A
         * generic operation needs only PAYLOAD_INFO: operation names it, and
         * the profile fields are zero" (§ Operations) — one carrying a
         * nonzero profile_version, action_id, property_id or binding_id
         * claims a profile entry its operation never invoked, and step 6
         * condemns it `UNKNOWN_ACTION`, at the same place in the chain as
         * the malformed PROFILE request's shape: before the target half of
         * step 6 or step 7 reads whether the Function exists at all. A stop
         * carries no exception here — § Stops excepts it at steps 8 and 9,
         * not at the shape check. The refusal executes nothing and the
         * record claimed above holds it. needed != 0 keeps the check on
         * recognised generic operations: NONE answered above, PROFILE is
         * condemned by its own shape, and an unrecognised operation keeps
         * step 6's first answer, UNSUPPORTED, whatever ids it carries. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION;
    } else if (needed != 0 && req.input_len != 0) {
        /* Step 6's other generic half: input belongs to a profile action,
         * so a generic request carries none — "`INVALID_INPUT` when
         * `input_len` is nonzero". An empty object is two bytes, not zero,
         * so even "{}" at a generic operation is a refusal. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_INVALID_INPUT;
    } else if (req.payload_id == 0 || req.payload_id != pm->cfg->payload_id ||
               req.function_id == 0 || fn_index < 0) {
        /* Processing Order steps 6 and 7: "Any other structurally invalid
         * request is rejected: ... `INVALID_TARGET` for `payload_id` or
         * `function_id` 0", then "`INVALID_TARGET` when the addressed payload
         * or function does not exist." This manager presents one Payload, so a
         * payload_id that is neither 0 nor this row's names a Payload that does
         * not exist, and a function_id with no table entry names a Function
         * that does not exist; the same result answers both halves and the
         * request's own ids. It sits here, not at the lookup above, because
         * steps 1 to 5 come first: a request that names someone else's target
         * is not ours to reject, a zero requester key gets no status at all, a
         * request under a recorded key goes to the repeat rules and answers its
         * recorded refusal rather than being re-checked, and authorisation and
         * operator control (steps 5, vacuous on this device: one Client, no
         * Gateway, nothing to authorise) precede a structural rejection. As a
         * step 6/7 rejection it outranks step 8: an unknown Function naming a
         * stale epoch reads `INVALID_TARGET`, and the probe stays a probe —
         * operation `NONE` answers `UNSUPPORTED` above this branch even when it
         * addresses function 0. The refusal executes nothing — no state
         * change, no Unit, no window, no report beside the status — and the
         * record claimed above holds it, so a repeat of the refused request is
         * answered from the record like any other recorded outcome. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_INVALID_TARGET;
    } else if ((needed != 0 || p.is_profile) &&
               !is_generic_stop(req.operation, fn) &&
               (req.instance_epoch == 0 ||
                req.instance_epoch != pm->instance_epoch)) {
        /* Processing Order step 8: "`STALE_INSTANCE` when `instance_epoch` is
         * 0 or does not match the current instance", answered at the first
         * check that fails — so it outranks the capability, state and inhibit
         * refusals below it, but not step 6's refusal of an unrecognised
         * operation (`needed == 0`, kept above), and not the probe's, which
         * step 6 rejects as operation `NONE` before step 8 can reach it: a
         * Client that knows no epoch probes with 0 and must still be told the
         * current one, or nothing bootstraps. The refusal executes nothing —
         * no Unit, no state change, no window — and the status still answers
         * its own request whatever epoch it names (§ Instance Changes),
         * echoing it in requested_instance_epoch beside the current one.
         *
         * A generic stop is the step-8 exception § Stops names: "Acts on the
         * current instance whatever `instance_epoch` it carries", and "A stop
         * that carries epoch 0 acts on the current instance". So an
         * arm-delayed or epoch-lost Client's recovery DISARM runs rather than
         * being refused: the whole point of the exception is that a requester
         * who cannot learn the current instance can still make the Function
         * safe. This manager remembers no retired epochs across an
         * instance-only restart, so the exception's one refusal — a payload
         * the manager knows was replaced since the epoch the stop names —
         * never fires here, which is the documented behaviour for a manager
         * that "treats a stop that names an epoch it has not issued since the
         * restart as naming a replaced payload" only when it does not keep
         * the Function on the same equipment; this bench row does. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_STALE_INSTANCE;
    } else if (request_is_expired(req.request_time_usec, req.time_basis,
                                  req.valid_for_msec, now_usec,
                                  is_generic_stop(req.operation, fn) ||
                                      p.is_stop)) {
        /* Processing Order step 9: an unfresh request is refused before it can
         * run, answered at the first check that fails — so it outranks the
         * capability refusal below it, but not steps 6 to 8, which it sits
         * behind. The refusal executes nothing — no state change, no Unit, no
         * window — and the record claimed above holds it, so a repeat answers
         * from the record rather than being re-checked. The stop exception is
         * the helper's: a recovery DISARM stamped 0 on an `UNKNOWN` basis is
         * ageless, not expired. § Stops gives that same exception to a profile
         * stop — a disarm/deactivate-effect action under the current
         * descriptor — and p.is_stop carries it. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_EXPIRED;
    } else if (p.mismatch) {
        /* Processing Order step 10, made real by issue #36: a PROFILE
         * request names the description its meaning comes from, and this
         * manager's current descriptor is one number — pm->descriptor_revision,
         * the value PAYLOAD_INFO reports. Zero or another revision is
         * PROFILE_MISMATCH before any side effect; the profile_version of
         * the profile that declares the requested action or property is
         * compared in the same breath (classify computed both halves).
         * A generic request's descriptor_revision stays unchecked here —
         * that half is still #3's decision — #48's gate is step 6's
         * structure fields alone — and the generic suites prove this change
         * left them alone. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_PROFILE_MISMATCH;
    } else if (!p.is_profile &&
               (needed == 0 || (fn->capability_flags & needed) == 0)) {
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_UNSUPPORTED;
    } else if (p.unresolved) {
        /* Processing Order step 11 for PROFILE: no bound profile declares
         * the action or property, the matched declaration does not carry the
         * requested binding_id, the binding's role does not match the
         * request, or the property does not declare the role written. Not
         * the blanket UNSUPPORTED this answer was before issue #36. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_UNKNOWN_ACTION;
    } else if (p.bad_input) {
        /* Processing Order step 12: the input is not the RFC 8785
         * serialisation of a value that conforms — an action that declares
         * no inputSchema carried one, or the write's integer is malformed,
         * out of range, or not canonical. No side effect: the property keeps
         * its old value, which the next read shows. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_INVALID_INPUT;
    } else if (p.action &&
               capability_for_operation(p.effect) != 0 &&
               (fn->capability_flags & capability_for_operation(p.effect)) == 0) {
        /* An action is reported exactly as the generic operation its
         * lifecycleEffect names would be — and that includes UNSUPPORTED:
         * an action that arms a Function with no arming to give answers as
         * a generic ARM would, whatever profile declared the action. The
         * three bound Functions advertise every effect their profiles use,
         * so no shipped row takes this branch. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_UNSUPPORTED;
    } else if (p.read) {
        /* A property read observes and changes nothing: no run holds it
         * ("A property read changes nothing, so it never makes the function
         * busy") and no control gate does. Its escape from the fault gate is
         * the manager's prevents-list stance — step 13 refuses an inhibition
         * only when the catalogue entry lists the operation in `prevents`,
         * and none is published (ADR-0005, §10) — not an exemption the law
         * gives a read. The value goes back as the RFC 8785
         * serialisation the manager itself writes; one that cannot fit the
         * 64-byte field is reported OUTPUT_TOO_LARGE with no output defined,
         * the completion the schema validated already stated. */
        if (p.entry->item == PM_PROFILE_ITEM_STR_READ) {
            const uint8_t len = canonical_json_str(p.entry->string_value,
                                                   rec.output);
            if (len == 0) {
                stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
                result = PAYLOAD_OPERATION_RESULT_OUTPUT_TOO_LARGE;
            } else {
                rec.output_len = len;
                stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
                result = PAYLOAD_OPERATION_RESULT_SUCCESS;
            }
        } else {
            rec.output_len = canonical_json_int(st->profile_value, rec.output);
            stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
            result = PAYLOAD_OPERATION_RESULT_SUCCESS;
        }
    } else if (p.write || (p.action && p.effect == 0)) {
        /* A property write, or an action whose lifecycleEffect is none: no
         * lifecycle precondition comes from this protocol, but the function
         * is busy for it while an operation is outstanding — § Lifecycle
         * Preconditions counts every request other than a stop or a property
         * read busy — so the write lands between runs, not across one. It
         * sits above the fault gate too — the same prevents-list stance the
         * read answers by, the law exempting reads from control and busy
         * rather than from step-13 inhibition, and nothing published making
         * a fault hold a write back. */
        if (find_running_activation(pm, req.function_id) >= 0) {
            stage = PAYLOAD_OPERATION_STAGE_REJECTED;
            result = PAYLOAD_OPERATION_RESULT_UNAVAILABLE;
        } else {
            if (p.write) {
                st->profile_value = p.write_value;
            }
            stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
            result = PAYLOAD_OPERATION_RESULT_SUCCESS;
        }
#if PGM_BENCH
    } else if (pm->inhibits[PM_INHIBIT_FAULT].active) {
        /* The payload's own fault refuses operations — a Fail-safe most of
         * all, since nothing short of a restart commands it back into action.
         * The refusal names the inhibited result rather than a bare
         * unavailability, and the fault's record goes out beside the answer so
         * the Client can see what is holding; the operation changes nothing. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_INHIBITED;
        report_inhibit = true;
#endif
    } else if (eff_op == PAYLOAD_OPERATION_ARM && pm_inhibit_holds(pm)) {
        /* Arming before the window closes is refused, and the refusal names
         * an inhibited result rather than a bare unavailability; the
         * co-issued records beside the status say which one is holding. A
         * profile action whose effect is arm asks for the same arming and
         * meets the same hold. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_INHIBITED;
        report_inhibit = true;
    } else if (eff_op == PAYLOAD_OPERATION_ACTIVATE && !p.is_profile &&
               fn->activation_pattern == PAYLOAD_ACTIVATION_PATTERN_CONTINUOUS &&
               st->activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVE) {
        /* Already running: § Lifecycle Preconditions — "A generic `ACTIVATE` of
         * a continuous function while `ACTIVE` completes with `SUCCESS` and
         * changes nothing", because the answers in that column "apply before
         * the precondition is checked, so a repeat of a state already reached
         * completes with SUCCESS rather than WRONG_STATE". No second run
         * begins: nothing is opened, no state report rides with the answer, and
         * the ACTIVE interval the first start began carries on untouched. An
         * action that activates does not get that answer: § Lifecycle
         * Preconditions gives it WRONG_STATE "for the same reason" the arming
         * action gets it — its input would not be applied — so it is not
         * exempted here and falls through to the precondition refusal. */
        stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
        result = PAYLOAD_OPERATION_RESULT_SUCCESS;
    } else if (eff_op == PAYLOAD_OPERATION_ACTIVATE &&
               (!activate_precondition_met(fn, st->activation_state) ||
                pool_dry)) {
        /* Not armed is not activatable, which covers the completed, spent
         * Function too, and an armed Function with nothing left to spend is
         * refused the same way. Where the pool is spent the co-issued pool
         * report names the exhausted condition beside the wrong-state
         * result. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_WRONG_STATE;
        report_pool = pool_dry;
    } else if (eff_op == PAYLOAD_OPERATION_ACTIVATE) {
        /* The run starts: the units are spent now, the Function moves onto
         * ACTIVATING, and the request stays open until the run ends on a
         * later tick or a stop preempts it first. A full-auto Mode
         * spends a burst from the one shared pool in this single Activation;
         * against a partly-filled magazine it spends what is left rather than
         * refusing or overspending, so the count lands at zero and the run
         * completes the magazine.
         *
         * The interval: a Function's `activation_duration_usec` is scaled by
         * the same bench factor that compresses the Safe separation timer, so
         * a capture runs at full speed or compressed and every Payload row
         * sets its own timing. A zero duration collapses the interval to the
         * grant instant and preserves today's next-tick behaviour for rows
         * that want it.
         *
         * The stage sequence with a non-zero interval becomes the documented
         * one — § Operations, activation-pattern table: "COMPLETED with
         * SUCCESS when the action finishes", reached through ACCEPTED at the
         * grant and EXECUTING while the run holds. ACCEPTED is permitted
         * latitude, not a mandate (the spec's "Latitude is recorded" note:
         * "`ACCEPTED` is never mandated, only shown"); we emit it because the
         * sequence diagrams show it. Dialect
         * (PAYLOAD_OPERATION_STAGE): "RECEIVED, ACCEPTED, EXECUTING, and
         * CANCELLING carry UNKNOWN". */
        if (pm_function_advertises_resource(fn)) {
            uint32_t burst = fn->burst_size != 0 ? fn->burst_size : 1;
            uint32_t spend = burst < pm->pool.remaining_count ? burst
                                                              : pm->pool.remaining_count;
            pm->pool.remaining_count -= spend;
        }
        st->activation_state = PAYLOAD_ACTIVATION_STATE_ACTIVATING;
        st->activating_since_usec = now_usec;
        /* A new run starts with no cancellation of its own: the fields the
         * last run left behind must not answer a cancel of this one or close
         * it before its time. */
        st->cancel_pending = false;
        st->cancel_bound_answered = false;
        st->cancel_cancelling_reported = false;
        uint64_t run_usec = pm_scaled_duration_usec(pm->cfg,
                                                    fn->activation_duration_usec);
        st->activating_until_usec = now_usec + run_usec;
        stage = run_usec > 0 ? PAYLOAD_OPERATION_STAGE_ACCEPTED
                             : PAYLOAD_OPERATION_STAGE_EXECUTING;
        result = PAYLOAD_OPERATION_RESULT_UNKNOWN;
        report_state = true;
        report_pool = pm_function_advertises_resource(fn);
        /* The separation opens the Safe separation window: arming is not
         * yet permitted until it closes, and the record says so. */
        window_opened = pm_open_safe_separation(pm, now_usec);
    } else if ((eff_op == PAYLOAD_OPERATION_DISARM ||
                eff_op == PAYLOAD_OPERATION_DEACTIVATE) &&
               st->activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVE) {
        /* The stop of a running CONTINUOUS Function — generic, or a profile
         * action whose effect deactivates: it "is reported exactly as the
         * generic ... DEACTIVATE operation would be". § Stops answers a
         * deactivate on arrival only from `DISARMED`, `ARMED`, `INACTIVE` or
         * `COMPLETED` — never from `ACTIVE` — and "an accepted stop that has not
         * already completed is always attempted on the device", so the request
         * is answered EXECUTING and completes on the device's answer that the
         * operation stopped, which pm_advance_activations observes on the first
         * tick strictly later than the row's stop interval. § Operations'
         * CONTINUOUS row and § Stops give where it lands: "`ARMED` if the
         * function stays armed, or otherwise `INACTIVE`" — and a disarm stops
         * it and takes the arming with it, so it lands DISARMED. */
        uint64_t stop_usec =
            pm_scaled_duration_usec(pm->cfg, fn->stop_duration_usec);
        st->stop_final_state =
            eff_op == PAYLOAD_OPERATION_DISARM
                ? PAYLOAD_ACTIVATION_STATE_DISARMED
                : (pm_function_can_be_armed(fn) ? PAYLOAD_ACTIVATION_STATE_ARMED
                                             : PAYLOAD_ACTIVATION_STATE_INACTIVE);
        if (stop_usec != 0) {
            st->stop_pending = true;
            st->stop_due_usec = now_usec + stop_usec;
            st->activation_state = PAYLOAD_ACTIVATION_STATE_DEACTIVATING;
            stage = PAYLOAD_OPERATION_STAGE_EXECUTING;
            result = PAYLOAD_OPERATION_RESULT_UNKNOWN;
        } else {
            /* A row that says the device stops as the request is processed
             * completes at receipt: the state the stop asks for is reached
             * with the answer, which is the reading § Stops gives a stop whose
             * state is already reached. */
            st->activation_state = st->stop_final_state;
            stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
            result = PAYLOAD_OPERATION_RESULT_SUCCESS;
        }
        report_state = true;
    } else if ((eff_op == PAYLOAD_OPERATION_DISARM ||
                eff_op == PAYLOAD_OPERATION_DEACTIVATE) &&
               st->activation_state == PAYLOAD_ACTIVATION_STATE_ACTIVATING) {
        /* A stop arriving while the Function is activating ends that
         * operation as preempted, on the activation's own status key: the
         * cause is named (a request) and, over the link, the stop's sender
         * is identified. Deactivate leaves the Function armed, disarm takes
         * it to disarmed. The unit the run spent stays spent — a stop is not
         * a Replenishment. */
        int8_t run = find_running_activation(pm, req.function_id);
        if (run >= 0) {
            struct pm_operation_record *running = &pm->operation_records[run];
            /* The stop ends the run whatever a cancel was waiting on, and it
             * ends it PREEMPTED rather than CANCELLED: § Stops, "A stop ends
             * every outstanding operation it conflicts with, whether or not
             * that operation is declared cancellable and whoever sent the
             * stop. The operation ends with stage CANCELLED and result
             * PREEMPTED, reported to its own requester." */
            st->cancel_pending = false;
            running->stage = PAYLOAD_OPERATION_STAGE_CANCELLED;
            running->result = PAYLOAD_OPERATION_RESULT_PREEMPTED;
            running->result_time_usec = now_usec;
            running->preempting_change_source = PAYLOAD_CHANGE_SOURCE_REQUEST;
            running->preempting_system_id = req.requester_system_id;
            running->preempting_component_id = req.requester_component_id;
            pm_emit_operation_status(pm, running,
                                  running->target_system_id,
                                  running->target_component_id,
                                  now_usec, 0,
                                  PAYLOAD_OPERATION_STAGE_CANCELLED,
                                  PAYLOAD_OPERATION_RESULT_PREEMPTED, out);
        }
        st->activation_state = eff_op == PAYLOAD_OPERATION_DISARM
                                   ? PAYLOAD_ACTIVATION_STATE_DISARMED
                                   : PAYLOAD_ACTIVATION_STATE_ARMED;
        stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
        result = PAYLOAD_OPERATION_RESULT_SUCCESS;
        report_state = true;
    } else if (p.action && eff_op == PAYLOAD_OPERATION_ARM &&
               st->activation_state != PAYLOAD_ACTIVATION_STATE_DISARMED) {
        /* § Lifecycle Preconditions: a generic ARM while ARMED completes with
         * SUCCESS and changes nothing, but "an action that arms gets
         * WRONG_STATE, since its input would not be applied" — the repeat of
         * a state already reached is a generic operation's answer, not an
         * action's. The action asks for its arming only from DISARMED. */
        stage = PAYLOAD_OPERATION_STAGE_REJECTED;
        result = PAYLOAD_OPERATION_RESULT_WRONG_STATE;
    } else {
        /* Accepted. Arming moves the addressed Function on its own ladder and
         * nothing fans out; an already-satisfied request changes no state.
         * Completed yields only to Replenishment, so a stop or an arm against
         * a completed, spent Function succeeds where it stands and neither
         * reverses the activation that completed. */
        if (eff_op == PAYLOAD_OPERATION_ARM &&
            st->activation_state != PAYLOAD_ACTIVATION_STATE_ARMED &&
            st->activation_state != PAYLOAD_ACTIVATION_STATE_COMPLETED) {
            st->activation_state = PAYLOAD_ACTIVATION_STATE_ARMED;
            report_state = true;
        } else if (eff_op == PAYLOAD_OPERATION_DISARM &&
                   st->activation_state != PAYLOAD_ACTIVATION_STATE_DISARMED &&
                   st->activation_state != PAYLOAD_ACTIVATION_STATE_COMPLETED) {
            st->activation_state = PAYLOAD_ACTIVATION_STATE_DISARMED;
            report_state = true;
        }
        stage = PAYLOAD_OPERATION_STAGE_COMPLETED;
        result = PAYLOAD_OPERATION_RESULT_SUCCESS;
    }
    rec.stage = stage;
    rec.result = result;
    /* The status is produced now, so the record ages a replay from this time. */
    rec.result_time_usec = now_usec;

    pm_emit_operation_status(pm, &rec, msg->sysid, msg->compid, now_usec, 0,
                          stage, result, out);
    if (report_state) {
        /* This request is the cause of the state the report below first
         * observes: REQUEST with this request's own requester ids, so one
         * Client's arming and another Client's Activation read differently on
         * the wire, and a request that changed nothing notes no cause at all
         * (§ Operations, PAYLOAD_CHANGE_SOURCE_REQUEST). */
        pm_note_change(pm, (uint8_t)fn_index, PAYLOAD_CHANGE_SOURCE_REQUEST,
                       req.requester_system_id, req.requester_component_id,
                       now_usec);
        pm_emit_payload_state(pm, (uint8_t)fn_index, now_usec, out);
        pm_renewal_on_change(pm, (uint8_t)fn_index, now_usec);
    }
    if (report_pool) {
        pm_emit_payload_resource(pm, (uint8_t)fn_index, now_usec, out);
    }
    if (window_opened) {
        pm_emit_inhibit_reports(pm, PM_INHIBIT_ID_SAFE_SEPARATION_TIMER, now_usec, out);
    }
    if (report_inhibit) {
        /* The refusal names what is holding: every record still active goes
         * out beside the status, in table order. */
        for (uint8_t i = 0; i < PM_INHIBIT_COUNT; i++) {
            if (pm->inhibits[i].active) {
                pm_emit_inhibit_reports_filtered(pm,
                                              pm_inhibit_descriptors[i].inhibit_id,
                                              req.function_id, now_usec, out);
            }
        }
    }

    /* Update the record claimed early with the outcome actually reported. */
    pm->operation_records[record_slot] = rec;
}

/* Whether a recorded stage is final: the operation has an outcome and nothing
 * the device does afterwards can change it. § Cancellation step 3 rests the
 * whole cancel decision on this distinction: "A cancel whose target has
 * reached a final stage is answered exactly as a repeat of the target request
 * would be, with its recorded stage, result, and output." */
static bool stage_is_final(uint8_t stage)
{
    switch (stage) {
    case PAYLOAD_OPERATION_STAGE_COMPLETED:
    case PAYLOAD_OPERATION_STAGE_FAILED:
    case PAYLOAD_OPERATION_STAGE_REJECTED:
    case PAYLOAD_OPERATION_STAGE_CANCELLED:
        return true;
    default:
        return false;
    }
}

/* The cancellation exchange's turn on one observation of the Function's run.
 * Returns true when the cancellation has taken effect and the run ended here,
 * so the caller moves the Function off ACTIVATING and reports the change.
 *
 * § Cancellation, in the manager's own words:
 *   "Otherwise the _Payload Manager_ answers CANCELLING, and later CANCELLED
 *    once the cancellation has taken effect."
 *   "For a cancellable operation, the _Payload Manager_ answers within the
 *    `cancelResponseMsec` that the action, or the `genericOperations` entry,
 *    declares, measured from its receipt of the cancel. When the device has
 *    not decided by then ... it answers the current stage with
 *    `CANCEL_REFUSED` at that bound. A later decision still takes effect and
 *    is reported with `CANCELLING` or `CANCELLED`."
 *
 * So the answer is due at the earlier of the device's decision and the bound,
 * and the refusal rides the target's current, non-final stage: the dialect
 * admits DENIED, EXPIRED, UNSUPPORTED and CANCEL_REFUSED only "in a status
 * answering a PAYLOAD_OPERATION_CANCEL", on the stages that otherwise carry
 * UNKNOWN, and CANCELLED carries only CANCELLED or PREEMPTED.
 *
 * The device's answer arrives as two observations of the run, exactly as the
 * *Cancel Not Decided in Time* diagram draws them (the controller's "stopping"
 * and its "stopped"): CANCELLING at or after the decision instant, the close
 * on the first observation strictly later than it — the same discipline the
 * Activation interval and the Safe separation window use, so the injected
 * clock alone decides which tick reports which half. */
static bool pm_cancel_duty(struct payload_manager *pm, uint8_t fn_index,
                           uint64_t now_usec, struct pm_emit *out)
{
    struct pm_function_state *st = &pm->functions[fn_index];
    if (!st->cancel_pending) {
        return false;
    }
    int8_t run = find_running_activation(pm, pm->cfg->functions[fn_index].function_id);
    if (run < 0) {
        /* The run is gone — some other ending got there first. Nothing is
         * left to cancel, and a cancel already on its way is answered by the
         * record of whatever the run became. */
        st->cancel_pending = false;
        return false;
    }
    struct pm_operation_record *rec = &pm->operation_records[run];

    if (now_usec >= st->cancel_decision_due_usec) {
        if (!st->cancel_cancelling_reported) {
            st->cancel_cancelling_reported = true;
            rec->stage = PAYLOAD_OPERATION_STAGE_CANCELLING;
            rec->result = PAYLOAD_OPERATION_RESULT_UNKNOWN;
            rec->result_time_usec = now_usec;
            pm_emit_operation_status(pm, rec, st->cancel_target_system_id,
                                  st->cancel_target_component_id, now_usec,
                                  st->cancel_time_usec,
                                  PAYLOAD_OPERATION_STAGE_CANCELLING,
                                  PAYLOAD_OPERATION_RESULT_UNKNOWN, out);
        }
        if (now_usec > st->cancel_decision_due_usec) {
            st->cancel_pending = false;
            rec->stage = PAYLOAD_OPERATION_STAGE_CANCELLED;
            rec->result = PAYLOAD_OPERATION_RESULT_CANCELLED;
            rec->result_time_usec = now_usec;
            pm_emit_operation_status(pm, rec, st->cancel_target_system_id,
                                  st->cancel_target_component_id, now_usec,
                                  st->cancel_time_usec,
                                  PAYLOAD_OPERATION_STAGE_CANCELLED,
                                  PAYLOAD_OPERATION_RESULT_CANCELLED, out);
            return true;
        }
        return false;
    }

    if (now_usec >= st->cancel_bound_due_usec && !st->cancel_bound_answered) {
        st->cancel_bound_answered = true;
        pm_emit_operation_status(pm, rec, st->cancel_target_system_id,
                              st->cancel_target_component_id, now_usec,
                              st->cancel_time_usec, rec->stage,
                              PAYLOAD_OPERATION_RESULT_CANCEL_REFUSED, out);
    }
    return false;
}

void pm_handle_operation_cancel(struct payload_manager *pm,
                             const mavlink_message_t *msg, uint64_t now_usec,
                             struct pm_emit *out)
{
    mavlink_payload_operation_cancel_t cancel;
    mavlink_msg_payload_operation_cancel_decode(msg, &cancel);

    if (cancel.target_system != 0 && cancel.target_system != pm->cfg->system_id) {
        return;
    }
    if (cancel.target_component != 0 &&
        cancel.target_component != pm->cfg->component_id) {
        return;
    }

    int8_t idx = find_operation_record(pm, cancel.requester_system_id,
                                       cancel.requester_component_id,
                                       cancel.session_id, cancel.request_id);
    if (idx < 0) {
        /* § Cancellation step 2: "A cancel for which the _Payload Manager_
         * holds no record of the target request, or no longer holds its
         * outcome, or whose `payload_id` or `function_id` differs from the
         * target's, also gets no status, since no status could be matched to
         * it." A cancel for a request that never existed is therefore answered
         * by the record rules and falls silent — it is not a success, and it
         * is not a FAILED either: § Cancellation limits the answers to
         * "CANCELLING, a final stage, or one of these refusals", and FAILED is
         * none of them. The COMMAND_ACK FAILED ticket 13 pins belongs to the
         * command path, where a command that names something absent has an
         * acknowledgement to carry it; a cancel has only a status keyed on the
         * target request, and here there is no target to key it on.
         *
         * This is where the record the request gets before any status leaves
         * its mark: a request that passed steps 1 to 3 is recorded whether or
         * not a status went out for it, so a cancel for a request whose answer
         * was lost on the link still finds its record and is answered. Only a
         * key that was never a request at all is silent. */
        return;
    }
    struct pm_operation_record *rec = &pm->operation_records[idx];
    if (rec->payload_id != cancel.payload_id || rec->function_id != cancel.function_id) {
        return;
    }

    /* Step 3: the target has an outcome already, so the cancel is answered
     * exactly as a repeat of the target would be — the recorded stage, result
     * and output — and it cancels nothing. The answer rides the target's own
     * key with the cancel's stamp echoed, and the target's request is not
     * re-run or re-checked. */
    if (stage_is_final(rec->stage)) {
        pm_emit_operation_status(pm, rec, msg->sysid, msg->compid, now_usec,
                              cancel.request_time_usec, rec->stage, rec->result, out);
        return;
    }

    /* Step 5: EXPIRED when the cancel is not fresh, "judged by its own
     * request_time_usec, time_basis, and valid_for_msec as step 9 judges a
     * request" (§ Cancellation) — the request rule unchanged, a cancel never
     * being a stop. The answer carries the target's current, non-final stage
     * and changes nothing, like every answer from steps 4 to 7. */
    if (request_is_expired(cancel.request_time_usec, cancel.time_basis,
                           cancel.valid_for_msec, now_usec, false)) {
        pm_emit_operation_status(pm, rec, msg->sysid, msg->compid, now_usec,
                              cancel.request_time_usec, rec->stage,
                              PAYLOAD_OPERATION_RESULT_EXPIRED, out);
        return;
    }

    int8_t fn_index = -1;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        if (pm->cfg->functions[i].function_id == rec->function_id) {
            fn_index = i;
            break;
        }
    }
    const struct pm_function_config *fn =
        fn_index >= 0 ? &pm->cfg->functions[fn_index] : NULL;

    /* Step 6: UNSUPPORTED when the target is a property request, a stop, or a
     * generic operation that is not declared cancellable (§ Cancellation step
     * 6). With no catalogue published (ADR-0005) the declaration is the
     * payload row: a Function with `cancel_response_usec` 0 declares no
     * cancellable generic operation. And "a stop is never cancellable,
     * whatever is declared" — a DISARM/DEACTIVATE the manager has accepted but
     * not yet finished (the FUNCTION is on DEACTIVATING, the stop's own request
     * EXECUTING) is a stop, so a cancel naming it answers UNSUPPORTED, not the
     * step-7 CANCEL_REFUSED the old code fell through to because the state was
     * not ACTIVATING. The answer carries the target's current, non-final stage
     * and changes nothing, "so refusing a cancellation cannot turn a running
     * request into a rejected one, and the operation continues".
     * No profile action on the shipped rows declares a `cancelResponseMsec`
     * (that declaration would be the action's own, in the catalogue), so a
     * cancel of a profile action in flight answers UNSUPPORTED like any
     * operation not declared cancellable. shortcut: when a row declares an
     * action's own bound, this check reads that declaration for a PROFILE
     * target instead of refusing all of them. */
    if (fn == NULL || fn->cancel_response_usec == 0 ||
        rec->operation == PAYLOAD_OPERATION_PROFILE ||
        is_generic_stop(rec->operation, fn)) {
        pm_emit_operation_status(pm, rec, msg->sysid, msg->compid, now_usec,
                              cancel.request_time_usec, rec->stage,
                              PAYLOAD_OPERATION_RESULT_UNSUPPORTED, out);
        return;
    }
    struct pm_function_state *st = &pm->functions[fn_index];
    if (st->activation_state != PAYLOAD_ACTIVATION_STATE_ACTIVATING) {
        pm_emit_operation_status(pm, rec, msg->sysid, msg->compid, now_usec,
                              cancel.request_time_usec, rec->stage,
                              PAYLOAD_OPERATION_RESULT_CANCEL_REFUSED, out);
        return;
    }

    /* The target is a cancellable operation in flight: the manager asks the
     * device to stop it and owes an answer by its own receipt plus the
     * declared bound. A second cancel refreshes the stamp, the address and the
     * two deadlines — each cancel is timed "measured from its receipt of the
     * cancel" — but leaves the CANCELLING report alone, so a repeat never
     * reports the same stage twice, and answers at most once per cancel at the
     * bound. */
    st->cancel_pending = true;
    st->cancel_time_usec = cancel.request_time_usec;
    st->cancel_target_system_id = msg->sysid;
    st->cancel_target_component_id = msg->compid;
    st->cancel_requester_system_id = cancel.requester_system_id;
    st->cancel_requester_component_id = cancel.requester_component_id;
    st->cancel_bound_due_usec =
        now_usec + pm_scaled_duration_usec(pm->cfg, fn->cancel_response_usec);
    st->cancel_decision_due_usec =
        now_usec + pm_scaled_duration_usec(pm->cfg, fn->cancel_decision_usec);
    if (!st->cancel_cancelling_reported) {
        st->cancel_bound_answered = false;
    }

    /* A device that answers at once is decided before this call returns, and
     * the answer goes out with the cancel, not on a later tick. */
    pm_cancel_duty(pm, (uint8_t)fn_index, now_usec, out);
}

/* Where a run ending leaves the Function's ladder position, for the endings
 * that are not a CONTINUOUS interval close: COMPLETED when the pool it draws on
 * is spent, ARMED with units left. A cancellation and a fault both land here; a
 * CONTINUOUS interval close returns ACTIVE before reaching this and is not it. */
static uint8_t post_run_ladder_state(const struct payload_manager *pm,
                                     uint8_t fn_index)
{
    const struct pm_function_config *fn = &pm->cfg->functions[fn_index];
    return (pm_function_advertises_resource(fn) && pm->pool.remaining_count == 0)
               ? PAYLOAD_ACTIVATION_STATE_COMPLETED
               : PAYLOAD_ACTIVATION_STATE_ARMED;
}

/* Close the Function's running activation record at the end of a run: stamp the
 * final stage and result on it and answer the recorded request under its own
 * key. Shared by the three endings that resolve their record in place — the
 * stop, the fault and the interval close — each passing the stage and result it
 * owes. A Function with no running activation record emits nothing. */
static void end_run_record(struct payload_manager *pm, uint8_t fn_index,
                           uint8_t stage, uint16_t result, uint64_t now_usec,
                           struct pm_emit *out)
{
    int8_t run = find_running_activation(pm, pm->cfg->functions[fn_index].function_id);
    if (run < 0) {
        return;
    }
    struct pm_operation_record *running = &pm->operation_records[run];
    running->stage = stage;
    running->result = result;
    running->result_time_usec = now_usec;
    pm_emit_operation_status(pm, running, running->target_system_id,
                          running->target_component_id, now_usec, 0,
                          stage, result, out);
}

/* Where the end of the configured interval leaves a Function whose run was
 * closed by time, rather than by a stop or by a fault.
 *
 * For a CONTINUOUS Function the interval on the row is the time the device
 * takes to get operation STARTED, not the length of the run: § Operations'
 * CONTINUOUS row completes the start request "once operation has started" and
 * PAYLOAD_ACTIVATION_STATE says of ACTIVE that "for a continuous function this
 * state persists until deactivation or failure". So the end of the interval
 * completes the start with the Function ACTIVE and the run carries on until a
 * stop ends it — nothing here closes it by itself.
 *
 * Every other pattern's interval is the action itself, so its end returns the
 * Function to the state it rests in: COMPLETED when the pool it draws on is
 * spent, ARMED with units left. A run a stop or a fault ended never comes this
 * way: its operation never began, so those endings leave even a continuous
 * Function at its resting state. */
static uint8_t interval_close_activation_state(const struct payload_manager *pm,
                                              uint8_t fn_index)
{
    const struct pm_function_config *fn = &pm->cfg->functions[fn_index];
    if (fn->activation_pattern == PAYLOAD_ACTIVATION_PATTERN_CONTINUOUS) {
        return PAYLOAD_ACTIVATION_STATE_ACTIVE;
    }
    return post_run_ladder_state(pm, fn_index);
}

/* End the Activation runs whose time is up, and any run a fault has landed
 * inside its interval, which ends as FAILED with FAULT rather than
 * completing. A run that spent the last unit of the shared pool leaves its
 * Function completed; one with units left returns to armed, ready for the
 * next discrete activation; a CONTINUOUS Function's interval ends the start,
 * so its run closes at ACTIVE and keeps running. Each ending answers its
 * recorded request under the key it was opened with and reports the Function's
 * new ladder position. */
uint8_t pm_advance_activations(struct payload_manager *pm, uint64_t now_usec,
                               struct pm_emit *out)
{
    uint8_t reported_mask = 0;
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        struct pm_function_state *st = &pm->functions[i];
        /* A stop of a running CONTINUOUS Function is the other thing this loop
         * waits on: the Function is on DEACTIVATING rather than ACTIVATING
         * while the device puts it out, so the visit happens before the
         * ACTIVATING test below. The device's answer is the first tick
         * strictly later than the row's stop interval — the same discipline the
         * start interval, the Safe separation window and the cancellation all
         * use, so the injected clock alone decides which tick reports which
         * half — and it completes the stop's own request and reports where the
         * stop left the Function. */
        if (st->stop_pending) {
            if (now_usec <= st->stop_due_usec) {
                continue; /* still stopping: the device has not answered */
            }
            st->stop_pending = false;
            st->activation_state = st->stop_final_state;
            end_run_record(pm, i, PAYLOAD_OPERATION_STAGE_COMPLETED,
                           PAYLOAD_OPERATION_RESULT_SUCCESS, now_usec, out);
            /* The cause is the one the stop request was noted with when it was
             * accepted: a change made in carrying out an accepted request keeps
             * that request as its source, including the report that ends it, so
             * no re-note happens here. */
            pm_emit_payload_state(pm, i, now_usec, out);
            pm_renewal_on_change(pm, i, now_usec);
            reported_mask |= (uint8_t)(1u << i);
            continue;
        }
        if (st->activation_state != PAYLOAD_ACTIVATION_STATE_ACTIVATING) {
            continue;
        }
        /* A cancel the manager accepted is answered before the run's own
         * timing is considered: the device has been told to stop, so the
         * decision it returns owns the ending. When it has taken effect the
         * run ends CANCELLED here and never reaches COMPLETED, whatever the
         * interval still had left; the Unit it spent at the grant stays spent,
         * because a cancellation is not a Replenishment. The Function leaves
         * ACTIVATING on the ladder the way every other ending of a run does —
         * COMPLETED on a spent pool, ARMED with units left — and the change
         * the report below names is the cancel: a REQUEST with the cancel's
         * own requester pair, § Operations' PAYLOAD_CHANGE_SOURCE_REQUEST
         * ("The change requester fields identify its original requester"). */
        if (pm_cancel_duty(pm, i, now_usec, out)) {
            st->activation_state = post_run_ladder_state(pm, i);
            pm_note_change(pm, i, PAYLOAD_CHANGE_SOURCE_REQUEST,
                           st->cancel_requester_system_id,
                           st->cancel_requester_component_id, now_usec);
            pm_emit_payload_state(pm, i, now_usec, out);
            pm_renewal_on_change(pm, i, now_usec);
            reported_mask |= (uint8_t)(1u << i);
            continue;
        }
#if PGM_BENCH
        /* A fault landing inside the interval ends the run as a failure
         * instead of letting it finish: § Operations — "One that a fault
         * ends reports FAILED with FAULT." FAILED carries FAULT is a pair
         * the dialect declares valid (military.h PAYLOAD_OPERATION_STAGE);
         * any other pairing would be discarded by a receiver as an unknown
         * outcome. The run never reaches COMPLETED and the Unit spent at
         * the grant stays spent: the failure takes the same post-run ladder
         * position the success does (COMPLETED on a spent pool, ARMED with
         * units left), and only a Replenishment returns the Unit.
         *
         * The cause the following state report names is the fault itself,
         * not the request that opened the run: this is the one ending of an
         * accepted run that re-notes through pm_note_change —
         * PAYLOAD_CHANGE_SOURCE_FUNCTION, which the dialect gives for a
         * change the Function made by itself "after a fault", requester
         * pair 0. A fault that lands between runs never reaches this
         * branch: the Function is off ACTIVATING and the completed record
         * is no longer a running activation, so no failure is fabricated
         * for a request that already completed. */
        if (pm_fault_active(&pm->fault_state)) {
            /* The run ends by the fault, so whatever cancel was waiting on the
             * device has nothing left to stop: the record is final and a later
             * copy of the cancel answers from it. */
            st->cancel_pending = false;
            st->activation_state = post_run_ladder_state(pm, i);
            end_run_record(pm, i, PAYLOAD_OPERATION_STAGE_FAILED,
                           PAYLOAD_OPERATION_RESULT_FAULT, now_usec, out);
            pm_note_change(pm, i, PAYLOAD_CHANGE_SOURCE_FUNCTION, 0, 0, now_usec);
            pm_emit_payload_state(pm, i, now_usec, out);
            pm_renewal_on_change(pm, i, now_usec);
            reported_mask |= (uint8_t)(1u << i);
            continue;
        }
#endif
        /* End of the configured interval, or the grant instant for a
         * zero-duration row (activating_until_usec was set to the grant
         * there), so the close is on the first tick strictly later than
         * that instant. Same discipline the Safe separation window uses. */
        uint64_t until = st->activating_until_usec != 0 ? st->activating_until_usec
                                                          : st->activating_since_usec;
        if (now_usec <= until) {
            /* Still inside the interval: on the first tick strictly later
             * than the grant, an ACCEPTED grant moves to EXECUTING under the
             * same status key, so a Client sees "granted, running, finished"
             * as three moments on the wire. The Function's ladder position
             * is unchanged (ACTIVATING throughout), so no state report rides
             * with it.
             *
             * A zero-duration row has no ACCEPTED to move on (the grant
             * already answered EXECUTING), so nothing is emitted here and
             * today's next-tick behaviour is preserved exactly.
             *
             * Dialect (PAYLOAD_OPERATION_STAGE): EXECUTING carries UNKNOWN. */
            if (now_usec > st->activating_since_usec) {
                int8_t run = find_running_activation(pm,
                                                     pm->cfg->functions[i].function_id);
                if (run >= 0 &&
                    pm->operation_records[run].stage == PAYLOAD_OPERATION_STAGE_ACCEPTED) {
                    struct pm_operation_record *running = &pm->operation_records[run];
                    running->stage = PAYLOAD_OPERATION_STAGE_EXECUTING;
                    pm_emit_operation_status(pm, running,
                                          running->target_system_id,
                                          running->target_component_id,
                                          now_usec, 0,
                                          PAYLOAD_OPERATION_STAGE_EXECUTING,
                                          PAYLOAD_OPERATION_RESULT_UNKNOWN, out);
                }
            }
            continue;
        }
        /* The run's own interval ended with the device still undecided on a
         * cancel: the operation ran to its actual outcome, which is what
         * § Cancellation says it does when no decision arrived first ("the
         * operation continues, unless a later decision after a refusal at the
         * bound cancels it"), so it COMPLETES and the waiting cancel is
         * dropped — a later copy of it is answered from this record by step 3.
         * The Unit it spent stays spent: a completion is not a Replenishment. */
        st->cancel_pending = false;
        st->activation_state = interval_close_activation_state(pm, i);
        end_run_record(pm, i, PAYLOAD_OPERATION_STAGE_COMPLETED,
                       PAYLOAD_OPERATION_RESULT_SUCCESS, now_usec, out);
        /* A completion is an observable occurrence, and on the Function
         * whose profile binds events it is a bound one: the EVENT rides
         * this tick out on the change-driven reserve (issue #33). The
         * CONTINUOUS close of the start interval is not a completion —
         * that run carries on until a stop ends it — and a Function with
         * no bound profile, like the bomb's proximity, sends nothing. */
        if (pm->cfg->functions[i].activation_pattern !=
            PAYLOAD_ACTIVATION_PATTERN_CONTINUOUS) {
            pm_emit_bound_event(pm, i, PM_EVENT_SUB_ACTIVATION_COMPLETED,
                             PM_EVENT_LOGS_INFO, now_usec, out);
        }
        /* The run ending is a state change: its report is the change-driven
         * one and re-anchors the renewal duty, which then carries the new
         * state — on indefinitely if the ending left it live, for the
         * three-period tail if it left the live condition (COMPLETED).
         * The cause is the one noted when the run was granted: a change made
         * in carrying out an accepted request keeps that request as its
         * source, including the state that ends the run (§ Operations,
         * PAYLOAD_CHANGE_SOURCE), so no re-note happens here, and a run a
         * Function started for itself ends under the FUNCTION cause it was
         * noted with instead. */
        pm_emit_payload_state(pm, i, now_usec, out);
        pm_renewal_on_change(pm, i, now_usec);
        reported_mask |= (uint8_t)(1u << i);
    }
    return reported_mask;
}
