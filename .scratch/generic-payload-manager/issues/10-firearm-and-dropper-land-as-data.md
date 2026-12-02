# 10: Firearm and dropper land as data

**What to build:** The other two simulated payload types arrive as rows in the payload configuration table
rather than as new protocol logic, which is the proof that the table is genuinely data. One firmware image
simulates any of the three, chosen at compile time.

**Blocked by:** 05 (Activation and the shared resource pool), 06 (Safe separation inhibit and its
countdown).

**Status:** ready-for-agent

- [ ] The firearm presents two Functions — semi-auto and full-auto — both cargo dispensing and
      multiple-use, both advertising the same capability set as the bomb's Functions.
- [ ] Both firearm Modes draw on one shared magazine: one round per semi-auto activation, a configured
      burst of rounds per full-auto activation.
- [ ] Firearm exhaustion and replenishment behave as the bomb's pool already does, with no new state
      machine.
- [ ] The dropper presents one Function, cargo release, multiple-use, with its own item count.
- [ ] Payload identity distinguishes the three types so a log says which payload type produced it without
      knowing what was flashed.
- [ ] Compile-time selection picks the type and nothing else changes; the bomb's behaviour is unchanged by
      the ticket.
- [ ] Each type's validity period, capacity, burst size, labels, fault profile and default intervals come
      from its row.
- [ ] The proximity Function keeps its self-activating flag and the bomb keeps no protective flag.
