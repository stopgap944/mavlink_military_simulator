cmake_minimum_required(VERSION 3.20.0)
project(pgm_host_tests C)
enable_testing()

set(DIALECT_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../deps/generated/include/mavlink/v2.0")
if(NOT EXISTS "${DIALECT_INCLUDE_DIR}/military/mavlink.h")
  message(FATAL_ERROR
    "MAVLink dialect headers not found. Generate them first with: ./scripts/generate_dialect.sh")
endif()

set(PGM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../lib/payload_manager")

# The module's sources, the same list the Zephyr build compiles (see
# lib/payload_manager/CMakeLists.txt): every suite links the whole module.
set(PGM_LIB_SOURCES
  "${PGM_DIR}/payload_manager.c"
  "${PGM_DIR}/pm_tables.c"
  "${PGM_DIR}/pm_reports.c"
  "${PGM_DIR}/pm_faults.c"
  "${PGM_DIR}/pm_streaming.c"
  "${PGM_DIR}/pm_operations.c"
  "${PGM_DIR}/pm_catalogue.c"
  "${PGM_DIR}/pm_events.c")

# Capacity variant runs (#67): a cache var for one of the core's capacities
# (cmake -DPM_MAX_EMIT=8 -DPM_MAX_OPERATION_RECORDS=8 -DPM_EVENT_RING=4, the
# Nucleo's config from PR #65) reaches the compiler, so the shipped small
# sizes are RUN and not just compiled. Unset, the payload_manager.h defaults
# stand, which is what the default run and its expectations are written at.
foreach(cap IN ITEMS PM_MAX_EMIT PM_MAX_OPERATION_RECORDS PM_EVENT_RING)
  if(DEFINED ${cap})
    add_compile_definitions(${cap}=${${cap}})
  endif()
endforeach()

set(PGM_TEST_SUITES
  payload_manager
  payload_manager_intervals
  per_function_arming
  activation_resource_pool
  activation_duration
  continuous_operation
  cancellation_bound
  payload_manager_signing
  payload_manager_renewal
  safe_separation_inhibit
  epochs_restart
  fault_injection
  fault_ends_activation
  firearm_and_dropper
  resend_recorded_status
  stream_rule_resolution
  stream_capacity
  command_results
  state_change_source
  epoch_probe_refused
  stale_instance_refused
  control_refused
  invalid_target_refused
  request_freshness_refused
  generic_structure_refused
  indefinite_never_completes
  self_activating_function
  ftp_catalogue
  profile_operations
  events
  transport_fault)

# The bench apparatus (ADR-0009). ON, like the bench-persona boards, is
# what the suites grade. Configure -DPGM_BENCH_PROFILE=OFF to run the
# modeling persona's stripped library here: the apparatus is compiled out,
# and the suites that drive it are excluded with it.
option(PGM_BENCH_PROFILE "Compile the bench apparatus into the library" ON)
if(PGM_BENCH_PROFILE)
  add_compile_definitions(CONFIG_PGM_BENCH_PROFILE=1)
else()
  list(REMOVE_ITEM PGM_TEST_SUITES
    fault_injection fault_ends_activation activation_duration
    state_change_source profile_operations events ftp_catalogue
    transport_fault)
endif()

foreach(suite IN LISTS PGM_TEST_SUITES)
  add_executable(test_${suite}
    "${CMAKE_CURRENT_SOURCE_DIR}/test_${suite}.c"
    ${PGM_LIB_SOURCES})
  target_include_directories(test_${suite} PRIVATE
    "${PGM_DIR}"
    "${DIALECT_INCLUDE_DIR}")
  # transport_fault.h is the one header a suite needs from the firmware's
  # src/, so only its suite looks there (#113).
  if(suite STREQUAL transport_fault)
    target_include_directories(test_${suite} PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/../src")
  endif()
  target_compile_options(test_${suite} PRIVATE -Wno-address-of-packed-member)
  add_test(NAME ${suite} COMMAND test_${suite})
endforeach()
