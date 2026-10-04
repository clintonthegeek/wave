# SPDX-License-Identifier: GPL-3.0-or-later
#
# Structural guard for the seam rules in src/core/README.md: the three seam
# headers must not include each other, and none of them may reach for a Qt
# module, an engine header or a transport header.
#
# They are allowed to share the vocabulary headers (Types.h, Position.h,
# Operation.h, Refusal.h, Event.h), which carry data and no behaviour. A seam
# that needs another seam's header is a seam that has begun to merge, and this
# fails the build at that moment rather than at review time.

if(NOT DEFINED WAVE_CORE_INCLUDE_DIR)
    message(FATAL_ERROR "WAVE_CORE_INCLUDE_DIR must be set")
endif()

set(_seam_headers
    WaveTransport.h
    Document.h
    FederationAdapter.h
)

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
    QList
    QObject
    QString
    QStringList
    QVariant
)

set(_violations "")

foreach(_header IN LISTS _seam_headers)
    set(_path "${WAVE_CORE_INCLUDE_DIR}/wave/${_header}")
    if(NOT EXISTS "${_path}")
        message(FATAL_ERROR "missing seam header: ${_path}")
    endif()
    file(STRINGS "${_path}" _lines)

    foreach(_line IN LISTS _lines)
        if(_line MATCHES "^[ \t]*#[ \t]*include[ \t]*[<\"]([^>\"]+)[>\"]")
            set(_included "${CMAKE_MATCH_1}")
            if(_included MATCHES "^wave/(WaveTransport|Document|FederationAdapter)\\.h$")
                if(NOT _included STREQUAL "wave/${_header}")
                    list(APPEND _violations "${_header} includes ${_included}")
                endif()
            elseif(_included MATCHES "^wave/")
                get_filename_component(_base "${_included}" NAME)
                if(NOT _base IN_LIST _vocabulary_headers)
                    list(APPEND _violations "${_header} includes non-vocabulary header ${_included}")
                endif()
            elseif(_included MATCHES "^[Qq][A-Za-z0-9_]+$")
                if(NOT _included IN_LIST _allowed_qt_headers)
                    list(APPEND _violations "${_header} includes Qt header ${_included}")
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
        "vocabulary headers, never another seam. See src/core/README.md.")
endif()

list(LENGTH _seam_headers _count)
message(STATUS "seam independence: ${_count} headers, no cross-includes")
