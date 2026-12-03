cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(teensy_mavlink)

set(DIALECT_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/deps/generated/include/mavlink/v2.0)
if(NOT EXISTS ${DIALECT_INCLUDE_DIR}/military/mavlink.h)
  message(FATAL_ERROR
    "MAVLink dialect headers not found. Generate them first with: ./scripts/generate_dialect.sh")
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

target_sources(app PRIVATE src/main.c)