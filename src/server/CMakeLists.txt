# waveserver — the stage 2 host
#
# A fourth target, and the first one whose job is to be the authority. `waveshell`
# links Wave::Core and nothing else; this links Wave::Store because **the server owns the
# canonical log** and writes the same `EventStore` the client replays. The plan
# (docs/plans/2026-10-05-stage2-server-and-auth.md) argues why reusing that code beats writing a
# second implementation of the canonical encoding: two implementations must agree byte for byte,
# and a disagreement there is a fork of the log rather than a bug report.
#
# It links no part of the shell. The server knows nothing about panes, and a host that
# imported a widget would be a host whose authority depends on a UI toolkit's include path.

set(waveserver_PUBLIC_HEADERS
    include/wave/server/UserStore.h
    include/wave/server/ConversationRegistry.h
    include/wave/server/SocketServer.h
    include/wave/server/ProviderXmpp.h
    include/wave/server/ProviderServiceServer.h
    include/wave/server/ProviderServiceClient.h
    include/wave/server/ProviderReplicaSync.h
)

add_library(waveserver STATIC
    ${waveserver_PUBLIC_HEADERS}
    src/UserStore.cpp
    src/ConversationRegistry.cpp
    src/SocketServer.cpp
    src/ProviderXmpp.cpp
    src/ProviderServiceServer.cpp
    src/ProviderServiceClient.cpp
    src/ProviderReplicaSync.cpp
)
add_library(Wave::Server ALIAS waveserver)

target_include_directories(waveserver
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${KDE_INSTALL_INCLUDEDIR}/Wave>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(waveserver PUBLIC Wave::Store Wave::Wire Qt6::Sql Qt6::Network Qt6::WebSockets QXmpp::QXmpp)
target_compile_features(waveserver PUBLIC cxx_std_20)
set_target_properties(waveserver PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Argon2id for passwords. The reference implementation, from the system, because a
# memory-hard KDF is not something to reimplement and `QCryptographicHash` is the wrong
# tool for a guessable secret.
find_path(WAVE_ARGON2_INCLUDE_DIR argon2.h)
find_library(WAVE_ARGON2_LIBRARY argon2)
if(NOT WAVE_ARGON2_INCLUDE_DIR OR NOT WAVE_ARGON2_LIBRARY)
    message(FATAL_ERROR
        "wave-server needs libargon2 (argon2.h and libargon2) for password hashing. "
        "Install the development package — on Debian and derivatives that is libargon2-dev — "
        "or T-201 does not build. There is deliberately no QCryptographicHash fallback: a "
        "fast hash is the wrong tool for a password, and a build that quietly used one "
        "would be worse than a build that refuses.")
endif()

target_include_directories(waveserver PRIVATE ${WAVE_ARGON2_INCLUDE_DIR})
target_link_libraries(waveserver PRIVATE ${WAVE_ARGON2_LIBRARY})

# `wave-server`, not `waveserver`: CMake will not give two targets the same name, and the
# first cut resolved that by calling the library `waveserverdb` — a name that was honest for
# one task and stopped being true the moment T-202 put a socket in it. A wrong name in a build
# file is the same defect as a wrong comment: it sends the next reader somewhere the thing is
# not, and this project has already paid for one of those.
add_executable(wave-server src/main.cpp)
target_compile_definitions(wave-server PRIVATE
    WAVE_PROJECT_VERSION="${PROJECT_VERSION}"
    WAVE_BUILD_ID="${WAVE_BUILD_ID}"
    WAVE_SOURCE_COMMIT="${WAVE_BUILD_COMMIT}"
    WAVE_BUILD_DIRTY=${WAVE_BUILD_DIRTY}
)
target_link_libraries(wave-server PRIVATE Wave::Server Qt6::Core)
target_link_libraries(wave-server PRIVATE Wave::CollabTextAdapter)
