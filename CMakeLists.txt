cmake_minimum_required(VERSION 3.21)
project(dc-7zip VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(ENABLE_QT6_DIALOG "Use Qt6 Widgets for native ConfigurePacker dialog" ON)
option(BUILD_TESTS "Build standalone WCX test suite" ON)

set(DC7ZIP_HAVE_QT6 OFF)
if(ENABLE_QT6_DIALOG)
    find_package(Qt6 QUIET COMPONENTS Widgets)
    if(Qt6_FOUND)
        set(DC7ZIP_HAVE_QT6 ON)
        message(STATUS "Qt6 Widgets found: native ConfigurePacker dialog enabled")
    else()
        message(STATUS "Qt6 Widgets not found: falling back to Double Commander Dialog API")
    endif()
endif()

add_library(dc7zip MODULE
    src/wcxplugin.h
    src/SevenZipAbi.h
    src/UtfUtils.h
    src/UtfUtils.cpp
    src/Settings.h
    src/Settings.cpp
    src/PasswordCache.h
    src/PasswordCache.cpp
    src/SevenZipLibrary.h
    src/SevenZipLibrary.cpp
    src/SevenZipStreams.h
    src/SevenZipStreams.cpp
    src/ArchiveSession.h
    src/ArchiveSession.cpp
    src/PackEngine.h
    src/PackEngine.cpp
    src/ConfigDialog.h
    src/ConfigDialog.cpp
    src/wcx_entry.cpp
)

set_target_properties(dc7zip PROPERTIES
    PREFIX ""
    OUTPUT_NAME "dc7zip"
    SUFFIX ".wcx"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

target_compile_options(dc7zip PRIVATE -Wall -Wextra -Wpedantic)
target_link_options(dc7zip PRIVATE "-Wl,-z,nodelete")
target_link_libraries(dc7zip PRIVATE ${CMAKE_DL_LIBS} pthread)

if(DC7ZIP_HAVE_QT6)
    target_compile_definitions(dc7zip PRIVATE DC7ZIP_HAVE_QT6=1)
    target_link_libraries(dc7zip PRIVATE Qt6::Widgets)
endif()

if(BUILD_TESTS)
    enable_testing()
    add_executable(dc7zip_test tools/dc7zip_test.cpp)
    target_include_directories(dc7zip_test PRIVATE src)
    target_compile_options(dc7zip_test PRIVATE -Wall -Wextra -Wpedantic)
    target_link_libraries(dc7zip_test PRIVATE ${CMAKE_DL_LIBS} pthread)
    add_test(NAME dc7zip_wcx_suite COMMAND dc7zip_test $<TARGET_FILE:dc7zip>)
endif()

install(TARGETS dc7zip
    LIBRARY DESTINATION "$ENV{HOME}/.local/lib/doublecmd/wcx"
)
