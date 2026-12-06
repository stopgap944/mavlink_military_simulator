# Issue tracker: GitHub Issues

Issues are GitHub issues on `stopgap944/mavlink_military_simulator`. `gh` is authenticated for it. Specs and working
notes stay as local markdown under `.scratch/`.

## Conventions

- **Issue**: one unit of work. Reference it as `stopgap944/mavlink_military_simulator#12`, or `#12` inside this repo.
- **Triage state**: a label. `triage-labels.md` maps the five canonical roles to the label strings, and all
  five exist on this repo. `conformance` marks an issue about the payload protocol's own rules.
- **Spec**: local, at `.scratch/<feature-slug>/spec.md`. The issue body names that path.
- **Conversation**: issue comments. A local file's `## Comments` block holds history from before the move.
- **Local ticket files**: `.scratch/<feature-slug>/issues/<NN>-<slug>.md` were the pre-move record of a
  pass. The generic-payload-manager and payload-protocol-conformance tickets are now closed on GitHub and
  their files retired, leaving only active work under `.scratch/`; the bench captures that backed them
  are under `docs/evidence/`. New work opens on GitHub.

## When a skill says "publish to the issue tracker"

Create one issue, with exactly one triage label and one type label:

    gh issue create -R stopgap944/mavlink_military_simulator --title "..." \
      --label conformance --label ready-for-agent --body-file - <<'EOF'
    ...
    EOF

## When a skill says "fetch the relevant ticket"

    gh issue view <n> -R stopgap944/mavlink_military_simulator --comments

An argument that reads as a path is a file: the specs and the pre-move tickets live under `.scratch/`.

## Wayfinding operations

Used by `/wayfinder`. The **map** stays local markdown, because it holds the Notes, Decisions-so-far and Fog
body that a GitHub issue renders badly.

- **Map**: `.scratch/<effort>/map.md`.
- **Child ticket**: a GitHub issue labelled `wayfinder:<effort>`, with the question in the body, linked from
  the map's ticket list.
- **Blocking**: GitHub's native relationship, set with `gh issue edit <n> --add-blocked-by <m>`. A ticket is
  unblocked when every issue that blocks it is closed.
- **Frontier**: open issues with the effort label, unblocked and unassigned, lowest number first.
- **Claim**: `gh issue edit <n> --add-assignee @me`.
- **Resolve**: comment the answer under an `## Answer` heading, close the issue, then append a context
  pointer (gist plus issue link) to the map's Decisions-so-far in `map.md`.
