cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(teensy_mavlink)

set(DIALECT_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/lib/generated/include)
if(NOT EXISTS ${DIALECT_INCLUDE_DIR}/military/mavlink.h)
  message(FATAL_ERROR
    "MAVLink dialect headers not found. Generate them first with: ./scripts/generate_dialect.sh")
endif()

target_include_directories(app PRIVATE ${DIALECT_INCLUDE_DIR})
target_compile_options(app PRIVATE -Wno-address-of-packed-member)

target_sources(app PRIVATE src/main.c src/esad_state.c src/payload_manager.c)