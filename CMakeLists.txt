cmake_minimum_required(VERSION 3.24)
project(pureclone VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Qt6 REQUIRED COMPONENTS
    Core
    Gui
    Widgets
    OpenGL
    OpenGLWidgets
    Svg
    Network
    DBus
    Concurrent
)
find_package(ZLIB REQUIRED)
find_package(PkgConfig QUIET)

set(HAVE_WAYLAND_NATIVE OFF)
if(PkgConfig_FOUND)
    pkg_check_modules(WAYLAND_CLIENT QUIET wayland-client)
    if(WAYLAND_CLIENT_FOUND)
        set(HAVE_WAYLAND_NATIVE ON)
    endif()
endif()

add_library(pureclone_core STATIC
    src/core/Types.h
    src/core/SceneItem.h
    src/core/SceneItem.cpp
    src/core/UndoStack.h
    src/core/UndoStack.cpp
    src/core/Scene.h
    src/core/Scene.cpp
    src/core/LayoutEngine.h
    src/core/LayoutEngine.cpp
    src/core/MediaStore.h
    src/core/MediaStore.cpp
    src/core/BoardFormat.h
    src/core/BoardFormat.cpp
    src/core/PurImporter.h
    src/core/PurImporter.cpp
    src/core/Settings.h
    src/core/Settings.cpp
    src/theme/ThemeEngine.h
    src/theme/ThemeEngine.cpp
    src/render/Camera.h
    src/render/Camera.cpp
    src/render/TextureCache.h
    src/render/TextureCache.cpp
    src/render/GlRenderer.h
    src/render/GlRenderer.cpp
    src/ui/HudOverlay.h
    src/ui/HudOverlay.cpp
    src/ui/NoteEditorOverlay.h
    src/ui/NoteEditorOverlay.cpp
    src/ui/CommandPalette.h
    src/ui/CommandPalette.cpp
    src/ui/ContextMenu.h
    src/ui/ContextMenu.cpp
    src/ui/KeymapDialog.h
    src/ui/KeymapDialog.cpp
    src/ui/CanvasWidget.h
    src/ui/CanvasWidget.cpp
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
)

target_include_directories(pureclone_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(pureclone_core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::OpenGL
    Qt6::OpenGLWidgets
    Qt6::Svg
    Qt6::Network
    Qt6::DBus
    Qt6::Concurrent
    ZLIB::ZLIB
)

if(HAVE_WAYLAND_NATIVE)
    target_compile_definitions(pureclone_core PRIVATE PURECLONE_HAVE_WAYLAND_CLIENT=1)
    target_include_directories(pureclone_core PRIVATE ${WAYLAND_CLIENT_INCLUDE_DIRS})
    target_link_libraries(pureclone_core PRIVATE ${WAYLAND_CLIENT_LIBRARIES})
endif()

target_compile_options(pureclone_core PRIVATE
    -Wall -Wextra -Wno-unused-parameter
    $<$<CONFIG:Release>:-O3 -march=native>
)

add_executable(pureclone
    src/main.cpp
)
target_link_libraries(pureclone PRIVATE pureclone_core)

include(GNUInstallDirs)
install(TARGETS pureclone RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES packaging/pureclone.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES packaging/pureclone-mime.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/mime/packages)
install(FILES packaging/pureclone.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)

option(PURECLONE_BUILD_TESTS "Build PureClone unit and integration tests" ON)
if(PURECLONE_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 REQUIRED COMPONENTS Test)

    function(pureclone_add_test name source)
        add_executable(${name} ${source})
        target_link_libraries(${name} PRIVATE pureclone_core Qt6::Test)
        add_test(NAME ${name} COMMAND ${name})
        set_tests_properties(${name} PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        )
    endfunction()

    pureclone_add_test(test_scene_layout tests/test_scene_layout.cpp)
    pureclone_add_test(test_formats tests/test_formats.cpp)
    pureclone_add_test(test_theme_engine tests/test_theme_engine.cpp)
    pureclone_add_test(test_offscreen_render tests/test_offscreen_render.cpp)
endif()
