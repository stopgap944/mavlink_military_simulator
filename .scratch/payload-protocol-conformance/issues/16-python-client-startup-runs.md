# 16: The Python client's startup path runs against the simulator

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

**Status:** ready-for-agent

- [ ] It connects on the Bench link the simulator actually presents, rather than a port and rate assumed in a comment
- [ ] It requests the catalogue status and the Function descriptions and builds its catalogue from what comes back
- [ ] Where it asks for component metadata it copes with whatever the simulator answers, instead of waiting forever for a message that never comes
- [ ] It installs a status Stream rule and reports arrive at the installed rate
- [ ] The 50 Hz rate the skeleton assumed is either accepted or refused with TEMPORARILY_REJECTED, and the refusal is handled rather than assumed away
- [ ] It does not expect success from the epoch probe, and it names an Instance in its requests
- [ ] The generated Python dialect it uses is regenerated from the pinned base rather than hand-carried
- [ ] The whole startup runs unattended against a flashed device, so a later pass can use it as a Client-side check
