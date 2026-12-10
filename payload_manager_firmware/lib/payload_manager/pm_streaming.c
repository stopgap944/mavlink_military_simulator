/* Payload Manager streaming: the stream rule table, report routes,
 * output-path capacity and the inbound commands that drive them. */

#include "payload_manager_priv.h"

void pm_streaming_wire_channel(struct payload_manager *pm)
{
    pm_channel_attach_signing(pm);
}

/* A selector of 0 selects every payload or Function, matching the reports'
 * rule that 0 means unspecified. */
bool pm_selector_matches(uint16_t selector, uint16_t id)
{
    return selector == 0 || selector == id;
}

/* Whether one selector tuple selects one resolved record, the matching the
 * schedule resolves by and the capacity computation charges by alike: a
 * resolved id of 0 names a record with no dimension at that level (the
 * catalogue status has no Function and no record), which every selector at
 * that level selects. */
static bool tuple_selects_record(const struct pm_selector_tuple *sel,
                                 uint32_t message_id, uint16_t payload_id,
                                 uint16_t function_id, uint16_t record_id)
{
    return sel->message_id == message_id &&
           pm_selector_matches(sel->payload_selector, payload_id) &&
           (function_id == 0 || pm_selector_matches(sel->function_selector, function_id)) &&
           (record_id == 0 || pm_selector_matches(sel->record_selector, record_id));
}

/* The rule-table identity: one rule is its message id plus the complete
 * selector tuple (Querying and Streaming Reports). */
static bool tuple_same_rule(const struct pm_selector_tuple *a,
                            const struct pm_selector_tuple *b)
{
    return a->message_id == b->message_id &&
           a->payload_selector == b->payload_selector &&
           a->function_selector == b->function_selector &&
           a->record_selector == b->record_selector;
}

/* ---- Which rule schedules one record ----
 *
 * "Where several rules match one record, the shortest interval wins, and the
 * record has one schedule" (Querying and Streaming Reports). The rule table
 * stays the install surface with its identity semantics; scheduling resolves
 * per record at emission, so overlapping rules — a wildcard plus a
 * single-Function rule, say — give each record one stream at the shortest
 * matching interval rather than one copy per matching rule. */

static uint32_t rule_interval_usec(const struct payload_manager *pm,
                                   const struct pm_stream_rule *rule);

/* The rule that schedules one resolved record: the shortest effective
 * interval among the rules that match it. A rule restored to the payload
 * type's default of 0 schedules nothing and never wins. Ties break by table
 * order: the first match wins and an equal shadowed behind it answers to it
 * until the winner goes. A resolved id of 0 names a payload-level record
 * with no Function or record dimension (the catalogue status), which every
 * selector at that level selects: there is nothing there for the selector
 * to narrow. */
static const struct pm_stream_rule *record_scheduling_rule(
    const struct payload_manager *pm, uint32_t message_id,
    uint16_t function_id, uint16_t record_id)
{
    const struct pm_stream_rule *winner = NULL;
    uint32_t winner_interval_usec = 0;

    for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
        const struct pm_stream_rule *rule = &pm->rules[i];
        if (!rule->in_use || rule->suspended) {
            continue; /* a suspended rule schedules nothing until it resumes */
        }
        if (!tuple_selects_record(&rule->sel, message_id, pm->cfg->payload_id,
                                  function_id, record_id)) {
            continue;
        }
        uint32_t interval = rule_interval_usec(pm, rule);
        if (interval == 0) {
            continue; /* unsolicited default: no schedule to win with */
        }
        if (winner == NULL || interval < winner_interval_usec) {
            winner = rule;
            winner_interval_usec = interval;
        }
    }
    return winner;
}

/* Whether the rule the scheduled pass is visiting now is the one that
 * schedules this record. Outside a scheduled pass — a one-shot pull or a
 * change report — there is no schedule to resolve and every matched record
 * is emitted. */
bool pm_pass_rule_schedules_record(const struct payload_manager *pm,
                                uint16_t function_id,
                                uint16_t record_id)
{
    if (pm->pass_rule == NULL) {
        return true;
    }
    return record_scheduling_rule(pm, pm->pass_rule->sel.message_id,
                                  function_id, record_id) == pm->pass_rule;
}

static void emit_command_ack(const struct payload_manager *pm, uint16_t command,
                             uint8_t result, uint8_t requester_sysid,
                             uint8_t requester_compid, struct pm_emit *out)
{
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    mavlink_msg_command_ack_pack(pm->cfg->system_id, pm->cfg->component_id,
                                 &out->msgs[out->count++],
                                 command, result,
                                 255, /* progress: unknown */
                                 0,   /* result_param2 */
                                 requester_sysid, requester_compid);
}

/* ---- Stream rules: MAV_CMD_SET_MESSAGE_INTERVAL ----
 *
 * The dialect puts the selectors of this command one place over from the
 * one-shot request, because parameter 2 carries the interval there:
 * parameter 1 message id, 2 interval in microseconds, 3 payload_id,
 * 4 function_id, 5 the record selector (resource_id, inhibit_id or
 * measurement_id), 6 unused. Zero is a wildcard at every selector level,
 * -1 removes the identical rule and 0 restores this payload type's default
 * for that report. */

/* Command parameters arrive as floats and the dialect lets a client leave an
 * unused one at NaN, which the receiver reads as 0. Settling NaN first keeps
 * every float-to-integer conversion defined. */
static bool param_is_nan(float p)
{
    return p != p;
}

static uint32_t message_id_param(float p)
{
    return param_is_nan(p) ? 0u : (uint32_t)p;
}

static uint16_t selector_param(float p)
{
    return param_is_nan(p) ? 0u : (uint16_t)p;
}

static int32_t interval_param(float p)
{
    return param_is_nan(p) ? 0 : (int32_t)p;
}

/* Selector parameters are exact whole numbers from 0 to 65534; 65535 is
 * reserved (Querying and Streaming Reports). NaN reads as 0, the wildcard —
 * the dialect's tolerance for an unused parameter, settled at this seam by
 * commit bc60e42 — so it stays valid and never DENIED here. */
static bool selector_param_is_valid(float p)
{
    if (param_is_nan(p)) {
        return true;
    }
    if (!(p >= 0.0f) || p > 65534.0f) {
        return false; /* negative, out of range, reserved, or non-finite */
    }
    return p == (float)(int32_t)p; /* fractional */
}

