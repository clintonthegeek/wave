# SPDX-License-Identifier: GPL-3.0-or-later
#
# Structural guard for the seam rules in src/core/README.md.
#
# Seven seams: the three T-003 froze, plus `ConversationSource` (T-101, ADR 0007),
# `AttachmentTransfer` (T-801, ADR 0021), `ConversationSearch` (T-802, ADR 0022),
# and `ConversationRecovery` (T-1001, ADR 0027).
# They must not include each other, and none of them may reach for a Qt module,
# an engine header, a transport header, a storage header or a widget.
#
# They are allowed to share the vocabulary headers (Types.h, Position.h,
# Refusal.h, Operation.h, Event.h), which carry data and no behaviour. A seam
# that needs another seam's header is a seam that has begun to merge, and this
# fails the required ctest check before changes are accepted.
#
# Two vocabulary headers are guarded more strictly than the rest:
# ConversationSource.h is the GUI's read side, so it additionally may not reach
# for anything in Wave::Store — the middle pane being a database view is the
# specific failure ADR 0007 exists to prevent.

if(NOT DEFINED WAVE_CORE_INCLUDE_DIR)
    message(FATAL_ERROR "WAVE_CORE_INCLUDE_DIR must be set")
endif()

# The interfaces themselves. None of these may include another.
set(_seam_headers
    WaveTransport.h
    Document.h
    FederationAdapter.h
    ConversationSource.h
    AttachmentTransfer.h
    ConversationSearch.h
    ConversationRecovery.h
)

# The headers that sit beside a seam rather than being one: its trivial
# implementation, or a companion that operates on its vocabulary. Each may
# include exactly one seam header — the one it belongs to — and is held to every
# other rule a seam is held to. The mapping is explicit rather than
# pattern-matched, so adding a companion is a deliberate edit and a reviewer sees
# exactly which seam it is allowed to reach.
set(_companions_of
    "EmptyConversationSource.h=ConversationSource.h"
    # The navigation filter rule. It takes and returns `ConversationSummary`, so it
    # needs the read side's vocabulary; it cannot reach storage or a widget.
    "ConversationFilter.h=ConversationSource.h"
    "WholeDocumentDocument.h=Document.h"
    "LocalFederationAdapter.h=FederationAdapter.h"
)

set(_companion_headers)
foreach(_pair IN LISTS _companions_of)
    string(REPLACE "=" ";" _split "${_pair}")
    list(APPEND _companion_headers ${_split})
endforeach()

set(_vocabulary_headers
    Types.h
    Position.h
    Refusal.h
    Operation.h
    Event.h
)

# Qt Core value types only. A seam header that reaches for a widget, a socket, a
# SQL handle or an engine header has stopped being a seam and become an
# implementation.
set(_allowed_qt_headers
    QByteArray
    QHash
    QList
    QObject
    QString
    QStringList
    QVariant
    QMap
)

set(_allowed_std_headers compare cstdint optional variant utility functional)
set(_violations "")

list(LENGTH _seam_headers _count)

foreach(_header IN LISTS _seam_headers _vocabulary_headers _companion_headers)
    set(_path "${WAVE_CORE_INCLUDE_DIR}/wave/${_header}")
    if(NOT EXISTS "${_path}")
        message(FATAL_ERROR "missing seam header: ${_path}")
    endif()
    file(STRINGS "${_path}" _lines)

    # The one seam header this file may include, if any: its companion's own.
    # Interfaces and vocabulary have none; the loop below leaves this empty for them.
    set(_own_interface "")
    foreach(_pair IN LISTS _companions_of)
        string(REPLACE "=" ";" _split "${_pair}")
        list(GET _split 0 _impl)
        if(_impl STREQUAL _header)
            list(GET _split 1 _own_interface)
        endif()
    endforeach()

    foreach(_line IN LISTS _lines)
        if(_line MATCHES "^[ \t]*#[ \t]*include[ \t]*[<\"]([^>\"]+)[>\"]")
            set(_included "${CMAKE_MATCH_1}")
            if(_included MATCHES "^wave/(WaveTransport|Document|FederationAdapter|ConversationSource|AttachmentTransfer|ConversationSearch|ConversationRecovery)\\.h$")
                if(NOT _included STREQUAL "wave/${_header}"
                   AND NOT _included STREQUAL "wave/${_own_interface}")
                    list(APPEND _violations "${_header} includes ${_included}")
                endif()
            elseif(_included MATCHES "^wave/")
                get_filename_component(_base "${_included}" NAME)
                if(NOT _base IN_LIST _vocabulary_headers)
                    list(APPEND _violations "${_header} includes non-vocabulary header ${_included}")
                endif()
            elseif(_included IN_LIST _allowed_qt_headers OR _included IN_LIST _allowed_std_headers)
                # Core value types and explicitly allowed standard vocabulary.
            else()
                list(APPEND _violations "${_header} includes non-allowlisted header ${_included}")
            endif()

            # The read side specifically: nothing from Wave::Store may appear in
            # it or in the implementation beside it. Listed separately so the
            # diagnosis names the actual mistake rather than "non-allowlisted".
            if(_header MATCHES "ConversationSource|EmptyConversationSource|ConversationFilter")
                if(_included MATCHES "^wave/(EventStore|ConversationProjection|LocalTransport|Canonical|Schema)\\.h$")
                    list(APPEND _violations
                        "${_header} includes storage header ${_included} - the GUI read side may not know it is reading SQLite")
                endif()
            endif()
        endif()
    endforeach()
endforeach()

if(_violations)
    string(REPLACE ";" "\n  - " _report "${_violations}")
    message(FATAL_ERROR
        "Seam independence broken:\n  - ${_report}\n"
        "A seam header may include only Qt Core-adjacent value types via the shared "
        "vocabulary headers, never another seam, never storage. See src/core/README.md.")
endif()

list(LENGTH _companion_headers _companion_count)
message(STATUS "seam independence: ${_count} interfaces, ${_companion_count} companions, no cross-includes")
