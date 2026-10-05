# Everything below src/ hangs off this directory: wavecore (the library holding
# the three seams), wavestore (the canonical event log and the local transport),
# the wave application, and the tests that hold the seams in place. See
# src/core/README.md for the seam rules themselves.

add_subdirectory(core)
add_subdirectory(store)
add_subdirectory(app)

if(BUILD_TESTING)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
    enable_testing()
    add_subdirectory(tests)
endif()
