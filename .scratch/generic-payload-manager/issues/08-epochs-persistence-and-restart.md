# 08: Epochs, persistence and restart

**What to build:** A restarted payload is never mistaken for an older one. The instance epoch survives a
power cycle and always moves forward, the client can tell a restart happened, and the link visibly drops
and comes back the way an integrator would meet it.

**Blocked by:** 03 (Interval and request rule table).

**Status:** ready-for-agent

- [ ] A reserved region of the board's non-volatile storage exists before the epoch is written to it: the
      Teensy 4.0 offers two megabytes of external quad-SPI NOR flash that the firmware executes from,
      declared today with no partitions, so a partition is carved for it and the settings backend is enabled
      on top of the flash map as part of this ticket.
- [ ] The instance epoch is persisted there and every new value is greater than every value seen before
      across restarts.
- [ ] Survival is proven across a power cycle, not only a warm reset: the battery-backed register on the
      processor survives a warm reset alone, so it does not satisfy this ticket.
- [ ] The manager epoch changes on every restart and is visible in catalogue status.
- [ ] A real device reboot is the default: the serial link drops, the host re-enumerates, and the log shows
      the gap.
- [ ] A configuration option restarts the device-side instance only, raising the instance epoch while
      keeping the log and the installed rules, so scripted runs stay cheap.
- [ ] Reports from before a restart and after it never mix under one instance epoch.
- [ ] A restart discards the client's installed stream rules, and reinstalling them after noticing the
      manager epoch change is proven end to end.
- [ ] Settings storage is a board-layer concern: the core receives the epoch as configuration and asks the
      board to persist it.