/* The interval of MAV_CMD_SET_MESSAGE_INTERVAL: -1 removes, 0 restores the
 * payload type's default, a positive whole number schedules. NaN has no
 * reading here — the wildcard belongs to the selectors — so a non-finite
 * interval is DENIED, as is a fractional one or a number below -1
 * (Command Results). */
static bool interval_param_is_valid(float p)
{
    if (param_is_nan(p)) {
        return false;
    }
    if (!(p >= -1.0f) || p >= 2147483648.0f) {
        return false; /* below -1, out of int32 range, or non-finite */
    }
    return p == (float)(int32_t)p; /* fractional */
}

/* An unused parameter is permitted at zero, or at NaN where the command
 * allows it; anything else is DENIED and changes nothing
 * (Command Results). */
static bool unused_param_is_clear(float p)
{
    return param_is_nan(p) || p == 0.0f;
}

/* A parameter the selector table fixes at zero for both commands: the Response
 * target (parameter 7) and MAV_CMD_REQUEST_MESSAGE's spare parameters 5 and 6,
 * which — unlike MAV_CMD_SET_MESSAGE_INTERVAL's single spare — carry no NaN
 * tolerance (Querying and Streaming Reports, selector parameter table). NaN is
 * not zero, so it fails here. */
static bool param_is_zero(float p)
{
    return !param_is_nan(p) && p == 0.0f;
}

/* The correlation key of a PAYLOAD_CATALOGUE_STATUS request: command
 * parameters 4 and 5 carry its request_id and session_id, whole numbers in
 * 0-16777215 (PAYLOAD_CATALOGUE_STATUS in military.xml). 0, and NaN read as
 * 0, asks for no key; the reply then answers 0 as an unsolicited status
 * reads. */
static bool catalogue_key_param(float p, uint32_t *key)
{
    if (param_is_nan(p)) {
        *key = 0;
        return true;
    }
    if (!(p >= 0.0f) || p > 16777215.0f || p != (float)(int32_t)p) {
        return false; /* negative, out of range, fractional or non-finite */
    }
    *key = (uint32_t)p;
    return true;
}

/* ---- The report routes: one table keyed by message id ----
 *
 * The message id a Client names picks the report three ways at once: which
 * stream kind its default interval is filed under, what a due Stream rule
 * emits, and what a REQUEST_MESSAGE pull can produce. One row per
 * streamable report owns all three, so adding a report is one row plus its
 * emit function — not a cascade to repeat in three places. */

/* One fresh observation of the report the selector tuple names, filed under
 * every Function it selects. renewed_mask answers the renewal duty's share
 * of a scheduled pass (a pull passes 0); requester_sysid and
 * requester_compid are who a PAYLOAD_CATALOGUE_STATUS names — 0,0 for an
 * unscheduled broadcast, the Client for a pull. */
struct pm_report_route {
    uint32_t message_id;
    enum pm_stream_kind kind;
    void (*emit)(struct payload_manager *pm, const struct pm_selector_tuple *sel,
                 uint64_t now_usec, uint8_t renewed_mask,
                 uint8_t requester_sysid, uint8_t requester_compid,
                 struct pm_emit *out);
};

void pm_emit_route_info(struct payload_manager *pm,
                     const struct pm_selector_tuple *sel,
                     uint64_t now_usec, uint8_t renewed_mask,
                     uint8_t requester_sysid, uint8_t requester_compid,
                     struct pm_emit *out)
{
    (void)renewed_mask;
    (void)requester_sysid;
    (void)requester_compid;
    if (!pm_selector_matches(sel->payload_selector, pm->cfg->payload_id)) {
        return;
    }
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        if (!pm_selector_matches(sel->function_selector,
                              pm->cfg->functions[i].function_id)) {
            continue;
        }
        if (!pm_pass_rule_schedules_record(pm, pm->cfg->functions[i].function_id,
                                        0)) {
            continue;
        }
        pm_emit_payload_info(pm, i, now_usec, out);
    }
}

static void emit_route_state(struct payload_manager *pm,
                             const struct pm_selector_tuple *sel,
                             uint64_t now_usec, uint8_t renewed_mask,
                             uint8_t requester_sysid, uint8_t requester_compid,
                             struct pm_emit *out)
{
    (void)requester_sysid;
    (void)requester_compid;
    if (!pm_selector_matches(sel->payload_selector, pm->cfg->payload_id)) {
        return;
    }
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        if (!pm_selector_matches(sel->function_selector,
                              pm->cfg->functions[i].function_id)) {
            continue;
        }
        if ((renewed_mask >> i) & 1u) {
            continue; /* the renewal already sent this report this tick */
        }
        if (!pm_pass_rule_schedules_record(pm, pm->cfg->functions[i].function_id,
                                        0)) {
            continue;
        }
        pm_emit_payload_state(pm, i, now_usec, out);
    }
}

static void emit_route_resource(struct payload_manager *pm,
                                const struct pm_selector_tuple *sel,
                                uint64_t now_usec, uint8_t renewed_mask,
                                uint8_t requester_sysid, uint8_t requester_compid,
                                struct pm_emit *out)
{
    (void)renewed_mask;
    (void)requester_sysid;
    (void)requester_compid;
    if (!pm_selector_matches(sel->payload_selector, pm->cfg->payload_id)) {
        return;
    }
    for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
        /* The pool report is filed under each advertising Function; the
         * record selector is the resource id it names. */
        if (!pm_selector_matches(sel->function_selector,
                              pm->cfg->functions[i].function_id) ||
            !pm_selector_matches(sel->record_selector, pm->cfg->resource_id) ||
            !pm_function_advertises_resource(&pm->cfg->functions[i])) {
            continue;
        }
        if (!pm_pass_rule_schedules_record(pm, pm->cfg->functions[i].function_id,
                                        pm->cfg->resource_id)) {
            continue;
        }
        pm_emit_payload_resource(pm, i, now_usec, out);
    }
}

static void emit_route_inhibit(struct payload_manager *pm,
                               const struct pm_selector_tuple *sel,
                               uint64_t now_usec, uint8_t renewed_mask,
                               uint8_t requester_sysid, uint8_t requester_compid,
                               struct pm_emit *out)
{
    (void)renewed_mask;
    (void)requester_sysid;
    (void)requester_compid;
    if (!pm_selector_matches(sel->payload_selector, pm->cfg->payload_id)) {
        return;
    }
    /* One fresh observation of each raised record whose selectors match;
     * a record never raised has no schedule to keep. */
    pm_emit_raised_inhibit_reports(pm, sel->function_selector,
                                sel->record_selector, now_usec, out);
}

