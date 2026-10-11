# The `wave` executable. Nothing but `main.cpp`.
#
# Everything the window needs lives in waveshell (Wave::Shell), so `tst_shell` and
# `tst_mainwindow` exercise the same window this binary runs rather than a
# hand-copied list of sources.

qt_add_executable(wave
    main.cpp
)

# Wave::Store is linked here and *only* here. `main.cpp` is where the stores are
# constructed and where the read side is wired to a `ConversationSource`, which is
# what lets `waveshell` refuse to link it: a pane that needed the store would not
# compile, which is a better diagnostic than a review catching it (ADR 0007).
#
# Wave::Wire arrives for the same reason and for the same rule: T-204 made the transport a
# choice rather than a constant, and the choice is construction policy. `waveshell` still links
# neither, so a pane that reached for a socket would not compile either.
target_link_libraries(wave
    PRIVATE
        Wave::Shell
        Wave::Store
        Wave::Wire
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Sql
        Qt6::Network
        Qt6::WebSockets
        KF6::CoreAddons
        KF6::I18n
        KF6::IconThemes
)

if(WAVE_ENABLE_COLLABTEXT_ADAPTER)
    target_link_libraries(wave PRIVATE Wave::CollabTextAdapter)
    target_compile_definitions(wave PRIVATE WAVE_ENABLE_COLLABTEXT_ADAPTER=1)
endif()
