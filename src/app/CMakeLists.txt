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
target_link_libraries(wave
    PRIVATE
        Wave::Shell
        Wave::Store
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Sql
        Qt6::Network
        KF6::CoreAddons
        KF6::I18n
        KF6::IconThemes
)
