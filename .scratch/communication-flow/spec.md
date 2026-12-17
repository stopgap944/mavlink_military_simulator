# Spec: Communication-flow page — the Client ↔ Payload Manager conversation, start to finish

## Problem Statement

The repo documents the Generic Payload protocol with 45 sequence diagrams under
`docs/sequence-diagrams/generic_payload_sequences_svg/`, but each diagram depicts one scenario or
edge case — router forwarding, lost final status, cancel timing. Nothing shows the MVP conversation
between the Client and the Payload Manager from start to finish: which exchanges happen, in what
order, and where the flow forks (arm accepted vs denied, activation completed vs re-armed vs
continuous). A new engineer must assemble the order from the ICD and the client guide themselves;
the existing diagrams answer "how does this scene work?" but never "what happens first, and what
if it goes wrong?"

## Solution

One self-contained interactive page at `docs/communication-flow/index.html` presenting the MVP
communication flow as a flowchart of **flow steps**. Clicking a step opens a modal with its UML
sequence diagram (the existing exported-SVG style), the messages involved, and pre/post-conditions.
A "failure modes" toggle reveals six classes of failure branches, each itself a clickable flow step
with its own diagram. A second view shows device blocks (Client, Payload Manager, Payload) with
the step's messages animated along the edges — per step or as a full happy-path playthrough — with
a Direct / Router / Gateway topology selector. The complete index of all sequence diagrams,
including the multi-component scenes that never enter the flow, sits below the chart. Zero build:
opened straight from `file://`, linked from the README.

## User Stories

