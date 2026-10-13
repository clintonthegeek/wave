add_executable(wave-demo-host main.cpp)
target_link_libraries(wave-demo-host PRIVATE Wave::Server Wave::CollabTextAdapter Qt6::Network)