static void emit_route_measurement(struct payload_manager *pm,
                                   const struct pm_selector_tuple *sel,
                                   uint64_t now_usec, uint8_t renewed_mask,
                                   uint8_t requester_sysid, uint8_t requester_compid,
                                   struct pm_emit *out)
{
    (void)renewed_mask;
    (void)requester_sysid;
    (void)requester_compid;
    if (!pm_selector_matches(sel->payload_selector, pm->cfg->payload_id) ||
        !pm_selector_matches(sel->record_selector,
                          PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING)) {
        return;
    }
    pm_emit_measurement_reports(pm, sel->function_selector, now_usec, out);
}

void pm_emit_route_catalogue_status(struct payload_manager *pm,
                                 const struct pm_selector_tuple *sel,
                                 uint64_t now_usec, uint8_t renewed_mask,
                                 uint8_t requester_sysid,
                                 uint8_t requester_compid,
                                 struct pm_emit *out)
{
    (void)renewed_mask;
    if (!pm_selector_matches(sel->payload_selector, pm->cfg->payload_id)) {
        return;
    }
    /* The catalogue status is one payload-level record: 0,0 has no Function or
     * record dimension, so every rule naming this message selects it and the
     * shortest of their intervals schedules it. */
    if (!pm_pass_rule_schedules_record(pm, 0, 0)) {
        return;
    }
    pm_emit_catalogue_status(pm, now_usec, requester_sysid, requester_compid, out);
}

static const struct pm_report_route pm_report_routes[] = {
    {MAVLINK_MSG_ID_PAYLOAD_INFO,             PM_STREAM_INFO,             pm_emit_route_info},
    {MAVLINK_MSG_ID_PAYLOAD_STATE,            PM_STREAM_STATE,            emit_route_state},
    {MAVLINK_MSG_ID_PAYLOAD_RESOURCE,         PM_STREAM_RESOURCE,         emit_route_resource},
    {MAVLINK_MSG_ID_PAYLOAD_INHIBIT,          PM_STREAM_INHIBIT,          emit_route_inhibit},
    {MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT,      PM_STREAM_MEASUREMENT,      emit_route_measurement},
    {MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS, PM_STREAM_CATALOGUE_STATUS, pm_emit_route_catalogue_status},
};

#define PM_REPORT_ROUTE_COUNT \
    (sizeof(pm_report_routes) / sizeof(pm_report_routes[0]))

/* The route a message id names, or NULL when it names no report this
 * manager can put on a schedule or produce for a pull. */
static const struct pm_report_route *pm_report_route_for(uint32_t message_id)
{
    for (uint8_t i = 0; i < PM_REPORT_ROUTE_COUNT; i++) {
        if (pm_report_routes[i].message_id == message_id) {
            return &pm_report_routes[i];
        }
    }
    return NULL;
}

/* Which streamable report a message id names, or -1 when the id is not a
 * report this manager can put on a schedule. */
static int pm_stream_kind_of(uint32_t message_id)
{
    const struct pm_report_route *route = pm_report_route_for(message_id);
    return route != NULL ? (int)route->kind : -1;
}

/* Whether the selector tuple names only things that exist right now: the
 * payload this manager presents, a Function of the payload table, and for
 * the record-level reports a record with that id — the one pool for a
 * resource, and for an inhibit or a measurement the record the manager
 * defines for the whole epoch, whatever it reports at this instant:
 * whether a defined record is raised or counting right now is a currency
 * question, and an existing record with no current report is the empty
 * ACCEPTED answer, not a missing record. A wildcard (0)
 * selects whatever currently exists and so names nothing that could be
 * missing. (Command Results: a query, or a rate other than -1, naming a
 * payload, function, or record that does not exist is FAILED.)
 * The catalogue status is one payload-level record: its Function and
 * record levels have nothing for the selector to narrow. */
