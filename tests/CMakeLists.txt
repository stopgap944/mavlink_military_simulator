cmake_minimum_required(VERSION 3.20.0)
project(esad_host_tests C)
enable_testing()

set(DIALECT_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../lib/generated/include")
if(NOT EXISTS "${DIALECT_INCLUDE_DIR}/military/mavlink.h")
  message(FATAL_ERROR
    "MAVLink dialect headers not found. Generate them first with: ./scripts/generate_dialect.sh")
endif()

add_executable(test_payload_manager
  "${CMAKE_CURRENT_SOURCE_DIR}/test_payload_manager.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/payload_manager.c")
target_include_directories(test_payload_manager PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../src"
  "${DIALECT_INCLUDE_DIR}")
target_compile_options(test_payload_manager PRIVATE -Wno-address-of-packed-member)

add_test(NAME payload_manager COMMAND test_payload_manager)

add_executable(test_payload_manager_intervals
  "${CMAKE_CURRENT_SOURCE_DIR}/test_payload_manager_intervals.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/payload_manager.c")
target_include_directories(test_payload_manager_intervals PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../src"
  "${DIALECT_INCLUDE_DIR}")
target_compile_options(test_payload_manager_intervals PRIVATE -Wno-address-of-packed-member)

add_test(NAME payload_manager_intervals COMMAND test_payload_manager_intervals)

add_executable(test_per_function_arming
  "${CMAKE_CURRENT_SOURCE_DIR}/test_per_function_arming.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/payload_manager.c")
target_include_directories(test_per_function_arming PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../src"
  "${DIALECT_INCLUDE_DIR}")
target_compile_options(test_per_function_arming PRIVATE -Wno-address-of-packed-member)

add_test(NAME per_function_arming COMMAND test_per_function_arming)

add_executable(test_activation_resource_pool
  "${CMAKE_CURRENT_SOURCE_DIR}/test_activation_resource_pool.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/payload_manager.c")
target_include_directories(test_activation_resource_pool PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../src"
  "${DIALECT_INCLUDE_DIR}")
target_compile_options(test_activation_resource_pool PRIVATE -Wno-address-of-packed-member)

add_test(NAME activation_resource_pool COMMAND test_activation_resource_pool)

add_executable(test_payload_manager_signing
  "${CMAKE_CURRENT_SOURCE_DIR}/test_payload_manager_signing.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/payload_manager.c")
target_include_directories(test_payload_manager_signing PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../src"
  "${DIALECT_INCLUDE_DIR}")
target_compile_options(test_payload_manager_signing PRIVATE -Wno-address-of-packed-member)

add_test(NAME payload_manager_signing COMMAND test_payload_manager_signing)

add_executable(test_payload_manager_renewal
  "${CMAKE_CURRENT_SOURCE_DIR}/test_payload_manager_renewal.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/payload_manager.c")
target_include_directories(test_payload_manager_renewal PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../src"
  "${DIALECT_INCLUDE_DIR}")
target_compile_options(test_payload_manager_renewal PRIVATE -Wno-address-of-packed-member)

add_test(NAME payload_manager_renewal COMMAND test_payload_manager_renewal)

add_executable(test_safe_separation_inhibit
  "${CMAKE_CURRENT_SOURCE_DIR}/test_safe_separation_inhibit.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/payload_manager.c")
target_include_directories(test_safe_separation_inhibit PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../src"
  "${DIALECT_INCLUDE_DIR}")
target_compile_options(test_safe_separation_inhibit PRIVATE -Wno-address-of-packed-member)

add_test(NAME safe_separation_inhibit COMMAND test_safe_separation_inhibit)

add_executable(test_epochs_restart
  "${CMAKE_CURRENT_SOURCE_DIR}/test_epochs_restart.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/payload_manager.c")
target_include_directories(test_epochs_restart PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../src"
  "${DIALECT_INCLUDE_DIR}")
target_compile_options(test_epochs_restart PRIVATE -Wno-address-of-packed-member)

add_test(NAME epochs_restart COMMAND test_epochs_restart)

add_executable(test_fault_injection
  "${CMAKE_CURRENT_SOURCE_DIR}/test_fault_injection.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/payload_manager.c")
target_include_directories(test_fault_injection PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../src"
  "${DIALECT_INCLUDE_DIR}")
target_compile_options(test_fault_injection PRIVATE -Wno-address-of-packed-member)

add_test(NAME fault_injection COMMAND test_fault_injection)

add_executable(test_firearm_and_dropper
  "${CMAKE_CURRENT_SOURCE_DIR}/test_firearm_and_dropper.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/payload_manager.c")
target_include_directories(test_firearm_and_dropper PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../src"
  "${DIALECT_INCLUDE_DIR}")
target_compile_options(test_firearm_and_dropper PRIVATE -Wno-address-of-packed-member)

add_test(NAME firearm_and_dropper COMMAND test_firearm_and_dropper)
