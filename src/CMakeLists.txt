# Everything below src/ hangs off this directory: wavecore (the library holding
# the four seams), wavestore (the canonical event log and the local transport),
# waveshell (the window and the three panes), waveserver (the stage 2 host), the wave
# application, and the tests that hold the seams in place. See src/core/README.md for the
# seam rules.
#
# The order is not alphabetical and not arbitrary: waveshell must come before waveserver,
# because waveserver links Wave::Store and the guard below reads better when the client's
# boundary is stated before the host's.

add_subdirectory(core)
add_subdirectory(store)

if(WAVE_ENABLE_COLLABTEXT_ADOPTION_PROBES)
    # The alpha Core enters through this separate adapter target. Neither the
    # app, Wave::Core nor Wave::Store acquires an engine dependency by default.
    find_package(collabtext 0.2.0 EXACT CONFIG REQUIRED COMPONENTS core)
    add_subdirectory(collabtext)
endif()

add_subdirectory(shell)
add_subdirectory(wire)
add_subdirectory(server)
add_subdirectory(app)

if(BUILD_TESTING)
    find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
    enable_testing()
    add_subdirectory(tests)
endif()