static bool selectors_name_existing(const struct payload_manager *pm,
                                    uint32_t message_id,
                                    const struct pm_selector_tuple *sel,
                                     uint64_t now_usec)
{
    (void)now_usec; /* existence is an epoch question, not a currency one */
    if (!pm_selector_matches(sel->payload_selector, pm->cfg->payload_id)) {
        return false;
    }
    if (message_id == MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS) {
        return true;
    }
    if (sel->function_selector != 0) {
        bool found = false;
        for (uint8_t i = 0; i < pm->cfg->function_count; i++) {
            if (pm->cfg->functions[i].function_id == sel->function_selector) {
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    switch (message_id) {
    case MAVLINK_MSG_ID_PAYLOAD_RESOURCE:
        return pm_selector_matches(sel->record_selector, pm->cfg->resource_id);
    case MAVLINK_MSG_ID_PAYLOAD_INHIBIT:
        if (sel->record_selector == 0) {
            return true;
        }
        /* Each defined inhibit record exists for the whole epoch, like the
         * countdown above: whether it is raised right now is a currency
         * question, so naming a defined record that holds nothing is the
         * empty ACCEPTED answer, not FAILED. FAILED is reserved for an
         * inhibit id this manager has never defined. */
        for (uint8_t i = 0; i < PM_INHIBIT_COUNT; i++) {
            if (pm_inhibit_descriptors[i].inhibit_id == sel->record_selector) {
                return true;
            }
        }
        return false;
    case MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT:
        if (sel->record_selector == 0) {
            return true;
        }
        /* The countdown record exists for the whole epoch: it is the one
         * measurement this manager defines. Whether it is reporting right now
         * (its window holds) is a currency question — § Incomplete Exchanges
         * calls an existing record with no current report "not current", not
         * "absent" — so a query naming it outside its window is the empty
         * ACCEPTED answer, not FAILED. FAILED is reserved for a measurement id
         * this manager has never defined. */
        return sel->record_selector == PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING;
    default:
        return true; /* INFO and STATE carry no record level */
    }
}

static struct pm_stream_rule *find_stream_rule(struct payload_manager *pm,
                                               const struct pm_selector_tuple *sel)
{
    for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
        struct pm_stream_rule *rule = &pm->rules[i];
        if (!rule->in_use) {
            continue;
        }
        if (rule->sel.message_id == sel->message_id &&
            rule->sel.payload_selector == sel->payload_selector &&
            rule->sel.function_selector == sel->function_selector &&
            rule->sel.record_selector == sel->record_selector) {
            return rule;
        }
    }
    return NULL;
}

/* Claim a free rule slot, or NULL when the fixed table is full: nothing is
 * evicted any more — over capacity the install answers
 * MAV_RESULT_TEMPORARILY_REJECTED and leaves every existing rule exactly as
 * it was, so a Client never loses a rule it installed earlier (Querying and
 * Streaming Reports). */
static struct pm_stream_rule *claim_stream_rule(struct payload_manager *pm)
{
    for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
        if (!pm->rules[i].in_use) {
            return &pm->rules[i];
        }
    }
    return NULL;
}

/* ---- Output-path capacity: the worst-case load of the schedule ----
 *
 * "Each output path has a configured budget for periodic reports, a reserve
 * for command, protocol, change-driven, and safety-relevant traffic, and a
 * maximum inventory of every record type a wildcard can select. ... Before
 * accepting a positive interval, the Payload Manager computes the
 * worst-case load of the whole schedule, counting complete frames (header,
 * payload, checksum, signature, and transport framing) and assuming the
 * maximum inventory for wildcards. If the load exceeds the budget, it
 * answers MAV_RESULT_TEMPORARILY_REJECTED and leaves existing rules
 * unchanged." (Querying and Streaming Reports)
 *
 * One scheduled record at one interval is one complete frame per period,
 * so the load is frames per second, carried as milli-frames per second to
 * stay in integers. The computation charges each record once at the
 * interval it resolves to — the shortest among the rules that match it,
 * exactly as emission resolves it (record_scheduling_rule) — so a rule
 * fully shadowed by a shorter one over the same records adds nothing,
 * while a rule that adds a record or shortens a record's resolved interval
 * does. Wildcards are charged at the configured maximum inventory: the
 * worst case a wildcard may select, not the count that happens to exist
 * right now, so each dimension a wildcard rule is broad on is padded with
 * ghost records no concrete selector names. A suspended rule emits nothing
 * and is charged nothing. */

/* Ghost ids stand for the inventory a wildcard may yet select; every real
 * id this manager uses is far below this base. */
#define PM_CAP_GHOST_ID_BASE 60000u
/* Bound on the per-type enumeration: an inventory configured beyond this
 * is charged as if it were this. */
#define PM_CAP_MAX_RECORD_IDS 20u

/* Whether one message type has a record level a selector can narrow: the
 * three record-keyed reports do; INFO, STATE and the catalogue status do
 * not. Shared by the load enumeration and the breadth measure below, so
 * the two can never disagree about which levels a rule is actually broad
 * on. */
static bool message_has_record_level(uint32_t message_id)
{
    return message_id == MAVLINK_MSG_ID_PAYLOAD_RESOURCE ||
           message_id == MAVLINK_MSG_ID_PAYLOAD_INHIBIT ||
           message_id == MAVLINK_MSG_ID_PAYLOAD_MEASUREMENT;
}

/* Milli-frames per second one record schedules at; 0 for no schedule. */
static uint64_t pm_mfps_for_interval(uint32_t interval_usec)
{
    return interval_usec == 0 ? 0 : 1000000000ULL / interval_usec;
}

/* The periodic budget in milli-frames per second; 0 in the row reads as no
 * cap, so a table that models no output-path capacity never refuses. */
static uint64_t pm_link_budget_mfps(const struct payload_manager *pm)
{
    if (pm->cfg->bench_link_periodic_budget_fps == 0) {
        return UINT64_MAX / 4;
    }
    return (uint64_t)pm->cfg->bench_link_periodic_budget_fps * 1000ULL;
}

/* The inventory a wildcard is charged at per record type; 0 in the row
 * charges wildcards at what exists today (no ghost padding). */
static uint16_t pm_link_max_inventory(const struct payload_manager *pm)
{
    uint16_t inventory = pm->cfg->bench_link_max_wildcard_inventory;
    if (inventory > PM_CAP_MAX_RECORD_IDS) {
        inventory = PM_CAP_MAX_RECORD_IDS;
    }
    return inventory;
}

/* Whether a rule counts toward the schedule: installed, not suspended, and
 * scheduled at a non-zero effective interval. */
static bool rule_schedules(const struct payload_manager *pm,
                           const struct pm_stream_rule *rule)
{
    return rule->in_use && !rule->suspended &&
           rule_interval_usec(pm, rule) != 0;
}

/* The worst-case periodic load of the whole schedule in milli-frames per
 * second. extra_sel/extra_interval_usec, when extra_sel is non-NULL, is a
 * candidate rule standing in for the tuple it names: the rule with the same
 * tuple is replaced, so its old interval is not charged, and a fresh tuple
 * joins the schedule. The candidate is what the install-time check runs
 * with; the suspension pass runs it with no candidate to read the schedule
 * as installed. */
static uint64_t pm_schedule_load_mfps(const struct payload_manager *pm,
                                      const struct pm_selector_tuple *extra_sel,
                                      uint32_t extra_interval_usec)
{
    uint64_t load_mfps = 0;
    uint16_t inventory = pm_link_max_inventory(pm);

    for (uint8_t r = 0; r < PM_REPORT_ROUTE_COUNT; r++) {
        uint32_t message_id = pm_report_routes[r].message_id;
        bool catalogue = message_id == MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS;

        /* Pass one: which rules are in the running for this type, and which
         * dimensions they leave wild. */
        bool any = extra_sel != NULL && extra_sel->message_id == message_id &&
                   extra_interval_usec != 0;
        bool fn_wild = any && extra_sel->function_selector == 0;
        bool rec_wild = any && extra_sel->record_selector == 0;
        for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
            const struct pm_stream_rule *rule = &pm->rules[i];
            if (!rule_schedules(pm, rule) ||
                rule->sel.message_id != message_id) {
                continue;
            }
            if (extra_sel != NULL && tuple_same_rule(&rule->sel, extra_sel)) {
                continue; /* the candidate replaces this rule's charge */
            }
            any = true;
            if (rule->sel.function_selector == 0) {
                fn_wild = true;
            }
            if (rule->sel.record_selector == 0) {
                rec_wild = true;
            }
        }
        if (!any) {
            continue;
        }

        /* The record space of one type: the catalogue status is the single
         * payload-level record; the Function-keyed reports are one record
         * per Function; the record-keyed reports are one record per record
         * id of the type, filed under each Function that advertises the
         * capability, so their Function dimension rides too. Each dimension
         * a wildcard is broad on is padded to the maximum inventory. */
        uint16_t fn_ids[PM_CAP_MAX_RECORD_IDS];
        uint16_t rec_ids[PM_CAP_MAX_RECORD_IDS];
        uint8_t fn_count = 0;
        uint8_t rec_count = 0;

        if (catalogue) {
            fn_ids[fn_count++] = 0;
            rec_ids[rec_count++] = 0;
        } else {
            bool rec_level = message_has_record_level(message_id);
            for (uint8_t i = 0; i < pm->cfg->function_count &&
                                fn_count < PM_CAP_MAX_RECORD_IDS; i++) {
                fn_ids[fn_count++] = pm->cfg->functions[i].function_id;
            }
            if (fn_wild) {
                while (fn_count < inventory && fn_count < PM_CAP_MAX_RECORD_IDS) {
                    uint16_t ghost = (uint16_t)(PM_CAP_GHOST_ID_BASE + fn_count);
                    fn_ids[fn_count] = ghost;
                    fn_count++;
                }
            }
            if (rec_level) {
                switch (message_id) {
                case MAVLINK_MSG_ID_PAYLOAD_RESOURCE:
                    rec_ids[rec_count++] = pm->cfg->resource_id;
                    break;
                case MAVLINK_MSG_ID_PAYLOAD_INHIBIT:
                    for (uint8_t i = 0; i < PM_INHIBIT_COUNT; i++) {
                        rec_ids[rec_count++] =
                            pm_inhibit_descriptors[i].inhibit_id;
                    }
                    break;
                default:
                    rec_ids[rec_count++] =
                        PM_MEASUREMENT_ID_SAFE_SEPARATION_REMAINING;
                    break;
                }
                if (rec_wild) {
                    while (rec_count < inventory &&
                           rec_count < PM_CAP_MAX_RECORD_IDS) {
                        uint16_t ghost =
                            (uint16_t)(PM_CAP_GHOST_ID_BASE + rec_count);
                        rec_ids[rec_count] = ghost;
                        rec_count++;
                    }
                }
            } else {
                /* INFO and STATE carry no record level: one dimension with
                 * nothing for a record selector to narrow. */
                rec_ids[rec_count++] = 0;
            }
        }

        /* Pass two: charge each record once at its resolved interval — the
         * shortest among the rules that select it, candidate included, the
         * same resolution the emission pass makes. */
        for (uint8_t f = 0; f < fn_count; f++) {
            for (uint8_t c = 0; c < rec_count; c++) {
                uint32_t resolved = 0;
                for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
                    const struct pm_stream_rule *rule = &pm->rules[i];
                    if (!rule_schedules(pm, rule)) {
                        continue;
                    }
                    if (extra_sel != NULL &&
                        tuple_same_rule(&rule->sel, extra_sel)) {
                        continue;
                    }
                    if (!tuple_selects_record(&rule->sel, message_id,
                                              pm->cfg->payload_id,
                                              fn_ids[f], rec_ids[c])) {
                        continue;
                    }
                    uint32_t interval = rule_interval_usec(pm, rule);
                    if (resolved == 0 || interval < resolved) {
                        resolved = interval;
                    }
                }
                if (extra_sel != NULL &&
                    extra_sel->message_id == message_id &&
                    extra_interval_usec != 0 &&
                    tuple_selects_record(extra_sel, message_id,
                                         pm->cfg->payload_id,
                                         fn_ids[f], rec_ids[c]) &&
                    (resolved == 0 || extra_interval_usec < resolved)) {
                    resolved = extra_interval_usec;
                }
                load_mfps += pm_mfps_for_interval(resolved);
            }
        }
    }
    return load_mfps;
}

