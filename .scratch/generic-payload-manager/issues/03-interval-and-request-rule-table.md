# 03: Interval and request rule table

**What to build:** A client can make the payload report on a schedule it chooses: install a periodic
stream for one report of one Function, widen it with wildcards, replace it, silence it, or put it back to
the default. Every command the payload is asked to act on gets an acknowledgement, including the ones it
does not understand.

**Blocked by:** 02 (Payload manager seam and the enumeration tracer).

**Status:** done — implemented and merged in 586bb3e; stream rule table keyed by message id and selectors, with wildcards, replacement, defaults and answered commands

- [x] Rules are keyed by message identifier together with the full selector tuple, so a client can pin a
      stream to one Function or one record.
- [x] Wildcard selectors install a rule across every matching Function and record.
- [x] Installing a rule where one already exists replaces it rather than accumulating a second stream.
- [x] Removal silences the stream; restoring the default returns the record to its per-type default
      interval.
- [x] Every rule command is answered accepted — capacity budgeting, rule suspension and the associated
      status text are not computed here.
- [x] A command carried on the integer carrier is answered with the defined long-only result rather than
      being ignored, so a client can retry once and move on.
- [x] An unrecognised command is answered unsupported rather than dropped silently.
- [x] The rule table is inspected by the core on each tick, so a rule change takes effect without a
      restart.

## Comments

Decisions made during implementation, to be carried into the interface contract (ticket 14) and relied on by
later tickets:

- **Interval command parameter layout.** The dialect fixes it — `generic_payload.md` "Querying and Streaming
  Reports" and each report's own description — so nothing was invented: parameter 1 message id, parameter 2
  interval in microseconds, parameter 3 `payload_id`, parameter 4 `function_id`, parameter 5 the record
  selector (`resource_id`, `inhibit_id` or `measurement_id`, whichever the named message carries), parameter
  6 unused, parameter 7 response target. That is the one-shot reading settled in ticket 02 shifted by one
  place, because parameter 2 carries the interval here; `0` is a wildcard at every selector level. The three
  selector levels do fit, so the full tuple needs no deviation from the dialect.
- **NaN in parameters.** The dialect lets a client leave an unused selector at NaN and says the receiver
  reads it as `0`, so every command parameter is tested for NaN before any float-to-integer conversion.
- **Rule table.** One entry per (message id, payload selector, function selector, record selector). A repeat
  install replaces the entry, `-1` removes the identical entry and answers accepted even when that entry is
  already absent or its target has gone, and `0` resolves at emit time against
  `pm_config.default_interval_usec[]` per report type, so giving a payload type a default stream stays a data
  change. The table is fixed at `PM_MAX_STREAM_RULES`; an install that overflows it makes the first entry
  way and still answers accepted, because no capacity is budgeted here.
- **The bomb's defaults stay zero**, matching the spec's unsolicited default, so restoring the default on
  today's image silences. The non-zero default path is proven by a test-local configuration rather than by
  changing the bomb table.
- **Scheduling.** The table is walked on every tick. The first scheduled report comes one interval after the
  install, and every scheduled report is a fresh observation with its own `report_sequence` and observation
  time. A streamed `PAYLOAD_CATALOGUE_STATUS` carries no request key and is broadcast: requester and target
  `0`.
- **Results answered here.** `ACCEPTED` for a rule command naming a report this manager can stream,
  including a wildcard that matches nothing and a selector naming a payload this manager does not present —
  `FAILED` and `TEMPORARILY_REJECTED` are not computed. `UNSUPPORTED` for a message id outside the streamable
  payload reports, and for a command the manager does not know on either carrier. `COMMAND_LONG_ONLY` for a
  command the manager knows arriving on `COMMAND_INT`, which changes nothing, so the retry is the client's.
- **For a later ticket.** Where several different rules match one record the dialect gives that record one
  schedule at the shortest interval; each rule here keeps its own schedule, so overlapping wildcards can each
  emit a copy of the same record. `PAYLOAD_RESOURCE`, `PAYLOAD_INHIBIT` and `PAYLOAD_MEASUREMENT` rules are
  installed and keyed by their record selector but emit nothing yet — the tickets that produce those reports
  add their branch to the rule emit path.

