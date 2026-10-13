# SPDX-License-Identifier: GPL-3.0-or-later
#
# The guard is only worth having if it fails when it should. Each case copies the
# real headers, injects one illegal dependency, and requires the guard script to
# reject it with a diagnosis.
#
# Cases 1-3 are the stage-0 three: a SQL handle in a seam, a widget in the
# vocabulary, an engine header in a seam. Case 4 is T-101's specific failure:
# ConversationSource.h reaching for the event store, which would make the middle
# pane a database view.

file(REMOVE_RECURSE "${FIXTURE_DIR}")
file(MAKE_DIRECTORY "${FIXTURE_DIR}")
foreach(_case RANGE 1 7)
    file(COPY "${SOURCE_HEADERS}/wave" DESTINATION "${FIXTURE_DIR}")
    if(_case EQUAL 1)
        file(APPEND "${FIXTURE_DIR}/wave/Document.h" "\n#include <QtSql/QSqlDatabase>\n")
    elseif(_case EQUAL 2)
        file(APPEND "${FIXTURE_DIR}/wave/Types.h" "\n#include <QWidget>\n")
    elseif(_case EQUAL 3)
        file(APPEND "${FIXTURE_DIR}/wave/Document.h" "\n#include <collabtext/Buffer.h>\n")
    elseif(_case EQUAL 4)
        # T-101's specific failure: the GUI read side reaching for the store.
        file(APPEND "${FIXTURE_DIR}/wave/ConversationSource.h"
             "\n#include \"wave/EventStore.h\"\n")
    elseif(_case EQUAL 5)
        # Two seams merging. ConversationSource cannot reach Document.
        file(APPEND "${FIXTURE_DIR}/wave/ConversationSource.h"
             "\n#include \"wave/Document.h\"\n")
    elseif(_case EQUAL 6)
        # An implementation reaching for a seam that is not its own.
        file(APPEND "${FIXTURE_DIR}/wave/EmptyConversationSource.h"
             "\n#include \"wave/WaveTransport.h\"\n")
    else()
        # Search is independent of conversation rendering and operation transport.
        file(APPEND "${FIXTURE_DIR}/wave/ConversationSearch.h"
             "\n#include \"wave/ConversationSource.h\"\n")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DWAVE_CORE_INCLUDE_DIR=${FIXTURE_DIR}"
        -P "${GUARD_SCRIPT}" RESULT_VARIABLE _result OUTPUT_VARIABLE _out ERROR_VARIABLE _err)
    # Each diagnosis the guard is capable of printing. Matching on the set rather
    # than one string means a new violation class is added to the guard and this
    # self-test starts rejecting for the right reason, not by accident.
    if(_result EQUAL 0
       OR NOT _err MATCHES "non-allowlisted|includes wave/|includes [^ ]+\\.h|reading SQLite")
        message(FATAL_ERROR "seam guard missed injected dependency case ${_case}: ${_out}${_err}")
    endif()
    file(REMOVE_RECURSE "${FIXTURE_DIR}/wave")
endforeach()
file(REMOVE_RECURSE "${FIXTURE_DIR}")