/* How broad a rule is: the count of selector levels that still select
 * everything at a level the message actually has. Suspension goes "broader
 * wildcards before narrower rules"; this is the measure of broad, and a
 * wildcard on a level the report does not carry (a record selector on
 * PAYLOAD_STATE) is not breadth. */
static uint8_t pm_capacity_rule_breadth(uint32_t message_id,
                                        const struct pm_selector_tuple *sel)
{
    uint8_t breadth = sel->payload_selector == 0 ? 1 : 0;
    if (message_id != MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS &&
        sel->function_selector == 0) {
        breadth++;
    }
    if (message_has_record_level(message_id) && sel->record_selector == 0) {
        breadth++;
    }
    return breadth;
}

/* Minimum spacing between capacity STATUSTEXTs, so a rule flapping across
 * the budget boundary "cannot flood the link that is already short of
 * capacity" (Querying and Streaming Reports). A module rate, not protocol
 * data; the frames it spaces out are the ones the spec demands. */
#define PM_CAPACITY_STATUSTEXT_MIN_USEC 1000000ULL

/* The capacity STATUSTEXT — the first kind this manager emits. The report
 * section's close demands it "when a rule is suspended or resumed",
 * rate-limited; the severity tells the two apart on the wire. */
static void emit_capacity_status_text(struct payload_manager *pm, bool resumed,
                                      uint64_t now_usec, struct pm_emit *out)
{
    if (pm->capacity_text_sent &&
        now_usec - pm->last_capacity_text_usec <
            PM_CAPACITY_STATUSTEXT_MIN_USEC) {
        return; /* rate-limited: the event happened, the link is not charged */
    }
    if (out->count == PM_MAX_EMIT) {
        return;
    }
    char text[MAVLINK_MSG_STATUSTEXT_FIELD_TEXT_LEN];
    pm_copy_label(text, sizeof(text),
               resumed ? "payload stream rule resumed"
                       : "payload stream rule suspended");
    mavlink_msg_statustext_pack(pm->cfg->system_id, pm->cfg->component_id,
                                &out->msgs[out->count++],
                                resumed ? MAV_SEVERITY_INFO
                                        : MAV_SEVERITY_WARNING,
                                text, 0, 0);
    pm->capacity_text_sent = true;
    pm->last_capacity_text_usec = now_usec;
}

