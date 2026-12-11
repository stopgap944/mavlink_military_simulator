cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(teensy_mavlink)

# The application sits beside client_simulator/ at the repository root, and the
# dialect is generated once for both of them into deps/ up there.
get_filename_component(REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/.. ABSOLUTE)
set(DIALECT_INCLUDE_DIR ${REPO_ROOT}/deps/generated/include/mavlink/v2.0)
if(NOT EXISTS ${DIALECT_INCLUDE_DIR}/military/mavlink.h)
  message(FATAL_ERROR
    "MAVLink dialect headers not found. Generate them first with: ./scripts/generate_dialect.sh")
endif()

# The Nucleo-F103RB carries 20 KB of RAM where the Teensies carry 256 KB,
# and the bench image overflowed it (issue #42). The emit table, the
# operation-record store, the event ring and the rx queue are capacities,
# not protocol contracts (see payload_manager.h), so this board builds
# with smaller ones; the Teensies and the host tests keep the defaults.
# The Trinket M0 needs the same trim: its 32 KB overflowed by 1.1 KB once
# the USB device stack claimed its pools (issue #81). Issue #82 reviewed
# the degraded config against the #42 precedent and kept these exact
# capacities: the image links at 24928 B of 32 KB, ~8 KB spare for the
# payload variants and transports of the matrix.
# Before add_subdirectory(lib) so the payload_manager library sees them too.
if(CONFIG_BOARD_NUCLEO_F103RB OR CONFIG_BOARD_ADAFRUIT_TRINKET_M0)
  add_compile_definitions(
    PM_MAX_EMIT=8
    PM_MAX_OPERATION_RECORDS=8
    PM_EVENT_RING=4
    PGM_RX_SLAB_BLOCKS=8)
endif()

add_subdirectory(lib)

# Modules under lib/ are included and linked by name, the way ArduPilot carries
# its libraries, so a new module needs only its own CMakeLists.txt plus one
# entry in this list.
target_include_directories(app PRIVATE
  ${DIALECT_INCLUDE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/lib)
target_link_libraries(app PRIVATE payload_manager)
target_compile_options(app PRIVATE -Wno-address-of-packed-member)

# Exactly one transport compiles in with the seam's five calls (ADR-0008):
# the serial transport on the mavlink-uart alias, or the Teensy 4.1's UDP
# Ethernet transport (issue #77).
if(CONFIG_PGM_TRANSPORT_ETH)
  target_sources(app PRIVATE src/main.c src/transport_eth.c)
else()
  target_sources(app PRIVATE src/main.c src/transport.c)
endif()