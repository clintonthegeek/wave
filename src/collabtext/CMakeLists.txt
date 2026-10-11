# Required Stage-4 implementation of the neutral Document seam. The engine
# remains behind this adapter and outside the conversation model.
add_library(wavecollabtextadapter STATIC
    include/wave/collabtext/DurableIdentityAllocator.h
    include/wave/collabtext/LegacyBodyTranslator.h
    include/wave/collabtext/CollabTextDocument.h
    src/DurableIdentityAllocator.cpp
    src/LegacyBodyTranslator.cpp
    src/CollabTextDocument.cpp
)
add_library(Wave::CollabTextAdapter ALIAS wavecollabtextadapter)

target_include_directories(wavecollabtextadapter
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(wavecollabtextadapter
    PUBLIC Wave::Core CollabText::Core
)
target_compile_features(wavecollabtextadapter PUBLIC cxx_std_20)
set_target_properties(wavecollabtextadapter PROPERTIES POSITION_INDEPENDENT_CODE ON)
