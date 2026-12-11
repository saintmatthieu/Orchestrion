if (APPLE)
    # MuseScore requires 3.31 on macOS (incremental-build issues with older versions)
    cmake_minimum_required(VERSION 3.31)
else()
    cmake_minimum_required(VERSION 3.28)
endif()
cmake_policy(SET CMP0079 NEW)

# Set the project name and version
# The three components (x.y.z) are needed for WiX's Product/@Version attribute.
set(ORCHESTRION_VERSION "0.0.0" CACHE STRING "App version; CI sets this from the git tag on release builds.")
string(REGEX REPLACE "^v" "" ORCHESTRION_VERSION "${ORCHESTRION_VERSION}")
if(NOT ORCHESTRION_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
    message(FATAL_ERROR "ORCHESTRION_VERSION must be of the form [v]x.y.z, got \"${ORCHESTRION_VERSION}\"")
endif()
# Before project(): it sets CMAKE_OSX_DEPLOYMENT_TARGET
include(${CMAKE_CURRENT_LIST_DIR}/MuseScore/muse/buildscripts/cmake/SetupMacOSDeploymentTarget.cmake)
project(Orchestrion VERSION ${ORCHESTRION_VERSION} LANGUAGES C CXX)

# A real version is only injected on tag-triggered CI builds; those are the
# stable releases. Everything else (local builds, CI dev builds) keeps the
# 0.0.0 fallback and builds in "dev" mode.
if(ORCHESTRION_VERSION STREQUAL "0.0.0")
    set(MUSE_APP_BUILD_MODE "dev")
else()
    set(MUSE_APP_BUILD_MODE "release")
endif()

# Find the Qt6 packages
find_package(Qt6 6.10 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 QuickLayouts Widgets ShaderTools WebEngineQuick)

qt_policy(SET QTP0001 NEW)
qt_policy(SET QTP0004 NEW)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# On Linux with GCC, some MuseScore source files use memset/memcpy without including <cstring>
if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-include$<SEMICOLON>cstring>)
endif()

set(MuseScore_ROOT_DIR ${PROJECT_SOURCE_DIR}/MuseScore)

include_directories(${PROJECT_SOURCE_DIR}/src)

# The MuseScore fork, the Muse framework and their dependencies (see the file)
include(MuseScore.cmake)

# This statement must be after include(MuseScore.cmake), as it sets QT_INSTALL_LIBS
if (OS_IS_MAC)
    set(CMAKE_INSTALL_RPATH "${QT_INSTALL_LIBS};@loader_path/../Frameworks")
elseif (OS_IS_LIN)
    set(CMAKE_INSTALL_RPATH "${QT_INSTALL_LIBS};$ORIGIN/../lib")
else()
    set(CMAKE_INSTALL_RPATH "${QT_INSTALL_LIBS}")
endif()
if (OS_IS_MAC)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}" CACHE PATH "Installation prefix for macOS" FORCE)
else()
    set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}/install" CACHE PATH "Installation prefix for other OS" FORCE)
endif()

add_subdirectory(src/ExternalDevices)
add_subdirectory(src/GestureControllers)
add_subdirectory(src/MuseScoreShell)
add_subdirectory(src/OrchestrionConfiguration)
add_subdirectory(src/OrchestrionNotation)
add_subdirectory(src/OrchestrionOnboarding)
add_subdirectory(src/OrchestrionSequencer)
add_subdirectory(src/OrchestrionShell)
add_subdirectory(src/OrchestrionSynthesis)
add_subdirectory(src/ScoreAnimation)
add_subdirectory(src/PositionEstimation)

set(MACOSX_BUNDLE_ICON_FILE icons/orchestrion.icns)

qt_add_executable(Orchestrion WIN32 MACOSX_BUNDLE
    src/main.cpp
    src/App/CommandLineParser.cpp
    src/App/CommandLineParser.h
    src/App/CommandOptions.h
    src/App/OrchestrionApp.cpp
    src/App/OrchestrionApp.h
    src/App/OrchestrionAppFactory.cpp
    src/App/OrchestrionAppFactory.h
    src/App/OrchestrionConsoleApp.cpp
    src/App/OrchestrionConsoleApp.h
    src/App/OpenRequestReceiver.cpp
    src/App/OpenRequestReceiver.h
)

if (OS_IS_LIN)
    target_sources(Orchestrion PRIVATE
        src/App/OfflineRenderer.cpp
        src/App/OfflineRenderer.h
        src/App/AppImageIntegration.cpp
        src/App/AppImageIntegration.h
    )
    # The offline renderer's event dispatcher wraps Qt's
    find_package(Qt6 REQUIRED COMPONENTS GuiPrivate)
    target_link_libraries(Orchestrion PRIVATE Qt6::GuiPrivate)
