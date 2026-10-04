qt_add_executable(wave
    main.cpp
    MainWindow.cpp
    MainWindow.h
)

# How the Corbomite precedent passes the dev identity into C++: one option at
# the top of the tree, one compile definition here, and the #ifdef lives next to
# the strings it changes.
if(WAVE_DEV_BUILD)
    target_compile_definitions(wave PRIVATE WAVE_DEV_BUILD)
endif()

target_link_libraries(wave
    PRIVATE
        Wave::Core
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Sql
        Qt6::Network
        KF6::CoreAddons
        KF6::I18n
        KF6::IconThemes
)

target_compile_definitions(wave PRIVATE WAVE_VERSION_STRING="${PROJECT_VERSION}")
