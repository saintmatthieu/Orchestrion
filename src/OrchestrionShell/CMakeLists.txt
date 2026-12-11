declare_module(OrchestrionShell)

set(MODULE_QRC ${CMAKE_CURRENT_LIST_DIR}/OrchestrionShell.qrc)

set(MODULE_SRC
  internal/ControllerMenuManager.cpp
  internal/ControllerMenuManager.h
  internal/DemoCursor.cpp
    internal/DemoCursor.h
  internal/DemoKeys.cpp
  internal/DemoKeys.h
  internal/Tutorials.cpp
  internal/Tutorials.h
  internal/DeviceMenuManager.cpp
  internal/DeviceMenuManager.h
  internal/OrchestrionActionController.cpp
  internal/OrchestrionActionController.h
  internal/OrchestrionEventProcessor.cpp
  internal/OrchestrionEventProcessor.h
  internal/OrchestrionCommands.cpp
  internal/OrchestrionCommands.h
  internal/OrchestrionShortcutsResolver.cpp
  internal/OrchestrionShortcutsResolver.h
  internal/OrchestrionUiActions.cpp
  internal/OrchestrionUiContextResolver.cpp
  internal/OrchestrionUiContextResolver.h
  internal/OrchestrionUiActions.h
  internal/OpenRequests.cpp
  internal/OpenRequests.h
  internal/OrchestrionStartupScenario.cpp
  internal/OrchestrionStartupScenario.h
  internal/PlaybackDeviceMenuManager.cpp
  internal/PlaybackDeviceMenuManager.h
  internal/PerformanceEndWatcher.cpp
  internal/PerformanceEndWatcher.h
  internal/RecordingSync.cpp
  internal/RecordingSync.h
  internal/RecordingSyncSession.cpp
  internal/RecordingSyncSession.h
  internal/Transcription.cpp
  internal/Transcription.h
  internal/VideoClock.cpp
  internal/VideoClock.h
  internal/RollsLibrary.cpp
  internal/RollsLibrary.h
  internal/YouTubeLinks.cpp
  internal/YouTubeLinks.h
  internal/MuseScorePlaceholderMetaTags.h
  internal/FuzzySearch.cpp
  internal/FuzzySearch.h
  internal/ScoreIncipitCache.cpp
  internal/ScoreIncipitCache.h
  internal/ScoreTitles.cpp
  internal/ScoreTitles.h
  internal/SleepInhibitor.cpp
  internal/SleepInhibitor.h
  internal/SynthesizerMenuManager.cpp
  internal/SynthesizerMenuManager.h
  internal/Take.cpp
  internal/Take.h
  internal/TakeRecorder.cpp
  internal/TakeRecorder.h
  internal/TakeReplayer.cpp
  internal/TakeReplayer.h
  view/NotationPaintViewLoaderModel.cpp
  view/NotationPaintViewLoaderModel.h
  view/OrchestrionTheme.cpp
  view/OrchestrionTheme.h
  view/ScoreHeadingModel.cpp
  view/ScoreHeadingModel.h
  view/TempoModel.cpp
  view/TempoModel.h
  view/GradingModel.cpp
  view/GradingModel.h
  view/MidiKeyboardIconModel.cpp
  view/MidiKeyboardIconModel.h
  view/VirtualKeyboardModel.cpp
  view/VirtualKeyboardModel.h
  view/PedalIndicatorModel.cpp
  view/PedalIndicatorModel.h
  view/PlaybackButtonModel.cpp
  view/PlaybackButtonModel.h
  view/ScoreAttributionModel.cpp
  view/ScoreAttributionModel.h
  view/KeyboardNavigationModel.cpp
  view/KeyboardNavigationModel.h
  view/TutorialOfferModel.cpp
  view/TutorialOfferModel.h
  view/ScoreShelfHintModel.cpp
  view/ScoreShelfHintModel.h
  view/ScoreRecordingsModel.cpp
  view/ScoreRecordingsModel.h
  view/ScoreShelfModel.cpp
  view/ScoreShelfModel.h
  IOrchestrionStartupScenario.h
  IOrchestrionUiActions.h
  ITutorials.h
  IRollsLibrary.h
  IOpenRequests.h
  RollsLink.h
  OrchestrionShellModule.cpp
  OrchestrionShellModule.h
  OrchestrionShellTypes.h
)

set(MODULE_INCLUDE
  ${vst3sdk_SOURCE_DIR}
)

if (OS_IS_WIN)
  # SleepInhibitor.cpp includes <windows.h>, whose macros (e.g. wingdi.h's ABSOLUTE) break
  # engraving headers included later in the same unity source.
  set_source_files_properties(internal/SleepInhibitor.cpp PROPERTIES
    SKIP_UNITY_BUILD_INCLUSION ON
  )
elseif (OS_IS_LIN)
  find_package(Qt6 REQUIRED COMPONENTS DBus)
  set(MODULE_LINK Qt6::DBus)
elseif (OS_IS_MAC)
  set(MODULE_LINK "-framework IOKit" "-framework AppKit")
  list(APPEND MODULE_SRC
    view/MacOSWindowChrome.h
    view/MacOSWindowChrome.mm
  )
  # Don't mix C++ and Objective-C++ in unity/PCH builds (same treatment as the
  # .mm files in MuseScore's muse_ui module).
  set_source_files_properties(view/MacOSWindowChrome.mm PROPERTIES
    SKIP_UNITY_BUILD_INCLUSION ON
    SKIP_PRECOMPILE_HEADERS ON
  )
endif()

setup_module()

if (MUSE_ENABLE_UNIT_TESTS)
    add_subdirectory(tests)
endif()
