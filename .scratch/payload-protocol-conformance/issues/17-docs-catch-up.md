# 17: The interface control document and the client guide catch up

Tracked on GitHub as stopgap944/teensy_mavlink#23, closed here as a mirror.


**What to build:** The two documents a reader trusts say what the device now does, and — just as importantly
— say which of our choices the spec merely permits rather than requires. The register of deliberate
departments has been carrying several entries that are not departures at all, and the diagram map lists as
deviations things the sequence diagrams drew as illustration. A reader should finish either document without
having to work out for themselves whether a behaviour is a bug, a choice, or a rule.

**Clause:** Every section of `deps/mavlink-military/docs/en/services/generic_payload.md` cited by tickets 01 to 16, so this
ticket is where those citations land.

**Blocked by:** 01, 02, 03, 04, 05, 06, 07, 08, 09, 10, 11, 12, 13, 14, 15, 16 — every other ticket in this
set, so the documents describe the finished device.

**Status:** done — implemented and merged in 8ba4866; both documents describe the finished device with
the permitting clause beside every latitude; the worked transcript's replacement landed with the
post-pass captures — guide §15 keeps the firearm session as the previous feature's lines it is and
carries a verbatim post-pass excerpt from bench-capture-dropper-runA.log

- [x] Each latitude taken carries the clause that permits it: the accepted stage never mandated; a report may precede its acknowledgement; the last Unit of a multiple-use Function ending completed, stated per row; a Replenished Function lifting to disarmed rather than inactive; the catalogue unavailable with an all-zero manifest digest
      — ICD §10 "Latitude the protocol page only permits",
      docs/interface-control-document.md:599-611: one row each for ACCEPTED-never-mandated,
      report-before-ACK, last-Unit-ends-COMPLETED (row by row as §8 states), Replenished-to-DISARMED,
      and the UNAVAILABLE-with-zero-digest catalogue, each naming its clause; the table also carries
      the two late latitudes (the device waits; `cancel_response_usec` zero), recorded on tickets 08/09.
- [x] The arming-only Inhibit gate is flagged against the diagram that refuses an activation, naming the unpublished catalogue prevents list as the reason and ADR-0005 as what keeps that list absent
      — ICD §10 :612 (the gate row, citing Processing Order step 13 and ADR-0005) and §19's row for
      `18-request-refused-by-an-inhibition.svg` :1055 ("the diagram refuses an ACTIVATE… this device
      gates ARM only").
- [x] The probe refusal and the epoch-0 staleness rule are recorded as Client-visible changes, each with the change a Client needs
      — ICD §7 "The probe is a refusal, and it stands outside the gates" (:386) and §12's closing
      bullet (:671-673, epoch 0 stale, generic stop exempt); client guide checklist items 11 and 15
      (docs/client-interface-guide.md:606, :613) name the change each one asks of a Client.
- [x] The diagram map is corrected: the accepted stage shown as illustration, the acknowledgement ordering no longer listed as a deviation, and the rows this pass makes match moved out of the differences table
      — ICD §19 preamble :1022-1026 ("Two things they draw are illustration rather than requirement…
      Neither is (§10)") and the Matches table now carrying diagrams 04/05/06/09/14/16/23/27/36 with
      proof named; guide §14 "These moved onto the match list with the conformance pass" (:536).
- [x] The wire surface section records the new traffic: the status text, the cancelling stage, the two new activation patterns, and every result the manager can now refuse with
      — ICD §14 "What the conformance pass put on this surface" :721-741: STATUSTEXT, CANCELLING,
      ACCEPTED/EXECUTING, the COMMAND_ACK refusal set (DENIED, FAILED, TEMPORARILY_REJECTED) and the
      operation-status set (STALE_INSTANCE, CANCEL_REFUSED, EXPIRED, PREEMPTED, UNSUPPORTED); the two
      patterns are on the §3 Function rows (:141-142).
- [x] The wire surface section says plainly that `PAYLOAD_RESOURCE` is the carrier for a shared Unit pool, and that the *Shared Resource Exhausted* storage scene in the diagrams belongs to typed profile operations and so is out of scope here — the finding that dropped ticket 15
      — ICD §14 :742-748 (`PAYLOAD_RESOURCE` is the carrier; the scene draws STORAGE_INFORMATION with
      a PROFILE action; PAYLOAD_MEASUREMENT_KIND has no storage entry) and §19's row for
      `31-shared-resource-exhausted.svg`.
- [x] Every behaviour introduced in this pass is traced to the section of the vendored protocol page that requires or permits it
      — the citation pattern is document-wide: §3 quotes *Operations*/*Cancellation*/*Stops* beside
      each wait and link number (:147-206), §10's latitude column names the clause per row, §14 cites
      *Querying and Streaming Reports* for the STATUSTEXT rate limit, and §19 opens by naming the
      protocol page as contract and the diagrams as illustration.
- [x] The client guide's worked session matches the wire after the pass, its transcript replaced from a post-pass capture
      — settled against the logs, not assumed: every §15 exchange this pass touched re-reads the same on the
      post-pass wire — wildcard enumeration answering two PAYLOAD_INFO records, catalogue UNAVAILABLE with pc=1
      fc=2, and the pool pull (bench-capture-bomb-surface-runB2.log step 5); ARM COMPLETED/SUCCESS (step 2b);
      ACTIVATE EXECUTING then COMPLETED/SUCCESS with the lockout record clearing to CLEAR beside the run
      (bench-capture-dropper-runA.log 4b, and iid=1 "state=CLEAR" at [28.530]). Guide §15 now says exactly that:
      its paragraph no longer claims a pre-pass-only status, and the section carries a post-pass transcript
      verbatim from bench-capture-dropper-runA.log steps 5c-5f, labelled with its log file. The firearm lines
      themselves stay as the previous feature's session the pass left unmoved — note kept that the drain log
      does not start at a full magazine — with their drain tail (six spends, EXHAUSTED, WRONG_STATE on a spent
      store, DISARM) resting where it was written, on the ticket-13 firearm capture, since no post-pass run
      re-ran it.
- [x] Nothing in either document contradicts the eight fixes or the latitude list when re-read cold
      — the pre-pass claims are gone from both documents, not reinterpreted: ICD §10 :594-597 ("Two
      readings the earlier tickets logged here are gone, because the device now does what the dialect
      asks" — overlapping rules, evict-on-full), §15's preamble :791-793 (deviations vs latitude, the
      DUPLICATE-always and probe-success answers retired with them), and §17's closing
      "Not yet proven on the wire — the conformance pass" paragraph keeps the wire gate honestly open
      rather than claiming the captures.

## Comments

- The register of deliberate departments this ticket inherited was itself part of the fix: the two
  entries that were never departures (overlap scheduling, rule-table full) moved out of §15 with their
  readings paragraph, and §10 gained the clause column so a cold reader can sort rule / choice / bug
  without asking.
- The ticket-15 finding (dropped: PAYLOAD_RESOURCE is the shared-pool carrier, the storage scene is
  typed-profile) folded in here as §14's paragraph and §19's diagram-31 row, exactly as that ticket's
  comments asked.
- The three latitudes the pass took beyond the spec's list (ICD §10's last two rows, §3's five
  device waits) are recorded where the spec is quiet: the page fixes the answers that depend on a
  device wait but no wait itself, and with no catalogue the row is the cancellation declaration.
