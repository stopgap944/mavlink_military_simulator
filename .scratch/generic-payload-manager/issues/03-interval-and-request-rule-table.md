# 03: Interval and request rule table

**What to build:** A client can make the payload report on a schedule it chooses: install a periodic
stream for one report of one Function, widen it with wildcards, replace it, silence it, or put it back to
the default. Every command the payload is asked to act on gets an acknowledgement, including the ones it
does not understand.

**Blocked by:** 02 (Payload manager seam and the enumeration tracer).

**Status:** ready-for-agent

- [ ] Rules are keyed by message identifier together with the full selector tuple, so a client can pin a
      stream to one Function or one record.
- [ ] Wildcard selectors install a rule across every matching Function and record.
- [ ] Installing a rule where one already exists replaces it rather than accumulating a second stream.
- [ ] Removal silences the stream; restoring the default returns the record to its per-type default
      interval.
- [ ] Every rule command is answered accepted — capacity budgeting, rule suspension and the associated
      status text are not computed here.
- [ ] A command carried on the integer carrier is answered with the defined long-only result rather than
      being ignored, so a client can retry once and move on.
- [ ] An unrecognised command is answered unsupported rather than dropped silently.
- [ ] The rule table is inspected by the core on each tick, so a rule change takes effect without a
      restart.
