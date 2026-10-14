# wavecore — the six seams, and nothing else
#
# This target deliberately contains no conversation model, no event log and no
# storage. It holds the vocabulary types the protocol spec names, the six
# independent interfaces, and trivial implementations where useful.

set(wavecore_PUBLIC_HEADERS
    include/wave/AttachmentTransfer.h
    include/wave/Types.h
    include/wave/Position.h
    include/wave/Refusal.h
    include/wave/Operation.h
    include/wave/Event.h
    include/wave/WaveTransport.h
    include/wave/DraftCoalescer.h
    include/wave/Document.h
    include/wave/FederationAdapter.h
    include/wave/ConversationSource.h
    include/wave/ConversationSearch.h
    include/wave/ConversationRecovery.h
    # Navigation filtering over the read side's summaries. In wavecore rather than
    # in the shell so "which waves are in my inbox" has exactly one
    # implementation and is testable without a widget.
    include/wave/ConversationFilter.h
    # The write side: assembles operations from user intent and hands them to a
    # transport. It lives here, not in wavestore, because it needs no storage at all —
    # which is what lets the GUI use it without waveshell linking Wave::Store.
    include/wave/ConversationWriter.h
    include/wave/WholeDocumentDocument.h
    include/wave/LocalFederationAdapter.h
    include/wave/EmptyConversationSource.h
)

add_library(wavecore STATIC
    ${wavecore_PUBLIC_HEADERS}
    src/AttachmentTransfer.cpp
    src/ConversationSearch.cpp
    src/ConversationRecovery.cpp
    src/Types.cpp
    src/Position.cpp
    src/Refusal.cpp
    src/Operation.cpp
    src/WaveTransport.cpp
    src/DraftCoalescer.cpp
    src/Document.cpp
    src/FederationAdapter.cpp
    src/ConversationSource.cpp
    src/ConversationFilter.cpp
    src/ConversationWriter.cpp
    src/WholeDocumentDocument.cpp
    src/LocalFederationAdapter.cpp
    src/EmptyConversationSource.cpp
)
add_library(Wave::Core ALIAS wavecore)

# Public headers only. src/*.cpp is private by construction: nothing outside this
# directory is on the include path for it.
target_include_directories(wavecore
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${KDE_INSTALL_INCLUDEDIR}/Wave>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# Qt6::Core and nothing else. No Widgets, no Sql, no Network, no KXmlGui: a
# conversation model that links this target cannot reach a widget or a socket
# even by accident, which is half of what makes the seams hold.
target_link_libraries(wavecore PUBLIC Qt6::Core)

target_compile_features(wavecore PUBLIC cxx_std_20)

set_target_properties(wavecore PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)
