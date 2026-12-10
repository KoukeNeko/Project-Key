# The Fcitx5 input method: an addon that drives the shared engine
# (core/engine) and shows its candidates in its own window (Sources/Panel.cpp), on
# X11 or as a Wayland input method popup, and the settings windows (Settings/).
# build.sh fetches McBopomofo (MIT) into build/mcbopomofo and points MCBOPOMOFO here.
cmake_minimum_required(VERSION 3.16)
project(fcitx5-projectkey VERSION 0.16.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(Fcitx5Core REQUIRED)
find_package(Fcitx5Utils REQUIRED)
find_package(Fcitx5ModuleDBus REQUIRED)
find_package(Fcitx5ModuleWayland REQUIRED)
find_package(Fcitx5ModuleNotifications REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(ENCHANT REQUIRED IMPORTED_TARGET enchant-2)
pkg_check_modules(PANEL REQUIRED IMPORTED_TARGET xcb xcb-xkb cairo cairo-xcb pangocairo wayland-client gio-2.0)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
include(GNUInstallDirs)

# The KDE settings window in the Qt that KDE's own look (the Breeze style and KDE's platform
# theme) is installed for: Qt 6 on Plasma 6, Qt 5 on Plasma 5 (Ubuntu 24.04), where a Qt 6
# window would fall back to Fusion. Distributions keep Qt's plugins in <libdir>/qt5|qt6/plugins, the
# libdir Fcitx5 is in (installed elsewhere, as by Homebrew, the install prefix's is not it).
set(PROJECTKEY_QT "" CACHE STRING "Qt for the KDE settings window: 5 or 6 (default: the one KDE's look is installed for)")
if(NOT PROJECTKEY_QT)
  set(PROJECTKEY_QT 6)
  get_filename_component(THEMES "${Fcitx5Core_DIR}/../.." ABSOLUTE)
  if(EXISTS "${THEMES}/qt5/plugins/platformthemes/KDEPlasmaPlatformTheme.so" AND
     NOT EXISTS "${THEMES}/qt6/plugins/platformthemes/KDEPlasmaPlatformTheme6.so")
    set(PROJECTKEY_QT 5)
  endif()
endif()
find_package(Qt${PROJECTKEY_QT} REQUIRED COMPONENTS Widgets DBus Network)
message(STATUS "KDE settings window: Qt ${PROJECTKEY_QT}")

set(MCBOPOMOFO "" CACHE PATH "McBopomofo checkout")
set(CORE "${CMAKE_CURRENT_SOURCE_DIR}/../../core/engine")
add_subdirectory("${MCBOPOMOFO}/Source/Engine" mcbopomofo EXCLUDE_FROM_ALL)
# Workaround on McBopomofoLMLib over libcxx
# See: https://github.com/openvanilla/McBopomofo/pull/932
target_compile_options(McBopomofoLMLib PRIVATE "SHELL:-include iterator")

# The engine shared with macOS, Windows and iOS.
add_library(engine STATIC "${CORE}/Composer.cpp" "${CORE}/Reading.cpp" "${CORE}/Bigram.cpp" "${CORE}/CharModel.cpp" "${CORE}/SentenceModel.cpp" "${CORE}/PersonalModel.cpp" "${CORE}/UserChoices.cpp" "${CORE}/MixedWords.cpp" "${CORE}/Controller.cpp" "${CORE}/InputMacro.cpp")
target_include_directories(engine PUBLIC "${CORE}" "${MCBOPOMOFO}/Source/Engine")
find_package(Threads REQUIRED)  # SentenceModel's matrix products
target_link_libraries(engine PUBLIC McBopomofoLMLib MandarinLib gramambular2_lib Threads::Threads)
# The advanced model the settings windows download (core/engine/AdvancedModel.h) runs on llama.cpp
# (MIT), built in from a checkout when one is given; without it the addon never asks for one.
set(PROJECTKEY_LLAMA "" CACHE PATH "llama.cpp checkout, for the advanced model (optional)")
if(PROJECTKEY_LLAMA)
  set(BUILD_SHARED_LIBS OFF)
  # One static CPU backend for x86-64-v3 (AVX2 and FMA, since 2013 and 2015), not the build machine's own.
  foreach(option GGML_NATIVE GGML_OPENMP LLAMA_BUILD_TESTS LLAMA_BUILD_EXAMPLES LLAMA_BUILD_TOOLS LLAMA_BUILD_SERVER LLAMA_CURL MTMD_VIDEO)
    set(${option} OFF CACHE BOOL "" FORCE)
  endforeach()
  # mtmd, llama.cpp's audio input, for the speech model (core/engine/SpeechModel.h).
  set(LLAMA_BUILD_MTMD ON CACHE BOOL "" FORCE)
  foreach(option GGML_AVX GGML_AVX2 GGML_FMA GGML_F16C GGML_BMI2)
    set(${option} ON CACHE BOOL "" FORCE)
  endforeach()
  add_subdirectory("${PROJECTKEY_LLAMA}" llama EXCLUDE_FROM_ALL)
  target_sources(engine PRIVATE "${CORE}/SpeechModel.cpp" "${CORE}/BlackBear.cpp" "${CORE}/Microphone.cpp")
  target_compile_definitions(engine PUBLIC PROJECTKEY_ADVANCED_MODEL)
  target_link_libraries(engine PUBLIC llama mtmd PRIVATE vendor::miniaudio ${CMAKE_DL_LIBS})
endif()

foreach(test ComposerTest ControllerTest)
  add_executable(${test} "${CORE}/Tests/${test}.cpp")
  target_link_libraries(${test} engine)
endforeach()
# Includes SentenceModel.cpp whole to test its thread pool, so it does not link the engine.
add_executable(PoolStressTest "${CORE}/Tests/PoolStressTest.cpp")
target_include_directories(PoolStressTest PRIVATE "${CORE}")
target_link_libraries(PoolStressTest engine Threads::Threads)

set(DATA_DIR "${CMAKE_INSTALL_FULL_DATADIR}/fcitx5/projectkey")
# On Wayland: the input method popups the candidate window goes into (wlroots' protocol, as Fcitx5
# uses) or, under KWin's input method (v1), its input panel surfaces, the blur behind them where the compositor offers it (wayland-protocols' staging, newer than
# the distributions') with the alpha that fades it along, and the fractional scale (125%, 150%) they
# are drawn at.
set(WAYLAND_PROTOCOLS input-method-unstable-v2 input-method-unstable-v1 ext-background-effect-v1 alpha-modifier-v1 fractional-scale-v1 viewporter)
set(WAYLAND_PROTOCOL_SOURCES)
foreach(protocol ${WAYLAND_PROTOCOLS})
  set(xml "${CMAKE_CURRENT_SOURCE_DIR}/protocols/${protocol}.xml")
  add_custom_command(
    OUTPUT ${protocol}-client-protocol.h ${protocol}-protocol.c
    COMMAND "${WAYLAND_SCANNER}" client-header "${xml}" ${protocol}-client-protocol.h
    COMMAND "${WAYLAND_SCANNER}" private-code "${xml}" ${protocol}-protocol.c
    DEPENDS "${xml}")
  list(APPEND WAYLAND_PROTOCOL_SOURCES "${CMAKE_CURRENT_BINARY_DIR}/${protocol}-protocol.c")
endforeach()
add_library(projectkey MODULE Sources/ProjectKey.cpp Sources/Panel.cpp Sources/X11Screen.cpp Sources/GnomeScreen.cpp Sources/WaylandScreen.cpp
  ${WAYLAND_PROTOCOL_SOURCES})
target_include_directories(projectkey PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(projectkey PRIVATE engine Fcitx5::Core Fcitx5::Utils Fcitx5::Module::DBus Fcitx5::Module::Wayland Fcitx5::Module::Notifications
  PkgConfig::ENCHANT PkgConfig::PANEL)
target_compile_definitions(projectkey PRIVATE PROJECTKEY_DATA_DIR="${DATA_DIR}" PROJECTKEY_VERSION="${PROJECT_VERSION}" FCITX_GETTEXT_DOMAIN="fcitx5-projectkey"
  PROJECTKEY_SETTINGS="${CMAKE_INSTALL_FULL_BINDIR}/projectkey-settings")
set_target_properties(projectkey PROPERTIES PREFIX "")

# The settings window, opened from the Fcitx5 menu or the app launcher through the
# projectkey-settings script: Qt on KDE, GTK (libadwaita) on GNOME when it is built.
add_executable(projectkey-settings-qt Settings/Qt.cpp)
# Fcitx5's key names, for the key the 語音輸入鍵 row records.
target_link_libraries(projectkey-settings-qt PRIVATE Qt${PROJECTKEY_QT}::Widgets Qt${PROJECTKEY_QT}::DBus Qt${PROJECTKEY_QT}::Network Fcitx5::Utils)
target_include_directories(projectkey-settings-qt PRIVATE "${CORE}")  # Models.h
target_compile_definitions(projectkey-settings-qt PRIVATE PROJECTKEY_VERSION="${PROJECT_VERSION}" PROJECTKEY_DATA_DIR="${DATA_DIR}")
# libadwaita 1.5 for its dialogs; older ones (Ubuntu 22.04's 1.1) get the Qt window.
pkg_check_modules(ADWAITA IMPORTED_TARGET libadwaita-1>=1.5 libsoup-3.0 json-glib-1.0)
if(ADWAITA_FOUND)
  add_executable(projectkey-settings-gtk Settings/Gtk.cpp)
  target_link_libraries(projectkey-settings-gtk PRIVATE PkgConfig::ADWAITA)
  target_include_directories(projectkey-settings-gtk PRIVATE "${CORE}")  # Models.h
  target_compile_definitions(projectkey-settings-gtk PRIVATE PROJECTKEY_VERSION="${PROJECT_VERSION}" PROJECTKEY_DATA_DIR="${DATA_DIR}")
  install(TARGETS projectkey-settings-gtk DESTINATION "${CMAKE_INSTALL_BINDIR}")
else()
  message(STATUS "libadwaita 1.5, libsoup 3 or json-glib missing: building only the Qt settings window")
endif()
# The 進階模型 row, only where the addon can use what it downloads.
if(PROJECTKEY_LLAMA)
  target_compile_definitions(projectkey-settings-qt PRIVATE PROJECTKEY_ADVANCED_MODEL)
  if(ADWAITA_FOUND)
    target_compile_definitions(projectkey-settings-gtk PRIVATE PROJECTKEY_ADVANCED_MODEL)
  endif()
endif()

install(TARGETS projectkey DESTINATION "${FCITX_INSTALL_LIBDIR}/fcitx5")
install(TARGETS projectkey-settings-qt DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(PROGRAMS projectkey-settings DESTINATION "${CMAKE_INSTALL_BINDIR}")
# By full path: a session's PATH may not have the install prefix's bin (Homebrew's).
configure_file(projectkey-settings.desktop.in projectkey-settings.desktop @ONLY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/projectkey-settings.desktop" DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
# The icon (tools/icon/make-icons.ps1), for the input method and the settings launcher. Desktops read
# icons through hicolor's cache, so refresh it as a package's trigger would.
install(FILES fcitx-projectkey.svg fcitx-projectkey-symbolic.svg DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")
# The GNOME Shell extension that shows Project Key's windows on GNOME (Sources/GnomeScreen.cpp),
# where Mutter lets no input method place them; it is turned on in GNOME's Extensions app.
# GNOME 45 made extensions ES modules, which GNOME 42 to 44 (Ubuntu 22.04) cannot load: for those it
# is rewritten in their form here. GNOME and GLib come together, GNOME 45 with GLib 2.78.
# shortcut: told apart by the GLib built against, wrong for a GLib other than the desktop's (Homebrew's).
set(EXTENSION project-key@koukeneko.github.io)
if(PANEL_gio-2.0_VERSION AND PANEL_gio-2.0_VERSION VERSION_LESS 2.78)
  file(READ gnome-shell/${EXTENSION}/extension.js js)
  string(REGEX REPLACE "import ([A-Za-z]+) from 'gi://[A-Za-z]+';" "const \\1 = imports.gi.\\1;" js "${js}")
  string(REPLACE "import * as Main from 'resource:///org/gnome/shell/ui/main.js';" "const Main = imports.ui.main;" js "${js}")
  string(REPLACE "import {Extension} from 'resource:///org/gnome/shell/extensions/extension.js';\n" "" js "${js}")
  string(REPLACE "export default class ProjectKeyExtension extends Extension {" "class ProjectKeyExtension {" js "${js}")
  if(js MATCHES "import |export ")
    message(FATAL_ERROR "gnome-shell/${EXTENSION}/extension.js: an import or export the GNOME 42 form does not rewrite")
  endif()
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/${EXTENSION}/extension.js" "${js}\nfunction init() {\n    return new ProjectKeyExtension();\n}\n")
  file(READ gnome-shell/${EXTENSION}/metadata.json metadata)
  string(REGEX REPLACE "\"shell-version\": \\[[^\n]*\\]" "\"shell-version\": [\"42\", \"43\", \"44\"]" metadata "${metadata}")
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/${EXTENSION}/metadata.json" "${metadata}")
  install(DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/${EXTENSION}" DESTINATION "${CMAKE_INSTALL_DATADIR}/gnome-shell/extensions")
else()
  install(DIRECTORY gnome-shell/${EXTENSION} DESTINATION "${CMAKE_INSTALL_DATADIR}/gnome-shell/extensions")
endif()
# The Fcitx5 theme in the candidate window's look, for Fcitx5's own panel (Wayland, other input methods).
install(DIRECTORY theme/ DESTINATION "${FCITX_INSTALL_PKGDATADIR}/themes/projectkey")
install(CODE "execute_process(COMMAND gtk-update-icon-cache -q -t -f \"\$ENV{DESTDIR}${CMAKE_INSTALL_FULL_DATADIR}/icons/hicolor\" ERROR_QUIET)")
# Fcitx5 finds an addon's library in its own addon directory; installed under another prefix
# (Homebrew's), the conf names it by full path.
if(FCITX_INSTALL_USE_FCITX_SYS_PATHS)
  set(LIBRARY projectkey)
else()
  set(LIBRARY "${FCITX_INSTALL_ADDONDIR}/projectkey")
endif()
configure_file(projectkey-addon.conf.in projectkey-addon.conf @ONLY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/projectkey-addon.conf" RENAME projectkey.conf DESTINATION "${FCITX_INSTALL_PKGDATADIR}/addon")
install(FILES projectkey.conf DESTINATION "${FCITX_INSTALL_PKGDATADIR}/inputmethod")
install(FILES "${MCBOPOMOFO}/Source/Data/data.txt" "${MCBOPOMOFO}/Source/Data/associated-phrases-v2.txt" DESTINATION "${DATA_DIR}")
install(FILES "${MCBOPOMOFO}/LICENSE.txt" RENAME McBopomofo-LICENSE.txt DESTINATION "${DATA_DIR}")
# The emoji, and the license of their annotations (tools/emoji/build-emoji.py).
install(FILES ../../core/data/emoji.txt ../../core/data/EMOJI-NOTICE.txt DESTINATION "${DATA_DIR}")
# OpenCC's table for 簡體中文, and its license.
install(FILES ../../core/data/TSCharacters.txt ../../core/data/OPENCC-LICENSE.txt ../../core/data/mixed-words.txt DESTINATION "${DATA_DIR}")
# From tools/bigram-trainer when it was run: the dictionary with the words McBopomofo
# lacks (it replaces McBopomofo's) and the context ranking models.
# REQUIRE_MODELS stops the build without them, as releases need them; models-version.txt is
# what the settings windows show.
set(TRAINED "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/bigram-trainer/.cache")
option(REQUIRE_MODELS "Fail without the trained models (tools/bigram-trainer/fetch-models.sh)" OFF)
foreach(file data.txt bigram.bin chars.bin models-version.txt)
  if(REQUIRE_MODELS AND NOT EXISTS "${TRAINED}/${file}")
    message(FATAL_ERROR "no ${TRAINED}/${file}: run tools/bigram-trainer/fetch-models.sh")
  endif()
  if(EXISTS "${TRAINED}/${file}")
    install(FILES "${TRAINED}/${file}" DESTINATION "${DATA_DIR}")
  endif()
endforeach()
if(EXISTS "${TRAINED}/japanese.txt")  # optional: 日's lexicon and its notices (tools/bigram-trainer/japanese.py)
  install(FILES "${TRAINED}/japanese.txt" "${TRAINED}/japanese-bigram.bin" "${TRAINED}/japanese-readings.tsv" "${TRAINED}/JAPANESE-NOTICE.txt" DESTINATION "${DATA_DIR}")
endif()
if(EXISTS "${TRAINED}/sentence.bin")  # optional: tools/lm-trainer
  install(FILES "${TRAINED}/sentence.bin" DESTINATION "${DATA_DIR}")
endif()
# Their licenses and sources go with them.
if(EXISTS "${TRAINED}/data.txt" OR EXISTS "${TRAINED}/bigram.bin")
  install(FILES ../../tools/bigram-trainer/MODELS-NOTICE.txt ../../tools/bigram-trainer/LICENSE-LGPL-2.1.txt DESTINATION "${DATA_DIR}")
endif()
