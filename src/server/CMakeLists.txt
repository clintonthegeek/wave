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
)

add_library(waveserverdb STATIC
    ${waveserver_PUBLIC_HEADERS}
    src/UserStore.cpp
    src/ConversationRegistry.cpp
)
# Named `waveserverdb` rather than `waveserver` because the executable is `waveserver`, and
# two targets cannot share a name. The suffix says what is in it: the server's own
# persistent state and its view of the log. T-202 adds the socket to it.
add_library(Wave::ServerDB ALIAS waveserverdb)

target_include_directories(waveserverdb
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${KDE_INSTALL_INCLUDEDIR}/Wave>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(waveserverdb PUBLIC Wave::Store Qt6::Sql)
target_compile_features(waveserverdb PUBLIC cxx_std_20)
set_target_properties(waveserverdb PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Argon2id for passwords. The reference implementation, from the system, because a
# memory-hard KDF is not something to reimplement and `QCryptographicHash` is the wrong
# tool for a guessable secret.
find_path(WAVE_ARGON2_INCLUDE_DIR argon2.h)
find_library(WAVE_ARGON2_LIBRARY argon2)
if(NOT WAVE_ARGON2_INCLUDE_DIR OR NOT WAVE_ARGON2_LIBRARY)
    message(FATAL_ERROR
        "waveserver needs libargon2 (argon2.h and libargon2) for password hashing. "
        "Install the development package — on Debian and derivatives that is libargon2-dev — "
        "or T-201 does not build. There is deliberately no QCryptographicHash fallback: a "
        "fast hash is the wrong tool for a password, and a build that quietly used one "
        "would be worse than a build that refuses.")
endif()

target_include_directories(waveserverdb PRIVATE ${WAVE_ARGON2_INCLUDE_DIR})
target_link_libraries(waveserverdb PRIVATE ${WAVE_ARGON2_LIBRARY})

add_executable(waveserver src/main.cpp)
target_link_libraries(waveserver PRIVATE Wave::ServerDB Qt6::Core Qt6::Network)