# The Payload Manager module: the MAVLink-M generic payload protocol core.
#
# The module is one seam told in files by concern (the map is at the top of
# payload_manager_priv.h). The host test suites compile these sources
# directly (see tests/CMakeLists.txt); this file only covers the Zephyr build.

# Named so the application can link it explicitly: Zephyr collects the
# zephyr_library targets when it processes find_package(Zephyr), which happens
# before an application adds its own subdirectories.
zephyr_library_named(payload_manager)
zephyr_library_sources(
  payload_manager.c
  pm_tables.c
  pm_reports.c
  pm_faults.c
  pm_streaming.c
  pm_operations.c
  pm_catalogue.c
  pm_events.c
)
zephyr_library_include_directories(
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${DIALECT_INCLUDE_DIR}
)
