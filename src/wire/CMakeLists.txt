# wavewire — the stage 2 socket: frames, the client transport, and the server side
#
# A separate target because `WaveTransport` itself must stay in `wavecore`, which links
# `Qt6::Core` **only**. A transport needs a socket, and putting the socket in `wavecore`
# would make every consumer of the seam a consumer of Qt Network — including `wavecore`'s own
# tests, and including anything that only ever wanted the interface.
#
# So `wavecore` holds the four seams and knows nothing about sockets, and this target holds
# everything that does. Both the client transport and the server speak the same `Frames`, which
# is the reason the codec is not inside either of them: a wire format that exists twice is a
# wire format that will differ.
#
# It links Qt6::WebSockets (T-202) and Wave::Store, because carrying an event over a socket
# means canonical encoding it and verifying its hash, and that code already exists and is
# conformance-tested.

add_library(wavewire STATIC
    include/wave/wire/Frames.h
    include/wave/wire/WebSocketTransport.h
    src/Frames.cpp
    src/WebSocketTransport.cpp
)
add_library(Wave::Wire ALIAS wavewire)

target_include_directories(wavewire
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${KDE_INSTALL_INCLUDEDIR}/Wave>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(wavewire PUBLIC Wave::Core Wave::Store Qt6::WebSockets)
target_compile_features(wavewire PUBLIC cxx_std_20)
set_target_properties(wavewire PROPERTIES POSITION_INDEPENDENT_CODE ON)
