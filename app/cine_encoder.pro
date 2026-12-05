#***********************************************************************
#
#                          C I N E   E N C O D E R
#                                JULY, 2020
#                            COPYRIGHT (C) 2020
#
# FILE: cine_encoder.pro
# LICENSE: GNU General Public License v3.0
#
#***********************************************************************

# QT
QT += core
QT += gui
QT += multimedia
QT += svg
greaterThan(QT_MAJOR_VERSION, 4): QT += widgets
CONFIG += c++11
CODECFORSRC = UTF-8

# GENERAL
TARGET = cine_encoder
TEMPLATE = app
VERSION = 3.5.5

# DIRS
CONFIG -= debug_and_release debug_and_release_target
DESTDIR =     $$PWD/../builddir
OBJECTS_DIR = $$PWD/../builddir/obj
MOC_DIR =     $$PWD/../builddir/moc
UI_DIR =      $$PWD/../builddir/ui
RCC_DIR =     $$PWD/../builddir/rcc

# DEFINES
#DEFINES += QT_DEPRECATED_X

# FILES
SOURCES += \
    fileiconprovider.cpp \
    popupmessage.cpp \
    report.cpp \
    widgets/qstreamview.cpp \
    widgets/qanimatedsvg.cpp \
    widgets/qdoublebutton.cpp \
    basedialog.cpp \
    encoder.cpp \
    encoderstream.cpp \
    ffmpegjob.cpp \
    ffmpegworker.cpp \
    helper.cpp \
    main.cpp \
    mainwindow.cpp \
    message.cpp \
    notification.cpp \
    preset.cpp \
    progress.cpp \
    settings.cpp \
    streamconverter.cpp

HEADERS += \
    fileiconprovider.h \
    popupmessage.h \
    report.h \
    widgets/qstreamview.h \
    widgets/qanimatedsvg.h \
    widgets/qdoublebutton.h \
    basedialog.h \
    constants.h \
    encoder.h \
    encoderstream.h \
    ffmpegworker.h \
    ffmpegjob.h \
    helper.h \
    mainwindow.h \
    message.h \
    notification.h \
    preset.h \
    progress.h \
    settings.h \
    streamconverter.h \
    tables.h

FORMS += \
    mainwindow.ui \
    message.ui \
    notification.ui \
    popupmessage.ui \
    preset.ui \
    progress.ui \
    report.ui \
    settings.ui \
    streamconverter.ui


contains(DEFINES, WM_CUSTOM) {
    SOURCES += \
        basewindow_cwm.cpp
    HEADERS += \
        basewindow_cwm.h
} else {
    unix:!macx {
        SOURCES += \
            platform_unix/basewindow.cpp \
            platform_unix/xutil.cpp

        HEADERS += \
            platform_unix/basewindow.h \
            platform_unix/xutil.h
    }
    win32 {
        SOURCES += \
            platform_win/basewindow.cpp

        HEADERS += \
            platform_win/basewindow.h
    }
}

win32 {
    RC_FILE = icon.rc
}

TRANSLATIONS += \
    $$PWD/resources/translation/translation_de.ts \
    $$PWD/resources/translation/translation_ru.ts \
    $$PWD/resources/translation/translation_zh.ts \
    $$PWD/resources/translation/translation_nl.ts

RESOURCES += \
    files.qrc


# LIBS
isEmpty(FFMPEG_ROOT): FFMPEG_ROOT = $$(FFMPEG_ROOT)
isEmpty(FFMPEG_ROOT):exists($$PWD/../builddir/nvenc-compat/install/lib/pkgconfig/libavcodec.pc) {
    FFMPEG_ROOT = $$clean_path($$PWD/../builddir/nvenc-compat/install)
}
unix {
    !isEmpty(FFMPEG_ROOT) {
        PKG_CONFIG = env PKG_CONFIG_PATH=$$shell_quote($$FFMPEG_ROOT/lib/pkgconfig:$$(PKG_CONFIG_PATH)) pkg-config
        QMAKE_RPATHDIR += $$FFMPEG_ROOT/lib
        message(Using FFmpeg from $$FFMPEG_ROOT)
    }
    CONFIG += link_pkgconfig
    PKGCONFIG += libavcodec libavformat libavutil libavfilter libswscale libswresample
}
win32 {
    # Point FFMPEG_ROOT to an FFmpeg 5.1+ shared development build.
    !isEmpty(FFMPEG_ROOT) {
        INCLUDEPATH += $$FFMPEG_ROOT/include
        LIBS += -L$$FFMPEG_ROOT/lib
    }
    LIBS += -lavcodec -lavformat -lavutil -lavfilter -lswscale -lswresample
}

unix:!macx {
    QT += x11extras
    CONFIG += link_pkgconfig
    PKGCONFIG += xext
    LIBS += -lX11 \
            -lmediainfo
}

win32 {
    LIBS += -luser32 \
            -ldwmapi
}

# INSTALLS
qnx: target.path = /tmp/bin
else: unix:!android {
    target.path = /usr/bin
}
!isEmpty(target.path): INSTALLS += target

# BIN     = $(DESTDIR)/usr/bin
# ICONS   = $(DESTDIR)/usr/share/icons/hicolor/64x64/apps
