# 13: The command results the results table requires

**What to build:** The manager can say no in the ways the Command Results table says it must. Today it can
only ever answer accepted, unsupported, or the carrier-only result, so a Client that asks for a record that
does not exist is told "accepted" and hears nothing, and a Client that sends a fractional interval is told
"accepted" and gets a wildcard. Both mistakes cost the Client a round trip to discover.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Command Results (the condition-to-result table) and
§ Querying and Streaming Reports (selector parameter values).

**Blocked by:** None (can start immediately).

**Status:** ready-for-agent

- [ ] A query naming a Payload, Function or record that does not exist is answered FAILED and nothing is sent
- [ ] A rate other than minus one naming something that does not exist is answered FAILED and changes nothing
- [ ] A wildcard that matches nothing is still answered ACCEPTED with no reports
- [ ] A non-finite or fractional interval or selector is answered DENIED and changes nothing
- [ ] A reserved or out-of-range selector is answered DENIED and changes nothing
- [ ] An unused parameter left at neither zero nor the permitted NaN is answered DENIED
- [ ] A parameter left at NaN is still read as the wildcard
- [ ] Minus one with valid selectors stays ACCEPTED even when the rule and its target are both gone
- [ ] The unsupported result and the carrier-only result keep their current meaning
- [ ] Capture: a query for a never-raised record answered FAILED, and a fractional interval answered DENIED, as a Client reads them
