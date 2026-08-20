QT       += core gui widgets

greaterThan(QT_MAJOR_VERSION, 4): QT += widgets

CONFIG += c++11
CONFIG += utf8_source

TARGET = EncoderUI
TEMPLATE = app

INCLUDEPATH += \
    $$PWD/Widget/include \
    $$PWD/data/include \
    $$PWD/ThirdParty/HCNetSDK/include

# OpenCV 4.10.0 (project-local ThirdParty)
isEmpty(OPENCV_DIR): OPENCV_DIR = $$PWD/ThirdParty/OpenCV
isEmpty(OPENCV_WORLD_VERSION): OPENCV_WORLD_VERSION = 4100
INCLUDEPATH += $$OPENCV_DIR/include
LIBS += -L$$OPENCV_DIR/x64/vc16/lib
CONFIG(debug, debug|release) {
    LIBS += -lopencv_world$${OPENCV_WORLD_VERSION}d
} else {
    LIBS += -lopencv_world$${OPENCV_WORLD_VERSION}
}

LIBS += -L$$PWD/ThirdParty/HCNetSDK/lib -lHCNetSDK -lHCCore -lPlayCtrl

SOURCES += \
    main.cpp \
    Widget/src/mainwindow.cpp \
    Widget/src/videopanel.cpp \
    data/src/hikencoderclient.cpp \
    data/src/hikencoderclientold.cpp \
    data/src/streamdecodechannel.cpp

HEADERS += \
    Widget/include/mainwindow.h \
    Widget/include/videopanel.h \
    data/include/iencoderclient.h \
    data/include/hikencoderclient.h \
    data/include/hikencoderclientold.h \
    data/include/streamdecodechannel.h

msvc {
    QMAKE_CXXFLAGS += /utf-8
}