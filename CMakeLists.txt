cmake_minimum_required(VERSION 3.21)
project(fide VERSION 2.2.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# 6.8 is the first release with QStyleHints::setColorScheme.
find_package(Qt6 6.8 REQUIRED COMPONENTS Network Widgets Svg)
qt_standard_project_setup()

qt_add_library(fidecore STATIC
  src/aboutdialog.cpp src/aboutdialog.h
  src/accounts.cpp src/accounts.h
  src/acpclient.cpp src/acpclient.h
  src/agents.cpp src/agents.h
  src/backups.cpp src/backups.h
  src/browsermodule.cpp src/browsermodule.h
  src/chatpanel.cpp src/chatpanel.h
  src/clonedialog.cpp src/clonedialog.h
  src/codeeditor.cpp src/codeeditor.h
  src/dapclient.cpp src/dapclient.h
  src/debugger.cpp src/debugger.h
  src/debugpanel.cpp src/debugpanel.h
  src/devices.cpp src/devices.h
  src/diffview.cpp src/diffview.h
  src/editing.cpp src/editing.h
  src/editorconfig.cpp src/editorconfig.h
  src/emulatorclient.cpp src/emulatorclient.h
  src/emulatorpanel.cpp src/emulatorpanel.h
  src/filetree.cpp src/filetree.h
  src/findbar.cpp src/findbar.h
  src/flatstyle.cpp src/flatstyle.h
  src/gitpanel.cpp src/gitpanel.h
  src/highlighter.cpp src/highlighter.h
  src/historyview.cpp src/historyview.h
  src/icons.cpp src/icons.h
  src/imageview.cpp src/imageview.h
  src/intellisense.cpp src/intellisense.h
  src/languages.cpp src/languages.h
  src/linediff.cpp src/linediff.h
  src/commitlist.cpp src/commitlist.h
  src/forge.cpp src/forge.h
  src/listrows.cpp src/listrows.h
  src/lspclient.cpp src/lspclient.h
  src/macstyle.cpp src/macstyle.h
  src/mainwindow.cpp src/mainwindow.h
  src/managedservers.cpp src/managedservers.h
  src/markdown.cpp src/markdown.h
  src/newprojectdialog.cpp src/newprojectdialog.h
  src/outline.cpp src/outline.h
  src/outputview.cpp src/outputview.h
  src/passwordstore.cpp src/passwordstore.h
  src/plugins.cpp src/plugins.h
  src/pluginsdialog.cpp src/pluginsdialog.h
  src/popuplist.cpp src/popuplist.h
  src/preferencesdialog.cpp src/preferencesdialog.h
  src/processrunner.cpp src/processrunner.h
  src/project.cpp src/project.h
  src/projectfiles.cpp src/projectfiles.h
  src/publishdialog.cpp src/publishdialog.h
  src/quickopen.cpp src/quickopen.h
  src/releasenotes.cpp src/releasenotes.h
  src/runcontroller.cpp src/runcontroller.h
  src/searchpanel.cpp src/searchpanel.h
  src/settings.cpp src/settings.h
  src/shortcuts.cpp src/shortcuts.h
  src/sidepanel.cpp src/sidepanel.h
  src/signindialog.cpp src/signindialog.h
  src/snippets.cpp src/snippets.h
  src/pseudoterminal.h
  src/terminalpanel.cpp src/terminalpanel.h
  src/terminalscreen.cpp src/terminalscreen.h
  src/terminalview.cpp src/terminalview.h
  src/testfinder.cpp src/testfinder.h
  src/textfile.cpp src/textfile.h
  src/textsearch.cpp src/textsearch.h
  src/tools.cpp src/tools.h
  src/updates.cpp src/updates.h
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
# For the password store of the system.
if(WIN32)
  target_link_libraries(fidecore PUBLIC advapi32)
elseif(APPLE)
  target_link_libraries(fidecore PUBLIC "-framework Security" "-framework CoreFoundation")
else()
  find_package(Qt6 6.8 REQUIRED COMPONENTS DBus)
  target_link_libraries(fidecore PUBLIC Qt6::DBus)
endif()
# The official plugins are part of the program, so installing one needs no network.
file(GLOB FIDE_PLUGINS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS plugins/*.json)
qt_add_resources(fidecore "plugins" PREFIX "/" FILES ${FIDE_PLUGINS})
# Shown after an update.
qt_add_resources(fidecore "notes" PREFIX "/" FILES CHANGELOG.md)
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
target_compile_definitions(fide PRIVATE FIDE_VERSION="${PROJECT_VERSION}")
qt_add_resources(fide "assets" PREFIX "/" BASE assets FILES assets/fide.svg)
if(WIN32)
  enable_language(RC)
  configure_file(packaging/fide.rc.in fide.rc @ONLY)
  target_sources(fide PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/fide.rc)
endif()
if(APPLE)
  target_sources(fide PRIVATE packaging/fide.icns)
  set_source_files_properties(packaging/fide.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  set_target_properties(fide PROPERTIES
    MACOSX_BUNDLE_BUNDLE_NAME Fide
    MACOSX_BUNDLE_GUI_IDENTIFIER io.github.nahnah.Fide
    MACOSX_BUNDLE_ICON_FILE fide.icns
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION})
endif()

include(GNUInstallDirs)
# Where the program looks for the browser module, seen from its own folder.
target_compile_definitions(fidecore PRIVATE FIDE_MODULES="../${CMAKE_INSTALL_LIBDIR}/fide")
install(TARGETS fide
  BUNDLE DESTINATION . COMPONENT app
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT app)
if(MSVC)
  # The C++ runtime goes next to the program, so its own installer is not needed.
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION ${CMAKE_INSTALL_BINDIR})
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_COMPONENT app)
  include(InstallRequiredSystemLibraries)
elseif(UNIX AND NOT APPLE)
  string(TIMESTAMP FIDE_RELEASE_DATE "%Y-%m-%d" UTC)
  configure_file(packaging/io.github.nahnah.Fide.metainfo.xml.in io.github.nahnah.Fide.metainfo.xml @ONLY)
  install(FILES packaging/io.github.nahnah.Fide.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications COMPONENT app)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/io.github.nahnah.Fide.metainfo.xml
    DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo COMPONENT app)
  install(FILES assets/fide.svg RENAME io.github.nahnah.Fide.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps COMPONENT app)
  if(EXISTS /etc/debian_version)
    install(FILES LICENSE RENAME copyright DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/fide COMPONENT app)
  else()
    install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/fide COMPONENT app)
  endif()
endif()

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
    install(TARGETS fide_browser LIBRARY DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT browser)
  else()
    install(TARGETS fide_browser LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/fide COMPONENT browser)
  endif()
else()
  message(STATUS "Qt WebEngine was not found, so Fide will open web pages in the system's browser")
endif()

option(FIDE_BUILD_TESTS "Build the tests" ON)
if(FIDE_BUILD_TESTS)
  find_package(Qt6 6.8 REQUIRED COMPONENTS Test)
  enable_testing()
  foreach(name tests features)
    qt_add_executable(fide_${name} tests/${name}.cpp)
    target_link_libraries(fide_${name} PRIVATE fidecore Qt6::Test)
    set(output)
    if(WIN32) # where nothing is shown of what a program without a console prints
      set(output -o ${name}.txt,txt)
    endif()
    add_test(NAME fide_${name} COMMAND fide_${name} ${output})
    set_tests_properties(fide_${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
  endforeach()
endif()

# `cpack -G DEB` or `cpack -G RPM` in the build folder makes the Linux packages: fide and,
# because Qt WebEngine is large, fide-browser on its own.
set(CPACK_PACKAGE_NAME fide)
set(CPACK_PACKAGE_VENDOR nahnah)
set(CPACK_PACKAGE_CONTACT "nahnah (https://github.com/Nandanrmenon/fide)")
set(CPACK_PACKAGE_HOMEPAGE_URL https://fide.blatfiron.com)
set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
set(CPACK_STRIP_FILES ON)
set(CPACK_COMPONENTS_ALL app)
if(FIDE_BROWSER)
  list(APPEND CPACK_COMPONENTS_ALL browser)
endif()
set(CPACK_COMPONENTS_GROUPING IGNORE)
set(CPACK_COMPONENT_APP_DESCRIPTION "Simple code editor that grows with plugins
A small IDE with a file tree, search, Git, a terminal and your own run
commands. Plugins add languages and frameworks such as Flutter, React,
Python, Rust and Go.")
set(CPACK_COMPONENT_BROWSER_DESCRIPTION "Built-in browser for Fide
Shows web apps and Flutter DevTools inside Fide, with Qt WebEngine.")

set(CPACK_DEB_COMPONENT_INSTALL ON)
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION devel)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_APP_PACKAGE_NAME fide)
set(CPACK_DEBIAN_APP_PACKAGE_DEPENDS qt6-svg-plugins)
set(CPACK_DEBIAN_APP_PACKAGE_RECOMMENDS "git, qt6-image-formats-plugins, qt6-wayland")
set(CPACK_DEBIAN_APP_PACKAGE_SUGGESTS fide-browser)
set(CPACK_DEBIAN_BROWSER_PACKAGE_NAME fide-browser)
set(CPACK_DEBIAN_BROWSER_PACKAGE_DEPENDS "fide (= ${PROJECT_VERSION})")

set(CPACK_RPM_COMPONENT_INSTALL ON)
set(CPACK_RPM_MAIN_COMPONENT app)
set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_PACKAGE_LICENSE GPL-3.0-only)
set(CPACK_RPM_APP_PACKAGE_SUMMARY "Simple code editor that grows with plugins")
set(CPACK_RPM_APP_PACKAGE_RECOMMENDS "git-core, qt6-qtimageformats")
set(CPACK_RPM_APP_PACKAGE_SUGGESTS fide-browser)
set(CPACK_RPM_BROWSER_PACKAGE_NAME fide-browser)
set(CPACK_RPM_BROWSER_PACKAGE_SUMMARY "Built-in browser for Fide")
set(CPACK_RPM_BROWSER_PACKAGE_REQUIRES "fide = ${PROJECT_VERSION}")
# Folders that belong to other packages.
foreach(folder applications metainfo licenses icons icons/hicolor icons/hicolor/scalable icons/hicolor/scalable/apps)
  list(APPEND CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION /usr/share/${folder})
endforeach()
include(CPack)
