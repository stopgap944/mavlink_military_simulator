# Triage Labels

The skills speak in terms of five canonical triage roles. This file maps those roles to the actual label strings used in this repo's issue tracker.

| Label in mattpocock/skills | Label in our tracker | Meaning                                  |
| -------------------------- | -------------------- | ---------------------------------------- |
| `needs-triage`             | `needs-triage`       | Maintainer needs to evaluate this issue  |
| `needs-info`               | `needs-info`         | Waiting on reporter for more information |
| `ready-for-agent`          | `ready-for-agent`    | Fully specified, ready for an AFK agent  |
| `ready-for-human`          | `ready-for-human`    | Requires human implementation            |
| `wontfix`                  | `wontfix`            | Will not be actioned                     |

When a skill mentions a role (e.g. "apply the AFK-ready triage label"), use the corresponding label string from this table.

Edit the "Label in our tracker" column to match whatever vocabulary you actually use.

## Which side of the architecture

Three further labels say which application, or the shared documentation, an
issue belongs to. Every issue carries at least one, so that the tracker can be
read side by side.

| Label              | The side it names | What lives there                                                                 |
| ------------------ | ----------------- | -------------------------------------------------------------------------------- |
| `client`           | the Bench Client  | `client_simulator/` - the package, its tests, its evidence records                  |
| `payload-manager`  | the device        | `payload_manager_firmware/` - the Zephyr application, `lib/payload_manager`, the board layer |
| `documentation`    | the shared docs   | the interface control document, the client guide, `GLOSSARY.md`, `docs/adr/`      |

One issue may carry two when it spans both applications - the dialect generation
is shared, so a finding about it names both.

`client-sim` and `conformance` stay where they already are and say something
other than a side: `client-sim` marks the interactive simulator work inside the
client, `conformance` marks a protocol-conformance finding, which is mostly
device side. New issues take a side label; neither of the old two is required.
