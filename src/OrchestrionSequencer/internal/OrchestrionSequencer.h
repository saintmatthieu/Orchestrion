/*
 * This file is part of Orchestrion.
 *
 * Copyright (C) 2024 Matthieu Hodgkinson
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
#pragma once

#include "IOrchestrionSequencer.h"
#include "IOrchestrionSequencerConfiguration.h"
#include "IStaffModes.h"
#include "ISynthesizerFeed.h"
#include "OrchestrionTypes.h"
#include "PositionEstimation/PositionTracker.h"
#include "internal/FollowerThread.h"
#include "internal/OrnamentSchedule.h"
#include "internal/PerformancePlayback.h"
#include "internal/PlayThread.h"
#include "internal/ScoreEvents.h"
#include "internal/VoiceSequencer.h"

#include <array>
#include <async/asyncable.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <modularity/ioc.h>
#include <mutex>
#include <notation/imasternotation.h>
#include <notation/types/loopboundaries.h>
#include <project/iprojectsession.h>
#include <random>
#include <thread>
#include <types/retval.h>
#include <vector>

#include "OrchestrionCommon/OrchestrionIoc.h"
#include "PlayedLog.h"
namespace dgk
{
/**
 * Plays the score: lives on the play thread (see ../threading.md), but for
 * its construction and destruction, on the main thread, and for what says
 * so. The main thread uses it through a SequencerProxy (the
 * IOrchestrionSequencer), which tells it of the settings it reads (staff
 * modes, loop, ...) when they change.
 */
