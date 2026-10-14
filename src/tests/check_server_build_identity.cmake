execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "WAVE_SERVER_DATA=${WAVE_VERSION_STATE_DIR}"
            "${WAVE_SERVER}" version
    RESULT_VARIABLE _result
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error
)
if(NOT _result EQUAL 0)
    message(FATAL_ERROR "wave-server version failed (${_result}): ${_error}")
endif()
if(EXISTS "${WAVE_VERSION_STATE_DIR}")
    message(FATAL_ERROR "wave-server version opened or created provider state")
endif()
file(READ "${WAVE_BUILD_INFO}" _manifest)
foreach(_field IN ITEMS "build_id" "source_commit" "version")
    string(JSON _runtime_${_field} ERROR_VARIABLE _runtime_error GET "${_output}" "${_field}")
    string(JSON _manifest_${_field} ERROR_VARIABLE _manifest_error GET "${_manifest}" "${_field}")
    if(_runtime_error OR _manifest_error)
        message(FATAL_ERROR "build identity is missing ${_field}: runtime=${_runtime_error}, manifest=${_manifest_error}")
    endif()
    if(NOT "${_runtime_${_field}}" STREQUAL "${_manifest_${_field}}")
        message(FATAL_ERROR "runtime and installed build manifest disagree on ${_field}")
    endif()
endforeach()
foreach(_schema IN ITEMS "wave.db" "server.db" "document-producers/local.db")
    string(JSON _schema_version ERROR_VARIABLE _schema_error GET "${_output}" schemas "${_schema}")
    if(_schema_error OR NOT _schema_version MATCHES "^[1-9][0-9]*$")
        message(FATAL_ERROR "wave-server version does not report a valid ${_schema} reader: ${_schema_error}")
    endif()
endforeach()

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "QT_QPA_PLATFORM=offscreen"
            "${WAVE_CLIENT}" --version
    RESULT_VARIABLE _client_result
    OUTPUT_VARIABLE _client_output
    ERROR_VARIABLE _client_error
)
if(NOT _client_result EQUAL 0)
    message(FATAL_ERROR "wave --version failed (${_client_result}): ${_client_error}")
endif()
string(FIND "${_client_output}" "${_manifest_build_id}" _client_identity_position)
if(_client_identity_position LESS 0)
    message(FATAL_ERROR "desktop client build identity differs from installed provider manifest: ${_client_output}")
endif()