/* "If the link's capacity falls, the Payload Manager keeps its reserve and
 * suspends whole rules until the schedule fits, broader wildcards before
 * narrower rules and the most recently installed first among equals. A
 * suspended rule resumes only when its whole reservation fits, and the
 * Payload Manager sends a rate-limited STATUSTEXT when a rule is suspended
 * or resumed." (Querying and Streaming Reports)
 *
 * Runs on every tick, so a fall in the configured capacity (the row behind
 * the same pointer moves, the way the Replenishment epoch moves) suspends
 * on the next tick and a recovery resumes on the next, with no command in
 * sight. Suspension takes whole rules, never partial records, and a
 * suspended rule schedules nothing: the records only it covered go quiet
 * while rules that name their own records keep streaming. A resumed rule
 * re-observes at once — its last observation is as stale as the pause. */
void pm_run_capacity(struct payload_manager *pm, uint64_t now_usec,
                     struct pm_emit *out)
{
    for (;;) {
        if (pm_schedule_load_mfps(pm, NULL, 0) <= pm_link_budget_mfps(pm)) {
            break;
        }
        int victim = -1;
        uint8_t victim_breadth = 0;
        uint64_t victim_seq = 0;
        for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
            const struct pm_stream_rule *rule = &pm->rules[i];
            if (!rule_schedules(pm, rule)) {
                continue; /* nothing charged here to take away */
            }
            uint8_t breadth = pm_capacity_rule_breadth(rule->sel.message_id,
                                                       &rule->sel);
            if (victim < 0 || breadth > victim_breadth ||
                (breadth == victim_breadth &&
                 rule->install_seq > victim_seq)) {
                victim = i;
                victim_breadth = breadth;
                victim_seq = rule->install_seq;
            }
        }
        if (victim < 0) {
            break; /* nothing left that carries charge */
        }
        pm->rules[victim].suspended = true;
        emit_capacity_status_text(pm, false, now_usec, out);
    }

    /* Resume in the reverse of the suspension order: narrowest first,
     * oldest first among equals — and only a rule whose whole reservation
     * fits inside the budget comes back. */
    for (;;) {
        int pick = -1;
        uint8_t pick_breadth = 0;
        uint64_t pick_seq = 0;
        for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
            const struct pm_stream_rule *rule = &pm->rules[i];
            if (!rule->in_use || !rule->suspended ||
                rule_interval_usec(pm, rule) == 0) {
                continue;
            }
            uint8_t breadth = pm_capacity_rule_breadth(rule->sel.message_id,
                                                       &rule->sel);
            if (pick < 0 || breadth < pick_breadth ||
                (breadth == pick_breadth && rule->install_seq < pick_seq)) {
                pick = i;
                pick_breadth = breadth;
                pick_seq = rule->install_seq;
            }
        }
        if (pick < 0) {
            break;
        }
        pm->rules[pick].suspended = false;
        if (pm_schedule_load_mfps(pm, NULL, 0) <= pm_link_budget_mfps(pm)) {
            emit_capacity_status_text(pm, true, now_usec, out);
            continue;
        }
        pm->rules[pick].suspended = true; /* the whole reservation still does not fit */
        break;
    }
}

static void handle_set_message_interval(struct payload_manager *pm,
                                        const mavlink_message_t *msg,
                                        uint64_t now_usec, struct pm_emit *out)
{
    mavlink_command_long_t cmd;
    mavlink_msg_command_long_decode(msg, &cmd);

    uint32_t message_id = message_id_param(cmd.param1);
    if (pm_stream_kind_of(message_id) < 0) {
        emit_command_ack(pm, cmd.command, MAV_RESULT_UNSUPPORTED,
                         msg->sysid, msg->compid, out);
        return;
    }

    /* Command Results: a selector or the interval being non-finite,
     * fractional, reserved or out of range, or the unused parameter 6 left at
     * neither the permitted zero nor NaN, or the Response target (parameter 7)
     * left at anything but zero, is DENIED and changes nothing. */
    if (!interval_param_is_valid(cmd.param2) ||
        !selector_param_is_valid(cmd.param3) ||
        !selector_param_is_valid(cmd.param4) ||
        !selector_param_is_valid(cmd.param5) ||
        !unused_param_is_clear(cmd.param6) ||
        !param_is_zero(cmd.param7)) {
        emit_command_ack(pm, cmd.command, MAV_RESULT_DENIED,
                         msg->sysid, msg->compid, out);
        return;
    }

    int32_t interval = interval_param(cmd.param2);
    struct pm_selector_tuple sel = {
        .message_id = message_id,
        .payload_selector = selector_param(cmd.param3),
        .function_selector = selector_param(cmd.param4),
        .record_selector = selector_param(cmd.param5),
    };

    struct pm_stream_rule *rule = find_stream_rule(pm, &sel);
    if (interval < 0) {
        /* Removal takes out the identical rule and answers accepted even when
         * that rule is already absent or its target has gone. */
        if (rule != NULL) {
            rule->in_use = false;
        }
    } else {
        /* A rate other than -1 naming a payload, function or record that
         * does not exist is FAILED and changes nothing (Command Results).
         * §6's PAYLOAD_RESOURCE wildcard is a pull-only deviation: a rule
         * tuple naming a foreign resource_id names no record here and is
         * FAILED, so the rule table only ever holds rules that can fire. */
        if (!selectors_name_existing(pm, message_id, &sel, now_usec)) {
            emit_command_ack(pm, cmd.command, MAV_RESULT_FAILED,
                             msg->sysid, msg->compid, out);
            return;
        }
        /* "Before accepting a positive interval, the Payload Manager
         * computes the worst-case load of the whole schedule ... If the
         * load exceeds the budget, it answers
         * MAV_RESULT_TEMPORARILY_REJECTED and leaves existing rules
         * unchanged" (Querying and Streaming Reports). The candidate is
         * charged in place of the rule with its tuple, and the load is per
         * record at the resolved interval, so a rule fully shadowed by a
         * shorter one over the same records is not the thing that trips
         * the budget. */
        if (pm_schedule_load_mfps(pm, &sel, (uint32_t)interval) >
            pm_link_budget_mfps(pm)) {
            emit_command_ack(pm, cmd.command, MAV_RESULT_TEMPORARILY_REJECTED,
                             msg->sysid, msg->compid, out);
            return;
        }
        if (rule != NULL) {
            rule->interval_usec = (uint32_t)interval;
            rule->last_emitted_usec = now_usec;
            /* A reinstall is a fresh install for the suspension order, and
             * the re-installed rule takes its place back in the schedule. */
            rule->install_seq = ++pm->next_rule_install_seq;
            rule->suspended = false;
        } else {
            rule = claim_stream_rule(pm);
            if (rule == NULL) {
                /* The table itself is a capacity: full means full, and the
                 * answer is the same temporary refusal with nothing
                 * evicted. */
                emit_command_ack(pm, cmd.command,
                                 MAV_RESULT_TEMPORARILY_REJECTED,
                                 msg->sysid, msg->compid, out);
                return;
            }
            rule->in_use = true;
            rule->sel = sel;
            rule->interval_usec = (uint32_t)interval;
            rule->last_emitted_usec = now_usec;
            rule->install_seq = ++pm->next_rule_install_seq;
            rule->suspended = false;
        }
    }

    emit_command_ack(pm, cmd.command, MAV_RESULT_ACCEPTED,
                     msg->sysid, msg->compid, out);
}

