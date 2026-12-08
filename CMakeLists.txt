cmake_minimum_required(VERSION 3.16)

project(BareVM VERSION 26.12.1 LANGUAGES C CXX)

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
