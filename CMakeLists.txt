cmake_minimum_required(VERSION 3.25)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)
project(gfx-editor VERSION 1.0.0 LANGUAGES CXX DESCRIPTION "LEGO Universe GFX user interface editor")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

include(FetchContent)
FetchContent_Declare(lu_assets
    GIT_REPOSITORY https://github.com/LU-Rebuilt/lu-assets.git
    GIT_TAG main
)
FetchContent_MakeAvailable(lu_assets)

find_package(Qt6 REQUIRED COMPONENTS Widgets)

FetchContent_Declare(tool_common
    GIT_REPOSITORY https://github.com/LU-Rebuilt/tool-common.git
    GIT_TAG main
)
FetchContent_MakeAvailable(tool_common)

add_executable(gfx_editor
    src/main.cpp
    src/main_window.cpp src/main_window.h
    src/document.cpp src/document.h
    src/movie_view.cpp src/movie_view.h
    src/sample_game.cpp src/sample_game.h src/sample_game.qrc
    src/code_view.cpp src/code_view.h
)
target_link_libraries(gfx_editor PRIVATE qt_common lu_assets Qt6::Widgets)
target_include_directories(gfx_editor PRIVATE src)

# Tests (off where this is a dependency)
if(PROJECT_IS_TOP_LEVEL)
    enable_testing()
    add_executable(gfx_editor_tests
        tests/gfx_editor_tests.cpp
        src/main_window.cpp src/main_window.h
        src/document.cpp src/document.h
    src/movie_view.cpp src/movie_view.h
    src/sample_game.cpp src/sample_game.h src/sample_game.qrc
    src/code_view.cpp src/code_view.h
    )
    target_link_libraries(gfx_editor_tests PRIVATE lu_assets Qt6::Widgets)
    target_include_directories(gfx_editor_tests PRIVATE src)
    add_test(NAME gfx_editor_tests COMMAND gfx_editor_tests)
endif()
