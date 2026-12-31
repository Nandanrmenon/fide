cmake_minimum_required(VERSION 3.21)
project(fide VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# 6.8 is the first release with QStyleHints::setColorScheme.
find_package(Qt6 6.8 REQUIRED COMPONENTS Network Widgets Svg)
qt_standard_project_setup()

qt_add_library(fidecore STATIC
  src/browsermodule.cpp src/browsermodule.h
  src/codeeditor.cpp src/codeeditor.h
  src/devices.cpp src/devices.h
  src/diffview.cpp src/diffview.h
  src/emulatorclient.cpp src/emulatorclient.h
  src/emulatorpanel.cpp src/emulatorpanel.h
  src/filetree.cpp src/filetree.h
  src/findbar.cpp src/findbar.h
  src/gitpanel.cpp src/gitpanel.h
  src/highlighter.cpp src/highlighter.h
  src/icons.cpp src/icons.h
  src/intellisense.cpp src/intellisense.h
  src/languages.cpp src/languages.h
  src/lspclient.cpp src/lspclient.h
  src/mainwindow.cpp src/mainwindow.h
  src/managedservers.cpp src/managedservers.h
  src/newprojectdialog.cpp src/newprojectdialog.h
  src/outputview.cpp src/outputview.h
  src/plugins.cpp src/plugins.h
  src/pluginsdialog.cpp src/pluginsdialog.h
  src/popuplist.cpp src/popuplist.h
  src/preferencesdialog.cpp src/preferencesdialog.h
  src/processrunner.cpp src/processrunner.h
  src/project.cpp src/project.h
  src/projectfiles.cpp src/projectfiles.h
  src/quickopen.cpp src/quickopen.h
  src/runcontroller.cpp src/runcontroller.h
  src/searchpanel.cpp src/searchpanel.h
  src/settings.cpp src/settings.h
  src/sidepanel.cpp src/sidepanel.h
  src/pseudoterminal.h
  src/terminalpanel.cpp src/terminalpanel.h
  src/terminalscreen.cpp src/terminalscreen.h
  src/terminalview.cpp src/terminalview.h
  src/textfile.cpp src/textfile.h
  src/textsearch.cpp src/textsearch.h
  src/tools.cpp src/tools.h
  src/welcomewindow.cpp src/welcomewindow.h
)
if(WIN32)
  target_sources(fidecore PRIVATE src/ptywindows.cpp)
else()
  target_sources(fidecore PRIVATE src/ptyunix.cpp)
endif()
if(UNIX AND NOT APPLE)
  target_link_libraries(fidecore PUBLIC util) # openpty, with older C libraries
endif()
# The official plugins are part of the program, so installing one needs no network.
file(GLOB FIDE_PLUGINS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS plugins/*.json)
qt_add_resources(fidecore "plugins" PREFIX "/" FILES ${FIDE_PLUGINS})
target_include_directories(fidecore PUBLIC src)
target_compile_definitions(fidecore PUBLIC QT_NO_CAST_FROM_BYTEARRAY)
target_link_libraries(fidecore PUBLIC Qt6::Network Qt6::Widgets Qt6::Svg)
if(MSVC)
  target_compile_options(fidecore PRIVATE /W4)
else()
  target_compile_options(fidecore PRIVATE -Wall -Wextra)
endif()

qt_add_executable(fide WIN32 MACOSX_BUNDLE src/main.cpp)
target_link_libraries(fide PRIVATE fidecore)
qt_add_resources(fide "assets" PREFIX "/" BASE ../assets FILES ../assets/fide.svg)

include(GNUInstallDirs)
install(TARGETS fide
  BUNDLE DESTINATION .
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# The built-in browser is optional, both here and for the user.
find_package(Qt6 6.8 QUIET OPTIONAL_COMPONENTS WebEngineWidgets)
option(FIDE_BROWSER "Build the browser module" ${Qt6WebEngineWidgets_FOUND})
if(FIDE_BROWSER)
  find_package(Qt6 6.8 REQUIRED COMPONENTS WebEngineWidgets)
  qt_add_plugin(fide_browser SHARED browser/browserview.cpp browser/browserview.h
    src/icons.cpp src/icons.h)
  target_include_directories(fide_browser PRIVATE src browser)
  target_link_libraries(fide_browser PRIVATE Qt6::WebEngineWidgets)
  if(WIN32) # a module counts as a library there too
    install(TARGETS fide_browser LIBRARY DESTINATION ${CMAKE_INSTALL_BINDIR})
  else()
    install(TARGETS fide_browser LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/fide)
  endif()
else()
  message(STATUS "Qt WebEngine was not found, so Fide will open web pages in the system's browser")
endif()

option(FIDE_BUILD_TESTS "Build the tests" ON)
if(FIDE_BUILD_TESTS)
  find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
  enable_testing()
  qt_add_executable(fide_tests tests/tests.cpp)
  target_link_libraries(fide_tests PRIVATE fidecore Qt6::Test)
  add_test(NAME fide_tests COMMAND fide_tests)
  set_tests_properties(fide_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
