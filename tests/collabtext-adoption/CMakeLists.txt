cmake_minimum_required(VERSION 3.19)
project(wave_collabtext_adoption_probe LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(collabtext CONFIG REQUIRED COMPONENTS core)
find_package(Qt6 6.11 REQUIRED COMPONENTS Core)

add_executable(wave_collabtext_adoption_probe main.cpp)
target_link_libraries(wave_collabtext_adoption_probe PRIVATE CollabText::Core)
target_link_libraries(wave_collabtext_adoption_probe PRIVATE Qt6::Core)
target_compile_definitions(wave_collabtext_adoption_probe PRIVATE
    WAVE_PROTOCOL_V2_EVENT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../protocol-v2-vectors/event-v2.json"
    WAVE_PROTOCOL_V1_HISTORY_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../protocol-v2-vectors/history-v1.json"
    WAVE_PROTOCOL_V2_REPLY_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../protocol-v2-vectors/reply-create-v2.json"
)

enable_testing()
add_test(NAME wave_collabtext_adoption_probe COMMAND wave_collabtext_adoption_probe)
