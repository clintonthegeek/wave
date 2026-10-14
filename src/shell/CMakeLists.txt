# waveshell — the stage-1 three-pane shell
#
# A library, not part of the `wave` executable, for one reason: `tst_shell` and
# `tst_mainwindow` must exercise the same window the application runs. Injecting
# MainWindow.cpp by hand (as stage 0 did) means the test compiles a copy of the
# source list and can drift from the executable's — the same class of harness bug
# that made a scratch connection read the previous test's database. A target is
# the fix; it is not tidiness.
#
# What this target links is the point of ADR 0007. It links Wave::Core for the
# read seam and Qt Widgets for the widgets. It does NOT link Wave::Store, so the
# shell cannot reach SQLite even by accident. If a future task finds itself
# wanting that link, the boundary is wrong and ConversationSource is where the
# fix goes.

set(waveshell_PUBLIC_HEADERS
    include/wave/shell/ShellWindow.h
)

# The pane headers live beside the sources and are listed here so AUTOMOC sees
# them and so an edit to one shows up as a change to the target in a build log.
# They are not installed and not on the public include path — see below.
set(waveshell_PRIVATE_HEADERS
    src/NavigationPane.h
    src/NavigationSectionsModel.h
    src/ConversationListPane.h
    src/ConversationListModel.h
    src/ConversationListDelegate.h
    src/ConversationRow.h
    src/ConversationPane.h
    src/ChecklistEditorDialog.h
    src/PrivateReplyDialog.h
    src/ConversationBody.h
    src/ParticipantIdentity.h
    src/ConversationComposer.h
    src/ParticipantBar.h
    src/PlaybackBar.h
)

# Only ShellWindow.h is public. The panes are reached through ShellWindow's
# accessors, so a consumer cannot construct one directly and skip the window's
# wiring — that wiring is the thing under test, and a two-pane window that called
# itself the shell would be a different program.


add_library(waveshell STATIC
    ${waveshell_PUBLIC_HEADERS}
    ${waveshell_PRIVATE_HEADERS}
    src/ShellWindow.cpp
    src/NavigationPane.cpp
    src/NavigationSectionsModel.cpp
    src/ConversationListPane.cpp
    src/ConversationListModel.cpp
    src/ConversationListDelegate.cpp
    src/ConversationRow.cpp
    src/ConversationPane.cpp
    src/ChecklistEditorDialog.cpp
    src/PrivateReplyDialog.cpp
    src/ConversationBody.cpp
    src/ConversationComposer.cpp
    src/ParticipantBar.cpp
    src/PlaybackBar.cpp
)
add_library(Wave::Shell ALIAS waveshell)

target_include_directories(waveshell
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${KDE_INSTALL_INCLUDEDIR}/Wave>
    PRIVATE
        # The pane headers, for the shell's own sources, and so `#include
        # "ShellWindow.h"` resolves. Not on the public path: see the note above
        # about why only ShellWindow.h is exported.
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/include/wave/shell
)

# Wave::Core for ConversationSource, Wave::Filter, Widgets for the panes. No
# Wave::Store, deliberately — see the target comment.
target_link_libraries(waveshell PUBLIC Wave::Core Qt6::Widgets KF6::I18n)
target_compile_features(waveshell PUBLIC cxx_std_20)
target_compile_definitions(waveshell PUBLIC
    WAVE_VERSION_STRING="${PROJECT_VERSION}"
    WAVE_BUILD_ID="${WAVE_BUILD_ID}"
)

# The dev identity has to reach the shell's own strings, and it is the shell that
# builds the window title. PUBLIC because tests link this target and assert on that
# title; without it the assertion would be testing a different binary from the one
# that ships.
if(WAVE_DEV_BUILD)
    target_compile_definitions(waveshell PUBLIC WAVE_DEV_BUILD)
endif()

set_target_properties(waveshell PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    AUTOMOC ON
)
