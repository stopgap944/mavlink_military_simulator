# 0005 — The payload catalogue is deliberately absent

Date: 2026-12-02
Status: accepted; superseded in part on 2026-12-07 (issue #35), further on 2026-12-07
        (issue #36) and on 2026-12-07 (issue #33) — see Updates

## Context

The dialect's discovery path runs through a payload catalogue: a JSON document served
over the component metadata exchange and the file transfer service, whose entries name
each private Function type with a reverse-domain `privateTypeKey` and list the inhibition
records and measurements a Function is expected to report.

None of that is in this branch. The catalogue document, the component metadata exchange
and the file transfer protocol are each out of scope, and a client that has to fetch a
file before it can enumerate anything cannot be built yet.

## Decision

The catalogue is absent on purpose, and discovery works through the dialect's documented
fallback:

- `PAYLOAD_CATALOGUE_STATUS` is answered with the expected payload and Function counts,
  `catalogue_state` = `PAYLOAD_CATALOGUE_STATE_UNAVAILABLE`, `manager_epoch` filled, and
  the definition manifest digest unfilled (all zero). Session and request ids stay 0,
  because no catalogue session exists.
- The Client follows the fallback the enum itself states: use `PAYLOAD_INFO`.
- What the catalogue would have carried is named in the interface control document
  instead: the reverse-domain keys standing in for the private Function types, and the
  inhibit record and measurement identifiers.
- A profile operation arriving without a catalogue is answered with the defined
  unsupported or mismatch result, not with an invented one.
- The catalogue stays off the discovery path so that adding file transfer later is
  additive rather than a rewrite of it.

## What this forecloses

- Cache invalidation by manifest digest. There is no manifest, so a Client cannot tell a
  changed catalogue from an unchanged one, and must not treat the zero digest as a hash
  it has seen.
- Discovering a private Function type from the wire alone. Every private Function arrives
  with the same `PAYLOAD_FUNCTION_TYPE_VENDOR_DEFINED` codeword, so a Client that does not
  know the key recorded in this document treats the type as unknown.
- Capability profiles, profile actions and properties with structured input and output —
  they ride on the catalogue, and the spec keeps typed profile operations out of scope.
- Anything that needs the file transfer service. A read-only file transfer server is the
  first item of follow-on work.
- A runtime switch for the catalogue mode in this image. The spec keeps the catalogue mode
  a runtime switch so file transfer can be added additively; no such switch exists in this
  image yet, so the change is additive but still a code change.

## Update — 2026-12-07 (issue #35)

The first follow-on item, "a read-only file transfer server", has landed, and with it the
catalogue itself. What changed:

- The manager now serves two generated JSON documents over a read-only File Transfer
  subset (`OpenFileRO`, `ReadFile`, `BurstReadFile`, `CalcFileCRC32`, `TerminateSession`,
  `ResetSessions`, and `NONE`, which is ignored and ACK'd; everything else is NAK'd
  `UnknownCommand`): the general metadata file `COMPONENT.metadata` and the catalogue
  `payload_catalogue.json`.
- `REQUEST_MESSAGE` for `COMPONENT_METADATA` is answered with the general file's URI and
  CRC32, so the exchange named in Context now exists.
- `PAYLOAD_CATALOGUE_STATUS` now answers `catalogue_state` = `AVAILABLE` with
  `catalogue_revision` 1 and the document's CRC32, and a solicited status echoes the
  correlation key from command parameters 4 and 5. A streamed or startup status carries 0
  there, as before.
- The document is generated from the build row's own data at init and byte-stable for the
  manager epoch, so a Client may cache by CRC.

What this forecloses that still stands: the manifest digest is still unfilled, the served
document carries no `prevents` lists or cancel-response declarations, there is still no
runtime switch, and the `PAYLOAD_INFO` fallback remains the documented path — a Client that
never opens an FTP session sees exactly the wire this ADR described. The ICD (issue #35's
amendments to §4–§6, §10, §11, §14, §15, §17–§19) is current; the text above is history.

## Update — 2026-12-07 (issue #36)

The foreclosed item "Capability profiles, profile actions and properties" has lifted, in
the minimum form the served catalogue now makes possible. Each payload row binds one
capability profile to its first Function — one action with a `lifecycleEffect`, one writable
integer property, one read-only string property — the manager lists it in the served
catalogue document, and a `PROFILE` request resolves against it through steps 10 to 12 of
the *Processing Order*: real `descriptor_revision` enforcement (`PROFILE_MISMATCH` at step
10, against per-Instance state `PAYLOAD_INFO` reports), `UNKNOWN_ACTION` for whatever does
not resolve instead of the blanket refusal this ADR deferred, `INVALID_INPUT` for input that
is not the canonical serialisation the bound schema accepts, and the status `output` field
carrying a property read's canonical value, `OUTPUT_TOO_LARGE` when it cannot fit. The
deferral it lifted was the answer, not the wire: the request fields, the result codes and
the output field were always in the dialect.

What still forecloses: profiles beyond one per row are row data no row asks for; the
canonical-input stance is complete only for the integer scalars the rows bind — binding a
string, number, enum or object property, or an action `inputSchema`, needs a full RFC 8785
validator; and the bench Client still speaks only generic operations, so typed profile
traffic is proven at the seam, not in the Client's own requests. The ICD (§3, §7, §10,
§14, §17, §19) is current.

## Update — 2026-12-07 (issue #33)

The Events deferral §14 had marked "expressible and deliberately unimplemented" has lifted.
Each row's profile binds three events — an Activation run completing on the Function that
carries the profile, and the seeded fault landing and clearing — as row data, and the
manager runs the Events interface over them: `EVENT` goes out broadcast on the output path's
change-driven reserve, carrying the composed wire id (the eventScope is the sending
component's own component id) with the identity arguments first; `CURRENT_EVENT_SEQUENCE`
broadcasts at a regular interval with the latest sequence, the reset flag riding the first
one after a manager init; `REQUEST_EVENT` is answered per sequence with a verbatim re-send
from the eight-event retransmit buffer or a `RESPONSE_EVENT_ERROR` with reason
`UNAVAILABLE`. The served documents are three: `EVENTS.metadata` defines the bound events
under their composed ids, and the general file lists it under `COMP_METADATA_TYPE_EVENTS`
beside the catalogue; the catalogue's profile block gained `eventScope` and an `events`
list. What still defers: events beyond the ones a row binds — the binding is the gate, and
the simulation observes no other occurrences worth binding — and event arguments beyond
identity, since events only notify and the state, inhibit and measurement reports stay the
state of record; and the bench Client does not yet consume events, so the interface is
proven at the seam, not in the Client's own handling. The ICD (§3, §6, §14, §17) is
current.
