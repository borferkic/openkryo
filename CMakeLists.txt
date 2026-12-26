cmake_minimum_required(VERSION 3.21)
project(openkryo VERSION 1.5.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 Widgets Svg Test)
if(WIN32)
  # Windows talks to the board's COM port through Qt Serial Port.
  find_package(Qt6 REQUIRED COMPONENTS SerialPort)
else()
  find_package(Qt6 REQUIRED COMPONENTS DBus)
endif()

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB openkryo_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM openkryo_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(openkryo_core STATIC ${openkryo_sources})
target_include_directories(openkryo_core PUBLIC src)
target_link_libraries(openkryo_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Widgets Qt6::Svg)
if(WIN32)
  target_link_libraries(openkryo_core PUBLIC Qt6::SerialPort)
else()
  target_link_libraries(openkryo_core PUBLIC Qt6::DBus)
endif()
if(MSVC)
  target_compile_options(openkryo_core PUBLIC /W4 /utf-8)
else()
  target_compile_options(openkryo_core PUBLIC -Wall -Wextra)
endif()

add_executable(openkryo src/main.cpp src/resources.qrc)
target_link_libraries(openkryo PRIVATE openkryo_core)
if(WIN32)
  # No console window behind the app, and its icon in Explorer and the taskbar.
  set_target_properties(openkryo PROPERTIES WIN32_EXECUTABLE ON)
  enable_language(RC)
  target_sources(openkryo PRIVATE packaging/windows/openkryo.rc)
  # The service that reads the processor's temperature: no Qt, nothing to find beside it.
  add_executable(openkryo-sensor sensor/openkryo-sensor.cpp)
  set_target_properties(openkryo-sensor PROPERTIES AUTOMOC OFF AUTORCC OFF)
  target_link_libraries(openkryo-sensor PRIVATE advapi32)
  if(MINGW)
    target_link_options(openkryo-sensor PRIVATE -static)
  endif()
endif()

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(openkryo_tests tests/openkryo_tests.cpp src/resources.qrc)
target_link_libraries(openkryo_tests PRIVATE openkryo_core Qt6::Test)
add_test(NAME openkryo_tests COMMAND openkryo_tests)
set_tests_properties(openkryo_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
if(WIN32)
  # `cmake --install build --prefix <dir>` then windeployqt copies Qt next to the exe.
  install(TARGETS openkryo RUNTIME DESTINATION .)
  install(FILES LICENSE DESTINATION .)
  return()
endif()
include(GNUInstallDirs)
install(TARGETS openkryo RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/openkryo.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/openkryo.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
# The unit names the installed binary, so it is written at install time, when the
# prefix (~/.local for a local try, /usr for a package) is known.
install(CODE "
  file(READ \"${CMAKE_SOURCE_DIR}/share/openkryo-daemon.service.in\" unit)
  string(REPLACE \"@BINDIR@\" \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}\" unit \"\${unit}\")
  set(target \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_DATADIR}/systemd/user\")
  file(MAKE_DIRECTORY \"\${target}\")
  file(WRITE \"\${target}/openkryo-daemon.service\" \"\${unit}\")
  message(STATUS \"Installing: \${target}/openkryo-daemon.service\")
")
install(FILES share/70-openkryo.rules DESTINATION lib/udev/rules.d)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/openkryo)
