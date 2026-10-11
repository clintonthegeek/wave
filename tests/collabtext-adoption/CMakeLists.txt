cmake_minimum_required(VERSION 3.19)
project(wave_collabtext_adoption_probe LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(collabtext CONFIG REQUIRED COMPONENTS core)

add_executable(wave_collabtext_adoption_probe main.cpp)
target_link_libraries(wave_collabtext_adoption_probe PRIVATE CollabText::Core)

enable_testing()
add_test(NAME wave_collabtext_adoption_probe COMMAND wave_collabtext_adoption_probe)
