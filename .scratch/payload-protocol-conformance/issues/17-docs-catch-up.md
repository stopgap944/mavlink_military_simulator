# 17: The interface control document and the client guide catch up

**What to build:** The two documents a reader trusts say what the device now does, and — just as importantly
— say which of our choices the spec merely permits rather than requires. The register of deliberate
departments has been carrying several entries that are not departures at all, and the diagram map lists as
deviations things the sequence diagrams drew as illustration. A reader should finish either document without
having to work out for themselves whether a behaviour is a bug, a choice, or a rule.

**Clause:** Every section of `deps/mavlink-military/docs/en/services/generic_payload.md` cited by tickets 01 to 16, so this
ticket is where those citations land.

**Blocked by:** 01, 02, 03, 04, 05, 06, 07, 08, 09, 10, 11, 12, 13, 14, 15, 16 — every other ticket in this
set, so the documents describe the finished device.

**Status:** ready-for-agent

- [ ] Each latitude taken carries the clause that permits it: the accepted stage never mandated; a report may precede its acknowledgement; the last Unit of a multiple-use Function ending completed, stated per row; a Replenished Function lifting to disarmed rather than inactive; the catalogue unavailable with an all-zero manifest digest
- [ ] The arming-only Inhibit gate is flagged against the diagram that refuses an activation, naming the unpublished catalogue prevents list as the reason and ADR-0005 as what keeps that list absent
- [ ] The probe refusal and the epoch-0 staleness rule are recorded as Client-visible changes, each with the change a Client needs
- [ ] The diagram map is corrected: the accepted stage shown as illustration, the acknowledgement ordering no longer listed as a deviation, and the rows this pass makes match moved out of the differences table
- [ ] The wire surface section records the new traffic: the status text, the cancelling stage, the two new activation patterns, and every result the manager can now refuse with
- [ ] The wire surface section says plainly that `PAYLOAD_RESOURCE` is the carrier for a shared Unit pool, and that the *Shared Resource Exhausted* storage scene in the diagrams belongs to typed profile operations and so is out of scope here — the finding that dropped ticket 15
- [ ] Every behaviour introduced in this pass is traced to the section of the vendored protocol page that requires or permits it
- [ ] The client guide's worked session matches the wire after the pass, its transcript replaced from a post-pass capture
- [ ] Nothing in either document contradicts the eight fixes or the latitude list when re-read cold
