# 08: Epochs, persistence and restart

**What to build:** A restarted payload is never mistaken for an older one. The instance epoch survives a
power cycle and always moves forward, the client can tell a restart happened, and the link visibly drops
and comes back the way an integrator would meet it.

**Blocked by:** 03 (Interval and request rule table).

**Status:** done — implemented and merged in 3a0106e; both restart paths captured on hardware, and
the stored epoch shown to survive a physical power pull as well as a warm Fail-safe reboot.

- [x] A reserved region of the board's non-volatile storage exists before the epoch is written to it: the
      Teensy 4.0 offers two megabytes of external quad-SPI NOR flash that the firmware executes from,
      declared today with no partitions, so a partition is carved for it and the settings backend is enabled
      on top of the flash map as part of this ticket.
- [x] The instance epoch is persisted there and every new value is greater than every value seen before
      across restarts.
- [x] Survival is proven across a power cycle, not only a warm reset: the battery-backed register on the
      processor survives a warm reset alone, so it does not satisfy this ticket. — The cable was pulled
      and re-seated while the connector was captured: `bench-capture-powercycle.log` shows
      `mepoch=1`/`ep=1` before, a 3.83 s gap with no device at all, then `mepoch=2`/`ep=2` on the far
      side. The settings partition outlived the de-power, so the register is not what is carrying it.
- [x] The manager epoch changes on every restart and is visible in catalogue status.
- [x] A real device reboot is the default: the serial link drops, the host re-enumerates, and the log shows
      the gap. *(Default mode implemented; the observable link gap is bench-link acceptance.)*
      — bench fault image (CONFIG_PGM_FAULT_PROFILE=3): the default sys_reboot drops the link at 22.59 s,
      the host read fails `Device not configured`, the port re-enumerates 2.82 s later, and the reports
      that come back carry manager_epoch 8 → 9 and instance_epoch 8 → 9 while report_sequence restarts at 1
      (bench-capture-fault-runD.log).
- [x] A configuration option restarts the device-side instance only, raising the instance epoch while
      keeping the log and the installed rules, so scripted runs stay cheap.
- [x] Reports from before a restart and after it never mix under one instance epoch.
- [x] A restart discards the client's installed stream rules, and reinstalling them after noticing the
      manager epoch change is proven end to end.
- [x] Settings storage is a board-layer concern: the core receives the epoch as configuration and asks the
      board to persist it.

## Comments

Decisions made during implementation, to be carried into the interface contract (ticket 14) and relied on
by later tickets:

- **One persisted value, two epochs.** Only the instance epoch is persisted (`pm/instance_epoch`, a
  `uint64_t` in the settings backend). The manager epoch is that value snapshotted at device boot: a real
  reboot re-initialises the core and moves both; `payload_manager_restart_instance` raises only the
  instance epoch, so an unchanged manager epoch is the Client's signal that its installed stream rules
  survived.
- **Epoch arithmetic is the core's, storage is the board's.** `pm_config` carries
  `persisted_instance_epoch` (what the board read, 0 = nothing stored) and a `persist_instance_epoch`
  hook; init and instance-only restart compute the new value and hand it back before any report is
  emitted. Boards without a settings backend (teensy41, nucleo as configured) pass a NULL hook and the
  epoch resets each boot there.
- **The partition.** teensy40.overlay carves the W25Q16 (2 MB, 4 KB erase blocks) into
  `application` (0x0–0x1c0000, the XIP image — ~83 KB today) and `settings` (0x1c0000, 256 KB) chosen as
  `zephyr,settings-partition`; ZMS is the settings backend. Nothing was carved on teensy41 (its NOR is a
  different node and size) or the Nucleo (internal flash, no room reserved).
- **XIP is already handled in this Zephyr.** `FLASH_MCUX_FLEXSPI_XIP` is implied by the chosen flash
  sitting behind FlexSPI, and under it the FlexSPI NOR driver code is relocated to ITCM
  (`CODE_DATA_RELOCATION`, `FLASH_MCUX_FLEXSPI_XIP_MEM="ITCM"`); erase and program run inside
  `irq_lock()` with an AHB bus-idle wait and the LUT switched off AHB reads, so the chip can be written
  while executing from it. Constraint respected here: settings calls come from the mav thread only,
  never an ISR (the driver path takes a mutex).
- **This Zephyr's settings read API is `settings_load_one`**, not `settings_get_one`; the board also
  calls `settings_subsys_init()` + `settings_load()` before first use because nothing in this tree
  auto-initialises the subsystem.
- **Restart mode is `CONFIG_PGM_RESTART_INSTANCE_ONLY`** (app Kconfig, off by default: `sys_reboot` is
  the real device reboot). The fault-injection ticket (09) is the first trigger to call `board_restart`.
- **Instance-only restart resets the Instance's protocol state** — Functions boot DISARMED, report
  sequences restart, operation records are forgotten — and emits nothing; startup reports on restart
  belong to the renewal duty (07).
- **Stale-epoch operation requests** are answered with the request's epoch echoed against
  `current_instance_epoch`, but not refused; whether to answer `STALE_INSTANCE` is left to a later
  ticket if a Client needs it.
