# The seam tests and the harness.
#
# Everything here is about the three interfaces holding, not about the protocol
# working: that each is abstract, that each can be implemented on its own, and
# that the types make §7.3's rules impossible to violate by accident.

add_executable(tst_seams tst_seams.cpp)
target_link_libraries(tst_seams PRIVATE Wave::Core Qt6::Core Qt6::Test)

add_test(NAME tst_seams COMMAND tst_seams)
set_tests_properties(tst_seams PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Structural guard: the three seam headers must not include each other. They
# share vocabulary headers (Types.h, Position.h, Operation.h, Refusal.h) which
# carry no behaviour; a seam that needs another seam's header is a seam that has
# already started to merge.
add_test(NAME tst_seam_independence
    COMMAND ${CMAKE_COMMAND}
            -DWAVE_CORE_INCLUDE_DIR=${CMAKE_SOURCE_DIR}/src/core/include
            -P ${CMAKE_CURRENT_SOURCE_DIR}/check_seam_independence.cmake
)

# The window has to exist and has to carry the dev identity; a stage-0 build with
# no runnable binary is not a scaffold.
add_executable(tst_mainwindow tst_mainwindow.cpp)
target_link_libraries(tst_mainwindow PRIVATE Wave::Core Qt6::Widgets Qt6::Test KF6::I18n)
target_sources(tst_mainwindow PRIVATE ${CMAKE_SOURCE_DIR}/src/app/MainWindow.cpp)
if(WAVE_DEV_BUILD)
    target_compile_definitions(tst_mainwindow PRIVATE WAVE_DEV_BUILD)
endif()
target_include_directories(tst_mainwindow PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
add_test(NAME tst_mainwindow COMMAND tst_mainwindow)
set_tests_properties(tst_mainwindow PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The protocol conformance suite (spec §11). Needs the store, since that is
# where the event log and the reducer live.
add_executable(tst_eventlog tst_eventlog.cpp)
target_link_libraries(tst_eventlog PRIVATE Wave::Store Qt6::Sql Qt6::Test)
add_test(NAME tst_eventlog COMMAND tst_eventlog)
set_tests_properties(tst_eventlog PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# Foundation regression scenarios consume the real library without source injection.
add_executable(tst_foundation tst_foundation.cpp)
target_link_libraries(tst_foundation PRIVATE Wave::Store Qt6::Test)
add_test(NAME tst_foundation COMMAND tst_foundation)

add_test(NAME tst_seam_guard
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_HEADERS=${CMAKE_SOURCE_DIR}/src/core/include
        -DFIXTURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/seam-guard-fixture
        -DGUARD_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/check_seam_independence.cmake
        -P ${CMAKE_CURRENT_SOURCE_DIR}/test_seam_guard.cmake
)
