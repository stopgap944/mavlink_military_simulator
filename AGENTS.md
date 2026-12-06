# AGENTS.md

## Agent skills

### Issue tracker

GitHub issues on `stopgap944/mavlink_military_simulator`. Specs and working notes are local markdown under
`.scratch/<feature-slug>/`. See `docs/agents/issue-tracker.md`.

### Triage labels

The five canonical role labels, used unchanged, plus three side labels that say
which part of the system an issue belongs to: `client`, `payload-manager`,
`documentation`. See `docs/agents/triage-labels.md`.

### Layout

Two applications sit side by side at the root: `payload_manager_firmware/` (the
Zephyr image for the device) and `client_simulator/` (the Bench Client). `deps/`,
`docs/` and `scripts/` are shared - the MAVLink dialect is generated once from
pinned definitions and reaches the C headers and the Python module alike.
`make test` runs the host suites, `make teensy40` cross-builds, `make
python-test` runs the client suite.

### Domain docs

Single-context: `GLOSSARY.md` + `docs/adr/` at the repo root. See `docs/agents/domain.md`.
