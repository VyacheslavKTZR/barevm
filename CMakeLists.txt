cmake_minimum_required(VERSION 3.16)

# CMake requires a purely numeric VERSION, so the human-readable release string
# (which contains the "-rc" suffix) is kept separately and passed to the code.
project(BareVM VERSION 26.12.0 LANGUAGES C CXX)

set(BAREVM_VERSION_STRING "26.12-rc2")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Network Svg)

set(BAREVM_SOURCES
    src/main.cpp
    src/about.h
    src/about.cpp
    src/vmconfig.h
    src/vmconfig.cpp
    src/vmcatalog.h
    src/vmcatalog.cpp
    src/qemurunner.h
    src/qemurunner.cpp
    src/icons.h
    src/icons.cpp
    src/vmlistwidget.h
    src/vmlistwidget.cpp
    src/detailspane.h
    src/detailspane.cpp
    src/previewwidget.h
    src/previewwidget.cpp
    src/createdialog.h
    src/createdialog.cpp
    src/settingsdialog.h
    src/settingsdialog.cpp
    src/vncview.h
    src/vncview.cpp
    src/vmwindow.h
    src/vmwindow.cpp
    src/mainwindow.h
    src/mainwindow.cpp
    resources.qrc
)

qt_add_executable(BareVM ${BAREVM_SOURCES})

target_link_libraries(BareVM PRIVATE Qt6::Widgets Qt6::Network Qt6::Svg)

# Human-readable version reported by the application and the About dialog.
target_compile_definitions(BareVM PRIVATE
    BAREVM_VERSION_STRING="${BAREVM_VERSION_STRING}")

# xcb is used (Linux/X11) to confine the pointer to the machine screen while the
# input is grabbed. Optional: without it the app still builds and falls back to
# pointer warping.
if(UNIX AND NOT APPLE)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(XCB QUIET xcb)
    endif()
    if(XCB_FOUND)
        target_include_directories(BareVM PRIVATE ${XCB_INCLUDE_DIRS})
        target_compile_options(BareVM PRIVATE ${XCB_CFLAGS_OTHER})
        target_link_libraries(BareVM PRIVATE ${XCB_LIBRARIES})
        target_compile_definitions(BareVM PRIVATE BAREVM_HAVE_XCB=1)
    else()
        find_library(XCB_LIBRARY xcb)
        if(XCB_LIBRARY)
            target_link_libraries(BareVM PRIVATE ${XCB_LIBRARY})
            target_compile_definitions(BareVM PRIVATE BAREVM_HAVE_XCB=1)
        endif()
    endif()
endif()

if(WIN32)
    # GUI application: no console window. qt_add_executable pulls in the Qt
    # entry point, and windeployqt (run after building) copies the Qt DLLs
    # and platform plugins next to the executable.
    set_target_properties(BareVM PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

if(APPLE)
    set_target_properties(BareVM PROPERTIES MACOSX_BUNDLE TRUE)
endif()

if(MSVC)
    # The sources contain UTF-8 string literals (icons, arrows, Cyrillic).
    target_compile_options(BareVM PRIVATE /utf-8)
endif()

install(TARGETS BareVM BUNDLE DESTINATION . RUNTIME DESTINATION bin)