endif()

if (MUSE_MODULE_TESTFLOW)
    target_sources(Orchestrion PRIVATE
        src/App/TestflowRunner.cpp
        src/App/TestflowRunner.h
    )
endif()

if (OS_IS_MAC)
    # Qt's default, plus the orchestrion:// scheme and MusicXML files.
    set_target_properties(Orchestrion PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/buildscripts/packaging/macOS/Info.plist.in"
    )
endif()

set_target_properties(Orchestrion PROPERTIES
    AUTOMOC ON
    AUTORCC ON
    AUTOUIC ON
)

# On Linux, the QML module creates an "Orchestrion/" directory in the build tree,
# which conflicts with the executable name "Orchestrion" (no extension on Linux).
# Place the executable in a bin/ subdirectory to avoid the collision.
if (OS_IS_LIN)
    set_target_properties(Orchestrion PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    # The app resolves its resources as <exe dir>/../share/. Point the build
    # tree's share/ at the installed one so the un-installed build/bin/Orchestrion
    # is runnable/debuggable too (after at least one install).
    file(CREATE_LINK "${CMAKE_INSTALL_PREFIX}/share" "${CMAKE_BINARY_DIR}/share" SYMBOLIC)
endif()

if (OS_IS_WIN)
    # Match the exe filename to MUSESCORE_EXECUTABLE_NAME used by the WiX installer,
    # so the shortcut and "launch on finish" file references resolve correctly.
    set_target_properties(Orchestrion PROPERTIES
        OUTPUT_NAME "Orchestrion"
    )
    # Embed the application icon so shortcuts and the taskbar show it.
    target_sources(Orchestrion PRIVATE src/App/app.rc)
endif()

# MuseScore / Muse framework libraries (only those built in this configuration)
set(MUSESCORE_LINK_LIBS ${QT_LIBRARIES} muse::global muse::draw)
macro(add_to_link_if_exists lib)
    if (TARGET ${lib})
        list(APPEND MUSESCORE_LINK_LIBS ${lib})
        if (TARGET ${lib}_qml)
            list(APPEND MUSESCORE_LINK_LIBS ${lib}_qml)
        endif()
    endif()
endmacro()
add_to_link_if_exists(muse::accessibility)
add_to_link_if_exists(muse::actions)
add_to_link_if_exists(muse::rcommand)
add_to_link_if_exists(muse::rcontrol)
add_to_link_if_exists(muse::audio)
add_to_link_if_exists(muse::audioplugins)
add_to_link_if_exists(muse::testflow)
add_to_link_if_exists(muse::automation)
add_to_link_if_exists(muse::cloud)
add_to_link_if_exists(muse::diagnostics)
add_to_link_if_exists(muse::dockwindow)
add_to_link_if_exists(muse::extensions)
add_to_link_if_exists(muse::interactive)
add_to_link_if_exists(muse::languages)
add_to_link_if_exists(muse::learn)
add_to_link_if_exists(muse::media)
add_to_link_if_exists(muse::midi)
add_to_link_if_exists(muse::midiremote)
add_to_link_if_exists(muse::mpe)
add_to_link_if_exists(muse::multiwindows)
add_to_link_if_exists(muse::musesampler)
add_to_link_if_exists(muse::network)
add_to_link_if_exists(muse::shortcuts)
add_to_link_if_exists(muse::testflow)
add_to_link_if_exists(muse::toast)
add_to_link_if_exists(muse::tours)
add_to_link_if_exists(muse::ui)
add_to_link_if_exists(muse::ui_dialogs_qml)
add_to_link_if_exists(muse::uicomponents)
add_to_link_if_exists(muse::uicomponents_qmlapi)
add_to_link_if_exists(muse::graphicaleffects_qml)
add_to_link_if_exists(muse::legacytreeview_qml)
add_to_link_if_exists(muse::update)
add_to_link_if_exists(muse::vst)
add_to_link_if_exists(muse::workspace)
add_to_link_if_exists(appshell)
add_to_link_if_exists(braille)
add_to_link_if_exists(context)
add_to_link_if_exists(engraving)
add_to_link_if_exists(iex_midi)
add_to_link_if_exists(iex_musicxml)
add_to_link_if_exists(iex_mei)
add_to_link_if_exists(iex_mnx)
add_to_link_if_exists(iex_ove)
add_to_link_if_exists(propertiespanel)
add_to_link_if_exists(instrumentsscene)
add_to_link_if_exists(musesounds)
add_to_link_if_exists(notation)
add_to_link_if_exists(notationscene)
add_to_link_if_exists(palette)
add_to_link_if_exists(playback)
add_to_link_if_exists(preferences)
add_to_link_if_exists(print)
add_to_link_if_exists(project)

target_link_libraries(Orchestrion PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::QuickLayouts
    Qt6::WebEngineQuick
    Qt6::Widgets

    ${MUSESCORE_LINK_LIBS}

    ExternalDevices
    GestureControllers
    MusescoreShell
    OrchestrionConfiguration
    OrchestrionNotation
    OrchestrionOnboarding
    OrchestrionSequencer
    OrchestrionShell
    OrchestrionSynthesis
    ScoreAnimation
)

if (OS_IS_WIN)
    target_link_libraries(Orchestrion PRIVATE runtimeobject)
endif()

# Add QML files to the project (for IDEs and resource system).
# Mark the singletons BEFORE qt_add_qml_module consumes them —
# qt_add_qml_module reads QT_QML_SINGLETON_TYPE at registration time.
set_source_files_properties(src/qml/Theme.qml src/qml/TransportGlow.qml PROPERTIES
    QT_QML_SINGLETON_TYPE TRUE
)

qt_add_qml_module(Orchestrion
    URI Orchestrion
    VERSION 1.0
    QML_FILES "src/qml/Main.qml"
    QML_FILES "src/qml/PlaybackButton.qml"
    QML_FILES "src/qml/TempoReadout.qml"
    QML_FILES "src/qml/FullscreenButton.qml"
    QML_FILES "src/qml/StaffModeControls.qml"
    QML_FILES "src/qml/VirtualKeyboard.qml"
    QML_FILES "src/qml/GradingButton.qml"
    QML_FILES "src/qml/PedalIndicator.qml"
    QML_FILES "src/qml/GradingSettingsPopup.qml"
    QML_FILES "src/qml/AttributionToast.qml"
    QML_FILES "src/qml/MidiKeyboardIcon.qml"
    QML_FILES "src/qml/BackdropOrnament.qml"
    QML_FILES "src/qml/ScoreShelf.qml"
    QML_FILES "src/qml/MacMenuBar.qml"
    QML_FILES "src/qml/MacWindowChrome.qml"
    QML_FILES "src/qml/OrchestrionTitleBar.qml"
    QML_FILES "src/qml/OrchestrionMenuBar.qml"
    QML_FILES "src/qml/OrchestrionSystemButtons.qml"
    QML_FILES "src/qml/TitleBarButtonBackground.qml"
    QML_FILES "src/qml/OrchestrionStandardDialog.qml"
    QML_FILES "src/qml/TakesDialog.qml"
    QML_FILES "src/qml/VideoBand.qml"
    QML_FILES "src/qml/BuiltInEffectDialog.qml"
    QML_FILES "src/qml/LatencyDialog.qml"
    QML_FILES "src/qml/GlitchToast.qml"
    QML_FILES "src/qml/EffectHeader.qml"
    QML_FILES "src/qml/OrchestrionVstEditorDialog.qml"
    QML_FILES "src/qml/Theme.qml"
    QML_FILES "src/qml/BackdropFrame.qml"
    QML_FILES "src/qml/MetalGlyph.qml"
        QML_FILES "src/qml/DemoCursorOverlay.qml"
    QML_FILES "src/qml/DemoKeysOverlay.qml"
    QML_FILES "src/qml/DemoKeysBand.qml"
    QML_FILES "src/qml/LinkToast.qml"
    QML_FILES "src/qml/DemoCaption.qml"
    QML_FILES "src/qml/TransportButton.qml"
    QML_FILES "src/qml/TransportGlow.qml"
    QML_FILES "src/qml/OrchestrionToolTip.qml"
    QML_FILES "src/qml/OrchestrionMenu.qml"
    QML_FILES "src/qml/OrchestrionMenuItem.qml"
    QML_FILES "src/qml/OrchestrionMenuSeparator.qml"
)

qt_add_resources(RESOURCES resources.qrc)
qt_add_resources(RESOURCES src/App/OrchestrionApp.qrc)
qt_add_resources(RESOURCES src/OrchestrionSequencer/OrchestrionSequencer.qrc)

target_sources(Orchestrion PRIVATE
    ${RESOURCES}
)

add_subdirectory(DSPFilters/shared/DSPFilters)

# Keep these RELATIVE — CPack rejects absolute install DESTINATIONs because
# they'd escape the package staging directory.
if (OS_IS_MAC)
    set(resource_install_dir "Orchestrion.app/Contents/Resources")
elseif (OS_IS_LIN)
    set(resource_install_dir "share")
elseif (OS_IS_WIN)
    set(resource_install_dir ".")
endif()
install(DIRECTORY "${CMAKE_SOURCE_DIR}/scores/"             DESTINATION ${resource_install_dir}/scores)
install(DIRECTORY "${CMAKE_SOURCE_DIR}/wallpapers/"         DESTINATION ${resource_install_dir}/wallpapers)
if (MUSE_MODULE_TESTFLOW)
    # Testflow's scripts: the tutorials (see ITutorials), and the steps they share
    install(DIRECTORY "${CMAKE_SOURCE_DIR}/testflowscripts/" DESTINATION ${resource_install_dir}/testflowscripts)
endif()
install(DIRECTORY "${CMAKE_SOURCE_DIR}/icons"               DESTINATION ${resource_install_dir})

install(TARGETS Orchestrion
        RUNTIME DESTINATION bin
        BUNDLE DESTINATION .)

# Ensure all required Qt runtime DLLs/plugins are deployed into the install tree.
# This prevents runtime failures on CI artifacts when new Qt runtime modules are introduced.
if (OS_IS_WIN)
    # NO_COMPILER_RUNTIME: skip vc_redist.x64.exe — InstallRequiredSystemLibraries
    #   (included from SetupWindowsPackaging.cmake) already deploys the individual
    #   msvcp140/vcruntime140/concrt140 DLLs into bin/.
    # --no-opengl-sw: skip the 20 MB software OpenGL fallback. We rely on
    #   hardware OpenGL / ANGLE; add back if users hit blank windows on machines
    #   without a usable GPU driver.
    qt_generate_deploy_qml_app_script(
        TARGET Orchestrion
        OUTPUT_SCRIPT orchestrion_qt_deploy_script
        NO_UNSUPPORTED_PLATFORM_ERROR
        NO_COMPILER_RUNTIME
        DEPLOY_TOOL_OPTIONS "--no-opengl-sw"
    )
    install(SCRIPT ${orchestrion_qt_deploy_script})
endif()

### TRANSLATIONS ### Copied and adapted from MuseScore/share/locale/CMakeLists.txt
file(GLOB TS_FILES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/share/locale/*.ts)
# Orchestrion's wording for MuseScore strings it can show ("... MuseScore Studio
# ..."), in every language, English included. Edited by hand: the lupdate
# target below doesn't scan MuseScore/src, so it would drop them. Every
# language must have one (languages.cfg's resource_names).
file(GLOB OVERRIDE_TS_FILES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/share/locale/overrides/*.ts)

add_custom_target(translations ALL COMMENT "Generating .qm files" VERBATIM)
qt_add_lrelease(translations TS_FILES ${TS_FILES} ${OVERRIDE_TS_FILES} NO_GLOBAL_TARGET QM_FILES_OUTPUT_VARIABLE QM_FILES)

# Run with: cmake --build <build_dir> --target lupdate
# muse::TranslatableString(context, str) maps to QT_TRANSLATE_NOOP(context, str) semantics.
find_program(LUPDATE_EXECUTABLE lupdate HINTS "${QT_INSTALL_PREFIX}/bin" REQUIRED)
add_custom_target(lupdate
    COMMAND ${LUPDATE_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/src
            ${CMAKE_SOURCE_DIR}/MuseScore/muse/framework
            -tr-function-alias QT_TRANSLATE_NOOP+=TranslatableString
            -tr-function-alias translate+=trc
            -tr-function-alias translate+=qtrc
            -tr-function-alias translate+=mtrc
            -tr-function-alias qsTranslate+=qsTrc
            -ts ${TS_FILES}
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    COMMENT "Updating .ts translation files"
    VERBATIM
)

install(
    FILES ${CMAKE_SOURCE_DIR}/share/locale/languages.json ${QM_FILES}
    DESTINATION ${resource_install_dir}/locale
)

install(DIRECTORY ${QT_INSTALL_PREFIX}/translations/
    DESTINATION ${resource_install_dir}/locale
    FILES_MATCHING
    REGEX "qt_.*\\.qm"
    REGEX "qt_help_.*\\.qm" EXCLUDE
    REGEX "qtbase_.*\\.qm"
    REGEX "qt*_en\\.qm" EXCLUDE)
### TRANSLATIONS ###

# Added last so its cmake_install.cmake is included after every other
# subdirectory's — only then can we strip vendored dev artifacts that those
# subdirectories installed.
add_subdirectory(buildscripts/packaging/Windows/post-install-cleanup)

# Must be last: include(CPack) needs to see every install() rule above.
include(buildscripts/packaging/Windows/SetupWindowsPackaging.cmake)
