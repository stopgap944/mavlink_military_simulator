# 01: Reproducible dialect, build green again

**What to build:** A fresh clone of this repository produces the dialect headers it needs on demand and
compiles for the Teensy 4.0, with the generic payload messages available for the first time. Today a
clean clone cannot build at all: the pinned copy of the library predates those messages and the headers
the build reads are untracked leftovers.

**Blocked by:** None (can start immediately).

**Status:** done — implemented and merged in 51660dc; dialect pinned, headers generated on demand, host
suite green, all three boards build

- [x] The dialect dependency is pinned to a commit that contains the generic payload messages, recorded
      by both commit and the definition's content hash so the provenance of the generated headers can be
      re-checked later. — scripts/generate_dialect.sh records and verifies commit 6375c344 and the
      military.xml blob f2398fd6 against the checkout; the gitlink pins lib to 6375c344
- [x] One documented script generates the dialect headers from the pinned definition; generated output is
      not committed inside the dependency. — scripts/generate_dialect.sh (make dialect) generates into
      lib/generated/include; git -C lib ls-files generated shows nothing tracked there
- [x] The build's include path and the sources' dialect includes match the generated layout, so the
      base-include chain from the military dialect down to the standard messages — heartbeat, command,
      time synchronisation — resolves. — CMakeLists.txt and tests/CMakeLists.txt add
      lib/generated/include and the sources include <military/mavlink.h>; the payload_manager case of
      tests/test_payload_manager.c compiles and passes on that chain
- [x] References to enumerators the new dialect deleted are gone. The arm-delay setting becomes device
      data rather than a dialect constant, ready to be documented as such. — no ESAD_ARM_DELAY
      reference remains in src/, tests/, boards/ or Kconfig; the arm delay is per-payload data in
      payload_manager.c, scaled by Kconfig's PGM_ARM_DELAY_SCALE_PERCENT
- [x] The host test binary is compiled and run as part of the build rather than by an untracked hand
      command, with the existing suite edited only enough to compile and pass. — make test configures
      tests/ with CMake and runs ctest; BUILD_ROOT=/tmp/pgm-box-01 make test passed 10/10,
      payload_manager among them
- [x] A clean clone with an initialised dependency builds for the Teensy 4.0 with no manual step beyond
      the documented generation command. — a fresh worktree at HEAD, initialised lib submodule only,
      ran ./scripts/generate_dialect.sh through make teensy40 and linked zephyr.elf
- [x] The other supported boards still compile. — BUILD_ROOT=/tmp/pgm-box-01 make boards linked
      teensy41 and nucleo_f103rb on this checkout