/* The reports due under one rule now, each a new observation with its own
 * report_sequence and observation time. The route table dispatches on the
 * rule's message id; an unscheduled report is broadcast, so the catalogue
 * route gets requester and target 0. A Function whose renewal already put
 * this exact state report on the wire this tick (bit set in renewed_mask)
 * gets no second identical copy: the rule takes the renewal's report as its
 * scheduled observation. Where the rule shares a record with a shorter rule,
 * the route holds the record back: the shorter rule's own visit emits it. */
static void emit_rule_reports(struct payload_manager *pm,
                              const struct pm_stream_rule *rule,
                              uint64_t now_usec, uint8_t renewed_mask,
                              struct pm_emit *out)
{
    const struct pm_report_route *route =
        pm_report_route_for(rule->sel.message_id);
    if (route == NULL) {
        return; /* the rule names no report this manager produces */
    }
    route->emit(pm, &rule->sel, now_usec, renewed_mask, 0, 0, out);
}

/* What a rule schedules at: the interval the client installed, or this payload
 * type's default for that report when the client restored the default. */
static uint32_t rule_interval_usec(const struct payload_manager *pm,
                                   const struct pm_stream_rule *rule)
{
    if (rule->interval_usec != 0) {
        return rule->interval_usec;
    }
    return pm->cfg->default_interval_usec[pm_stream_kind_of(rule->sel.message_id)];
}

void pm_emit_scheduled_reports(struct payload_manager *pm, uint64_t now_usec,
                            uint8_t renewed_mask, struct pm_emit *out)
{
    for (uint8_t i = 0; i < PM_MAX_STREAM_RULES; i++) {
        struct pm_stream_rule *rule = &pm->rules[i];
        if (!rule->in_use || rule->suspended) {
            continue; /* a suspended rule emits nothing: whole-rule suspension */
        }
        uint32_t interval = rule_interval_usec(pm, rule);
        if (interval == 0) {
            continue; /* the default for this report is unsolicited */
        }
        if ((now_usec - rule->last_emitted_usec) < interval) {
            continue;
        }
        /* The schedule advances whether the rule's own copy went out, the
         * renewal's copy answered for it, or a shorter rule already schedules
         * every record this one selects, so none of those shifts the rule's
         * rhythm — and a rule that was shadowed falls back cleanly when the
         * shorter rule goes. */
        rule->last_emitted_usec = now_usec;
        /* The rule visits the records its selectors name; each record goes
         * out only for the one rule that schedules it, so where several rules
         * match one record the shortest interval wins and the record has one
         * schedule (Querying and Streaming Reports). */
        pm->pass_rule = rule;
        emit_rule_reports(pm, rule, now_usec, renewed_mask, out);
        pm->pass_rule = NULL;
    }
}

bool pm_command_for_this_manager(const struct payload_manager *pm,
                              uint8_t target_system,
                              uint8_t target_component)
{
    if (target_system != 0 && target_system != pm->cfg->system_id) {
        return false;
    }
    if (target_component != 0 && target_component != pm->cfg->component_id) {
        return false;
    }
    return true;
}

static bool command_is_known(uint16_t command)
{
    return command == MAV_CMD_REQUEST_MESSAGE ||
           command == MAV_CMD_SET_MESSAGE_INTERVAL;
}

/* Only the long carrier is accepted here, so a command the manager knows but
 * cannot carry still gets an answer: the defined long-only result, which lets
 * the client retry once and move on. A command it does not know at all is
 * unsupported whichever carrier brought it. */
void pm_handle_command_int(const struct payload_manager *pm,
                        const mavlink_message_t *msg, struct pm_emit *out)
{
    mavlink_command_int_t cmd;
    mavlink_msg_command_int_decode(msg, &cmd);

    if (!pm_command_for_this_manager(pm, cmd.target_system, cmd.target_component)) {
        return;
    }
    emit_command_ack(pm, cmd.command,
                     command_is_known(cmd.command) ? MAV_RESULT_COMMAND_LONG_ONLY
                                                   : MAV_RESULT_UNSUPPORTED,
                     msg->sysid, msg->compid, out);
}

void pm_handle_command_long(struct payload_manager *pm,
                         const mavlink_message_t *msg, uint64_t now_usec,
                         struct pm_emit *out)
{
    mavlink_command_long_t cmd;
    mavlink_msg_command_long_decode(msg, &cmd);

    if (!pm_command_for_this_manager(pm, cmd.target_system, cmd.target_component)) {
        return;
    }

    if (cmd.command == MAV_CMD_SET_MESSAGE_INTERVAL) {
        handle_set_message_interval(pm, msg, now_usec, out);
        return;
    }

