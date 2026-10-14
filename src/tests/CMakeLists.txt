# The seam tests and the harness.
#
# Everything here is about the interfaces holding, not about the protocol
# working: that each is abstract, that each can be implemented on its own, and
# that the types make §7.3's rules impossible to violate by accident.

add_executable(tst_seams tst_seams.cpp)
target_link_libraries(tst_seams PRIVATE Wave::Core Qt6::Core Qt6::Test)

add_test(NAME tst_seams COMMAND tst_seams)
set_tests_properties(tst_seams PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(tst_profiles tst_profiles.cpp ../app/ProfileCatalog.cpp ../app/ProfileCatalog.h
    ../app/ConnectionProfile.h)
target_link_libraries(tst_profiles PRIVATE Wave::Store Qt6::Sql Qt6::Test)
add_test(NAME tst_profiles COMMAND tst_profiles)
set_tests_properties(tst_profiles PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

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
# The window, through the library the executable uses. Stage 0 injected
# MainWindow.cpp by hand, which meant the test compiled a hand-written copy of the
# executable's source list — the same class of harness bug that made a scratch
# connection read the previous test's database. Linking Wave::Shell removes the
# possibility of the two drifting.
add_executable(tst_mainwindow tst_mainwindow.cpp)
target_link_libraries(tst_mainwindow PRIVATE Wave::Shell Qt6::Widgets Qt6::Test)
add_test(NAME tst_mainwindow COMMAND tst_mainwindow)
set_tests_properties(tst_mainwindow PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# The three-pane shell's behaviour. This is the T-101 suite and it is where the
# shell's real wiring is checked: panes present and ordered, the empty state
# honest, and selection/search/inbox filtering exercised end to end through a
# synthetic ConversationSource — the same path `main.cpp` uses.
add_executable(tst_shell tst_shell.cpp)
target_link_libraries(tst_shell PRIVATE
    Wave::Shell
    Wave::Core
    Wave::Store
    Qt6::Widgets
    Qt6::Sql
    Qt6::Test
    KF6::I18n
)
# The pane headers are private to the shell library by design; this test includes
# them to assert on pane behaviour, so it needs the same private include path the
# shell's own sources use.
target_include_directories(tst_shell PRIVATE
    ${CMAKE_SOURCE_DIR}/src/shell/src
    ${CMAKE_SOURCE_DIR}/src/shell/include/wave/shell
)
add_test(NAME tst_shell COMMAND tst_shell)
set_tests_properties(tst_shell PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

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

# The read side over a real event log (T-102). Needs the store, because that is
# where the log, the projections and `local.db` live — and the point of these tests
# is that `StoreConversationSource` answers correctly from them.
add_executable(tst_store_source tst_store_source.cpp)
target_link_libraries(tst_store_source PRIVATE Wave::Store Qt6::Sql Qt6::Test)
add_test(NAME tst_store_source COMMAND tst_store_source)
set_tests_properties(tst_store_source PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(tst_semantic_playback tst_semantic_playback.cpp)
target_link_libraries(tst_semantic_playback PRIVATE Wave::Store Wave::Shell Qt6::Sql Qt6::Widgets Qt6::Test KF6::I18n)
target_include_directories(tst_semantic_playback PRIVATE ${CMAKE_SOURCE_DIR}/src/shell/src)
add_test(NAME tst_semantic_playback COMMAND tst_semantic_playback)
set_tests_properties(tst_semantic_playback PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_test(NAME tst_seam_guard
    COMMAND ${CMAKE_COMMAND}
        -DSOURCE_HEADERS=${CMAKE_SOURCE_DIR}/src/core/include
        -DFIXTURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/seam-guard-fixture
        -DGUARD_SCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/check_seam_independence.cmake
        -P ${CMAKE_CURRENT_SOURCE_DIR}/test_seam_guard.cmake
)

# The stage 2 host: users, sessions, and the registry derived from the log.
#
# Separate from `tst_store_source` because the property under test is different in kind.
# That suite checks the log; this one checks the server's authority over credentials, and
# several of its tests read `server.db` back with plain SQL — a credential store that hashes
# correctly in memory and writes a plaintext column is green through the API and worthless.
add_executable(tst_server tst_server.cpp)
target_link_libraries(tst_server PRIVATE
    Wave::Store
    Wave::Server
    Qt6::Sql
    Qt6::Test
)
add_test(NAME tst_server COMMAND tst_server)

add_executable(tst_provider_xmpp tst_provider_xmpp.cpp)
target_link_libraries(tst_provider_xmpp PRIVATE Wave::Server QXmpp::QXmpp Qt6::Test)
add_test(NAME tst_provider_xmpp COMMAND tst_provider_xmpp)

add_executable(tst_provider_federation tst_provider_federation.cpp)
target_link_libraries(tst_provider_federation PRIVATE
    Wave::Server
    QXmpp::QXmpp
    Qt6::Network
    Qt6::Test
)
add_test(NAME tst_provider_federation COMMAND tst_provider_federation)

add_executable(tst_provider_service tst_provider_service.cpp)
target_link_libraries(tst_provider_service PRIVATE Wave::Server Wave::Wire Qt6::Network Qt6::Test)
add_test(NAME tst_provider_service COMMAND tst_provider_service)

# The stage 2 socket's codec.
#
# Its central test is the one that corrupts an event's body on purpose and asserts the frame is
# refused: the wire carries the canonical bytes verbatim and recomputes `event_id` on arrival, so
# history cannot be rewritten in transit. A round-trip-only suite would be green against a codec
# that drops that check, because the untampered case still decodes.
add_executable(tst_wire tst_wire.cpp)
target_link_libraries(tst_wire PRIVATE Wave::Wire Qt6::Test)
add_test(NAME tst_wire COMMAND tst_wire)

# The socket, both ends, over a real localhost connection.
#
# This is the suite that decides whether T-003's interface survives a second implementation.
# It links `Wave::Server` and `Wave::Wire` together, which nothing else does, so it is the only
# place the two halves of the protocol can be checked against each other rather than against
# their own assumptions.
add_executable(tst_socket tst_socket.cpp)
target_link_libraries(tst_socket PRIVATE
    Wave::Server
    Wave::Wire
    Qt6::WebSockets
    Qt6::Test
)
add_test(NAME tst_socket COMMAND tst_socket)
set_tests_properties(tst_socket PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# T-803: robot credentials cross the same authenticated socket and canonical
# event path as human writers, with narrower per-credential allowlists.
add_executable(tst_robots tst_robots.cpp)
target_link_libraries(tst_robots PRIVATE
    Wave::Server
    Wave::Store
    Wave::Wire
    Qt6::Test
    Qt6::WebSockets
)
add_test(NAME tst_robots COMMAND tst_robots)
set_tests_properties(tst_robots PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# T-204: the optimistic path over a real socket, with a real window.
#
# The suite that could not exist before this task, and it is not a bigger `tst_socket`. `tst_socket`
# has a socket and no window; `tst_shell` has a window and a transport that answers on the spot —
# so between them, "the pane renders before the host answers" had never been exercised against
# something that had not already answered. Optimism is invisible in both halves.
#
# It links all four libraries at once. `Wave::Server` and `Wave::Wire` are the two ends of the
# protocol, `Wave::Store` is the client's cache, and `Wave::Shell` is the window reading through
# `ConversationSource`. Nothing else in the build asserts across that seam, so nothing else in the
# build can catch a boundary that moved.
add_executable(tst_optimistic tst_optimistic.cpp)
target_link_libraries(tst_optimistic PRIVATE
    Wave::Shell
    Wave::Server
    Wave::Store
    Wave::Wire
    Qt6::Sql
    Qt6::Test
    Qt6::WebSockets
)
target_link_libraries(tst_optimistic PRIVATE Wave::CollabTextAdapter)
add_dependencies(tst_optimistic wave-demo-host)
# The pane headers are private to the shell library by design; this test reads what the window
# *rendered*, so it includes them the same way `tst_shell` does rather than reaching for object
# names — ONBOARDING trap 11 is a test that counts widgets by name and cannot fail once they are
# renamed.
target_include_directories(tst_optimistic PRIVATE
    ${CMAKE_SOURCE_DIR}/src/shell/src
    ${CMAKE_SOURCE_DIR}/src/shell/include/wave/shell
)
add_test(NAME tst_optimistic COMMAND tst_optimistic)
set_tests_properties(tst_optimistic PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# T-504: a restarted Wave window reads its accepted local snapshot without a
# socket and reports durable queued work separately from accepted content.
add_executable(tst_offline_window tst_offline_window.cpp)
target_link_libraries(tst_offline_window PRIVATE
    Wave::Shell
    Wave::Store
    Wave::Wire
    Qt6::Test
    Qt6::WebSockets
)
target_include_directories(tst_offline_window PRIVATE
    ${CMAKE_SOURCE_DIR}/src/shell/src
    ${CMAKE_SOURCE_DIR}/src/shell/include/wave/shell
)
add_test(NAME tst_offline_window COMMAND tst_offline_window)
set_tests_properties(tst_offline_window PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(tst_collabtext_adoption tst_collabtext_adoption.cpp)
target_link_libraries(tst_collabtext_adoption PRIVATE
    Wave::CollabTextAdapter
    Wave::Store
    CollabText::Core
    Qt6::Test
)
add_test(NAME tst_collabtext_adoption COMMAND tst_collabtext_adoption)

add_executable(tst_collabtext_adapter tst_collabtext_adapter.cpp)
target_link_libraries(tst_collabtext_adapter PRIVATE
    Wave::CollabTextAdapter
    Wave::Store
    Qt6::Test
)
add_test(NAME tst_collabtext_adapter COMMAND tst_collabtext_adapter)

add_executable(tst_collabtext_document tst_collabtext_document.cpp)
target_link_libraries(tst_collabtext_document PRIVATE
    Wave::CollabTextAdapter
    Wave::Store
    CollabText::Core
    Qt6::Sql
    Qt6::Test
)
add_test(NAME tst_collabtext_document COMMAND tst_collabtext_document)

# T-801: byte storage integrity, immutable promotion, and reference-aware orphan collection.
add_executable(tst_attachments tst_attachments.cpp)
target_compile_definitions(tst_attachments PRIVATE
    WAVE_STAGE8_FIXTURE_PATH="${CMAKE_SOURCE_DIR}/docs/specs/fixtures/0003-stage8-typed-extensions.json"
)
target_link_libraries(tst_attachments PRIVATE
    Wave::Server Wave::Wire Wave::Store Qt6::Test Qt6::WebSockets
)
add_test(NAME tst_attachments COMMAND tst_attachments)

# T-802: actor-scoped current/history search over reconstructed accepted state.
add_executable(tst_search tst_search.cpp)
target_compile_definitions(tst_search PRIVATE
    WAVE_STAGE8_FIXTURE_PATH="${CMAKE_SOURCE_DIR}/docs/specs/fixtures/0003-stage8-typed-extensions.json"
)
target_link_libraries(tst_search PRIVATE Wave::Store Qt6::Test)
add_test(NAME tst_search COMMAND tst_search)

# T-804: declarative checklist validation, replay, native rendering and conflict behavior.
add_executable(tst_gadgets tst_gadgets.cpp)
target_compile_definitions(tst_gadgets PRIVATE
    WAVE_STAGE8_FIXTURE_PATH="${CMAKE_SOURCE_DIR}/docs/specs/fixtures/0003-stage8-typed-extensions.json"
)
target_link_libraries(tst_gadgets PRIVATE
    Wave::Shell Wave::Server Wave::Wire Wave::Store Qt6::Widgets Qt6::WebSockets
    Qt6::Test KF6::I18n
)
target_include_directories(tst_gadgets PRIVATE
    ${CMAKE_SOURCE_DIR}/src/shell/src
    ${CMAKE_SOURCE_DIR}/src/shell/include/wave/shell
)
add_test(NAME tst_gadgets COMMAND tst_gadgets)
set_tests_properties(tst_gadgets PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# T-1101: an independently launched transport client used by the disposable
# service/restart smoke test. It is intentionally a separate process from the
# server and never shares the desktop client's local state.
add_executable(t1101-client t1101-client.cpp)
target_link_libraries(t1101-client PRIVATE Wave::Core Wave::Wire Qt6::Core Qt6::Network)

# T-1102: independent clients seed and verify a stopped-state restore fixture.
add_executable(t1102-client t1102-client.cpp)
target_link_libraries(t1102-client PRIVATE Wave::Core Wave::Wire Qt6::Core Qt6::Network)

# T-1103: the executable identity must agree with the installed build manifest,
# report reader schemas, and return without opening/creating provider state.
add_test(NAME tst_server_build_identity
    COMMAND ${CMAKE_COMMAND}
        -DWAVE_SERVER=$<TARGET_FILE:wave-server>
        -DWAVE_CLIENT=$<TARGET_FILE:wave>
        -DWAVE_BUILD_INFO=${CMAKE_BINARY_DIR}/wave-build-info.json
        -DWAVE_VERSION_STATE_DIR=${CMAKE_BINARY_DIR}/version-command-must-not-open
        -P ${CMAKE_CURRENT_SOURCE_DIR}/check_server_build_identity.cmake
)
