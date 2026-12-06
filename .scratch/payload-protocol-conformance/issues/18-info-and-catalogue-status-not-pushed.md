# 18: PAYLOAD_INFO and PAYLOAD_CATALOGUE_STATUS are not pushed after startup

**What to build:** A Client that cannot make a request still learns what the payload can do. The contract
requires the manager to put `PAYLOAD_CATALOGUE_STATUS` and each Function's `PAYLOAD_INFO` on the wire after
startup and whenever they change, so that a Client without a working request path still learns of changes.
This firmware produces both only in reply to a pull, or on a stream rule the Client itself installs, and
nothing at all at startup. Closing this means the startup push is sent, drawn from the spare capacity so no
installed rule loses rate, and is witnessed on the wire.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Discovery (:168-170, "so a _Client_
without a working request path still learns of changes") and § How to Implement the Payload Manager Interface
(:1900, "after startup, after every change, and when requested").

**Blocked by:** none.

**Status:** needs-triage — found after this pass closed, against a clause the pass read but never tested.
The maintainer decides whether this pass owns the fix or hands it on as a deviation.
Tracked on GitHub as stopgap944/teensy_mavlink#3, which also carries the `descriptor_revision` gap.

- [ ] After startup, and with no request from the host, the device sends `PAYLOAD_CATALOGUE_STATUS` and one
      `PAYLOAD_INFO` per current Function, taken from the spare capacity so an installed rule loses no rate.
- [ ] A capture log witnesses those frames arriving before the Client's first request. Wire evidence, to the
      same standard as the rest of this pass.
- [ ] The same push happens when a Function description changes, or this file records why that branch cannot
      arise here: the configuration is a const table (`pm->cfg->functions`), so no description changes at
      run time.
- [ ] `descriptor_revision` in the emitted `PAYLOAD_INFO` is either populated as `military.xml:2704` describes
      it, or recorded in the ICD as always 0 and read as "unknown", so a Client does not take 0 for version
      zero.
- [ ] The discovery wording in `docs/interface-control-document.md` and `docs/client-interface-guide.md`
      matches whichever way the two boxes above land.

## Comments

Found while deciding how the Python client simulator builds its Function model from the wire, so the answer
came from the code rather than from a run:

- `emit_payload_info` (`lib/payload_manager/payload_manager.c:609`) has exactly one caller,
  `emit_route_info` (`:1605`), which is reachable only through the report route table (`:1742`). That makes
  `PAYLOAD_INFO` a one-shot pull reply or a scheduled report, and nothing else.
- No startup push exists for either message, and the transcripts agree: every `PAYLOAD_INFO` in the records
  follows a request
  (`.scratch/payload-protocol-conformance/notes/16-python-client-startup.md:68-71` and `:187-190`).
- `descriptor_revision` is zeroed by the `memset` at `payload_manager.c:617` and never assigned, so the
  field leaves the device as "unknown" (`military.xml:2704`). The only place the firmware reads it is the
  repeated-request check, where a resend carrying a different value is `REJECTED` with `PROFILE_MISMATCH`
  (`:2977-2985`).

Two consequences for the simulator, recorded here so the firmware question does not have to be re-argued
later:

- Re-discovery keys off `instance_epoch` and a manual re-discover, because a field that is always 0 signals
  no change.
- The simulator holds one `descriptor_revision` for the whole session, since varying it on a resend is a
  `PROFILE_MISMATCH` by design.