1. As a new firmware engineer, I want one page that shows the MVP Client ↔ Payload Manager conversation from link liveness to teardown, so that I can build the right mental model before reading the ICD.
2. As an engineer, I want every flow step to open its UML sequence diagram, so that I can see the exact messages of any step on demand.
3. As a reviewer, I want the happy path to read as one mainline — link liveness → time sync → discovery → monitoring setup → readiness check → arm → activate → disarm → teardown — so that the order of the MVP is obvious.
4. As a reviewer, I want decision forks (arm accepted/denied; activation COMPLETED / back-to-ARMED / ACTIVE) drawn as decision nodes, so that the protocol's branching shape is visible in the chart, not inferred from prose.
5. As a reviewer, I want Cancel shown as an optional branch off the operating flow, so that it is clear it is not required on the happy path.
6. As a reader, I want the ongoing reports (Renewal duty states, EVENT, PAYLOAD_RESOURCE, PAYLOAD_MEASUREMENT) drawn as a streaming band rather than a spine step, so that I do not mistake ongoing traffic for a one-time transaction.
7. As a reviewer, I want the six failure classes behind a "failure modes" toggle, so that error paths are documented without cluttering the mainline.
8. As a reviewer, I want failure branches to be clickable steps with their own sequence diagrams, so that failure behavior is as inspectable as the happy path.
9. As a team member, I want the open step, the failure-mode toggle, and the topology selection persisted in the URL hash, so that a pasted link reproduces exactly what I am looking at.
10. As a reader, I want each step's modal to state its purpose, the message names involved, and entry/exit conditions, so that the contract is readable without counting arrows.
11. As a reader, I want device-persona notes in the modals (this device's discovery falls back to PAYLOAD_INFO enumeration; the served catalogue carries an all-zero manifest digest), so that I never confuse the protocol shape with the bench device's current behavior.
12. As a reader, I want the degraded-modes ladder explained at the discovery step — generic operations need only PAYLOAD_INFO; typed PROFILE operations need the downloaded capability profile; the manifest digest, learnable without file transfer, gates interpretation of the runtime reports — so that "is a MAVFTP-less platform still in control of a catalogue-rich payload?" is answered on the page.
13. As a trainee, I want a topology view with the Client, Payload Manager and Payload as device blocks and messages animated along the edges, per step and as a full happy-path playthrough, so that "who talks to whom, in what order" is visible at a glance.
14. As a reader, I want the topology selector (Direct / Router / Gateway) to retarget the animation only — the step chart never changes — so that the multi-component scenes do not need a second flowchart.
15. As a reader, I want a legend for the node shapes and colors (step, decision, failure step), so that the chart reads without external explanation.
16. As a reader, I want an index of every sequence diagram, including the multi-component scenes absent from the flow, below the chart, so that no diagram is orphaned and the page can serve as the docs entry point.
17. As a reader, I want node names to use MAVLink-Military spec vocabulary (Client, Payload Manager, Function; arm and disarm as acts on a Function), so that the page teaches the language the firmware's governing spec actually speaks.
18. As an engineer, I want the page to open from `file://` with no build step, no server and no network, so that it works from any checkout, anywhere.
19. As a docs maintainer, I want the flow defined in one declarative data block with hand-tuned layout coordinates, so that a protocol change is a data edit and the chart stays visually curated.
20. As a maintainer, I want a host-side checker that validates the page's data against the repo — diagram references resolve, the index covers every diagram file, cited message names belong to the ICD's wire surface, the graph is well formed, every step carries modal content — so that the page cannot rot silently.
21. As a maintainer, I want the missing mainline sequence diagrams (link liveness, time sync, Stream rule install, plain arm, plain disarm, teardown) authored in the existing mermaid style and committed as numbered SVGs, so that every flow step resolves to a diagram.
22. As a README reader, I want the page linked from the repo README, so that the flow is the first documentation artifact I find.
23. As a keyboard user, I want the modal to close on Esc and on overlay click, so that I never need the mouse to get back to the chart.

## Implementation Decisions

- **Artifact**: one self-contained page under `docs/communication-flow/` (HTML plus local CSS/JS);
  no CDN, no bundler, no vendored framework. Sibling of the `sequence-diagrams/` and
  `communication-patterns/` doc areas; follows the pattern deck's open-from-disk conventions and
  reuses its visual language so the docs family looks related. README gains a link to it.
- **Data-driven page**: the flow lives in a `<script type="application/json">` island — nodes
  (id, kind: step | decision | failure, label, hand-tuned x/y), edges (from, to, condition label,
  failure-class tag), step detail (purpose, messages, pre/post-conditions, persona notes, diagram
  reference), index entries, and topology scenes (device blocks, links, per-step choreography).
  Vanilla JS renders the chart to SVG from the data; no auto-layout. The JSON island exists so a
  host-side checker can read the flow definition without a JS runtime.
- **Diagrams are committed SVGs**: the 45 existing SVGs and their manual export pipeline stay
  untouched. The ~6 gap diagrams are authored as mermaid fences (sources kept beside the page) and
  rendered once at authoring time with `npx mmdc` into the diagram SVG folder with a distinct
  prefix (`m01-…`), so the page consumes all diagrams uniformly as SVG files and one rendering
  engine never appears at runtime.
- **Views and state**: step flowchart (default view) plus a topology tab. The failure toggle
  removes failure-classed nodes and edges entirely when off. URL hash carries the open step, the
  toggle state, and the topology choice for deep links.
- **Animation**: choreography is scripted from the same per-step message lists, played over the
  selected topology with message-name captions; controls are play-step and play-whole-happy-path.
  Router and Gateway scenes animate only their explicitly scripted routes — the page simulates no
  message router.
- **Modal**: sequence SVG plus purpose, messages involved, pre/post-conditions and persona notes;
  closes on Esc and overlay click. Chart labels stay conceptual; wire message names live in the
  modal and the animation captions.
- **Mainline**: link liveness (Client observes HEARTBEAT; SETUP_SIGNING when signing is on — no
  heartbeat burst: that is a Zephyr USB driver artifact of this bench, not architecture) → time
  sync (TIMESYNC) → discovery → monitoring setup (Stream rules via SET_MESSAGE_INTERVAL) →
  readiness check (fresh PAYLOAD_STATE and Inhibit-record reports — zero grants nothing) → arm
  Function → activate Function → disarm Function → teardown & silence (Renewal duties lapse;
  heartbeat the only unsolicited traffic). Cancel hangs off the operating flow as an optional
  branch; "operating reports" is a streaming band, not a spine step.
- **Six failure classes** for the toggle: denied-inhibited (REJECTED + INHIBITED with co-issued
  Inhibit record); timeout/no reply (lost final status, cancel undecided); link loss (heartbeat
  gap raises the link-loss Inhibit record); refused-for-space (TEMPORARILY_REJECTED, outcome
  unknown); cancel (refused / not decided in time / non-cancellable); restart & epoch change
  (manager epoch moved → Stream rules gone, reinstall; instance epoch stale → request refused).
- **Degraded modes are documented, not implemented**: the spec's Versions ladder — supported
  manifest digest → full runtime interpretation with or without the catalogue; manifest supported
  but catalogue schema unsupported → runtime fields only; digest missing/unsupported → only
  identity, `capability_flags`, labels and the generic stop on non-`PROTECTIVE` functions.
  Losing MAVFTP costs catalogue content and typed PROFILE traffic, never generic control. The
  bench persona (read-only served catalogue, all-zero digest per issue #35, PAYLOAD_INFO fallback
  as the documented path) appears as persona footnotes.
- **Terminology**: MAVLink-Military spec vocabulary is the authority for node names and prose
  (the firmware depends on the spec, not the other way around); the local glossary follows it.
  `GLOSSARY.md` gains the coined documentation term **flow step** and the spec-authority note
  (done during design).
- **Multi-component scenes** (router, gateway, two Clients, relayed operation, bound services,
  ESAD) stay out of the step chart and live in the diagram index below it.

## Testing Decisions

- **One new seam**: the page's JSON flow-definition island as shipped. A stdlib-only Python
  checker lives beside the page and is wired as a `make docs-test` target, running alongside the
  host and Python suites.
- The checker grades the artifact's consistency with the repo — external behavior, not the page's
  JavaScript internals:
  1. graph well-formedness: unique node ids, one entry point, every edge resolves to defined
     nodes, no orphan nodes, every decision branch defined;
  2. every diagram reference resolves to a tracked SVG file;
  3. index completeness: every SVG in the diagram folder appears in the page's index;
  4. modal completeness: every clickable flow step carries purpose, messages and pre/post-
     conditions;
  5. wire-surface membership: every message name cited in step data appears in the ICD's
     wire-surface list, parsed from the ICD markdown at check time.
- Browser interaction (modal, hash restore, animation, toggle) is smoke-tested manually at
  authoring; no browser/DOM harness enters the repo.
- Prior art: the pattern deck's generator reading tables from the pinned dialect rather than
  hand-typed values, and the Python suite's stdlib-unittest runner style.

## Out of Scope

- A browser/DOM test harness or any Node toolchain in CI (one-off `npx mmdc` at authoring time
  excepted).
- A general message router or arbitrary component-combination simulation; only the Direct, Router
  and Gateway topologies with hand-scripted choreography animate.
- Regenerating the 45 existing SVGs, scripting their export, or removing the saved VitePress
  export page.
- Any protocol change: the capability-negotiation gaps (all-zero definition manifest digest, the
  served catalogue's missing `prevents` list and cancel-response declaration) are documented
  as-is, not resolved here.
- A multi-Client or multi-Payload-Manager mainline, i18n, print stylesheets, and mobile-first
  layout.

## Further Notes

- The ICD's diagram map stays the conformance ledger; the page is orientation, consistent with the
  ICD's own line that the sequence diagrams illustrate the protocol and are not the contract.
- Mermaid sources for the 45 diagrams live in the upstream dialect submodule's docs; the gap
  diagrams' sources live with the page so they can be re-rendered without hunting the upstream.
- The heartbeat burst (45 frames on link open) is deliberately absent from the flow; if another
  implementation needs a liveness preamble, it belongs to that implementation's persona, not the
  mainline.
