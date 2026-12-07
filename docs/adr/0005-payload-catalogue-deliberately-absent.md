# 0005 — The payload catalogue is deliberately absent

Date: 2026-12-02
Status: accepted; superseded in part on 2026-12-07 (issue #35) — see Update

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
  `ResetSessions`; everything else is NAK'd `UnknownCommand`): the general metadata file
  `COMPONENT.metadata` and the catalogue `payload_catalogue.json`.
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
