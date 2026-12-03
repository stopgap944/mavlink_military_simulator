# 06: Activations take real time, and the stages show it

**What to build:** An Activation occupies a configured interval instead of finishing on the next scheduler
tick, so a Client can see it granted, running, and finished as three moments rather than one. This is the
prefactor the cancellation, continuous-operation and fault-ending tickets all need: without an interval
there is nowhere for those behaviours to happen. A Function that wants the old behaviour configures a zero
duration and keeps it.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Operations (activation-pattern table; the stage and
result pairs a receiver will not discard).

**Blocked by:** None (can start immediately). Gates 07, 08, 09 and 14.

**Status:** ready-for-agent

- [ ] Each Function carries an Activation duration in the payload table, scaled by the same bench knob that already compresses the Safe separation timer, so a capture can run compressed or at full speed
- [ ] A granted generic operation reports ACCEPTED at the grant, EXECUTING while it runs, and COMPLETED with SUCCESS at the end of the interval
- [ ] Only stage-and-result pairs the dialect declares valid are emitted; the refusal is never reported under a key for which ACCEPTED or EXECUTING has already been reported
- [ ] The Unit is spent at the start of the interval and the resource report shows the reduced count before the completion status arrives
- [ ] The Function stays ACTIVATING for the interval and reaches its pattern's post-Activation state only at the end
- [ ] A duration of zero preserves the current next-tick behaviour for rows that want it
- [ ] The emit batch capacity is raised to carry a grant, a state report, a resource report and an acknowledgement for one request, and stays documented as a capacity
- [ ] Mutation check: changing the configured duration changes the tested expectation, so the test proves the number
- [ ] Capture: the grant-to-completion interval visible on the wire with timestamps
