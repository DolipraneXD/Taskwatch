cmake_minimum_required(VERSION 3.22)

# The version is shared with the Windows app.
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/../src/version.h version_text)
foreach(part MAJOR MINOR PATCH)
    string(REGEX MATCH "TW_VERSION_${part}[ \t]+([0-9]+)" _ "${version_text}")
    set(TW_${part} ${CMAKE_MATCH_1})
endforeach()

project(Taskwatch VERSION ${TW_MAJOR}.${TW_MINOR}.${TW_PATCH} LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
option(TW_COVERAGE "Build with coverage counters" OFF)

# 6.4 is what Ubuntu 24.04 ships.
find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets DBus Concurrent OpenGL Svg Test)
add_compile_options(-Wall -Wextra)
if(TW_COVERAGE)
    add_compile_options(--coverage -O0)
    add_link_options(--coverage)
endif()

file(GLOB core_sources CONFIGURE_DEPENDS core/*.cpp core/*.h)
add_library(twcore STATIC ${core_sources})
target_include_directories(twcore PUBLIC core)
target_compile_definitions(twcore PUBLIC TW_VERSION="${PROJECT_VERSION}")
target_link_libraries(twcore PUBLIC Qt6::Core Qt6::DBus Qt6::Concurrent)

file(GLOB gui_sources CONFIGURE_DEPENDS gui/*.cpp gui/*.h)
list(FILTER gui_sources EXCLUDE REGEX "gui/main\\.cpp$")
add_library(twgui STATIC ${gui_sources})
target_include_directories(twgui PUBLIC gui)
target_link_libraries(twgui PUBLIC twcore Qt6::Widgets PRIVATE Qt6::OpenGL Qt6::Svg)
qt_add_resources(twgui icons PREFIX "/" FILES icons/check.svg icons/down.svg icons/up.svg)

add_executable(taskwatch gui/main.cpp)
target_link_libraries(taskwatch PRIVATE twgui)

include(GNUInstallDirs)
install(TARGETS taskwatch RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES data/taskwatch.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/taskwatch.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)

enable_testing()
add_subdirectory(tests)
