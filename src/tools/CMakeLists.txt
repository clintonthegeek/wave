# T-1105: explicit local capacity probe. Timings are evidence, not a pass/fail
# test target, and this developer/operator utility is not installed.
add_executable(t1105-capacity t1105-capacity.cpp)
target_link_libraries(t1105-capacity PRIVATE
    Wave::Shell Wave::Store Qt6::Widgets Qt6::Sql KF6::I18n
)
target_include_directories(t1105-capacity PRIVATE ${CMAKE_SOURCE_DIR}/src/shell/src)
target_compile_definitions(t1105-capacity PRIVATE
    WAVE_T1105_BUILD_ID="${WAVE_BUILD_ID}"
    WAVE_T1105_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}"
    WAVE_T1105_BUILD_TYPE="${CMAKE_BUILD_TYPE}"
)

# T-1105: authenticated provider-path load/catch-up probe. The Python runner
# creates a disposable TLS service and users; this client holds two independent
# authenticated WebSocket sessions to measure peer catch-up and live updates.
add_executable(t1105-network t1105-network.cpp)
target_link_libraries(t1105-network PRIVATE Wave::Wire Qt6::Network)
target_compile_definitions(t1105-network PRIVATE
    WAVE_T1105_BUILD_ID="${WAVE_BUILD_ID}"
    WAVE_T1105_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}"
)