class OrchestrionSequencer : public dgk::Injectable,
                             public muse::async::Asyncable
{
  // Read once, on the main thread, as it is constructed
  dgk::Inject<mu::project::IProjectSession> projectSession{this};
  dgk::Inject<IOrchestrionSequencerConfiguration> configuration{this};
  dgk::Inject<IStaffModes> staffModes{this};
  dgk::Inject<ISynthesizerFeed> synthesizerFeed{this};

public:
  using KeyRole = IOrchestrionSequencer::KeyRole;
  /** The staff modes, right hand first. */
  using Modes = std::array<StaffMode, 2>;

  using HandVoices = std::vector<std::unique_ptr<VoiceSequencer>>;

  /**
   * `staffEvents` are what the Notes mode follows the performer along, staff
   * by staff — right hand first — (see GetScoreEvents), at first at the
   * tempo of `firstChord`, one of the hands' (see NominalTicksPerMs);
   * `scoreEvents`, both staves', what a performance is aligned to.
   */
  OrchestrionSequencer(PlayThread &, InstrumentIndex, HandVoices rightHand,
                       HandVoices leftHand, PedalSequence,
                       std::array<std::vector<ScoreEvent>, 2> staffEvents,
                       std::array<std::vector<ScoreNote>, 2> staffNotes,
                       std::vector<ScoreEvent> scoreEvents,
                       const IChord *firstChord);
  ~OrchestrionSequencer();

  /** Both staves' events; any thread: they don't change. */
  const std::vector<ScoreEvent> &ScoreEvents() const { return m_scoreEvents; }
  /**
   * The tempo the performer is first expected at, in ticks per millisecond:
   * the first chord's (see IChord::GetNominalBpm, with the tempo multiplier),
   * 120 quarters per minute if there is none.
   */
  double NominalTicksPerMs() const;
  /** How a performance played the score; null for none. */
  void SetPerformed(std::shared_ptr<const PerformedScore>);
  /**
   * How fast the automatic player plays the performance, for the strikes
   * it makes: its ornaments as fast; none for other strikes (a
   * performer's), whose ornaments go by the performer's tempo.
   */
  void SetPerformanceRate(std::optional<double>);
  /**
   * The automatic player changes the sustain pedal as the performance did
   * (NextAutoPlayEvents::pedal): the score's pedalling stands aside until
   * it stops (AllNotesOff); a foot pedalling wins.
   */
  void OnPerformedPedal(bool down);

  /**
   * A key the performer played. It goes to the staff it is for, going by the
   * staff modes (see IStaffModes). A key of a Notes staff sounds as it is,
   * and the performer is followed in the score from it; one of a Rhythm
   * staff strikes its next chord. With a staff of each, the Rhythm one gets
   * the keys past the Notes one's range, a minor third clear of it; with two
   * Rhythm staves, they are split at middle C. If a note-on comes from a
   * controller that doesn't carry velocity, such as a computer keyboard, set
   * velocity to std::nullopt.
   */
  void OnInputEvent(NoteEventType, int pitch, std::optional<float> velocity);

  void OnSustainPedal(bool down);
  /**
   * Whether the pedal follows the player's foot rather than the score's pedal
   * markings — which it does by default, for there is no telling whether a
   * pedal is plugged in until it is used.
   */
  void SetFootPedalling(bool);

  /**
   * A gesture the machine makes on a hand's staff — the automatic player's,
   * the Follow mode's — whatever the staff's mode, but for a Mute one.
   */
  void OnHandInputEvent(NoteEventType, bool isLeftHand,
                        std::optional<float> velocity);

  /**
   * Releases whatever is sounding — the hands' held keys and the sustain
   * pedal — as if the player had lifted hands and foot. Called when playback
   * is stopped, so the notes don't ring on. The performance's tempo estimate
   * goes with it (see PerformedTempoNow), so the Follow staves stop too.
   */
  void AllNotesOff();

  std::map<TrackIndex, ChordTransition> GetCurrentTransitions() const;
  std::vector<TrackIndex> GetAllVoices() const;
  const IChord *GetNextChord(TrackIndex) const;
  muse::async::Channel<std::map<TrackIndex, ChordTransition>>
  ChordTransitions() const;
  muse::async::Channel<AutoPlayEvent> HandNoteEvents() const;
  /**
   * Told of each event sent to the synthesizers, on the thread that sends it
   * (the sequencer's output thread); none from now on if empty. For the
   * SequencerProxy, which relays them to the main thread.
   */
  void SetOutputObserver(std::function<void(const EventVariant &)>);
  /**
   * Keeps a log of what is played (PlayedLog), written to `path` when
   * playing stops and when this goes; before anything is played.
   */
  void LogPlayed(std::string path, std::vector<PlayedLog::Bar>);
  /** That log, as it is (playing stopped). */
  void WritePlayedLog() const;
  using MainThreadPoster = std::function<void(std::function<void()>)>;
  /**
   * What runs tasks on the main thread for it, in order (recording a chord's
   * velocity marks the score); none from now on if empty, and the tasks are
   * dropped. For the SequencerProxy.
   */
  void SetMainThreadPoster(MainThreadPoster);
  muse::async::Channel<std::vector<const IChord *>> WrongNotes() const;
  muse::async::Channel<int, JumpReason> AboutToJumpPosition() const;
  muse::async::Channel<IGestureInput::Gesture> Gestures() const;
  /** Sends Gestures: a gesture it is about to be given. */
  void ObserveGesture(const IGestureInput::Gesture &);
  void GoToTick(int tick, JumpReason reason);
  /**
   * To the first chord at or after `withRepeats`, in that pass of a repeat;
   * `withoutRepeats` is the same position in the score as written.
   */
  void GoToTickWithRepeats(int withRepeats, int withoutRepeats,
                           JumpReason reason);
  void GoToEnd();
  /**
   * While silent, nothing is played, though the score moves on as it does
   * when it is: the notes and the pedal aren't sent out. Any thread.
   */
  void SetSilent(bool silent);
  /**
   * While timed, what is sent out is played by a clock (the automatic
   * player's), not live: the synthesizers sound each event exactly as long
   * after it was due as the others, a few ms, rather than as soon as they
   * can, which is up to an audio block late. Any thread.
   */
  void SetTimed(bool timed);
  std::optional<PerformedTempo> PerformedTempoNow();
  /**
   * Moves the hand on, silently, to the first of its chords at or after the
   * tick (with repeats), letting go of what it holds: what a Follow staff
   * leaves out while there is no tempo to follow.
   */
  void SkipHandTo(bool isLeftHand, int tickWithRepeats);
  void GoToPrevNoteonTick();
  void GoToNextNoteonTick();
  /**
   * Returns the next batch of input events to play, with a delta tick count
   * relative to the previous call (0 at the start of the score). A chord with
   * grace notes before it is due early by their length, as a performer plays
   * it, so that the chord itself falls on its beat. Only the staves the
   * performer would play: not the Follow ones, which follow the player, nor
   * the Mute ones. Returns std::nullopt when there is nothing left to play.
   */
  std::optional<NextAutoPlayEvents> WhatToPlayNext();
  /** Where the automatic player is, in ticks with repeats. */
  int AutoPlayTick() const { return m_autoPlayTick; }
  KeyRole RoleOfKey(int pitch) const;

  /**
   * What a key plays (see RoleOfKey) with the staves in these modes. Reads
   * nothing that changes: callable from any thread.
   */
  KeyRole RoleOfKey(const Modes &, int pitch) const;
  /** The notation it plays. Any thread. */
  const mu::notation::IMasterNotation *Notation() const { return m_notation; }
  /** The time its tempo estimate goes by, in ms. Any thread. */
  double NowMs() const;
  /** A staff's mode (0: right hand, 1: left), as last told. */
  StaffMode ModeOf(int staff) const { return m_staffModes[staff]; }

  /**
   * The settings of the main thread's that it reads, copied when they
   * change. SetStaffModes moves the hands as a change of modes does.
   */
  void SetStaffModes(const Modes &);
  void SetLoopBoundaries(const mu::notation::LoopBoundaries &);
  void SetVelocityRecordingEnabled(bool);
  void SetOrnamentsEnabled(bool);
  /** The score's tempo multiplier changed (see ITempoMultiplier). */
  void OnTempoMultiplierChanged();

  /**
   * The tempo estimate (see PerformedTempoNow), sent whenever an onset, a
   * jump or a stop changes it — not as it glides between them. A copy (a
   * channel's payload must be assignable, which a PositionTracker isn't).
   */
  muse::async::Channel<std::shared_ptr<const PositionTracker>>
  TempoChanged() const;

private:
  struct Hand
  {
    HandVoices voices;
    std::optional<int> pressedKey;
  };

  /**
   * Jumps to `tick` (without repeats; `tickWithRepeats` with them), each
   * playing voice moved by `move`.
   */
  void
  Jump(int tick, int tickWithRepeats, JumpReason reason,
       const std::function<std::optional<ChordTransition>(VoiceSequencer &)>
           &move);

  /**
   * What a track has sounding and is to sound: the schedule of the chord
   * struck on it, where it has got to, and the move a gesture asked for
   * while a timed step was under way, to be made when the step ends.
   */
  struct TrackSchedule
  {
    OrnamentSchedule schedule;
    /** The step to sound next. */
    size_t next = 0;
    /** The pitches on — those a move silences. */
    std::vector<int> sounding;
    float velocity = 0.f;
    /** Tells this schedule's queue entry from a superseded one's. */
    unsigned generation = 0;
    /** When the timed step under way ends; empty while a step is held. */
    std::optional<std::chrono::steady_clock::time_point> stepEnd;
    struct Move
    {
      /** What to move on to; empty for a release. */
      std::optional<OrnamentSchedule> strike;
      float velocity = 0.f;
      /** Wait for the closing steps to run out, not for the step to end. */
      bool afterClosing = false;
    };
    std::optional<Move> move;
  };

  /** The ornament thread's queue entry: a step's end falling due on a track. */
  struct OrnamentStepDue
  {
    TrackIndex track;
    unsigned generation;
    std::chrono::steady_clock::time_point time;
  };

  /**
   * Where the chord is struck playing the performance: with the first of its
   * graces before it the performer played, if any (see
   * PerformedScore::StruckFrom).
   */
  static int PerformedStrikeTick(const IChord &, const PerformedScore &);
  /**
   * The chord's ornament (`scheduled`) as performed, struck at `strikeMs`
   * of the performance, its steps as loud relative to `reference`; none if
   * it wasn't. Grace notes before the chord included: struck with the
   * first, not ahead of the chord. Left out (the chord struck once, nothing
   * else): the chord alone.
   */
  std::optional<OrnamentSchedule>
  PerformedOrnament(const IChord &, const OrnamentSchedule &scheduled,
                    const PerformedScore &, float reference,
                    std::optional<double> strikeMs) const;
  /**
   * When the machine lets go of the hand's chord: the earliest of its
   * voices', each as performed if a performance is played, else as its
   * articulation says (IChord::GetReleaseTick).
   */
  std::optional<Tick> ReleaseTick(const Hand &) const;
  /**
   * When in the performance the chord is struck: the automatic player
   * strikes the event's earliest note; a performer, the hand's
   * (`handStrikeMs`).
   */
  std::optional<double>
  PerformanceStrikeMs(const IChord &, const PerformedScore &,
                      std::optional<double> handStrikeMs) const;
  /**
   * The time now for a ms of the performance at the chord: as the automatic
   * player plays it, or the performer, against the performance's tempo.
   */
  double PerformanceMsScale(const IChord &, const PerformedScore &) const;
  void SendTransitions(std::map<TrackIndex, ChordTransition>,
                       std::optional<float> velocity = std::nullopt,
                       bool isLeftHand = false);
  std::map<TrackIndex, ChordTransition> PrepareStaffTransitions(
      const HandVoices &,
      std::function<std::optional<ChordTransition>(VoiceSequencer &)>);

  using OptTimePoint =
      std::optional<std::chrono::time_point<std::chrono::steady_clock>>;

  template <typename EventType> struct QueueEntry
  {
    OptTimePoint time;
    EventType event;
  };

  template <typename EventType> struct ThreadMembers
  {
    std::deque<QueueEntry<EventType>> queue;
    std::mutex mutex;
    std::condition_variable cv;
    /** What is done with each entry once due. */
    std::function<void(EventType)> handle;
    /** Rendering offline: when the queue is next looked at, if it is. */
    std::optional<std::chrono::steady_clock::time_point> armed;
  };

  /**
   * The thread that handles the entries of `members` as they fall due; none
   * rendering offline, when time is virtual on the main thread only: the
   * output thread (the main thread then) handles them (see Wake).
   */
  template <typename EventType>
  static std::thread MakeThread(OrchestrionSequencer &self,
                                ThreadMembers<EventType> &members,
                                std::function<void(EventType)> cb);
  /** Entries were queued in `members`: to be handled once due. */
  template <typename EventType> void Wake(ThreadMembers<EventType> &members);
  /**
   * Rendering offline, under the lock of `members`: looks at its queue again
   * when its first entry falls due.
   */
  template <typename EventType>
  void ArmOffline(ThreadMembers<EventType> &members);
  /** Rendering offline: handles the entries of `members` that are due. */
  template <typename EventType>
  void HandleDueOffline(ThreadMembers<EventType> &members,
                        std::chrono::steady_clock::time_point armedAt);

  /**
   * The gesture of `key` on the hand: a press, or the release of the key the
   * hand holds (a release of another is ignored). One of the performer's
   * that finds nothing left to play starts the score over; the machine's
   * never do.
   */
  void OnInputEventRecursive(NoteEventType, bool isLeftHand, int key,
                             std::optional<float> velocity, bool loop,
                             bool byPerformer);
  /**
   * A gesture on the hand, `key` telling a release from that of another key:
   * see OnInputEventRecursive.
   */
  void OnGesture(NoteEventType, bool isLeftHand, int key,
                 std::optional<float> velocity, bool byPerformer);
  StaffMode Mode(bool isLeftHand) const;
  /**
   * Whether the hand's staff is one the performer plays — or the automatic
   * player, in their stead.
   */
  bool IsPerformed(bool isLeftHand) const;
  /** Whether the hand has voices and is in the mode. */
  bool HandIn(bool isLeftHand, StaffMode) const;
  /**
   * Whether a key the performer strikes is a note of the Notes staves
   * rather than a gesture on a Rhythm one. With one staff of each, the
   * Rhythm one gets the keys past the other's range, a minor third clear of
   * it, so that no key it might be played with strikes a chord instead.
   */
  bool IsNotesKey(int pitch) const;
  /**
   * A key of the Notes staves: it sounds as it is, and the performer is
   * followed in the score from it (see PerformanceFollower).
   */
  void OnPitchInput(NoteEventType, int pitch, std::optional<float> velocity);
  /** The track the keys of the Notes staves sound on. */
  TrackIndex NotesTrack() const;
  /**
   * Moves the Notes staves' voices, silently, to where the performer is
   * followed at.
   */
  void FollowTo(int tickWithRepeats);
  /**
   * Releases the Notes staves' chords none of whose keys is held any more,
   * as a release does in the Rhythm mode — once they are nearly over.
   */
  void ReleaseFollowedChords();
  /** Follows the Notes staves, any there are, from scratch. */
  void RebuildFollower();
  /** Lists the notes the automatic player plays the Notes staves with. */
  void RebuildAutoPlayNotes();
  /** Has the follower expect the next note where the Notes staves are. */
  void ResetFollower();
  /** Releases the keys the performer holds on the Notes staves. */
  void ReleasePlayedPitches();
  /** What the follower found of a note (see FollowerThread). */
  void OnFollowed(const FollowerThread::Followed &);
  /** Sends WrongNotes, from m_wrongNotes. */
  void PublishWrongNotes();
  /** Feeds the performance's tempo estimate an onset at the tick and time. */
  void ObserveTick(int tickWithRepeats, double ms);
  /**
   * Makes the transitions the current ones and tells the subscribers, with
   * nothing sounded.
   */
  void PublishTransitions(const std::map<TrackIndex, ChordTransition> &);
  /**
   * The hand a key the performer strikes is for (see OnInputEvent), if any.
   */
  std::optional<bool> PerformerHand(int pitch) const;
  /**
   * A staff changed modes: let go of what the hands hold, and have those that
   * play from now on start where the others were.
   */
  void OnStaffModesChanged();
  /**
   * Back to the loop's start from its end: a jump, but one the performance
   * carries on through, its tempo estimate moved back with the position
   * rather than started over. `before` is where the staves playing were next
   * due before the wrap, and `next` tells where they are after it.
   */
  void WrapLoop(int loopInTick, const Tick &before,
                const std::function<std::optional<Tick>()> &next);
  /** The voices of the staves not muted. */
  std::vector<const VoiceSequencer *> PlayingVoices() const;
  /**
   * Puts the pedal where the hands want it: down when the hands that are down
   * all stand within one and the same pedal span, up when they stand in
   * different spans or in none, unchanged when no hand is down.
   */
  void UpdatePedal();
  /**
   * Queues the pedal event for the pedal thread. A lift supersedes a pending
   * press. A press of the score's pedalling waits until the pedal has been up
   * for the dampers to act; the foot's is sent right away, the player's
   * timing being theirs.
   */
  void PostPedalEvent(PedalEvent event, bool byFoot = false);
  /**
   * Lifts the pedal, cutting what it sustains — then, if the foot is holding
   * it down, puts it back down for what is struck next.
   */
  void CutPedal();
  /**
   * Sends the events, several simultaneous strikes slightly spread and
   * shaded like a human's unless `strum` is false.
   */
  /**
   * `strum`: spreads the note-ons a little, at random. `rollMs`: strikes
   * them in the order given, this far apart instead (an arpeggio).
   */
  /**
   * `noteonDelays`, by pitch: strikes them this long after the others,
   * instead (a performance's).
   */
  void PostNoteEvents(
      NoteEvents events, bool strum = true,
      std::optional<double> rollMs = std::nullopt,
      const std::map<int, std::chrono::microseconds> &noteonDelays = {});

  /**
   * Feeds the performance's tempo estimate (m_tempo) the onset of the chords
   * the hand struck in this batch of transitions, if any — unless the hand is
   * a Follow one, which plays to that estimate rather than tells it anything.
   */
  void ObserveOnset(bool isLeftHand,
                    const std::map<TrackIndex, ChordTransition> &);
  /**
   * The tempo to time the chord's ornament with, in ticks per millisecond:
   * the performance's estimate once there is one, the score's tempo until
   * then.
   */
  double TicksPerMs(const IChord &) const;
  /** How the chord is to sound, struck now at the performance's tempo. */
  OrnamentSchedule ScheduleChord(const IChord &) const;
  /**
   * How far ahead of `strike` the hand is to come down on the chords due
   * there, in ticks, for the grace notes before them to be over by then: the
   * graces' length at the hand's tempo (see OrnamentSchedule::anticipation),
   * the longest across the voices struck; 0 when there are none.
   */
  int AnticipationTicks(const Hand &, const Tick &strike) const;
  /**
   * When the automatic player is to make the gesture striking the chords due
   * at `strike`, in ticks with repeats: ahead of them by their grace notes'
   * length (AnticipationTicks), and, if the hand is trilling, timed for the
   * trill step boundary nearest to that. A gesture takes effect when the
   * step under way ends, so one aimed at a boundary lands the resolution
   * within half a trill note of the beat, where one aimed at the beat itself
   * would fall anywhere in a step and wait out the rest of it. Never before
   * the events played last.
   */
  int AutoPlayStrikeTick(const Hand &, const Tick &strike);
  /**
   * Moves the track on to what the gesture struck — nothing for a release —
   * and returns the note events to send now. Returns none while the track is
   * mid-way through a timed ornament step: the move then waits for the step
   * to end, so that every note of a trill lasts its full length, the last one
   * included. A chord's closing notes, if any, sound first, the move
   * following them.
   */
  NoteEvents ProceedOnTrack(TrackIndex, const IChord *past,
                            std::optional<OrnamentSchedule> strike,
                            float velocity);
  /**
   * Starts sounding the schedule on the track from `start`: records it and
   * queues its first step's end if timed. Returns the first step's pitches,
   * for the caller to strike. The caller holds the mutex.
   */
  std::vector<int> Begin(TrackIndex, TrackSchedule &, OrnamentSchedule,
                         float velocity,
                         std::chrono::steady_clock::time_point start);
  /**
   * Ornament thread: the timed step on the track ended — sounds the next, or
   * makes the move a gesture asked for meanwhile.
   */
  void OnOrnamentStepDue(OrnamentStepDue);
  /** Queues the step's end in due-time order. The caller holds the mutex. */
  static void QueueOrnamentStep(std::deque<QueueEntry<OrnamentStepDue>> &,
                                OrnamentStepDue);
  /** Silences and forgets every track's schedule: a jump. */
  void CancelOrnaments();
  /** Sends TempoChanged. */
  void PublishTempo();
  /**
   * Output thread: sends to the synthesizers (ISynthesizerFeed), and tells
   * the observer. The only sender, so that what is sent stays in order (see
   * QueueOutput).
   */
  /** `due`: when it was due, if it was. */
  void SendOutput(EventVariant,
                  std::optional<std::chrono::steady_clock::time_point> due);
  /** Output thread: sends what is queued and due. */
  void SendDueOutput();
  /**
   * Queues the events for the output thread to send when due (now if not
   * given: before those timed), in order of due time, after those due at the
   * same time: the
   * other threads' output goes through it, so that a jump's cut comes after
   * all that was sent before and before all that is sent after it.
   */
  void QueueOutput(std::vector<QueueEntry<EventVariant>>);
  void QueueOutput(EventVariant);
  /**
   * A jump: what is queued for the output thread and not sent yet is dropped,
   * and the synthesizers cut what sounds (AllNotesOffEvent).
   */
  void CutOutput();
  bool HandIn(const Modes &, bool isLeftHand, StaffMode) const;
  bool IsNotesKey(const Modes &, int pitch) const;
  std::optional<bool> PerformerHand(const Modes &, int pitch) const;

  const InstrumentIndex m_instrument;

  Hand m_rightHand;
  Hand m_leftHand;
  //! The right hand's top (melody) voice, set only when the right hand has
  //! several voices. Lower voices are then attenuated so the melody stands out.
  const std::optional<TrackIndex> m_rightHandUpperVoice;
  const std::vector<const VoiceSequencer *> m_allVoices;
  const Tick m_finalTick;
  const PedalSequence m_pedalSequence;
  //! The span of m_pedalSequence the pedal is down in, if it is.
  std::optional<size_t> m_pedalSpan;

  // Read by the threads from the moment they start: initialized before them.
  bool m_finished = false;

  //! The pedal thread also carries the releases of notes struck under a pedal
  //! press still pending, held back until the press so that the pedal catches
  //! them.
  ThreadMembers<EventVariant> m_pedalThreadMembers;
  /** What the output thread is to send, sorted by due time (QueueOutput). */
  struct OutputQueue
  {
    std::deque<QueueEntry<EventVariant>> queue;
    std::mutex mutex;
  };
  OutputQueue m_output;
  //! Its queue is kept sorted by due time. Its mutex also guards m_tracks
  //! and m_ornamentGeneration.
  ThreadMembers<OrnamentStepDue> m_ornamentThreadMembers;
  //! The tracks with a struck chord on record: every ornamented one, and a
  //! plain one struck while an ornament was under way.
  std::map<TrackIndex, TrackSchedule> m_tracks;
  unsigned m_ornamentGeneration = 0;
  std::thread m_pedalThread;
  std::thread m_ornamentThread;
  /**
   * Sends to the synthesizers (SendDueOutput). Rendering offline, the main
   * thread, on its virtual clock, as the play thread is: what sounds when stays
   * the same from one render to the next.
   */
  std::unique_ptr<PlayThread> m_outputThread;
  const std::chrono::steady_clock::time_point m_epoch =
      std::chrono::steady_clock::now();

  /**
   * Where the performance is and how fast it goes: one estimate for the
   * staves the performer plays (ticks with repeats against the steady clock),
   * fed their onsets (see ObserveOnset). Reset on a jump, and started over
   * after a pause. The tick it was last fed: an onset struck by both hands,
   * not quite together, is one onset.
   */
  PositionTracker m_tempo{};
  std::optional<int> m_tempoTick;

  bool m_pedalDown = false;
  /**
   * Whether the pedal follows the foot (see SetFootPedalling), and where the
   * foot has it.
   */
  bool m_footPedalling = false;
  bool m_footDown = false;
  //! When the pedal was last lifted.
  std::chrono::steady_clock::time_point m_pedalLiftTime{};
  //! Counts the input events, to tell the notes struck since the pedal was
  //! last lifted (`m_liftSerial`) — those a pending press is to catch.
  unsigned m_inputSerial = 0;
  unsigned m_liftSerial = 0;
  //! The input event in which each sounding note, by track and pitch, was
  //! struck.
  std::map<std::pair<int, int>, unsigned> m_strikeSerial;
  std::mt19937 m_rng{0};
  std::uniform_int_distribution<int> m_delayDist{0, 30000};   // microseconds
  std::uniform_int_distribution<int> m_velocityDist{90, 110}; // percents

  muse::ValCh<std::map<TrackIndex, ChordTransition>> m_transitions;
  muse::async::Channel<AutoPlayEvent> m_handNoteEvent;
  muse::async::Channel<int /*tick*/, JumpReason> m_aboutToJumpPosition;
  muse::async::Channel<IGestureInput::Gesture> m_gestures;
  int m_autoPlayTick = 0;

  /**
   * The notation the sequencer plays, and the modes its hands were last
   * found in: the staff modes notify of another score's, too.
   */
  /** Resolved here, on the main thread, for the output thread. */
  const std::shared_ptr<ISynthesizerFeed> m_synthesizerFeed;
  std::atomic<bool> m_silent = false;
  /** See SetTimed. */
  std::atomic<bool> m_timed = false;
  const mu::notation::IMasterNotation *const m_notation;
  /** The staff modes, as last told (see SetStaffModes). */
  Modes m_staffModes;
  /** Those the hands were last moved for (see OnStaffModesChanged). */
  Modes m_modes;
  mu::notation::LoopBoundaries m_loop;
  std::mutex m_outputObserverMutex;
  std::unique_ptr<PlayedLog> m_playedLog;
  std::string m_playedLogPath;
  std::vector<PlayedLog::Bar> m_playedLogBars;
  std::function<void(const EventVariant &)> m_outputObserver;
  MainThreadPoster m_mainThreadPoster;
  muse::async::Channel<std::shared_ptr<const PositionTracker>> m_tempoChanged;

  /** What the Notes mode follows, staff by staff ([0]=right, [1]=left). */
  const std::array<std::vector<ScoreEvent>, 2> m_staffEvents;
  const std::vector<ScoreEvent> m_scoreEvents;
  std::shared_ptr<const PerformedScore> m_performed;
  std::optional<double> m_performanceRate;
  /** The next of the performance's pedal changes to play; none: to find. */
  std::optional<size_t> m_nextPedalChange;
  /** Whether the automatic player pedals as the performance did. */
  bool m_pedalByPerformance = false;
  /**
   * Each hand's loudest note performed at its last strike that had one
   * ([0]=right, [1]=left): for a strike none of whose notes was.
   */
  std::array<std::optional<float>, 2> m_performedLoudest;
  /** Each staff's notes, for the automatic player ([0]=right, [1]=left). */
  const std::array<std::vector<ScoreNote>, 2> m_staffNotes;
  struct AutoPlayNote
  {
    int tick = 0;
    NoteEventType type = NoteEventType::noteOn;
    int pitch = 0;
  };
  /** The Notes staves' notes struck and released, in order. */
  std::vector<AutoPlayNote> m_autoPlayNotes;
  /** The next of them to play. */
  size_t m_nextAutoPlayNote = 0;
  /** Each staff's lowest and highest pitch. */
  const std::array<std::pair<int, int>, 2> m_staffRanges;
  /** Null if the hands have no chord. */
  const IChord *const m_firstChord;
  /** Follows the Notes staves; nothing while no staff is in that mode. */
  FollowerThread m_follower;
  /** Where the Notes staves were last moved to by the follower. */
  std::optional<int> m_followedTick;
  /** The wrong keys held, and the chords each is wrong against. */
  std::map<int /*pitch*/, std::vector<const IChord *>> m_wrongNotes;
  muse::async::Channel<std::vector<const IChord *>> m_wrongNotesChannel;
  /** The keys held on the Notes staves, and the track each sounds on. */
  std::map<int /*pitch*/, TrackIndex> m_playedPitches;

  bool m_velocityRecordingEnabled = false;
  //! Whether the score's ornaments are played by the app (the automatic
  //! mode); otherwise every chord is struck plain.
  bool m_ornamentsEnabled = true;
};
} // namespace dgk
