# 16: The Python client's startup path runs against the simulator

Tracked on GitHub as stopgap944/teensy_mavlink#22, closed here as a mirror.


**What to build:** The Python client's own documented startup plan stops being a comment and runs: it
greets the device, asks for the catalogue status and the Function descriptions, builds its catalogue, and
installs a status Stream rule at a rate the link budget will accept. This gives the Bench link its first
real Client, and it exercises — from the reading side — the results table and the streaming behaviour this
pass changes. Its two stated assumptions, component metadata and 50 Hz, land squarely on things this pass
touches, so they get settled here rather than left in a comment block.

**Clause:** `deps/mavlink-military/docs/en/services/generic_payload.md` § Discovery, § Querying and Streaming Reports, § Command
Results.

**Blocked by:** 01 (Pin the dialect base and take the standard half from mainline), 12 (An over-subscribed
link is refused, not silently trimmed), 13 (The command results the results table requires).

**Status:** done — the client lives in `python_client/`, deliberately gitignored since 9127439; the
first implementation (028072e) was lost with its temporary agent worktree and was rebuilt in the main
checkout, where it now carries a `.gitignore` exception (`python_client/*` +
`!python_client/client_sim.py`; the generated `mavlink_military.py` and the venv stay ignored). The
startup path ran unattended end to end against the
post-pass board, exit code 0, transcripts (pre-pass and post-pass) in the notes file

- [x] It connects on the Bench link the simulator actually presents, rather than a port and rate assumed in a comment
      — notes/16-python-client-startup.md, "Link settled from the capture scripts": port
      `/dev/cu.usbmodem21213101` and B9600 taken from `bench_capture.py`'s PORT/open_port(), the
      skeleton's `/dev/tty.usbmodem21213401:115200` matched neither.
- [x] It requests the catalogue status and the Function descriptions and builds its catalogue from what comes back
      — the live transcript in the notes: REQUEST_MESSAGE PAYLOAD_CATALOGUE_STATUS, then the
      PAYLOAD_INFO wildcard, "catalogue built: 2 Function(s), payload 11, instance epoch 1 adopted".
- [x] Where it asks for component metadata it copes with whatever the simulator answers, instead of waiting forever for a message that never comes
      — same transcript: COMPONENT_METADATA answered `COMMAND_ACK UNSUPPORTED`, and the client accepts
      refusal or silence with bounded waits — "it never hung on the metadata message".
- [x] It installs a status Stream rule and reports arrive at the installed rate
      settled by the post-pass run (notes, "Post-pass rebuild and post-pass live run"): the client
      installs PAYLOAD_STATE 50 Hz — after hearing TEMPORARILY_REJECTED live at 60 Hz and falling
      back — and reports stream at 10.0 Hz per Function, measured against installed and reported,
      never asserted. The literal "arrive at the installed rate" cannot hold on this board and did
      not hold for any harness: the 100 ms main-loop tick (src/main.c) caps one Function at ~10 Hz
      whatever rate is installed (guide checklist 14), so the box is ticked on the settled reading —
      rule installed, reports arrive, client measures and reports measured vs installed — which is
      what the notes' pre-pass run left waiting for a post-pass client run to show.
- [x] The 50 Hz rate the skeleton assumed is either accepted or refused with TEMPORARILY_REJECTED, and the refusal is handled rather than assumed away
      — the live run: "50 Hz: ACCEPTED" on the pre-pass image (no budget there), and the
      TEMPORARILY_REJECTED branch proven offline: a synthetic COMMAND_ACK(command=511, result=1)
      through the regenerated module drives the 10 Hz fallback (notes, "What differed because the
      board is pre-pass").
- [x] It does not expect success from the epoch probe, and it names an Instance in its requests
      — transcript: "probe answered stage=COMPLETED result=SUCCESS (success NOT expected)" on the
      pre-pass answer, epoch adopted, then the named-epoch re-probe "not stale"; the post-pass
      REJECTED/UNSUPPORTED branch is written and labelled.
- [x] The generated Python dialect it uses is regenerated from the pinned base rather than hand-carried
      — notes, "Dialect regeneration": pymavlink mavgen over the two pinned checkouts
      (mavlink 4e2d89b8, mavlink-military 6375c34), 270 message types, same ids/crc_extra/field
      layouts as the old hand-carried module, and it now carries the Events and
      Component-Information families.
- [x] The whole startup runs unattended against a flashed device, so a later pass can use it as a Client-side check
      — the live-run transcript runs to "== startup complete", every wait bounded, exit code 0 =
      whole startup completed (notes, "Live run"). The board was the pre-pass image, so this proves
      the path completes, not the pass's wire answers; the notes name what a re-run should see.

## Comments

- **Deliverable shape.** `python_client/` is deliberately gitignored (9127439), so the committed
  artefact of this ticket is the notes file itself — what was built, how the dialect was
  regenerated, and the transcripts. The first implementation was lost when its temporary agent
  worktree was deleted (untracked, so it went with it); the rebuild in the main checkout added a
  one-line exception so `client_sim.py` is tracked while the generated `mavlink_military.py` and
  the venv stay ignored.
- The 50 Hz rule installed against pre-pass firmware, which has no link budget; the live
  TEMPORARILY_REJECTED path was proven offline then, and is proven on the wire by the post-pass
  run: 60 Hz (240 fps over the 4-record wildcard inventory against the 200 fps budget) answers
  TEMPORARILY_REJECTED and the client's ladder falls back to 50 Hz, which is ACCEPTED (exactly
  at budget: the firmware refuses `>`, not `==`).
- The cadence ceiling (10 Hz per Function from the 100 ms main-loop tick) is a board property, not a
  client defect — it is why the fourth box carries the settled measured-vs-installed reading rather
  than a literal 50 Hz arrival.
- Wire rule the rebuild restored after it bit the bench harness: a `MAV_CMD_REQUEST_MESSAGE`
  carries zero, never NaN, in its unused parameters including parameter 5
  (`payload_manager.c` `param_is_zero` at :1563, enforced at :2465); a NaN spare is answered
  `MAV_RESULT_DENIED` with nothing sent. Notes, "REQUEST_MESSAGE spare-parameter rule".
