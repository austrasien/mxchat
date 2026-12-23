cmake_minimum_required(VERSION 3.21)
project(mxchat LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)
# The QR code the phone scans to connect.
find_package(PkgConfig REQUIRED)
pkg_check_modules(QRENCODE REQUIRED IMPORTED_TARGET libqrencode)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB mxchat_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM mxchat_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(mxchat_core STATIC ${mxchat_sources})
target_include_directories(mxchat_core PUBLIC src)
target_link_libraries(mxchat_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus
  PkgConfig::QRENCODE ${CMAKE_DL_LIBS})
target_compile_options(mxchat_core PUBLIC -Wall -Wextra)

add_executable(mxchat src/main.cpp src/resources.qrc)
target_link_libraries(mxchat PRIVATE mxchat_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(mxchat_tests tests/mxchat_tests.cpp src/resources.qrc)
target_link_libraries(mxchat_tests PRIVATE mxchat_core Qt6::Test)
add_test(NAME mxchat_tests COMMAND mxchat_tests)
set_tests_properties(mxchat_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS mxchat RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/mxchat.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/mxchat.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/mxchat)

# A window-less session on the real core, to check the app against the phone.
add_executable(mxchat-probe tools/probe.cpp)
target_link_libraries(mxchat-probe PRIVATE mxchat_core)
