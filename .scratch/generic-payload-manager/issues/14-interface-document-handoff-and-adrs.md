# 14: Interface document, handoff note, and the ADRs

**What to build:** The documents that outlive this branch. The payload's interface control document becomes
the contract a drone-side effort is built from, a short handoff note carries what only the next two sessions
need, and the decisions worth defending get recorded where a future maintainer will find them.

**Blocked by:** 13 (Bench-link verification).

**Status:** done — implemented and merged in f7544d6; interface control document, throwaway handoff note, and the seven architecture decision records

- [x] The interface document names the pinned dialect by commit and by content hash, and gives the command
      that regenerates the headers.
- [x] It carries the payload configuration table: identity, Functions, types, activation patterns,
      capability flags, labels, validity periods, pool capacity and burst size for all three types.
- [x] It names the reverse-domain keys standing in for the private Function types, since the catalogue that
      would carry them is absent.
- [x] It names the inhibit record identifiers, including the safe separation timer and link loss.
- [x] It retains the arm-delay setting table as device data, with the delay itself defined here rather than
      by the dialect.
- [x] It states the wire surface, including what is deliberately not sent.
- [x] It states the time basis and the signing policy, including the warning about a signing timestamp
      starting far behind the peer's.
- [x] It states the instance epoch persistence rule and what a client must reinstall after a restart.
- [x] It lists every deliberate deviation from the dialect with its reason, so nobody repairs one by
      accident.
- [x] The handoff note for the client and drone-server efforts is written as explicitly throwaway.
- [x] The seven architecture decision records are written: the payload-owned manager with one component id
      per payload; the ESAD track below the connector; generating headers rather than vendoring them; Modes
      as Functions with per-Function arming; the catalogue being deliberately absent; signing off by
      default; and the bomb not being protective.
- [x] The verification findings from the bench-link ticket are reflected in the contract.
- [x] It states the request-message selector convention — which parameter selects the payload, which selects
      the Function, and what the wildcard value means — because the dialect fixes the fields but not their
      reading.
- [x] It states the rule the heartbeat mirror follows when the Functions of a payload are in different states.

## Comments

Where the documents landed: `docs/interface-control-document.md` (the contract),
`docs/handoff-bench-client-and-drone-server.md` (the throwaway note), `docs/adr/0001`–`0007`.
`GLOSSARY.md` gained four terms the contract needed and the glossary lacked: Manager epoch, Inhibit
record, Stream rule, Renewal duty.

**Later, superseded.** The throwaway note has been replaced by
`docs/client-interface-guide.md` and deleted: the client effort started, so the note had done its
job, exactly as this ticket's own box expected. The guide keeps everything the note carried, adds the
behaviour found on hardware afterwards, and maps the upstream sequence diagrams against what the
device really does.

Ambiguities and gaps found while writing, in the order they matter:

- **The reverse-domain keys had no source.** The dialect puts `privateTypeKey` in the catalogue
  entry, the catalogue is absent, and no ticket or code comment fixes a key string — and no
  organisation domain is recorded anywhere in the repo. The contract fixes the two keys for the
  bomb's Functions in §4 and says plainly that this document is where they are fixed, rather than
  implying it copied them from somewhere.
- **Ticket 13 recorded no findings.** It has no `## Comments` section and every acceptance box is
  still unticked, so there is nothing to reflect but the criteria themselves. The contract's
  verification section (§17) states what the seam proves, what the build proves, and lists the five
  bench items as pending on hardware, and adds one thing checked in the code rather than in a
  comment: nothing on the device yet calls `payload_manager_report_link`, so the link-loss record is
  never raised on the device today.
- **Tickets 01, 04, 10 also left no Comments and unticked boxes.** Their contract items — the pin
  values, compile-time type selection and the default row, the burst spend and the partial-magazine
  reading, the per-type arm delays and fault timings — were taken from `scripts/generate_dialect.sh`,
  `Kconfig`, the payload tables in `src/payload_manager.c` and the seam tests. That is the shipped
  behaviour, but it is not a recorded decision.
- **Reasons that exist nowhere, so the contract states the fact without a reason:** why the arm delay
  is 5 s for the firearm and 2 s for the dropper (only the bomb's 30 s has a history, as the legacy
  ESAD timeline); why `valid_for_msec` is 1000 for every Function of every type; why `resource_id` is
  1 on all three types; and the table capacities (8 stream rules, 16 emits, 4 operation records),
  which are capacities rather than contract.
- **"The catalogue mode remains a runtime switch"** appears in the spec and in the out-of-scope list,
  but no such switch exists in this image — `Kconfig` has no catalogue option. ADR-0005 records the
  claim as the spec's and says the change is additive but still a code change today.
- **Ticket 02's line "acknowledgements report progress as complete"** for time synchronisation could
  not be traced to a code path. The contract states only what the code does: a `TIMESYNC` with `tc1`
  zero is answered with the device clock in nanoseconds on the report clock, and an echo with `tc1`
  filled is not.
- **Signing has no build-time knob.** The switch is `pm_config.signing_enabled`, off in all three
  rows, so turning signing on is a change to the payload table. Whether that is intended as a bench
  convenience or as a gap is not recorded anywhere; the contract states it as fact and ADR-0006 lists
  it under what the decision forecloses.
