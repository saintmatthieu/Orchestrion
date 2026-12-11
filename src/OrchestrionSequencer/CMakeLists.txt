declare_module(OrchestrionSequencer)

set(MODULE_SRC
    internal/AutomaticOrchestrionPlayer.cpp
    internal/AutomaticOrchestrionPlayer.h
    internal/OrchestrionPlayerStub.h
    internal/ChordTransitionUtil.cpp
    internal/ChordTransitionUtil.h
    internal/FollowerThread.cpp
    internal/FollowerThread.h
    internal/FollowPlayer.cpp
    internal/IChord.cpp
    internal/FollowPlayer.h
    internal/GestureInputConnector.cpp
    internal/GestureInputConnector.h
    internal/ModifiableItemRegistry.cpp
    internal/ModifiableItemRegistry.h
    internal/MuseChord.cpp
    internal/MuseChord.h
    internal/MuseMelodySegment.cpp
    internal/MuseMelodySegment.h
    internal/MuseOrnament.cpp
    internal/MuseOrnament.h
    internal/MuseRest.cpp
    internal/MuseRest.h
    internal/Orchestrion.cpp
    internal/Orchestrion.h
    internal/OrchestrionSequencer.cpp
    internal/PlayedLog.cpp
    internal/PlayedLog.h
    internal/OrchestrionSequencer.h
    internal/OrchestrionSequencerConfiguration.cpp
    internal/OrchestrionSequencerConfiguration.h
    internal/OrchestrionSequencerFactory.cpp
    internal/OrchestrionSequencerFactory.h
    internal/OrchestrionTypes.cpp
    internal/OrnamentGesture.cpp
    internal/OrnamentGesture.h
    internal/OrnamentSchedule.cpp
    internal/OrnamentSchedule.h
    RecordingTimeline.h
    internal/RecordingTimeline.cpp
    internal/PerformanceAligner.cpp
    internal/PerformanceAligner.h
    internal/PerformancePlayback.cpp
    internal/PerformancePlayback.h
    Performance.h
    internal/PerformanceFollower.cpp
    internal/PerformanceFollower.h
    internal/PlayThread.cpp
    internal/PlayThread.h
    internal/ScoreEvents.cpp
    internal/SynthesizerFeed.cpp
    internal/SynthesizerFeed.h
    internal/SequencerProxy.cpp
    internal/SequencerProxy.h
    internal/ScoreEvents.h
    internal/SplitChord.cpp
    internal/SplitChord.h
    internal/StaffModes.cpp
    internal/StaffModes.h
    internal/TempoMultiplier.cpp
    internal/TempoMultiplier.h
    internal/VisibleScore.cpp
    internal/VisibleScore.h
    internal/TiedVoices.cpp
    internal/TiedVoices.h
    internal/VoiceBlank.cpp
    internal/VoiceBlank.h
    internal/VoiceSequencer.cpp
    internal/VoiceSequencer.h


    IChord.h
    IMelodySegment.h
    IModifiableItem.h
    IModifiableItemRegistry.h
    OrchestrionTypes.h
    IOrchestrion.h
    IOrchestrionPlayer.h
    IOrchestrionSequencer.h
    ISynthesizerFeed.h
    EventRing.h
    IRest.h
    IStaffModes.h
    ITempoMultiplier.h
    IVisibleScore.h
    OrchestrionModule.cpp
    OrchestrionModule.h
)

set(MODULE_USE_PCH OFF)
set(MODULE_USE_UNITY OFF)
set(MODULE_LINK muse_audio PositionEstimation)
set(MODULE_QRC OrchestrionSequencer.qrc)
set(MODULE_QML_IMPORT ${CMAKE_CURRENT_LIST_DIR}/qml)

setup_module()

if (MUSE_ENABLE_UNIT_TESTS)
    add_subdirectory(tests)
endif()
