cmake_minimum_required(VERSION 3.21)
project(oriel LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# WebEngineQuick is the Chromium this app puts WhatsApp Web in. It is linked
# into the app only: the tests drive the window with the web view switched
# off, so a test run needs no network, no Chromium, and no display.
find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus WebEngineQuick WebEngineCore Widgets Test)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB oriel_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM oriel_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(oriel_core STATIC ${oriel_sources})
target_include_directories(oriel_core PUBLIC src)
target_link_libraries(oriel_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus)
target_compile_options(oriel_core PUBLIC -Wall -Wextra)

# notificationicons talks to QWebEngineNotification's icon(), and screenshare
# to the desktop-media request's models; neither is callable from QML alone, so
# they live beside main.cpp and out of the WebEngine-free core.
add_executable(oriel
  src/main.cpp
  src/app/notificationicons.cpp
  src/app/notificationicons.h
  src/app/screenshare.cpp
  src/app/screenshare.h
  src/resources.qrc)
target_link_libraries(oriel PRIVATE oriel_core Qt6::WebEngineQuick Qt6::WebEngineCore Qt6::Widgets)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(oriel_tests tests/oriel_tests.cpp src/resources.qrc)
target_link_libraries(oriel_tests PRIVATE oriel_core Qt6::Test)
add_test(NAME oriel_tests COMMAND oriel_tests)
set_tests_properties(oriel_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS oriel RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/oriel.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/oriel.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
# AppStream looks the icon up by the component id.
install(FILES share/oriel.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps RENAME io.github.code_sharad.Oriel.svg)
install(FILES share/io.github.code_sharad.Oriel.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(FILES share/hypr/oriel.lua DESTINATION ${CMAKE_INSTALL_DATADIR}/oriel)
install(DIRECTORY share/browser-extension DESTINATION ${CMAKE_INSTALL_DATADIR}/oriel)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/oriel)
