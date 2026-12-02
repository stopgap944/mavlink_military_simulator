# 01: Reproducible dialect, build green again

**What to build:** A fresh clone of this repository produces the dialect headers it needs on demand and
compiles for the Teensy 4.0, with the generic payload messages available for the first time. Today a
clean clone cannot build at all: the pinned copy of the library predates those messages and the headers
the build reads are untracked leftovers.

**Blocked by:** None (can start immediately).

**Status:** ready-for-agent

- [ ] The dialect dependency is pinned to a commit that contains the generic payload messages, recorded
      by both commit and the definition's content hash so the provenance of the generated headers can be
      re-checked later.
- [ ] One documented script generates the dialect headers from the pinned definition; generated output is
      not committed inside the dependency.
- [ ] The build's include path and the sources' dialect includes match the generated layout, so the
      base-include chain from the military dialect down to the standard messages — heartbeat, command,
      time synchronisation — resolves.
- [ ] References to enumerators the new dialect deleted are gone. The arm-delay setting becomes device
      data rather than a dialect constant, ready to be documented as such.
- [ ] The host test binary is compiled and run as part of the build rather than by an untracked hand
      command, with the existing suite edited only enough to compile and pass.
- [ ] A clean clone with an initialised dependency builds for the Teensy 4.0 with no manual step beyond
      the documented generation command.
- [ ] The other supported boards still compile.
