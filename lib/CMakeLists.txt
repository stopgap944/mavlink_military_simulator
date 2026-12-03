# Application libraries.
#
# Each module lives in its own directory and builds as a zephyr_library, the way
# ArduPilot carries its reusable modules in libraries/. The application itself
# stays in src/ and links these through the Zephyr library mechanism.

add_subdirectory(payload_manager)
