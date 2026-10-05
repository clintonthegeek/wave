# The `wave` executable. Nothing but `main.cpp`.
#
# Everything the window needs lives in waveshell (Wave::Shell), so `tst_shell` and
# `tst_mainwindow` exercise the same window this binary runs rather than a
# hand-copied list of sources.

qt_add_executable(wave
    main.cpp
)

target_link_libraries(wave
    PRIVATE
        Wave::Shell
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Network
        KF6::CoreAddons
        KF6::I18n
        KF6::IconThemes
)