    if (cmd.command == MAV_CMD_REQUEST_MESSAGE) {
        /* Read against the selector table: the spares a query leaves unused are
         * zero, which is stricter than the interval command's parameter 6, and
         * keeps every float-to-integer conversion defined. */
        uint32_t requested = message_id_param(cmd.param1);
        struct pm_selector_tuple sel = {
            .message_id = requested,
            .payload_selector = selector_param(cmd.param2),
            .function_selector = selector_param(cmd.param3),
            /* The record selector sits at parameter 4 for the one-shot
             * reading, one place left of the interval command's parameter 5:
             * inhibit_id or measurement_id, whichever the named message
             * carries, zero wildcard. */
            .record_selector = selector_param(cmd.param4),
        };
        const struct pm_report_route *route = pm_report_route_for(requested);

        if (requested == MAVLINK_MSG_ID_COMPONENT_METADATA) {
            /* The component-metadata exchange (issue #35): a request for
             * COMPONENT_METADATA is answered with the URI and CRC32 of the
             * general metadata file, which lists the served catalogue; the
             * file itself is fetched from this manager over FTP. The query
             * has no selector level to narrow here, so parameters 2 through
             * 7 must all be zero, as for any other query's spares: a
             * non-zero one is DENIED and sends nothing. */
            if (param_is_zero(cmd.param2) && param_is_zero(cmd.param3) &&
                param_is_zero(cmd.param4) && param_is_zero(cmd.param5) &&
                param_is_zero(cmd.param6) && param_is_zero(cmd.param7)) {
                emit_command_ack(pm, cmd.command, MAV_RESULT_ACCEPTED,
                                 msg->sysid, msg->compid, out);
                if (out->count < PM_MAX_EMIT) {
                    mavlink_msg_component_metadata_pack(
                        pm->cfg->system_id, pm->cfg->component_id,
                        &out->msgs[out->count++],
                        (uint32_t)(now_usec / 1000ULL), pm->metadata_crc32,
                        PM_METADATA_URI);
                }
            } else {
                emit_command_ack(pm, cmd.command, MAV_RESULT_DENIED,
                                 msg->sysid, msg->compid, out);
            }
            return;
        }
        if (route == NULL) {
            emit_command_ack(pm, cmd.command, MAV_RESULT_UNSUPPORTED,
                             msg->sysid, msg->compid, out);
            return;
        }
        /* Command Results: a selector that is non-finite, fractional,
         * reserved or out of range, or an unused parameter left at neither
         * the permitted value nor (where the command allows it) NaN, is DENIED
         * and sends nothing. For MAV_CMD_REQUEST_MESSAGE the spare parameters
         * 5 and 6 are fixed at zero — the table grants no NaN to a query's
         * spares — and the Response target (parameter 7) is fixed at zero too.
         * The catalogue status carries its correlation key in parameters 4 and
         * 5 instead of the record selector and the spare parameter, so those
         * two are not checked here. */
        bool catalogue_status =
            requested == MAVLINK_MSG_ID_PAYLOAD_CATALOGUE_STATUS;
        uint32_t catalogue_request_id = 0;
        uint32_t catalogue_session_id = 0;
        bool catalogue_key_ok =
            catalogue_key_param(cmd.param4, &catalogue_request_id) &&
            catalogue_key_param(cmd.param5, &catalogue_session_id);
        if (!selector_param_is_valid(cmd.param2) ||
            !selector_param_is_valid(cmd.param3) ||
            !(catalogue_status || selector_param_is_valid(cmd.param4)) ||
            !(catalogue_status || param_is_zero(cmd.param5)) ||
            (catalogue_status && !catalogue_key_ok) ||
            !param_is_zero(cmd.param6) ||
            !param_is_zero(cmd.param7)) {
            emit_command_ack(pm, cmd.command, MAV_RESULT_DENIED,
                             msg->sysid, msg->compid, out);
            return;
        }
        /* A one-shot pool pull is payload-level: this manager has never
         * filtered it by resource id, so its record selector reads as the
         * wildcard here and only here — §6's one known deviation, applied
         * before the existence check so a pull naming a foreign
         * resource_id answers its pool rather than FAILED. */
        if (route->message_id == MAVLINK_MSG_ID_PAYLOAD_RESOURCE) {
            sel.record_selector = 0;
        }
        /* A query naming a payload, function or record that does not exist
         * is FAILED and sends nothing (Command Results). */
        if (!selectors_name_existing(pm, requested, &sel, now_usec)) {
            emit_command_ack(pm, cmd.command, MAV_RESULT_FAILED,
                             msg->sysid, msg->compid, out);
            return;
        }

        /* "One-shot replies to MAV_CMD_REQUEST_MESSAGE use only the budget
         * that the schedule leaves spare, never the reserve. Before
         * accepting a query, the Payload Manager checks that its replies,
         * counted at the current matching inventory together with replies
         * already queued, fit in that spare budget within a reply window
         * the output path configures ... If they do not fit, it answers
         * MAV_RESULT_TEMPORARILY_REJECTED and sends nothing" (Querying and
         * Streaming Reports). The provisional emit counts the replies at
         * the current matching inventory exactly; the roll-back keeps the
         * promise that nothing is sent. The seam drains after every entry
         * point, so no replies from an earlier command are queued. The
         * catalogue status is the documented exception: a single frame of
         * protocol traffic, carried by the reserve. */
        uint8_t reply_first = out->count;
        /* The catalogue status carries the request's correlation key; every
         * other pull leaves it 0. pm_emit_catalogue_status consumes it. */
        pm->catalogue_request_id = catalogue_status ? catalogue_request_id : 0;
        pm->catalogue_session_id = catalogue_status ? catalogue_session_id : 0;
        route->emit(pm, &sel, now_usec, 0, msg->sysid, msg->compid, out);
        if (!catalogue_status) {
            uint64_t load_mfps = pm_schedule_load_mfps(pm, NULL, 0);
            uint64_t budget_mfps = pm_link_budget_mfps(pm);
            uint64_t spare_mfps = budget_mfps > load_mfps
                                      ? budget_mfps - load_mfps : 0;
            uint64_t window_usec = pm->cfg->bench_link_reply_window_usec != 0
                                       ? pm->cfg->bench_link_reply_window_usec
                                       : 2000000ULL;
            uint64_t replies = (uint64_t)(out->count - reply_first);
            uint64_t demand_mfps =
                (replies * 1000000000ULL + window_usec - 1ULL) / window_usec;
            if (demand_mfps > spare_mfps) {
                out->count = reply_first; /* nothing is sent */
                emit_command_ack(pm, cmd.command,
                                 MAV_RESULT_TEMPORARILY_REJECTED,
                                 msg->sysid, msg->compid, out);
                return;
            }
        }
        emit_command_ack(pm, cmd.command, MAV_RESULT_ACCEPTED,
                         msg->sysid, msg->compid, out);
    } else {
        emit_command_ack(pm, cmd.command, MAV_RESULT_UNSUPPORTED,
                         msg->sysid, msg->compid, out);
    }
}
