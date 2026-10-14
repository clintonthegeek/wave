# wavestore — the canonical event log, the reducer, and the local transport
#
# Separate from wavecore on purpose, and the split is load-bearing rather than
# tidy: wavecore links Qt6::Core and nothing else, so the conversation model
# built against it cannot reach a database handle even by accident. The event
# log is the one place a QSqlDatabase is allowed to exist, so it lives here.
#
# The dependency runs one way only: wavestore knows about wavecore's vocabulary
# types and its four seams, and wavecore knows nothing about storage. A seam
# that needed SQLite would be a seam that had stopped being a seam.

set(wavestore_PUBLIC_HEADERS
    include/wave/AttachmentBlobStore.h
    include/wave/EventSearchIndex.h
    include/wave/Schema.h
    include/wave/Canonical.h
    include/wave/EventStore.h
    include/wave/ConversationProjection.h
    include/wave/HostValidator.h
    include/wave/Inverter.h
    include/wave/LogCache.h
    include/wave/LocalTransport.h
    include/wave/LocalStore.h
    include/wave/QueuedWaveTransport.h
    include/wave/StoreConversationSource.h
    include/wave/StoreConversationRecovery.h
)

add_library(wavestore STATIC
    ${wavestore_PUBLIC_HEADERS}
    src/OrderKeys.cpp
    src/AttachmentBlobStore.cpp
    src/EventSearchIndex.cpp
    src/Schema.cpp
    src/Canonical.cpp
    src/EventStore.cpp
    src/ConversationProjection.cpp
    src/HostValidator.cpp
    src/Inverter.cpp
    src/LogCache.cpp
    src/LocalTransport.cpp
    src/LocalStore.cpp
    src/QueuedWaveTransport.cpp
    src/StoreConversationSource.cpp
    src/StoreConversationRecovery.cpp
    src/ConversationSnapshotCodec.cpp
)
add_library(Wave::Store ALIAS wavestore)

target_include_directories(wavestore
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${KDE_INSTALL_INCLUDEDIR}/Wave>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(wavestore PUBLIC Wave::Core Qt6::Sql PRIVATE ICU::uc)
target_compile_features(wavestore PUBLIC cxx_std_20)
set_target_properties(wavestore PROPERTIES POSITION_INDEPENDENT_CODE ON)
