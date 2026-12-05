cmake_minimum_required(VERSION 3.16)
project(cine_encoder VERSION 3.5.5 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_INCLUDE_CURRENT_DIR ON)

# Set up AUTOMOC and some sensible defaults for runtime execution
# When using Qt 6.3, you can replace the code block below with
# qt_standard_project_setup()
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
include(GNUInstallDirs)
set(CMAKE_AUTOUIC ON)

find_package(QT NAMES Qt5 REQUIRED COMPONENTS Core)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Gui Multimedia Svg)
find_package(Qt${QT_VERSION_MAJOR} OPTIONAL_COMPONENTS Widgets X11Extras)

find_package(PkgConfig REQUIRED)
set(_ffmpeg_default_root "$ENV{FFMPEG_ROOT}")
if(NOT _ffmpeg_default_root AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/builddir/nvenc-compat/install/lib/pkgconfig/libavcodec.pc")
    set(_ffmpeg_default_root "${CMAKE_CURRENT_SOURCE_DIR}/builddir/nvenc-compat/install")
endif()
set(FFMPEG_ROOT "${_ffmpeg_default_root}" CACHE PATH "Optional FFmpeg shared-library installation")
set(_ffmpeg_module FFMPEG)
if(FFMPEG_ROOT)
    set(ENV{PKG_CONFIG_PATH} "${FFMPEG_ROOT}/lib/pkgconfig:$ENV{PKG_CONFIG_PATH}")
    # Separate pkg-config caches when switching FFmpeg installations.
    string(MD5 _ffmpeg_root_key "${FFMPEG_ROOT}")
    set(_ffmpeg_module "FFMPEG_${_ffmpeg_root_key}")
    message(STATUS "Using FFmpeg from ${FFMPEG_ROOT}")
endif()
pkg_check_modules(${_ffmpeg_module} REQUIRED IMPORTED_TARGET
    libavcodec>=59.37 libavformat>=59.27 libavutil>=57.28
    libavfilter>=8.44 libswscale>=6.7 libswresample>=4.7)
add_library(cine_ffmpeg STATIC
    app/ffmpegworker.h app/ffmpegworker.cpp app/ffmpegjob.h app/ffmpegjob.cpp)
target_include_directories(cine_ffmpeg PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/app)
target_link_libraries(cine_ffmpeg PUBLIC Qt::Core Qt::Gui PkgConfig::${_ffmpeg_module})

add_executable(cine_encoder WIN32 MACOSX_BUNDLE
    app/basedialog.cpp app/basedialog.h
    app/constants.h
    app/encoder.cpp app/encoder.h
    app/encoderstream.cpp app/encoderstream.h
    app/fileiconprovider.cpp app/fileiconprovider.h
    app/helper.cpp app/helper.h
    app/main.cpp
    app/mainwindow.cpp app/mainwindow.h app/mainwindow.ui
    app/message.cpp app/message.h app/message.ui
    app/notification.cpp app/notification.h app/notification.ui
    app/popupmessage.cpp app/popupmessage.h app/popupmessage.ui
    app/preset.cpp app/preset.h app/preset.ui
    app/progress.cpp app/progress.h app/progress.ui
    app/report.cpp app/report.h app/report.ui
    app/settings.cpp app/settings.h app/settings.ui
    app/streamconverter.cpp app/streamconverter.h app/streamconverter.ui
    app/tables.h
    app/widgets/qanimatedsvg.cpp app/widgets/qanimatedsvg.h
    app/widgets/qdoublebutton.cpp app/widgets/qdoublebutton.h
    app/widgets/qstreamview.cpp app/widgets/qstreamview.h
    app/files.qrc
)
target_link_libraries(cine_encoder PRIVATE
    cine_ffmpeg
    Qt::Core
    Qt::Gui
    Qt::Multimedia
    Qt::Svg
)

target_include_directories(cine_encoder PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app)

if((QT_VERSION_MAJOR GREATER 4))
    target_link_libraries(cine_encoder PRIVATE
        Qt::Widgets
    )
endif()

if(DEFINES___contains___WM_CUSTOM)
    target_sources(cine_encoder PUBLIC
        app/basewindow_cwm.cpp app/basewindow_cwm.h
    )
endif()

if(UNIX AND NOT DEFINES___contains___WM_CUSTOM AND NOT MACOS)
    target_sources(cine_encoder PUBLIC
        app/platform_unix/basewindow.cpp app/platform_unix/basewindow.h
        app/platform_unix/xutil.cpp app/platform_unix/xutil.h
    )
endif()

if(WIN32 AND NOT DEFINES___contains___WM_CUSTOM)
    target_sources(cine_encoder PUBLIC
        platform_win/basewindow.cpp platform_win/basewindow.h
    )
endif()

if(WIN32)
    target_link_libraries(cine_encoder PRIVATE
        dwmapi
        user32
    )
endif()

if(UNIX AND NOT MACOS)
    target_link_libraries(cine_encoder PRIVATE
        Qt::X11Extras
        X11
        Xext
        mediainfo
    )
endif()

install(TARGETS cine_encoder
    BUNDLE DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

include(CTest)
if(BUILD_TESTING)
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Test)
    add_executable(ffmpeg_integration_tests tests/ffmpeg_integration.cpp
        app/encoder.cpp app/encoder.h app/encoderstream.cpp app/encoderstream.h app/tables.h)
    target_link_libraries(ffmpeg_integration_tests PRIVATE cine_ffmpeg Qt::Test)
    add_test(NAME ffmpeg_integration COMMAND ffmpeg_integration_tests)
    set_tests_properties(ffmpeg_integration PROPERTIES TIMEOUT 120)
endif()

# Consider using qt_generate_deploy_app_script() for app deployment if
# the project can use Qt 6.3. In that case rerun qmake2cmake with
# --min-qt-version=6.3.
