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
#include "OrchestrionNotationPaintView.h"
#include "OrchestrionCommon/OrchestrionPalette.h"
#include "OrchestrionSequencer/IChord.h"
#include "OrchestrionSequencer/IOrchestrionSequencer.h"
#include "OrchestrionSequencer/IRest.h"
#include <QApplication>
#include <QClipboard>
#include <QGuiApplication>
#include <QImage>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QQuickWindow>
#include <QTimer>
#include <QVariantMap>
#include <QWheelEvent>
#include <algorithm>
#include <engraving/dom/bracket.h>
#include <engraving/dom/chord.h>
#include <engraving/dom/instrumentname.h>
#include <engraving/dom/masterscore.h>
#include <engraving/dom/measure.h>
#include <engraving/dom/note.h>
#include <engraving/dom/repeatlist.h>
#include <engraving/dom/segment.h>
#include <engraving/dom/staff.h>
#include <engraving/dom/system.h>
#include <engraving/dom/tie.h>
#include <engraving/rendering/iscorerenderer.h>
#include <engraving/rendering/paintoptions.h>
#include <engraving/types/constants.h>
#include <notation/imasternotation.h>
#include <project/inotationproject.h>
#include <notation/inotation.h>
#include <notation/inotationelements.h>
#include <notation/inotationinteraction.h>
#include <notation/inotationnoteinput.h>
#include <notation/inotationpainting.h>
#include <notation/inotationplayback.h>
#include <notation/inotationviewstate.h>
#include <translation.h>

#include <cmath>
#include <cstring>
#include <optional>
#include <random>

namespace dgk
{
namespace
{
// No dynamics verdict until the loudness curve holds this many gestures: a
// curve through two or three points fits the performer by construction (the
// same reasoning as the timing judgments' window).
constexpr std::size_t dynamicsMinKnots = 4;

// The staff-mode choice (see StaffModeSelector), pencilled left of the left
// cylinder, which rolls in to uncover it: how wide the room it takes is, how
// tall a sketch, and how far short of the room's right end its middle is, as
// fractions of a staff's height — so it zooms with the score. The room has
// space for the arrows to the sketch's left.
constexpr double staffSelectorLead = 2.3;
constexpr double staffSelectorSize = 0.8;
constexpr double staffSelectorInset = 0.8;

// How long the left cylinder takes to roll in or out; how long the staves'
// modes show when a score is opened, and how long after the pointer has left
// them.
constexpr int modesRollMs = 350;

// The zoom a score opens at: its staff spaces this many to the view's height,
// whatever the screen and whatever size the score is engraved at.
constexpr double defaultStaffSpacesPerViewHeight = 140;
constexpr int modesShownOnOpenMs = 4000;
constexpr int modesShownAfterLeavingMs = 1500;

// The colour a chord's notes are drawn in while a wrong key is held against it.
const QColor wrongNoteColor{200, 40, 40};

// The warp-bake animation: the score morphs from ideal to performed spacing
// (each step is a full horizontal relayout — cheap in linear view mode).
constexpr int warpAnimSteps = 18;
constexpr int warpAnimStepMs = 40;

// The post-take beat grid: one line per quarter note (the sequencer's tick
// resolution is 480 per quarter).
constexpr int beatGridTicks = 480;

// The treadmill ends: the number of stops the shading the belt turns into is
// built from (enough that the steps are invisible).
constexpr int rollShadeStops = 96;
//! How far the wrap's piecewise-linear slices are allowed to stray from the
//! true sine, in view pixels; the slice count follows from it and from the
//! radius. Each slice costs a drawImage call, and at a couple of dozen calls
//! an end that overhead is most of what the wrap costs — so no more of them
//! than the curve actually needs.
constexpr double rollWarpTolerance = 1.;

//! How many frames a strip may be carried along by shifting before it is
//! painted in full again — the backstop for anything that changed inside it
//! without the score scrolling.
constexpr int stripCacheMaxAge = 8;

// ...and the number of bands the cylinders' barrel lighting is built from.
constexpr int rollerShadeStops = 96;
// How tight the cylinders' specular band is, and how much of the bright metal
// it brings up.
constexpr double rollerGlossPower = 14.0;
constexpr double rollerGlossStrength = 0.85;
// The cylinders' corners, rounded off a touch so they read as turned metal
// rather than as cut rectangles.
constexpr double rollerCornerRadius = 4.0;

// The tacks that pin the parchment's end to the cylinder: how many down the
// sheet, how big their heads are, and how far in from the edge they are
// driven.
constexpr int tackCount = 7;
// Heads and their inset, and the shadow the parchment's cut end throws, as
// fractions of the cylinder's radius — hardware on the machine, so it grows
// and shrinks with it rather than staying a fixed number of screen pixels.
constexpr double tackRadiusRatio = 0.032;
constexpr double tackInsetRatio = 0.071;
constexpr double paperEdgeShadowRatio = 0.035;
//! Over how much of the turn the tacks fade in, rather than popping into
//! existence at the silhouette (where they cross the barrel in a frame or two
//! and would strobe).
constexpr double tackFadeIn = 0.25;

// The parchment's own thickness, as radius gained per turn wound on, and how
// fat a roll is allowed to get relative to its core.
constexpr double paperThicknessPerTurn = 0.9;
constexpr double maxWrapGrowth = 1.7;

// The grain both the parchment and the cylinders wear: a tile of faint
// flecks, drawn at this many view pixels each, so it reads as grain at any
// zoom. Kept dark-biased — paper takes dirt more readily than it takes light.
constexpr int grainTileSize = 64;
constexpr double grainPixelSize = 1.0;
constexpr int grainDarkAlpha = 14;
constexpr int grainLightAlpha = 8;
// Metal holds less of it than paper does.
constexpr double rollerGrainStrength = 0.55;
} // namespace

OrchestrionNotationPaintView::OrchestrionNotationPaintView(QQuickItem *parent)
    : mu::notation::NotationPaintView(parent), m_fader(
                                                   [this]
                                                   {
                                                     m_stripsDirty = true;
                                                     update();
                                                   }),
      m_timingOverlay(
          [this]
          {
            m_stripsDirty = true;
            update();
          }),
      m_follower(*this), m_kineticScroller([this](qreal physicalDx)
                                           { return moveCanvasBy(physicalDx); })
{
  m_clock.start();
  m_modesRevealAnimation.setDuration(modesRollMs);
  m_modesRevealAnimation.setEasingCurve(QEasingCurve::InOutCubic);
  connect(&m_modesRevealAnimation, &QVariantAnimation::valueChanged, this,
          [this](const QVariant &reveal)
          {
            m_modesReveal = reveal.toDouble();
            m_stripsDirty = true;
            update();
          });
  m_modesHideTimer.setSingleShot(true);
  m_modesHideTimer.callOnTimeout(this,
                                 [this]
                                 {
                                   if (!m_pointerOverModes && !m_modesHeld)
                                     revealModes(false);
                                 });
  m_warpTimer.setInterval(warpAnimStepMs);
  m_warpTimer.callOnTimeout([this] { applyWarpStep(); });
  // NOTE: nothing subscribes to currentThemeChanged() here, although the
  // highlights, loop markers and beat grid are all painted from the
  // palette: AbstractNotationPaintView already redraws on it from
  // onNotationSetup(), and a second subscription from the same receiver
  // would replace that one (or assert, being SetOnce by default).
}

OrchestrionNotationPaintView::~OrchestrionNotationPaintView()
{
  if (scoreTargets())
    scoreTargets()->setLocator(nullptr);
}

bool OrchestrionNotationPaintView::tempoVisualizationEnabled() const
{
  return sequencerConfiguration()->tempoVisualizationEnabled();
}

void OrchestrionNotationPaintView::subscribe(
    const IOrchestrionSequencer &sequencer,
    const IModifiableItemRegistry &registry)
{
  sequencer.ChordTransitions().onReceive(
      this,
      [this, &sequencer](std::map<TrackIndex, ChordTransition> transitions)
      {
        handleAged(sequencer, [&] { OnTransitions(transitions); });
        m_stripsDirty = true;
        update();
      });

  registry.ModifiedChanged().onNotify(
      this, [this] { update(); }, muse::async::Asyncable::Mode::SetReplace);

  sequencer.WrongNotes().onReceive(
      this,
      [this](const std::vector<const IChord *> &chords)
      {
        m_wrongChords = chords;
        m_stripsDirty = true;
        update();
      });

  // The raw controller velocity of each gesture, for the dynamics scoring:
  // the event precedes the transitions batch the gesture causes.
  sequencer.HandNoteEvents().onReceive(
      this,
      [this, &sequencer](const AutoPlayEvent &event)
      {
        handleAged(
            sequencer,
            [&]
            {
              if (event.type == NoteEventType::noteOn)
                m_pendingHandVelocity[event.isLeftHand ? 1 : 0] =
                    event.velocity;

              // Record the take's raw events, for the post-take replay — part
              // of the grading apparatus (without it, the play button is plain
              // metronomic playback).
              if (!sequencerConfiguration()->gradingEnabled())
                return;
              // A note-on while the previous take's stats are stale begins a
              // new take (this event precedes the transitions batch that
              // restarts the stats).
              if (orchestrion()->player()->IsReplaying())
                return; // the replay's own events aren't a new performance
              const bool newTake =
                  event.type == NoteEventType::noteOn &&
                  (m_timingStatsStale || m_replayEvents.empty());
              if (newTake)
              {
                m_replayEvents.clear();
                m_replayClock.restart();
                m_replayStartTick = std::numeric_limits<int>::max();
                m_takeOver = false;
                // From here on, the play button is the metronomic playback
                // again — until this take, in turn, is over.
                orchestrion()->player()->SetReplayTake(std::nullopt);
              }
              else if (m_replayEvents.empty())
                return; // a stray release before any take began
              m_replayEvents.push_back(
                  {newTake ? 0
                           : static_cast<int>(
                                 static_cast<double>(m_replayClock.elapsed()) -
                                 m_eventAgeMs),
                   event.type, event.isLeftHand, event.velocity});
              // A release arriving after the take ended still belongs to it:
              // keep the pushed copy complete, so replayed notes don't ring
              // forever.
              if (m_timingStatsStale && !newTake)
                pushReplayTake();
            });
      });

  if (const auto &transitions = sequencer.GetCurrentTransitions();
      !transitions.empty())
    OnTransitions(transitions);

  sequencer.AboutToJumpPosition().onReceive(this,
                                            [this](int, JumpReason reason)
                                            {
                                              m_kineticScroller.stop();
                                              // The position jumps: forget the
                                              // tempo estimate and re-frame at
                                              // the new location on the next
                                              // transitions.
                                              m_readingFocus.clear();
                                              // ...except for a click on the
                                              // page: what it jumps to is
                                              // under the pointer, on the page
                                              // already, so the follower stays
                                              // suspended (onMousePressed) and
                                              // the next struck note re-frames.
                                              // Likewise for a staff-mode
                                              // choice, the position staying
                                              // where it was.
                                              if (reason != JumpReason::Click &&
                                                  reason != JumpReason::Realign)
                                                m_follower.jump();
                                              m_focusUtick.reset();
                                              m_resumeUtick.reset();
                                              m_estimator.reset();
                                              m_loudness.clear();
                                              m_tempoVizModel.clear();
                                              m_boxes.clear();
                                              m_fader.clear();
                                              // An interruption: the timing
                                              // stats restart when playing
                                              // resumes (readable until then).
                                              m_timingStatsStale = true;
                                              endTake();
                                              // Past the last chord there is
                                              // nothing for the follower to
                                              // frame: the end is shown here.
                                              if (reason == JumpReason::End)
                                                showEnd();
                                              update();
                                            });
}

void OrchestrionNotationPaintView::handleAged(
    const IOrchestrionSequencer &sequencer, const std::function<void()> &handle)
{
  using namespace std::chrono;
  m_eventAgeMs = std::max(0.0, duration<double, std::milli>(
                                   steady_clock::now() - sequencer.EventTime())
                                   .count());
  handle();
  m_eventAgeMs = 0.0;
}

void OrchestrionNotationPaintView::OnTransitions(
    const std::map<TrackIndex, ChordTransition> &transitions)
{
  // Onsets driving the estimate, grouped per hand (= staff): the voices on a
  // staff are played by the same gestures, so they share one tracker. Each
  // hand's sounding onset is a tempo observation for it, at its
  // playback-unrolled tick. (The page scroll is fed per voice, through
  // m_readingFocus, below.)
  std::map<int /*staff*/, double /*utick*/> soundingTicks;
  // The gesture's controller velocity per hand, when the device measures one:
  // the dynamics judgments' input.
  std::map<int /*staff*/, double> soundingVelocity;
  std::map<int /*staff*/, int> presentScoreTicks; // engraved position
  std::map<int /*staff*/, const mu::engraving::EngravingItem *> presentAnchors;
  // Where to place a hand's timing gauge if its onset gets judged: the union
  // of the boxes of the notes it struck this batch, plus the staff's edges so
  // the gauge keeps clear of the staff lines.
  struct StaffHit
  {
    QRectF rect;
    double spatium = 1.0;
    double staffTop = 0.0;
    double staffBottom = 0.0;
    // The struck notes' engraving items, for the tempo-warped shadow copies.
    std::vector<mu::engraving::EngravingItem *> items;
  };
  std::map<int /*staff*/, StaffHit> staffHits;

  for (const auto &[track, transition] : transitions)
  {
    if (GetPastChord(transition))
    {
      // The note on this track just ended. Instead of dropping its highlight
      // instantly, hand it to the fader so it fades out (while any new note
      // below lights up at full strength).
      if (const auto it = m_boxes.find(track.id()); it != m_boxes.end())
      {
        m_fader.add(it->second);
        m_boxes.erase(it);
      }
    }

    const IMelodySegment *present = GetPresentThing(transition);
    const IChord *future = GetFutureChord(transition);

    // The onset of a thing on this track — its engraved x (the follow's
    // coordinate) and unrolled tick — taken from the segment element rather
    // than the hugging box, whose width includes ties. Nothing for a voice
    // blank, which no engraving segment represents.
    const auto onsetOf =
        [&](const IMelodySegment *item) -> std::optional<ReadingFocus::Onset>
    {
      if (!item)
        return std::nullopt;
      const auto *segment = chordRegistry()->GetSegment(item);
      const auto *el = segment ? segment->element(track.value) : nullptr;
      if (!el)
        return std::nullopt;
      return ReadingFocus::Onset{item->GetBeginTick().withRepeats,
                                 el->pageBoundingRect().center().x()};
    };
    // Fed for every track in the batch, gap rests included: the sequencer has
    // moved the hand there, visible or not. A voice struck — or moved on, in
    // the Notes mode, which never releases it — says nothing of its next
    // chord, which the sequencer knows: without it, the focus would fall on
    // another voice's next, however far ahead.
    const IChord *next = future;
    if (!next && present)
      if (const auto sequencer = orchestrion()->sequencer())
        next = sequencer->GetNextChord(track);
    m_readingFocus.onTransition(track.staffIndex(), track.id(),
                                onsetOf(present), onsetOf(next));

    const auto thing = present ? present : future;
    if (!thing)
      continue;

    const auto segment = chordRegistry()->GetSegment(thing);
    if (!segment)
      // Could be a voice blank, which isn't represented by an engraving segment
      continue;
    const std::vector<mu::engraving::EngravingItem *> items =
        getRelevantItems(track, segment, thing->AsChord());
    const auto invisible = std::all_of(
        items.begin(), items.end(),
        [](const auto item)
        {
          if (const auto rest = dynamic_cast<mu::engraving::Rest *>(item))
            return rest->isGap();
          else
            return false;
        });
    if (invisible)
      continue;
    mu::engraving::RectF huggingBox;
    for (const auto item : items)
      huggingBox = huggingBox.united(item->pageBoundingRect());
    const auto huggingRect = huggingBox.toQRectF();
    const auto spatium = items.front()->spatium();
    const bool active = present != nullptr;
    // The other staff's notes the chord plays (see GetGatheredChords) are in
    // its box: one box across both staves, for the one gesture.
    mu::engraving::RectF boxRect = huggingBox;
    if (const IChord *chord = thing->AsChord())
      for (const mu::engraving::Chord *gathered : chord->GetGatheredChords())
        for (const auto item :
             getRelevantItems(TrackIndex{static_cast<int>(gathered->track())},
                              gathered->segment()))
          boxRect = boxRect.united(item->pageBoundingRect());
    Highlight &box = m_boxes[track.id()];
    box.rect =
        boxRect.toQRectF().adjusted(-spatium, -spatium, spatium, spatium);
    box.spatium = spatium;
    // A ringing note is highlighted at full strength, the next note sits
    // faintly pre-lit. (Decaying the intensity over the note's ring would
    // need a render timer feeding a ring level here.)
    box.color =
        paletteColor(uiConfiguration()->currentTheme(), paletteKeys::highlight);
    box.intensity = active ? 1.0 : 0.3;

    if (active)
    {
      // The hand's own notes: the box may reach into the other staff.
      const QRectF own =
          huggingRect.adjusted(-spatium, -spatium, spatium, spatium);
      StaffHit &hit = staffHits[track.staffIndex()];
      hit.rect = hit.rect.isNull() ? own : hit.rect.united(own);
      hit.spatium = spatium;
      hit.items.insert(hit.items.end(), items.begin(), items.end());
      if (const mu::engraving::System *system = segment->measure()->system())
      {
        hit.staffTop = system->staffYpage(track.staffIndex());
        hit.staffBottom = hit.staffTop + 4.0 * spatium; // the 5 staff lines
      }
      else
      {
        hit.staffTop = hit.rect.top();
        hit.staffBottom = hit.rect.bottom();
      }
    }

    // This track's struck chord, for the estimate. A rest is "present" too —
    // the voice moves onto it as the chord before it is released — but that
    // is not an onset: fed as one, it lands a few ms after the release, and
    // the tracker reads a note's worth of ticks over next to no time as a
    // tempo of thousands of bpm.
    if (const auto el = segment->element(track.value);
        el && GetPresentChord(transition))
    {
      // Collapse a staff's voices into one onset (its latest), carrying the
      // playback-unrolled tick — continuous through repeats, voltas and jumps
      // — for the musical-tempo readout and the timing judgments.
      const int hand = track.staffIndex();
      const double utick =
          static_cast<double>(present->GetBeginTick().withRepeats);
      // The gesture's controller velocity (cached from HandNoteEvents just
      // before this batch), for the dynamics judgments.
      const std::optional<float> &velocity =
          m_pendingHandVelocity[hand > 0 ? 1 : 0];
      const auto it = soundingTicks.find(hand);
      if (it == soundingTicks.end() || utick > it->second)
      {
        soundingTicks[hand] = utick;
        if (velocity)
          soundingVelocity[hand] = *velocity;
        else
          soundingVelocity.erase(hand);
        presentScoreTicks[hand] = segment->tick().ticks();
        presentAnchors[hand] = el;
      }
    }
  }

  // A replay of the finished take: the review visuals (marks, ribbon, warp,
  // stats) stay frozen for comparison with what is heard; only the follower
  // (scroll) and the note highlights track the replayed events.
  const bool replaying = orchestrion()->player()->IsReplaying();

  // Which hands are about to have their estimate restarted (they had coasted
  // to a stop): their loudness curve restarts with it. Asked before the
  // estimator consumes this batch, which is what clears the coast.
  std::vector<int> resumingHands;
  for (const auto &[staff, utick] : soundingTicks)
    if (m_estimator.isCoasting(staff))
      resumingHands.push_back(staff);

  // When the onsets were played, not when this thread got to them
  const double nowMs = static_cast<double>(m_clock.elapsed()) - m_eventAgeMs;
  const PositionEstimator::Feedback feedback =
      m_estimator.onOnsets(nowMs, soundingTicks);
  const auto dynamicsJudgments =
      judgeDynamics(nowMs, soundingVelocity, resumingHands);
  // The machine-played hand is tracked (its onsets feed the estimate and the
  // viz) but never judged, and it is synchronised with the performer by
  // construction: it is not a performance.
  // Orchestrion is played with two hands: staff 0 is the right, staff 1 the
  // left. The estimator declines unless both are warmed up and playing.
  const auto handSync = isPerformedStaff(0) && isPerformedStaff(1)
                            ? m_estimator.asynchrony(0, 1, nowMs)
                            : std::optional<PositionEstimator::Judgment>{};

  // What the page keeps in view — the leading hand's reading (see
  // ReadingFocus) — and the barrier ahead of it.
  const std::optional<ReadingFocus::Onset> focus = m_readingFocus.focus();
  const std::optional<ReadingFocus::Onset> leader =
      m_readingFocus.leaderOnset();
  const std::optional<BarrierAhead> ahead =
      focus ? nextBarrier(focus->utick) : std::nullopt;
  m_focusUtick = focus ? std::optional{focus->utick} : std::nullopt;
  m_resumeUtick = ahead ? ahead->resumeUtick : std::nullopt;
  const auto xOf = [](const std::optional<ReadingFocus::Onset> &onset)
  { return onset ? std::optional{onset->x} : std::nullopt; };
  m_follower.onEvents(!soundingTicks.empty(), xOf(leader ? leader : focus),
                      xOf(focus),
                      ahead ? std::optional{ahead->barrier} : std::nullopt);

  // Feed the debug tempo strip: the onsets the estimate reacted to, and each
  // hand's re-fitted curve (replaced wholesale per onset).
  for (const auto &[staff, tMs] : feedback.onsetTMs)
  {
    m_tempoVizModel.addOnset(tMs, staff);
    m_tempoVizModel.setSmoothedCurve(staff,
                                     m_estimator.smoothedBpmCurve(staff));
  }
  // The cached velocities were for this batch only.
  m_pendingHandVelocity[0].reset();
  m_pendingHandVelocity[1].reset();

  // Track the take's earliest struck score tick: where its replay rewinds to.
  if (!replaying)
    for (const auto &[staff, tick] : presentScoreTicks)
      m_replayStartTick = std::min(m_replayStartTick, tick);

  // Playing has resumed after an interruption: the error stats start a fresh
  // take. (It stays readable while interrupted; only the resume clears it.)
  if (m_timingStatsStale && !soundingTicks.empty() && !replaying)
  {
    m_timingOverlay.reset();
    m_timingStatsStale = false;
    m_finalScoreShown = false;
    m_takeOnsetRecords.clear();
    clearPerformanceWarp();
    dismissFinalScore();
    emit smoothingTunerVisibleChanged();
  }

  // The game feedback: an error gauge next to the struck notes — above the
  // staff for the right hand, below for the left — and the hand's revised
  // judgments into the overlay (moving still-showing markers, re-binning the
  // box plot). The newest onset's judgment is the window's last.
  if (sequencerConfiguration()->gradingEnabled() && !replaying)
  {
    // Every sounding manual onset gets its marks (gauge, ribbon point, take
    // record) up front, in a pending state: the judgments fill them in as
    // they arrive — retroactively for the take's first onsets, which are
    // only judged once the spline has warmed up.
    for (const auto &[staff, tMs] : feedback.onsetTMs)
    {
      if (!isPerformedStaff(staff))
        continue;
      if (const auto it = staffHits.find(staff); it != staffHits.end())
      {
        const StaffHit &hit = it->second;
        const bool below = staff > 0; // left hand
        m_timingOverlay.addGauge(staff, tMs, hit.rect, hit.spatium, below,
                                 below ? hit.staffBottom : hit.staffTop,
                                 hit.items);
      }
      if (const auto tickIt = presentScoreTicks.find(staff);
          tickIt != presentScoreTicks.end())
        m_takeOnsetRecords.push_back(
            {staff, tMs, tickIt->second, soundingTicks.at(staff),
             static_cast<double>(m_replayClock.elapsed()) - m_eventAgeMs,
             presentAnchors.at(staff)});
    }
    for (const auto &[staff, window] : feedback.judgments)
      if (!window.empty() && isPerformedStaff(staff))
        m_timingOverlay.updateJudgments(staff, window);
    if (handSync && sequencerConfiguration()->handSyncScoreEnabled())
      m_timingOverlay.addSyncSample(handSync->tMs, handSync->errorMs);
    if (sequencerConfiguration()->dynamicsScoreEnabled())
      for (const auto &[staff, window] : dynamicsJudgments)
        m_timingOverlay.updateDynamicsJudgments(staff, window);
  }

  // End of the piece: nothing is sounding (notes *and* rests) and nothing is
  // upcoming on any voice — the last notes were just released — so raise the
  // final-score banner, once. (While a chord sounds or a rest passes, its
  // transition is a *present* state carrying no future, so both must be
  // absent to distinguish the true end; a mid-piece release holds a future
  // chord or a present rest instead.)
  if (!m_finalScoreShown && !replaying &&
      sequencerConfiguration()->gradingEnabled())
    if (const auto sequencer = orchestrion()->sequencer())
    {
      const auto &current = sequencer->GetCurrentTransitions();
      const bool done = !current.empty() &&
                        std::all_of(current.begin(), current.end(),
                                    [](const auto &entry) {
                                      return !GetFutureChord(entry.second) &&
                                             !GetPresentThing(entry.second);
                                    });
      if (done)
      {
        // The take is over: review time. Ends (and re-fits) the take before
        // the banner reads its score, so the verdict is the full-hindsight
        // one.
        endTake();
        if (const auto score = m_timingOverlay.takeFinalScore())
        {
          m_finalScoreShown = true;
          m_finalScore = *score;
          m_finalScoreBreakdown = m_timingOverlay.takeScoreBreakdown();
          m_finalScoreMetrics.clear();
          for (const auto &metric : m_timingOverlay.takeScoreMetrics())
            m_finalScoreMetrics.append(QVariantMap{{"label", metric.label},
                                                   {"score", metric.score},
                                                   {"detail", metric.detail}});
          emit finalScoreChanged();
          // endTake's visibility emit preceded m_finalScoreShown: re-emit.
          emit smoothingTunerVisibleChanged();
        }
      }
    }
}

std::map<int, std::vector<PositionEstimator::Judgment>>
OrchestrionNotationPaintView::judgeDynamics(
    double nowMs, const std::map<int, double> &velocities,
    const std::vector<int> &resumingHands)
{
  // The same retrospective principle as the timing judgments, over a loudness
  // curve instead of a position one: a gesture's velocity is (re-)measured
  // against the smoothed swell as later gestures refine it. The residual is
  // already the error (a velocity fraction) — no time conversion. Only
  // gestures whose device measures velocity contribute.
  std::map<int, std::vector<PositionEstimator::Judgment>> windows;
  for (const auto &[staff, velocity] : velocities)
  {
    auto it = m_loudness.find(staff);
    if (it == m_loudness.end())
      it = m_loudness
               .emplace(staff,
                        PositionSmoother{
                            sequencerConfiguration()->tempoSmoothingMemory()})
               .first;
    else if (std::find(resumingHands.begin(), resumingHands.end(), staff) !=
             resumingHands.end())
      // The performer stopped and resumed: the wound-down swell says nothing
      // about the dynamics they resume with.
      it->second.reset();
    PositionSmoother &smoother = it->second;
    smoother.addObservation(nowMs, velocity);
    if (smoother.knots().size() < dynamicsMinKnots)
      continue;
    std::vector<PositionEstimator::Judgment> window;
    const auto residuals = smoother.residuals();
    window.reserve(residuals.size());
    for (const auto &residual : residuals)
      window.push_back({residual.time, residual.error});
    windows[staff] = std::move(window);
  }
  return windows;
}

bool OrchestrionNotationPaintView::isPerformedStaff(int staff) const
{
  const StaffMode mode = staffModes()->mode(staff);
  return mode == StaffMode::notes || mode == StaffMode::rhythm;
}

void OrchestrionNotationPaintView::endTake()
{
  if (!m_takeOver)
  {
    m_takeOver = true;
    // The live judgments freeze with whatever hindsight the bounded
    // smoothing window happened to give them; the take's final verdicts
    // (ribbon, marks, stats, warp) come from one full-hindsight re-fit —
    // the same fit the γ slider explores, so the slider then only changes
    // anything when γ actually changes.
    refitTakeJudgments();
  }
  pushReplayTake();
  bakePerformanceWarp();
}

void OrchestrionNotationPaintView::refitTakeJudgments()
{
  if (m_takeOnsetRecords.empty())
    return;
  const double memory = sequencerConfiguration()->tempoSmoothingMemory();

  // Per staff, the take's raw observations, in onset order.
  std::map<int, std::vector<std::pair<double, double>>> observations;
  for (const TakeOnsetRecord &record : m_takeOnsetRecords)
    observations[record.staff].emplace_back(record.tMs, record.utick);
  for (const auto &[staff, obs] : observations)
  {
    const auto window = PositionEstimator::refitTake(obs, memory);
    if (!window.empty())
      m_timingOverlay.updateJudgments(staff, window);
  }
}

void OrchestrionNotationPaintView::pushReplayTake()
{
  const auto player = orchestrion()->player();
  if (!sequencerConfiguration()->gradingEnabled())
  {
    player->SetReplayTake(std::nullopt);
    return;
  }
  if (m_replayEvents.empty() ||
      m_replayStartTick == std::numeric_limits<int>::max())
    return;
  switch (orchestrion()->playMode())
  {
  case PlayMode::replayPerformance:
    player->SetReplayTake(ReplayTake{m_replayStartTick, m_replayEvents});
    break;
  case PlayMode::replayFittedTempo:
    player->SetReplayTake(ReplayTake{m_replayStartTick, fittedTempoEvents()});
    break;
  case PlayMode::metronome:
    player->SetReplayTake(std::nullopt);
    break;
  }
}

std::vector<ReplayEvent> OrchestrionNotationPaintView::fittedTempoEvents() const
{
  // Per hand, the take onsets' final fitted errors over the recording's
  // clock. (Staff 0 is the right hand, the rest the left — the same grouping
  // that routes the input events.)
  std::map<bool /*isLeft*/, std::vector<std::pair<double, double>>> errors;
  for (const TakeOnsetRecord &record : m_takeOnsetRecords)
    if (const auto error =
            m_timingOverlay.takeErrorAt(record.staff, record.tMs))
      errors[record.staff > 0].emplace_back(record.eventMs, *error);
  for (auto &[isLeft, series] : errors)
    std::sort(series.begin(), series.end());

  // The fitted error at any event time, by linear interpolation between the
  // hand's onsets (clamped at the take's ends). A Follow staff has no
  // judgments, hence no series: its events replay as recorded.
  const auto errorAt = [&errors](bool isLeft, double ms)
  {
    const auto it = errors.find(isLeft);
    if (it == errors.end() || it->second.empty())
      return 0.0;
    const auto &series = it->second;
    if (ms <= series.front().first)
      return series.front().second;
    if (ms >= series.back().first)
      return series.back().second;
    const auto next =
        std::lower_bound(series.begin(), series.end(), std::make_pair(ms, 0.0));
    const auto prev = std::prev(next);
    const double span = next->first - prev->first;
    const double frac = span > 0.0 ? (ms - prev->first) / span : 0.0;
    return prev->second + frac * (next->second - prev->second);
  };

  std::vector<ReplayEvent> events = m_replayEvents;
  // error = actual − fitted, so the fitted arrival is the shift-back.
  double lastMs[2] = {-std::numeric_limits<double>::infinity(),
                      -std::numeric_limits<double>::infinity()};
  for (ReplayEvent &event : events)
  {
    double ms = event.ms - errorAt(event.isLeftHand, event.ms);
    // Keep each hand's event order: a release hopping over the next strike
    // would make the sequencer cut the wrong chord.
    double &prev = lastMs[event.isLeftHand ? 1 : 0];
    ms = std::max(ms, prev);
    prev = ms;
    event.ms = static_cast<int>(std::lround(ms));
  }
  std::stable_sort(events.begin(), events.end(),
                   [](const ReplayEvent &a, const ReplayEvent &b)
                   { return a.ms < b.ms; });
  if (!events.empty())
  {
    const int firstMs = events.front().ms;
    for (ReplayEvent &event : events)
      event.ms -= firstMs;
  }
  return events;
}

void OrchestrionNotationPaintView::bakePerformanceWarp(bool animate)
{
  // The take is (or may be) over: the tuning slider shows/hides with it.
  emit smoothingTunerVisibleChanged();

  if (m_warpBaked ||
      !sequencerConfiguration()->timeProportionalSpacingEnabled() ||
      m_takeOnsetRecords.size() < 2)
    return;

  // Each onset's final, spline-settled fitted arrival time.
  struct Point
  {
    int scoreTick;
    double utick;
    double fittedMs;
    double tMs;
  };
  std::vector<Point> points;
  points.reserve(m_takeOnsetRecords.size());
  for (const TakeOnsetRecord &record : m_takeOnsetRecords)
    if (const auto error =
            m_timingOverlay.takeErrorAt(record.staff, record.tMs))
      points.push_back(
          {record.scoreTick, record.utick, record.tMs - *error, record.tMs});
  if (points.size() < 2)
    return;
  std::sort(points.begin(), points.end(),
            [](const Point &a, const Point &b) { return a.tMs < b.tMs; });

  // The take's constant-tempo reference: the line through its end onsets.
  const Point &first = points.front();
  const Point &last = points.back();
  const double span = last.fittedMs - first.fittedMs;
  if (span <= 0.0 || last.utick <= first.utick)
    return;
  const double refTempo = (last.utick - first.utick) / span;

  // The warped position per onset, folded back into score-tick space (a
  // repeat pass's tick offset cancels within the pass); the engraved bar of
  // a repeated section gets its *last* pass.
  std::map<int, std::pair<double /*tMs*/, double /*warped*/>> byScoreTick;
  for (const Point &p : points)
  {
    const double warpedUtick =
        first.utick + refTempo * (p.fittedMs - first.fittedMs);
    const double warped = warpedUtick - (p.utick - p.scoreTick);
    const auto it = byScoreTick.find(p.scoreTick);
    if (it == byScoreTick.end() || it->second.first < p.tMs)
      byScoreTick[p.scoreTick] = {p.tMs, warped};
  }

  // Assemble the layout table: sorted, monotonic, anchored so the first
  // onset keeps its place and the rest warps around it.
  std::vector<std::pair<int, double>> table;
  table.reserve(byScoreTick.size());
  double running = std::numeric_limits<double>::lowest();
  for (const auto &[tick, entry] : byScoreTick)
  {
    running = std::max(running, entry.second);
    table.emplace_back(tick, running);
  }
  const double shift = table.front().first - table.front().second;
  for (auto &[tick, warped] : table)
    warped += shift;

  m_warpTable = std::move(table);
  m_warpBaked = true;
  if (animate)
  {
    m_warpProgress = 0.0;
    m_warpTimer.start();
    return;
  }

  // Instant (re-tuning): apply the final table in one step.
  m_warpTimer.stop();
  m_warpProgress = 1.0;
  const auto masterNotation = projectSession()->masterNotation();
  if (const auto master =
          masterNotation ? masterNotation->masterScore() : nullptr)
  {
    master->setLayoutTickWarp(m_warpTable);
    master->doLayout();
  }
  m_timingOverlay.setWarpProgress(1.0);
  constrainScorePosition();
  update();
}

void OrchestrionNotationPaintView::retuneTake()
{
  refitTakeJudgments();

  // The layout warp and the fitted-tempo replay derive from the fitted
  // errors: rebuild them in place, without the animation.
  if (m_warpBaked)
  {
    m_warpBaked = false;
    bakePerformanceWarp(false);
  }
  if (m_takeOver)
    pushReplayTake();
  update();
}

bool OrchestrionNotationPaintView::smoothingTunerVisible() const
{
  return (m_timingStatsStale || m_finalScoreShown) &&
         !m_takeOnsetRecords.empty() &&
         sequencerConfiguration()->gradingEnabled();
}

double OrchestrionNotationPaintView::tempoSmoothing() const
{
  return sequencerConfiguration()->tempoSmoothingMemory();
}

void OrchestrionNotationPaintView::setTempoSmoothing(double memory)
{
  memory = std::clamp(memory, 0.05, 0.98);
  if (qFuzzyCompare(memory, sequencerConfiguration()->tempoSmoothingMemory()))
    return;
  sequencerConfiguration()->setTempoSmoothingMemory(memory);
  m_estimator.setMemory(memory); // future takes fit live with it
  retuneTake();                  // this take re-fits right now
  emit tempoSmoothingChanged();
}

void OrchestrionNotationPaintView::applyWarpStep()
{
  m_warpProgress =
      std::min(1.0, m_warpProgress + 1.0 / static_cast<double>(warpAnimSteps));
  // Ease out: fast start, gentle landing.
  const double eased = 1.0 - std::pow(1.0 - m_warpProgress, 3.0);
  auto table = m_warpTable;
  for (auto &[tick, warped] : table)
    warped = (1.0 - eased) * tick + eased * warped;

  const auto masterNotation = projectSession()->masterNotation();
  const auto master = masterNotation ? masterNotation->masterScore() : nullptr;
  if (!master)
  {
    m_warpTimer.stop();
    return;
  }
  master->setLayoutTickWarp(std::move(table));
  master->doLayout();
  m_timingOverlay.setWarpProgress(eased);
  if (m_warpProgress >= 1.0)
  {
    m_warpTimer.stop();
    constrainScorePosition();
  }
  update();
}

void OrchestrionNotationPaintView::clearPerformanceWarp()
{
  m_warpTimer.stop();
  m_warpProgress = 0.0;
  m_warpBaked = false;
  m_warpTable.clear();
  m_timingOverlay.setWarpProgress(0.0);
  const auto masterNotation = projectSession()->masterNotation();
  const auto master = masterNotation ? masterNotation->masterScore() : nullptr;
  if (master && master->hasLayoutTickWarp())
  {
    master->setLayoutTickWarp({});
    master->doLayout();
    constrainScorePosition();
    update();
  }
}

void OrchestrionNotationPaintView::dismissFinalScore()
{
  if (m_finalScore < 0)
    return;
  m_finalScore = -1;
  m_finalScoreBreakdown.clear();
  m_finalScoreMetrics.clear();
  emit finalScoreChanged();
}

void OrchestrionNotationPaintView::connectFrameTick(QQuickWindow *window)
{
  if (m_frameTickConnection)
    disconnect(m_frameTickConnection);
  if (!window)
    return;
  // afterAnimating is emitted on the GUI thread once per frame, after the
  // declarative animations have advanced and before the scene graph is
  // synchronised — so the canvas placement and the repaint it dirties land in
  // that same frame, at the display's own cadence.
  m_frameTickConnection = connect(window, &QQuickWindow::afterAnimating, this,
                                  [this] { onFrameTick(); });
}

void OrchestrionNotationPaintView::onFrameTick()
{
  const double nowMs = static_cast<double>(m_clock.elapsed());
  // The estimate is told that time has passed, so a hand whose next note is
  // overdue winds down instead of extrapolating for ever; then the scroll
  // advances in step with the display (asking the estimate about the jump
  // ahead, if any).
  m_estimator.heartbeat(nowMs);
  m_follower.frameTick();

  // The debug tempo strip's live trace: each tracked hand's current tempo.
  if (!sequencerConfiguration()->tempoVisualizationEnabled())
    return;
  std::vector<TempoVizModel::HandTempo> samples;
  for (int staff = 0; staff < 2; ++staff)
    if (const auto bpm = m_estimator.bpm(staff))
      samples.push_back({staff, *bpm, m_estimator.isCoasting(staff)});
  if (!samples.empty())
    m_tempoVizModel.addTempoSample(nowMs, samples);
}

double OrchestrionNotationPaintView::anchorX() const
{
  // The inverse of centerOn()'s placement (short of its clamping).
  return viewport().left() +
         ScoreFollower::anchorFrac * width() / currentScaling();
}

void OrchestrionNotationPaintView::showEnd()
{
  const auto extent = scoreExtent();
  if (!extent)
    return;
  // As far right as scrolling goes (centerOn clamps).
  centerOn(extent->right());
  m_atStart = false;
}

void OrchestrionNotationPaintView::centerOn(double logicalX)
{
  // constrainScorePosition() (via onMatrixChanged) would otherwise pull the
  // viewport back to hug the content; yield to us while we place the canvas.
  m_drivingScroll = true;

  const double scaling = currentScaling();
  const double logicalWidth = width() / scaling;
  // Rest the anchor at the follower's playhead fraction, but never past the
  // max-padding limit (so near the start/end of the score the anchor drifts
  // off its spot rather than opening a gap wider than a manual zoom-out would
  // allow).
  const double leftX =
      clampLeftX(logicalX - ScoreFollower::anchorFrac * logicalWidth, scaling);

  const bool moved =
      moveCanvasToPosition(muse::PointF{leftX, centredTopY(scaling)});

  m_drivingScroll = false;
  // The follow runs every frame, but the page stands still between turns:
  // repainting then would re-render the whole score (this is a
  // QQuickPaintedItem) for an identical picture, 60 times a second.
  if (moved)
    update();
}

std::vector<mu::engraving::EngravingItem *>
OrchestrionNotationPaintView::getRelevantItems(
    TrackIndex track, const mu::engraving::Segment *segment,
    const IChord *played) const
{
  const auto chord =
      dynamic_cast<const mu::engraving::Chord *>(segment->element(track.value));
  using NoteVector = std::vector<mu::engraving::Note *>;
  NoteVector notes = chord ? chord->notes() : NoteVector{};
  // A chord played in part (see SplitChord) shows its part only.
  if (played)
    if (auto own = played->GetEngravingNotes(); !own.empty())
      notes = std::move(own);
  std::vector<mu::engraving::EngravingItem *> items;
  std::for_each(notes.begin(), notes.end(),
                [&](mu::engraving::Note *note)
                {
                  while (note)
                  {
                    items.emplace_back(note);
                    auto tie = note->tieFor();
                    if (tie)
                      items.emplace_back(tie);
                    note = tie ? tie->endNote() : nullptr;
                  }
                });

  if (notes.empty())
  {
    // Get all consecutive rests, ignoring elements other than chords such as
    // bars, clefs, etc.
    while (segment)
    {
      auto item = segment->element(track.value);
      if (dynamic_cast<mu::engraving::Chord *>(item))
        break;
      if (const auto rest = dynamic_cast<mu::engraving::Rest *>(item))
        items.emplace_back(rest);
      segment = segment->next();
    }
  }
  return items;
}

void OrchestrionNotationPaintView::onLoadNotation(
    mu::notation::INotationPtr notation)
{
  mu::notation::NotationPaintView::onLoadNotation(std::move(notation));
  // We want hover events, which NotationPaintView::onLoadNotation may have set
  // to false.
  setAcceptHoverEvents(true);
  // ...and which it sets to false again whenever the note-input state of this
  // notation changes: replace its handler with one restoring them. Per
  // notation, the base class subscribing to each one it loads.
  if (const auto interaction = notationInteraction())
    interaction->noteInput()->stateChanged().onNotify(
        this,
        [this] {
          QTimer::singleShot(0, this, [this] { setAcceptHoverEvents(true); });
        },
        Mode::SetReplace);
  updateNotation();
}

void OrchestrionNotationPaintView::onUnloadNotation(
    mu::notation::INotationPtr notation)
{
  mu::notation::NotationPaintView::onUnloadNotation(std::move(notation));
  // The score was closed (a replacement gets updateNotation() from
  // onLoadNotation): reset the per-score state.
  if (!projectSession()->currentNotation())
    updateNotation();
}

bool OrchestrionNotationPaintView::eventFilter(QObject *watched, QEvent *event)
{
  const auto type = event->type();
  if (type == QEvent::HoverMove || type == QEvent::MouseMove ||
      type == QEvent::MouseButtonPress)
  {
    bool inScope = false;
    for (QObject *o = watched; o; o = o->parent())
      if (o == this)
      {
        inScope = true;
        break;
      }

    if (inScope)
    {
      // Gate on real pointer movement: Qt synthesises hover events as the
      // scene graph updates (e.g. when a child runs an infinite opacity
      // animation), and those carry the unchanged position. The event's,
      // rather than the system cursor's: the demo cursor (DemoCursor) moves
      // by events alone.
      if (type == QEvent::MouseButtonPress)
        emit mouseActivity();
      else
      {
        const QPoint pos =
            static_cast<QSinglePointEvent *>(event)->globalPosition().toPoint();
        if (pos != m_lastCursorPos)
        {
          m_lastCursorPos = pos;
          emit mouseActivity();
        }
      }
    }
  }

  if (watched == this)
  {
    const bool wasDraggingLoopFlag = m_draggedLoopBoundary.has_value();
    const auto mouseEvent = static_cast<QMouseEvent *>(event);
    switch (event->type())
    {
    case QEvent::MouseButtonPress:
      onMousePressed(mouseEvent->position(), mouseEvent->modifiers(),
                     mouseEvent->button());
      break;
    case QEvent::MouseMove:
      onMouseDragged(mouseEvent->position(), mouseEvent->buttons());
      break;
    case QEvent::MouseButtonRelease:
      onMouseReleased(mouseEvent->button());
      break;
    case QEvent::HoverMove:
      onMouseMoved(mouseEvent->position());
      break;
    case QEvent::HoverLeave:
      hoverStaffSelector(std::nullopt);
      break;
    default:
      break;
    }

    // A click on the staff-mode choice is the choice's alone, the release
    // after it included.
    if (type == QEvent::MouseButtonPress || type == QEvent::MouseMove ||
        type == QEvent::MouseButtonRelease)
      if (m_staffSelectorClick)
      {
        if (type == QEvent::MouseButtonRelease)
          m_staffSelectorClick = false;
        return true;
      }

    // A loop-flag drag owns the mouse: swallow its events so the base view
    // doesn't also pan the canvas or interact with the score.
    if ((m_draggedLoopBoundary.has_value() || wasDraggingLoopFlag) &&
        (type == QEvent::MouseButtonPress || type == QEvent::MouseMove ||
         type == QEvent::MouseButtonRelease))
      return true;
  }

  return mu::notation::NotationPaintView::eventFilter(watched, event);
}

void OrchestrionNotationPaintView::onMousePressed(
    const QPointF &pos, Qt::KeyboardModifiers modifiers, Qt::MouseButton button)
{
  // A beat marker is selected, not a click in the score.
  if (m_hoveredSyncBeat >= 0)
  {
    if (button == Qt::LeftButton)
      emit syncBeatClicked(m_hoveredSyncBeat,
                           modifiers.testFlag(Qt::ControlModifier));
    return;
  }
  if (button == Qt::LeftButton && modifiers == Qt::NoModifier)
  {
    const auto layout = staffSelectorLayout();
    if (const auto hit = modesUncoveredAt(pos)
                             ? m_staffSelector.hitAt(layout, pos)
                             : std::nullopt)
    {
      // A click on the sketch itself is just kept from the score.
      m_staffSelectorClick = true;
      if (hit->part != StaffModeSelector::Part::sketch)
      {
        // The page stays where the choice was made, until the next note.
        m_kineticScroller.stop();
        m_follower.suspend();
        staffModes()->setMode(
            hit->staff,
            StaffModeSelector::Step(layout.available, hit->mode, hit->part));
        hoverStaffSelector(pos);
      }
      return;
    }
  }

  m_kineticScroller.stop(); // a click on the score halts an in-progress glide
  m_follower.suspend();     // ...and hands auto-scroll control back to the user
  m_timingStatsStale = true; // timing stats restart when playing resumes
  endTake();                 // an interruption ends the take: review time
  const muse::PointF logicPos = toLogical(pos);
  const auto interaction = notationInteraction();
  const mu::notation::EngravingItem *hitElement =
      interaction ? interaction->hitElement(logicPos, hitWidth()) : nullptr;

  if (button == Qt::RightButton)
  {
    m_contextMenuTarget = loopBoundariesController()->chordTicks(hitElement);
    m_contextMenuNoteInfo = noteInformation(hitElement);
    emit contextMenuTargetChanged();
    emit contextMenuRequested(pos);
    return;
  }

  if (button == Qt::LeftButton && modifiers.testFlag(Qt::ShiftModifier))
  {
    if (const auto ticks = loopBoundariesController()->chordTicks(hitElement))
      loopBoundariesController()->onChordShiftClicked(*ticks);
    return;
  }

  if (button == Qt::LeftButton && modifiers == Qt::NoModifier)
    if ((m_draggedLoopBoundary = loopFlagAt(logicPos)))
      return;

  interactionProcessor()->onMousePressed(logicPos, hitWidth());

  // A plain left-drag starting on empty background pans the canvas (the base
  // view does the panning); track it so the release can add a kinetic throw.
  // Pressing an element, or holding a modifier, is selection — not panning.
  m_canvasDragging =
      button == Qt::LeftButton && modifiers == Qt::NoModifier && !hitElement;
  if (m_canvasDragging)
  {
    m_lastDragPos = pos;
    m_kineticScroller.beginDrag();
  }
}

void OrchestrionNotationPaintView::onMouseDragged(const QPointF &pos,
                                                  Qt::MouseButtons buttons)
{
  if (m_draggedLoopBoundary && (buttons & Qt::LeftButton))
  {
    dragLoopBoundaryTo(toLogical(pos));
    return;
  }

  if (!m_canvasDragging || !(buttons & Qt::LeftButton))
    return;
  // The base view pans the canvas to follow the cursor; we only feed the
  // horizontal cursor delta to the scroller so it can throw on release.
  m_kineticScroller.addDragSample(pos.x() - m_lastDragPos.x());
  m_lastDragPos = pos;
}

void OrchestrionNotationPaintView::onMouseReleased(Qt::MouseButton button)
{
  if (button == Qt::LeftButton && m_draggedLoopBoundary)
  {
    m_draggedLoopBoundary.reset();
    return;
  }

  if (button != Qt::LeftButton || !m_canvasDragging)
    return;
  m_canvasDragging = false;
  m_kineticScroller.endDrag();
}

bool OrchestrionNotationPaintView::contextMenuHasTarget() const
{
  return m_contextMenuTarget.has_value();
}

void OrchestrionNotationPaintView::contextMenuCopyNoteInfo()
{
  if (!m_contextMenuNoteInfo.isEmpty())
    QGuiApplication::clipboard()->setText(m_contextMenuNoteInfo);
}

QString OrchestrionNotationPaintView::noteInformation(
    const mu::engraving::EngravingItem *item) const
{
  const auto note = dynamic_cast<const mu::engraving::Note *>(item);
  if (!note || !note->chord() || !note->chord()->measure())
    return {};
  const mu::engraving::Chord *const chord = note->chord();
  const mu::engraving::Measure *const measure = chord->measure();
  static const char *const names[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                      "F#", "G",  "G#", "A",  "A#", "B"};
  const auto name = [](int pitch)
  {
    return QString("%1%2").arg(names[((pitch % 12) + 12) % 12]).arg(
        pitch / 12 - 1);
  };
  const int pitch = note->pitch();
  const double beat =
      1.0 + double((chord->tick() - measure->tick()).ticks()) /
                mu::engraving::Constants::DIVISION;

  QStringList lines;
  if (const auto project = projectSession()->project())
    lines << project->path().toQString().section('/', -1);
  lines << QString("Bar %1, beat %2, staff %3, voice %4: %5 (MIDI %6)")
               .arg(measure->measureNumber() + 1)
               .arg(beat, 0, 'g', 4)
               .arg(chord->staffIdx() + 1)
               .arg(chord->voice() + 1)
               .arg(name(pitch))
               .arg(pitch);

  // Each time it is played (a repeat played again is another chord of the
  // sequencer's).
  const IOrchestrionSequencerPtr sequencer = orchestrion()->sequencer();
  bool performance = false;
  for (IMelodySegment *const segment : chordRegistry()->GetMelodySegments())
  {
    const IChord *const played = segment->AsChord();
    if (!played || played->GetEngravingChord() != chord)
      continue;
    const int tick = played->GetBeginTick().withRepeats;
    const auto how =
        sequencer ? sequencer->HowPerformed(tick, pitch) : std::nullopt;
    if (!how)
      continue;
    performance = true;
    QString line = QString("At tick %1: ").arg(tick);
    if (how->onsetMs)
      line += QString("played as %1 at %2 s, velocity %3")
                  .arg(name(how->pitch.value_or(pitch)))
                  .arg(*how->onsetMs / 1000.0, 0, 'f', 3)
                  .arg(std::lround(how->velocity.value_or(0.f) * 127.f));
    else if (how->leftOut)
      line += "its chord left out by the performer";
    else
      line += "not played";
    if (how->strikeMs)
      line += QString("; its chord struck at %1 s")
                  .arg(*how->strikeMs / 1000.0, 0, 'f', 3);
    else
      line += "; its chord not struck as performed";
    lines << line;
  }
  if (!performance)
    lines << "No performance played";
  return lines.join('\n');
}

void OrchestrionNotationPaintView::contextMenuSetLoopStart()
{
  if (m_contextMenuTarget)
    loopBoundariesController()->setLoopStart(m_contextMenuTarget->start);
}

void OrchestrionNotationPaintView::contextMenuSetLoopEnd()
{
  if (m_contextMenuTarget)
    loopBoundariesController()->setLoopEnd(m_contextMenuTarget->end);
}

void OrchestrionNotationPaintView::clearLoop()
{
  loopBoundariesController()->clearLoop();
}

bool OrchestrionNotationPaintView::hoverStaffSelector(
    std::optional<QPointF> pos)
{
  pointerNearModes(pos);
  const auto layout = staffSelectorLayout();
  const std::optional<QPointF> uncovered =
      pos && modesUncoveredAt(*pos) ? pos : std::nullopt;
  if (m_staffSelector.hover(layout, uncovered))
  {
    update();
  }
  const auto hit =
      uncovered ? m_staffSelector.hitAt(layout, *uncovered) : std::nullopt;
  if (hit && pos)
  {
    m_hoveredNoteInfoPlacement = 0;
    setHoveredNoteInfo(staffSelectorTooltip(*hit), *pos);
  }
  else if (m_staffSelectorTooltip)
    // Whatever is under the pointer now sets its own, if any.
    setHoveredNoteInfo({}, pos.value_or(m_hoveredNoteInfoPos));
  m_staffSelectorTooltip = hit && pos;
  // Pointing hand on the arrows only: the sketch is not clicked.
  const bool over = hit && hit->part != StaffModeSelector::Part::sketch;
  if (over != m_staffSelectorCursor)
  {
    if (over)
      QApplication::setOverrideCursor(Qt::PointingHandCursor);
    else
      QApplication::restoreOverrideCursor();
    m_staffSelectorCursor = over;
  }
  return hit.has_value();
}

QString OrchestrionNotationPaintView::staffSelectorTooltip(
    const StaffModeSelector::Hit &hit) const
{
  if (hit.part != StaffModeSelector::Part::sketch)
    // The arrows tell nothing: what they lead to is a click away.
    return {};
  switch (hit.mode)
  {
  case StaffMode::notes:
    return muse::qtrc("orchestrion/staffmode", "Notes");
  case StaffMode::rhythm:
    return muse::qtrc("orchestrion/staffmode", "Rhythm");
  case StaffMode::follow:
    return muse::qtrc("orchestrion/staffmode", "Follow");
  case StaffMode::mute:
    return muse::qtrc("orchestrion/staffmode", "Mute");
  }
  return {};
}

void OrchestrionNotationPaintView::onMouseMoved(const QPointF &pos)
{
  if (hoverStaffSelector(pos))
    return;

  const muse::PointF logicPos = toLogical(pos);

  if (!m_syncBeatTicks.empty())
  {
    const int beat = syncBeatAt(QPointF{logicPos.x(), logicPos.y()});
    setHoveredSyncBeat(beat);
    if (beat >= 0)
      return;
  }

  const bool overLoopFlag = loopFlagAt(logicPos).has_value();
  if (overLoopFlag != m_loopFlagCursor)
  {
    if (overLoopFlag)
      QApplication::setOverrideCursor(Qt::SizeHorCursor);
    else
      QApplication::restoreOverrideCursor();
    m_loopFlagCursor = overLoopFlag;
  }
  if (overLoopFlag)
    // Keep the interaction processor from replacing the resize cursor with
    // the pointing hand of an element underneath the flag.
    return;

  interactionProcessor()->onMouseMoved(logicPos, hitWidth());

  // A timing gauge under the cursor tells its onset's error; anywhere else
  // along the deviation curve tells the smoothed tempo there; otherwise fall
  // back to the note-info debug tooltip (which has its own toggle).
  QString timingInfo;
  QPointF timingPos = pos;
  int placement = 0; // 0 = at the cursor
  if (sequencerConfiguration()->gradingEnabled())
  {
    const QPointF logical(logicPos.x(), logicPos.y());
    // The hovered onset also reveals its coloured shadow copy (gliding out
    // from the engraved notes to its error position); its tooltip anchors
    // beside the noteheads, on the copy-free side.
    m_timingOverlay.updateHover(logical);
    if (const auto tip = m_timingOverlay.gaugeTipAt(logical))
    {
      timingInfo = tip->text;
      const muse::PointF anchor =
          fromLogical(muse::PointF(tip->anchor.x(), tip->anchor.y()));
      timingPos = QPointF(anchor.x(), anchor.y());
      placement = tip->leftOfAnchor ? 1 : 2;
    }
    else
      timingInfo = m_timingOverlay.ribbonInfoAt(logical);
  }
  if (!timingInfo.isEmpty())
  {
    m_hoveredNoteInfoPlacement = placement;
    setHoveredNoteInfo(timingInfo, timingPos);
  }
  else
  {
    m_hoveredNoteInfoPlacement = 0;
    if (sequencerConfiguration()->noteInfoTooltipEnabled())
      updateHoveredNoteInfo(pos);
    else if (!m_hoveredNoteInfo.isEmpty())
      setHoveredNoteInfo({}, pos);
  }
}

std::optional<mu::notation::LoopBoundaryType>
OrchestrionNotationPaintView::loopFlagAt(const muse::PointF &logicPos) const
{
  const auto masterNotation = projectSession()->masterNotation();
  if (!masterNotation || !masterNotation->playback()->loopBoundaries().enabled)
    return std::nullopt;

  // Inflate horizontally by half the marker width so the thin flag line is
  // comfortable to grab.
  const auto contains = [&logicPos](const muse::RectF &rect)
  {
    if (rect.isEmpty())
      return false;
    const auto pad = rect.width() / 2;
    return muse::RectF{rect.left() - pad, rect.top(), rect.width() + 2 * pad,
                       rect.height()}
        .contains(logicPos);
  };

  const auto inRect = loopInMarkerRect();
  const auto outRect = loopOutMarkerRect();
  const bool inHit = contains(inRect);
  const bool outHit = contains(outRect);
  if (inHit && outHit)
    // Overlapping flags (a very short loop): pick the nearer one.
    return std::abs(logicPos.x() - inRect.center().x()) <=
                   std::abs(logicPos.x() - outRect.center().x())
               ? mu::notation::LoopBoundaryType::LoopIn
               : mu::notation::LoopBoundaryType::LoopOut;
  if (inHit)
    return mu::notation::LoopBoundaryType::LoopIn;
  if (outHit)
    return mu::notation::LoopBoundaryType::LoopOut;
  return std::nullopt;
}

void OrchestrionNotationPaintView::dragLoopBoundaryTo(
    const muse::PointF &logicPos)
{
  const auto notation = this->notation();
  const auto masterNotation = projectSession()->masterNotation();
  if (!notation || !masterNotation)
    return;

  const mu::engraving::Score *score = notation->elements()->msScore();
  mu::engraving::staff_idx_t staffIdx = 0;
  mu::engraving::Segment *segment = nullptr;
  score->pos2measure(logicPos, &staffIdx, nullptr, &segment, nullptr);
  if (!segment)
    return;

  // Snap to the chord under the cursor, and refuse to cross the other
  // boundary — the flag just stops at the last valid chord.
  const auto &boundaries = masterNotation->playback()->loopBoundaries();
  if (*m_draggedLoopBoundary == mu::notation::LoopBoundaryType::LoopIn)
  {
    const auto tick = segment->tick().ticks();
    if (tick != boundaries.loopInTick.ticks() &&
        tick < boundaries.loopOutTick.ticks())
      loopBoundariesController()->setLoopStart(tick);
  }
  else
  {
    const auto endTick = (segment->tick() + segment->ticks()).ticks();
    if (endTick != boundaries.loopOutTick.ticks() &&
        endTick > boundaries.loopInTick.ticks())
      loopBoundariesController()->setLoopEnd(endTick);
  }
}

void OrchestrionNotationPaintView::updateHoveredNoteInfo(const QPointF &itemPos)
{
  const auto interaction = notationInteraction();
  if (!interaction)
  {
    setHoveredNoteInfo({}, itemPos);
    return;
  }

  const mu::engraving::EngravingItem *const hitElement =
      interaction->hitElement(toLogical(itemPos), hitWidth());

  const mu::engraving::Chord *chord = nullptr;
  if (const auto note = dynamic_cast<const mu::engraving::Note *>(hitElement))
    chord = note->chord();
  else
    chord = dynamic_cast<const mu::engraving::Chord *>(hitElement);

  if (!chord)
  {
    setHoveredNoteInfo({}, itemPos);
    return;
  }

  // Map the hovered engraving chord back to its MuseChord. Matching on the
  // engraving-chord pointer disambiguates voices/staves sharing a segment.
  const IChord *museChord = nullptr;
  for (IMelodySegment *const segment : chordRegistry()->GetMelodySegments())
    if (IChord *const candidate = segment->AsChord();
        candidate && candidate->GetEngravingChord() == chord)
    {
      museChord = candidate;
      break;
    }

  if (!museChord)
  {
    setHoveredNoteInfo({}, itemPos);
    return;
  }

  const float dynamicVelocity = museChord->GetDynamicVelocity().value_or(0.f);
  setHoveredNoteInfo(
      QStringLiteral("dynamicVelocity: %1").arg(dynamicVelocity, 0, 'f', 3),
      itemPos);
}

void OrchestrionNotationPaintView::setHoveredNoteInfo(const QString &info,
                                                      const QPointF &itemPos)
{
  if (m_hoveredNoteInfo == info && m_hoveredNoteInfoPos == itemPos)
    return;
  m_hoveredNoteInfo = info;
  m_hoveredNoteInfoPos = itemPos;
  emit hoveredNoteInfoChanged();
}

QString OrchestrionNotationPaintView::hoveredNoteInfo() const
{
  return m_hoveredNoteInfo;
}

QPointF OrchestrionNotationPaintView::hoveredNoteInfoPos() const
{
  return m_hoveredNoteInfoPos;
}

float OrchestrionNotationPaintView::hitWidth() const
{
  return configuration()->selectionProximity() * 0.5f / currentScaling();
}

void OrchestrionNotationPaintView::wheelEvent(QWheelEvent *event)
{
  // A wheel/trackpad swipe (zoom or pan) is manual navigation: hand auto-scroll
  // control back to the user. An interruption also restarts the timing stats
  // once playing resumes, and ends the take: review time.
  m_follower.suspend();
  m_timingStatsStale = true;
  endTake();

  // Ctrl + wheel (or Ctrl + two-finger trackpad swipe, which Qt delivers as a
  // Ctrl-modified wheel event) zooms the score in/out about the cursor.
  if (event->modifiers() & Qt::ControlModifier)
  {
    zoomBy(*event);
    event->accept();
    return;
  }

  // The base class swallows wheel events (zoom + 2D scroll) because the
  // Orchestrion view controls its own scaling and keeps the single LINE-mode
  // system vertically centered. We re-enable just the one gesture we want:
  // a horizontal trackpad swipe pans the viewport left/right (with a kinetic
  // "throw"). Vertical scroll is ignored — there is nothing to scroll there.
  if (m_kineticScroller.handleWheelEvent(*event, width()))
    event->accept();
  else
    event->ignore();
}

void OrchestrionNotationPaintView::zoomBy(const QWheelEvent &event)
{
  // Mirrors mu::notation::NotationViewInputController::wheelEvent: turn the
  // wheel delta into "steps", then scale by zoomSpeed^steps about the cursor.
  // setScaling() runs constrainScorePosition() (via onMatrixChanged), so the
  // single LINE-mode system stays vertically centered after the zoom.
  QPoint pixels = event.pixelDelta();
  const QPoint angle = event.angleDelta();

#ifdef Q_OS_LINUX
  // pixelDelta is unreliable on X11; only trust it under Wayland (same caveat
  // as the base class and the KineticScroller).
  if (qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
    pixels = QPoint{};
#endif

  // A mouse notch is one step; a trackpad reports finer pixel deltas.
  constexpr int pixelsPerStep = 5;
  qreal stepsX = 0.;
  qreal stepsY = 0.;
  if (!pixels.isNull())
  {
    stepsX = pixels.x() / static_cast<qreal>(pixelsPerStep);
    stepsY = pixels.y() / static_cast<qreal>(pixelsPerStep);
  }
  else if (!angle.isNull())
  {
    stepsX = angle.x() / static_cast<qreal>(QWheelEvent::DefaultDeltasPerStep);
    stepsY = angle.y() / static_cast<qreal>(QWheelEvent::DefaultDeltasPerStep);
  }

  const qreal steps = std::sqrt(stepsX * stepsX + stepsY * stepsY) *
                      (stepsY > -stepsX ? 1 : -1);
  if (qFuzzyIsNull(steps))
    return;

  const qreal zoomSpeed =
      std::pow(2.0, 1.0 / configuration()->mouseZoomPrecision());
  qreal scaling = currentScaling() * std::pow(zoomSpeed, steps);

  // Clamp to the zoom range MuseScore allows (its 5%–1600% list).
  const QList<int> zooms = configuration()->possibleZoomPercentageList();
  if (!zooms.isEmpty())
  {
    const qreal minScaling =
        contextConfiguration()->scalingFromZoomPercentage(zooms.first());
    const qreal maxScaling =
        contextConfiguration()->scalingFromZoomPercentage(zooms.last());
    scaling = std::clamp(scaling, minScaling, maxScaling);
  }

  // setScaling() clamps again to what the machine allows (scalingLimits).
  setScaling(scaling, muse::PointF::fromQPointF(event.position()));
  // onMatrixChanged() records this as the user's new default zoom.
}

bool OrchestrionNotationPaintView::moveCanvasBy(qreal physicalDx)
{
  // The KineticScroller works in physical pixels; convert to the score's
  // logical units. constrainScorePosition() (via onMatrixChanged) clamps the
  // result, so at an edge the viewport doesn't move and we report that back to
  // stop the glide.
  const qreal before = viewport().left();
  moveCanvasHorizontal(physicalDx / currentScaling());
  return qAbs(viewport().left() - before) > 1e-3;
}

void OrchestrionNotationPaintView::loadOrchestrionNotation()
{
  qApp->installEventFilter(this);

  scoreTargets()->setLocator([this](const QString &target)
                             { return targetPosition(target); });

  // Drive the follow from the window's frame loop rather than from its own
  // timer (see ScoreFollower::frameTick).
  connect(this, &QQuickItem::windowChanged, this,
          &OrchestrionNotationPaintView::connectFrameTick);
  connectFrameTick(window());

  // MuseScore pans the canvas to keep *its* playback cursor in view whenever
  // its playback position changes. Orchestrion doesn't use that playhead at
  // all — the follower owns the scroll — so the two fight: every position
  // change yanked the canvas back to wherever MuseScore's cursor sat (near
  // the score start), and our next follow tick, up to 16 ms later, yanked it
  // back. One frame at the wrong x, i.e. a visible jerk, per position change.
  configuration()->setIsAutomaticallyPanEnabled(false);

  orchestrion()->sequencerChanged().onNotify(
      this,
      [this]
      {
        // The chords were the previous sequencer's.
        m_wrongChords.clear();
        const auto sequencer = orchestrion()->sequencer();
        const auto registry = orchestrion()->modifiableItemRegistry();
        if (!sequencer || !registry)
          return;
        subscribe(*sequencer, *registry);
      });
  const auto sequencer = orchestrion()->sequencer();
  const auto registry = orchestrion()->modifiableItemRegistry();
  if (sequencer && registry)
    subscribe(*sequencer, *registry);

  sequencerConfiguration()->noteInfoTooltipEnabledChanged().onNotify(
      this,
      [this]
      {
        if (!sequencerConfiguration()->noteInfoTooltipEnabled())
          setHoveredNoteInfo({}, m_hoveredNoteInfoPos);
      });

  sequencerConfiguration()->tempoVisualizationEnabledChanged().onNotify(
      this, [this] { emit tempoVisualizationEnabledChanged(); });

  m_estimator.setMemory(sequencerConfiguration()->tempoSmoothingMemory());

  // Re-arm (or disarm) the finished take when the play mode changes. A
  // half-recorded take stays unarmed; endTake will push it with the new mode.
  orchestrion()->playModeChanged().onNotify(this,
                                            [this]
                                            {
                                              if (m_takeOver)
                                                pushReplayTake();
                                            });

  m_follower.setAnticipateJumps(
      sequencerConfiguration()->jumpAnticipationEnabled());
  sequencerConfiguration()->jumpAnticipationEnabledChanged().onNotify(
      this,
      [this]
      {
        m_follower.setAnticipateJumps(
            sequencerConfiguration()->jumpAnticipationEnabled());
      });

  m_timingOverlay.setPersistent(
      sequencerConfiguration()->persistentTimingMarksEnabled());
  sequencerConfiguration()->persistentTimingMarksEnabledChanged().onNotify(
      this,
      [this]
      {
        m_timingOverlay.setPersistent(
            sequencerConfiguration()->persistentTimingMarksEnabled());
        update();
      });

  sequencerConfiguration()->handSyncScoreEnabledChanged().onNotify(
      this,
      [this]
      {
        // Toggled off: stale sync samples shouldn't linger in the verdict.
        // (Toggling on starts collecting from here on, nothing to do.)
        if (!sequencerConfiguration()->handSyncScoreEnabled())
          m_timingOverlay.clearSyncStats();
        update();
      });

  sequencerConfiguration()->dynamicsScoreEnabledChanged().onNotify(
      this,
      [this]
      {
        if (!sequencerConfiguration()->dynamicsScoreEnabled())
          m_timingOverlay.clearDynamicsStats();
        update();
      });

  // The staff-mode choice is drawn on the parchment, which the rolls carry.
  staffModes()->modesChanged().onNotify(this,
                                        [this]
                                        {
                                          m_stripsDirty = true;
                                          update();
                                        });

  // Toggling the layout mode re-lays-out the score; every cached x is stale,
  // which is exactly what updateNotation() resets (follower, stats, marks).
  // The shadow copies only mean anything on the time-proportional canvas.
  // The grading master switch gets the same treatment: turning
  // it off must return the score to plain engraving and clear every mark.
  const auto applyGradingMode = [this]
  {
    m_timingOverlay.setShadowsEnabled(
        sequencerConfiguration()->gradingEnabled() &&
        sequencerConfiguration()->timeProportionalSpacingEnabled());
    updateNotation();
  };
  m_timingOverlay.setShadowsEnabled(
      sequencerConfiguration()->gradingEnabled() &&
      sequencerConfiguration()->timeProportionalSpacingEnabled());
  sequencerConfiguration()->timeProportionalSpacingEnabledChanged().onNotify(
      this, applyGradingMode);
  sequencerConfiguration()->barNumbersVisibleChanged().onNotify(
      this,
      [this]
      {
        if (const auto notation = this->notation())
          applyBarNumbers(*notation);
        update();
      });
  sequencerConfiguration()->gradingEnabledChanged().onNotify(this,
                                                             applyGradingMode);

  load(); // sets up the notation; see onLoadNotation / onUnloadNotation
}

void OrchestrionNotationPaintView::onMatrixChanged(
    const muse::draw::Transform &oldMatrix,
    const muse::draw::Transform &newMatrix, bool overrideZoomType)
{
  NotationPaintView::onMatrixChanged(oldMatrix, newMatrix, overrideZoomType);

  // Any canvas move we didn't drive ourselves — a drag, a swipe, a zoom, a
  // relayout — moved the follower's page from under it: let it pick the page
  // up where it now is.
  if (!m_drivingScroll)
    m_follower.viewMoved();

  // A zoom (wheel, pinch, keyboard, toolbar, ...) is the user's choice — the
  // follower never zooms — and manual navigation: hand control back until
  // they play again.
  if (!m_drivingScroll && !qFuzzyCompare(oldMatrix.m11(), newMatrix.m11()))
  {
    m_follower.suspend();
    m_timingStatsStale = true;
    endTake();
  }

  // Scrolled sideways, by whatever means: no more keeping to the score's start.
  if (!m_constrainingScorePosition &&
      qFuzzyCompare(oldMatrix.m11(), newMatrix.m11()) &&
      qAbs(oldMatrix.dx() - newMatrix.dx()) > 1e-3)
    m_atStart = false;

  constrainScorePosition();
  updateVisibleTicks();
}

void OrchestrionNotationPaintView::onViewSizeChanged()
{
  NotationPaintView::onViewSizeChanged();
  if (notation())
    constrainScorePosition();
  updateVisibleTicks();
}

void OrchestrionNotationPaintView::updateVisibleTicks()
{
  const auto notation = this->notation();
  if (!notation)
    return;
  const mu::engraving::Score *score = notation->elements()->msScore();
  if (!score)
    return;
  const muse::RectF view = viewport();
  std::optional<int> begin;
  int end = 0;
  for (const mu::engraving::Measure *measure = score->firstMeasure(); measure;
       measure = measure->nextMeasure())
  {
    const muse::RectF rect = measure->pageBoundingRect();
    if (rect.right() < view.left() || rect.left() > view.right())
      continue;
    if (!begin)
      begin = measure->tick().ticks();
    end = measure->endTick().ticks();
  }
  visibleScore()->setVisibleTicks(begin.value_or(0), begin ? end : 0);
}

void OrchestrionNotationPaintView::updateNotation()
{
  // A score opened: it shows from its start, and its staves' modes for a
  // while.
  if (projectSession()->currentNotation())
  {
    m_atStart = true;
    m_defaultZoom = true;
    m_chosenScaling = 0.0;
    revealModes(true);
    m_modesHideTimer.start(modesShownOnOpenMs);
  }
  m_kineticScroller.stop(); // the score changed under us; cancel any glide
  m_follower.reset();       // and the follow state
  m_readingFocus.clear();
  m_estimator.reset(); // and the position estimate
  m_loudness.clear();
  m_tempoVizModel.clear();
  if (const auto notation = projectSession()->currentNotation())
  {
    applyBarNumbers(*notation);
    // Time-proportional spacing uses MuseScore's duration-proportional
    // layout (with the fork's global quantum), so equal horizontal distance
    // = equal musical time — the canvas for the tempo-warped note overlays.
    // It only serves the grading: without it, plain engraving.
    setViewMode(
        sequencerConfiguration()->gradingEnabled() &&
                sequencerConfiguration()->timeProportionalSpacingEnabled()
            ? mu::notation::ViewMode::HORIZONTAL_FIXED
            : mu::notation::ViewMode::LINE);
    auto config = notation->interaction()->scoreConfig();
    using mu::notation::ScoreConfigType;
    config.config[ScoreConfigType::ShowInvisibleElements] = false;
    config.config[ScoreConfigType::ShowUnprintableElements] = false;
    config.config[ScoreConfigType::ShowFrames] = false;
    config.config[ScoreConfigType::ShowPageMargins] = false;
    config.config[ScoreConfigType::ShowSoundFlags] = false;
    notation->interaction()->setScoreConfig(config);
    constrainScorePosition();
    // ...and again once the score has actually been laid out: the view mode
    // and the config above only ask for a relayout, so the systems this
    // centres on (see beltRect) are still the old ones — or not there at all
    // — when the call above runs. Without this the parchment sits off centre
    // until something else moves the canvas, a resize being the usual one.
    notation->notationChanged().onReceive(
        this, [this](const muse::RectF &) { constrainScorePosition(); },
        Mode::SetReplace);
  }
  m_boxes.clear();
  m_fader.clear();
  // A different score: the error stats start over immediately.
  m_timingOverlay.reset();
  m_timingStatsStale = false;
  m_finalScoreShown = false;
  m_takeOnsetRecords.clear();
  m_replayEvents.clear();
  m_replayStartTick = std::numeric_limits<int>::max();
  m_takeOver = false;
  orchestrion()->player()->SetReplayTake(std::nullopt);
  clearPerformanceWarp();
  dismissFinalScore();
  m_stripsDirty = true;
  emit smoothingTunerVisibleChanged();
  update();
}

void OrchestrionNotationPaintView::applyBarNumbers(
    mu::notation::INotation &notation)
{
  // The score is one endless system, so the default "number the first bar
  // of each system" would number none: when shown, every bar is numbered.
  // Set on the style directly, not through the undo stack — a display
  // choice, not a modification of the user's score.
  mu::engraving::Score *const score = notation.elements()->msScore();
  if (!score)
    return;
  using mu::engraving::Sid;
  const bool visible = sequencerConfiguration()->barNumbersVisible();
  mu::engraving::MStyle &style = score->style();
  if (style.styleB(Sid::showMeasureNumber) == visible &&
      !style.styleB(Sid::measureNumberSystem) &&
      style.styleI(Sid::measureNumberInterval) == 1)
    return;
  style.set(Sid::showMeasureNumber, visible);
  style.set(Sid::measureNumberSystem, false);
  style.set(Sid::measureNumberInterval, 1);
  score->doLayout();
  // As NotationStyle::setStyleValue does after its undoable change: the
  // notation then tells its observers it changed (repaint, re-centring).
  notation.style()->styleChanged().notify();
}

void OrchestrionNotationPaintView::setViewMode(mu::notation::ViewMode mode)
{
  const auto notation = this->notation();
  if (!notation)
    return;
  notation->viewState()->setViewMode(mode);
  notation->painting()->setViewMode(mode);
}

double OrchestrionNotationPaintView::centredTopY(double scaling) const
{
  const auto content = notationContentRect();
  const auto belt = beltRect();
  const double bandTop = belt ? belt->top() : content.top();
  const double bandHeight = belt ? belt->height() : content.height();
  // Centred between the title and what is under the score: in the view,
  // when they are as far from its edges
  const double centreY =
      (m_titleClearance + height() - effectiveBottomClearance()) / 2;
  return bandTop - (centreY - bandHeight * scaling / 2.) / scaling;
}

void OrchestrionNotationPaintView::constrainScorePosition()
{
  // While the follow logic is placing the canvas it owns the position (and
  // centers the system vertically itself); don't fight it.
  if (m_drivingScroll)
    return;

  // moveCanvasToPosition() below feeds back into this function via
  // onMatrixChanged(). Usually that re-entrant call lands on the same position
  // and stops, but at very low zoom our constraint and the base class's canvas
  // constraint disagree and never reach a common fixed point, so the recursion
  // overflows the stack. Guard against re-entry — a single pass is enough.
  if (m_constrainingScorePosition)
    return;
  m_constrainingScorePosition = true;

  // The zoom too is held within what the machine allows (scalingLimits):
  // setScaling() clamps it, but the limits move with what they are worked out
  // from — the view's size, the score's layout — and a zoom set before they
  // did is left outside them. A window growing after the score was opened,
  // or the score laid out after it was zoomed, left it zoomed out past the
  // point where the parchment reaches the cylinders.
  //
  // Until the user zooms, a score just opened is at the default zoom, which
  // follows the view's height (see defaultStaffSpacesPerViewHeight).
  m_zoomingItself = true;
  if (m_defaultZoom && laidOutOnLine())
  {
    double defaultScaling =
        height() / defaultStaffSpacesPerViewHeight /
        notation()->elements()->msScore()->style().spatium();
    // Not so large that it pushes the furniture: that is for the user to do
    if (const auto extent = scoreExtent();
        extent && extent->height() > 0 && m_restingParchmentHeight > 0)
      defaultScaling = std::min(defaultScaling,
                                (m_restingParchmentHeight - 2 * m_beltPadding) /
                                    extent->height());
    setScaling(defaultScaling, muse::PointF{width() / 2, height() / 2});
  }
  else if (const auto [minScaling, maxScaling] = scalingLimits();
           !qFuzzyCompare(std::clamp(m_chosenScaling > 0 ? m_chosenScaling
                                                         : currentScaling(),
                                     minScaling, maxScaling),
                          currentScaling()))
    setScaling(m_chosenScaling > 0 ? m_chosenScaling : currentScaling(),
               muse::PointF{width() / 2, height() / 2});
  m_zoomingItself = false;

  const auto scaling = currentScaling();
  const auto topLogicalY = centredTopY(scaling);

  // A view showing the score's start keeps showing it, through a zoom or a
  // window growing, until it is scrolled away from it - as a score just
  // opened is shown (see updateNotation).
  const double startLeftX =
      clampLeftX(std::numeric_limits<double>::lowest(), scaling);
  const double leftLogicalX =
      m_atStart ? startLeftX : clampLeftX(viewport().left(), scaling);
  m_atStart = leftLogicalX <= startLeftX + 1 / scaling;

  moveCanvasToPosition(muse::PointF{leftLogicalX, topLogicalY});

  m_constrainingScorePosition = false;
}

std::optional<OrchestrionNotationPaintView::BarrierAhead>
OrchestrionNotationPaintView::nextBarrier(int utick) const
{
  const auto notation = this->notation();
  if (!notation)
    return std::nullopt;
  const mu::engraving::Score *score = notation->elements()->msScore();
  if (!score)
    return std::nullopt;
  // The expanded list is the one the sequencer unrolled the score with (see
  // OrchestrionSequencerFactory), so its uticks are the chords'.
  const mu::engraving::RepeatList &repeats = score->repeatList(true);
  for (std::size_t i = 0; i < repeats.size(); ++i)
  {
    const mu::engraving::RepeatSegment *segment = repeats[i];
    if (utick >= segment->utick + segment->len())
      continue; // not there yet
    // The reading carries on from one unrolled segment into the next as long
    // as the next starts at the score tick where this one ends (the list is
    // also cut at repeat starts and voltas that are simply played through).
    while (i + 1 < repeats.size() &&
           repeats[i + 1]->tick == segment->tick + segment->len())
      segment = repeats[++i];
    const mu::engraving::Measure *last = segment->lastMeasure();
    if (!last)
      return std::nullopt;
    BarrierAhead ahead;
    ahead.barrier.x = last->pageBoundingRect().right();
    ahead.barrier.utick = segment->utick + segment->len();
    if (i + 1 >= repeats.size())
      return ahead; // the final barline: nowhere to resume
    // Where the reading resumes: the start of the next unrolled segment.
    const mu::engraving::RepeatSegment *next = repeats[i + 1];
    const mu::engraving::Measure *first = next->firstMeasure();
    if (!first)
      return ahead;
    ahead.barrier.resumeX = first->pageBoundingRect().left();
    // The first note after the jump: the first chord (any track) in the
    // segment resumed at — or, failing one, the jump itself.
    ahead.resumeUtick = next->utick;
    for (const mu::engraving::Measure *measure : next->measureList())
      for (const mu::engraving::Segment *seg =
               measure->first(mu::engraving::SegmentType::ChordRest);
           seg; seg = seg->next(mu::engraving::SegmentType::ChordRest))
        for (const mu::engraving::EngravingItem *el : seg->elist())
          if (el && el->isChord())
          {
            ahead.resumeUtick = next->utick + seg->tick().ticks() - next->tick;
            return ahead;
          }
    return ahead;
  }
  return std::nullopt;
}

std::optional<double> OrchestrionNotationPaintView::resumeExpectedInMs() const
{
  if (!m_resumeUtick)
    return std::nullopt;
  const auto sequencer = orchestrion()->sequencer();
  const auto performance =
      sequencer ? sequencer->PerformedTempoNow() : std::nullopt;
  // No estimate yet has no say; one coasting — the next note overdue, winding
  // down — has none either: it would only extrapolate a tempo the performer
  // has stopped keeping.
  if (!performance || performance->coasting || performance->ticksPerMs <= 0.0)
    return std::nullopt;
  // Not past the next note to play (see the declaration).
  double position = performance->tick;
  if (m_focusUtick)
    position = std::min(position, static_cast<double>(*m_focusUtick));
  return (*m_resumeUtick - position) / performance->ticksPerMs;
}

double OrchestrionNotationPaintView::clampLeftX(double desiredLeftX,
                                                double scaling) const
{
  // Two horizontal rules (shared by the manual constraint and the auto-follow):
  // 1. not more than maxEmptyPhysical empty pixels past either end of the
  // system;
  // 2. if the system fits between the cylinders, it stays centred there;
  // otherwise it scrolls, rather than hang its ends on both.
  const auto belt = beltRect();
  const QRectF content = belt ? *belt : notationContentRect().toQRectF();
  // Wound right out, the end of the parchment sits on the crown of the
  // cylinder — the tangent point, a margin and a radius in from the view's
  // edge — so half of that cylinder is bare. Without the rolls, the old
  // allowance of a couple of hundred pixels of empty space.
  const auto [margin, radius] = rollBase();
  const double emptyPhysical = radius >= 1 ? margin + radius : 200.;
  const double contentWidthPhysical = content.width() * scaling;
  if (contentWidthPhysical < width() - 2 * emptyPhysical)
    return content.left() - (width() - contentWidthPhysical) / (2 * scaling);
  const double minLeft = content.left() - emptyPhysical / scaling;
  const double maxLeft =
      content.right() + emptyPhysical / scaling - width() / scaling;
  return std::clamp(desiredLeftX, minLeft, maxLeft);
}

void OrchestrionNotationPaintView::paintBeatLines(QPainter *painter)
{
  if (!m_takeOver || m_takeOnsetRecords.size() < 2)
    return;

  // The onsets' (utick, live x): the anchors are the engraved elements, so
  // the grid follows the warp morph and the γ-slider re-fits. Between
  // onsets, both the utick→x layout and the utick→time fit are linear, so
  // beats interpolate exactly.
  std::vector<std::pair<double, double>> points;
  points.reserve(m_takeOnsetRecords.size());
  for (const TakeOnsetRecord &record : m_takeOnsetRecords)
    if (record.anchor)
      points.emplace_back(record.utick,
                          record.anchor->pageBoundingRect().center().x());
  std::sort(points.begin(), points.end());
  if (points.size() < 2)
    return;

  const QRectF view = viewport().toQRectF();
  painter->save();
  // A hairline in the highlight colour, faint enough to sit under the score.
  QColor gridColor =
      paletteColor(uiConfiguration()->currentTheme(), paletteKeys::highlight);
  gridColor.setAlpha(60);
  QPen pen(gridColor);
  pen.setWidthF(0.0);
  pen.setCosmetic(true);
  painter->setPen(pen);

  auto lower = points.begin();
  for (double beat =
           std::ceil(points.front().first / beatGridTicks) * beatGridTicks;
       beat <= points.back().first; beat += beatGridTicks)
  {
    while (lower + 1 != points.end() && (lower + 1)->first <= beat)
      ++lower;
    if (lower + 1 == points.end())
      break;
    const auto &[u0, x0] = *lower;
    const auto &[u1, x1] = *(lower + 1);
    // x jumping backwards = a repeat seam: no grid across the page jump.
    if (u1 <= u0 || x1 < x0)
      continue;
    const double x = x0 + (beat - u0) / (u1 - u0) * (x1 - x0);
    painter->drawLine(QPointF(x, view.top()), QPointF(x, view.bottom()));
  }
  painter->restore();
}

namespace
{
/** How long a beat marker takes to grow when the video reaches it. */
constexpr int kSyncBeatGrowMs = 150;
/** How much bigger the active one is. */
constexpr double kSyncBeatGrowth = 0.7;
/** How long the band following a video takes to fade in. */
constexpr int kFollowFadeInMs = 1000;
} // namespace

void OrchestrionNotationPaintView::setSyncBeats(const QVariantList &beats)
{
  m_syncBeats = beats;
  m_syncBeatTicks.clear();
  m_syncBeatLowLane.clear();
  for (const QVariant &beat : beats)
  {
    const int tick = beat.toMap().value("tick").toInt();
    const bool jumpedBack =
        !m_syncBeatTicks.empty() && tick < m_syncBeatTicks.back();
    m_syncBeatLowLane.push_back(m_syncBeatLowLane.empty()
                                    ? false
                                    : m_syncBeatLowLane.back() != jumpedBack);
    m_syncBeatTicks.push_back(tick);
  }
  if (m_hoveredSyncBeat >= static_cast<int>(m_syncBeatTicks.size()))
    setHoveredSyncBeat(-1);
  emit syncBeatsChanged();
  update();
}

void OrchestrionNotationPaintView::setActiveSyncBeat(int beat)
{
  if (beat == m_activeSyncBeat)
    return;
  m_previousSyncBeat = m_activeSyncBeat;
  m_activeSyncBeat = beat;
  m_syncBeatSince.start();
  // Syncing, the page keeps the anchor the video is at in view, as it does
  // the notes played: back at a repeat, on as anchors are tapped.
  if (beat >= 0 && beat < static_cast<int>(m_syncBeatTicks.size()))
    if (const auto x = syncBeatX(m_syncBeatTicks[beat]))
    {
      if (m_previousSyncBeat >= 0 &&
          m_previousSyncBeat < static_cast<int>(m_syncBeatTicks.size()) &&
          m_syncBeatTicks[beat] < m_syncBeatTicks[m_previousSyncBeat])
        m_follower.jump();
      m_follower.onEvents(true, *x, *x, std::nullopt);
    }
  if (!m_syncBeatAnimationConnected)
  {
    m_syncBeatAnimationConnected = true;
    m_syncBeatAnimation.setInterval(16);
    m_syncBeatAnimation.callOnTimeout(this,
                                      [this]
                                      {
                                        update();
                                        if (m_syncBeatSince.elapsed() >
                                            kSyncBeatGrowMs)
                                          m_syncBeatAnimation.stop();
                                      });
  }
  m_syncBeatAnimation.start();
  emit syncBeatsChanged();
  update();
}

void OrchestrionNotationPaintView::setHighlightNotes(bool highlight)
{
  if (highlight == m_highlightNotes)
    return;
  m_highlightNotes = highlight;
  emit followSpanChanged();
  update();
}

bool OrchestrionNotationPaintView::followBandFadingIn() const
{
  return m_followBandShown.isValid() &&
         m_followBandShown.elapsed() < kFollowFadeInMs;
}

void OrchestrionNotationPaintView::setFollowSpan(const QVariantMap &span)
{
  // Appearing, it fades in.
  if (m_followSpanMap.isEmpty() && !span.isEmpty())
    m_followBandShown.start();
  m_followSpanMap = span;
  m_followSpan = span.isEmpty() ? std::pair{-1, -1}
                                : std::pair{span.value("from").toInt(),
                                            span.value("to").toInt()};
  m_followFraction = span.value("fraction").toDouble();
  m_followMsLeft = span.value("msLeft").toDouble();
  m_followSpanSince.start();
  // Repainted every frame while it glides.
  if (!m_followSpanAnimationConnected)
  {
    m_followSpanAnimationConnected = true;
    m_followSpanAnimation.setInterval(16);
    m_followSpanAnimation.callOnTimeout(this,
                                        [this]
                                        {
                                          update();
                                          if (m_followSpanSince.elapsed() >
                                                  m_followMsLeft &&
                                              !followBandFadingIn())
                                            m_followSpanAnimation.stop();
                                        });
  }
  if (m_followMsLeft > 0.0 || followBandFadingIn())
    m_followSpanAnimation.start();
  else
    m_followSpanAnimation.stop();
  emit followSpanChanged();
  update();
}

void OrchestrionNotationPaintView::paintFollowSpan(QPainter *painter)
{
  const auto notation = this->notation();
  const BeltGeometry belt = sampleBelt();
  if (!notation || !belt.valid || m_followSpan.first < 0 ||
      m_followSpan.second <= m_followSpan.first)
    return;
  const auto from = syncBeatX(m_followSpan.first);
  if (!from)
    return;
  const double spatium = notation->elements()->msScore()->style().spatium();
  // Its end, or a little on if that's on another system.
  const double to =
      syncBeatX(m_followSpan.second).value_or(*from + 4 * spatium);
  if (to <= *from)
    return;

  // Where the video is now: as far into the span as it was told, gliding on
  // to its end in the time it was told it would take.
  double fraction = m_followFraction;
  if (m_followMsLeft > 0.0)
    fraction += (1.0 - fraction) *
                std::min(1.0, m_followSpanSince.elapsed() / m_followMsLeft);
  const double centre = *from + fraction * (to - *from);

  // A rough indication of where the music is, not of where a beat starts
  // and ends (its timing is only as close as the anchors): a flat top about
  // a beat wide, fading out smoothly over about a bar, the same width
  // wherever it is, lest it look as if it meant something.
  QColor tint =
      paletteColor(uiConfiguration()->currentTheme(), paletteKeys::highlight);
  const double flat = 6.0 * spatium;
  const double fade = 12.0 * spatium;
  // Fading in, when it appears.
  const double shown =
      std::min(1.0, m_followBandShown.isValid()
                        ? m_followBandShown.elapsed() / double(kFollowFadeInMs)
                        : 1.0);
  const double strength = 0.22 * shown * shown * (3 - 2 * shown);
  const double left = centre - flat / 2 - fade;
  const double right = centre + flat / 2 + fade;
  QLinearGradient gradient{left, 0.0, right, 0.0};
  const double fadeShare = fade / (right - left);
  constexpr int steps = 6;
  for (int i = 0; i <= steps; ++i)
  {
    // Eased in and out: no edge to the fade either.
    const double t = double(i) / steps;
    QColor colour = tint;
    colour.setAlphaF(strength * t * t * (3 - 2 * t));
    gradient.setColorAt(t * fadeShare, colour);
    gradient.setColorAt(1.0 - t * fadeShare, colour);
  }
  painter->save();
  painter->setPen(Qt::NoPen);
  painter->setBrush(gradient);
  painter->drawRect(QRectF{QPointF{left, belt.paper.top()},
                           QPointF{right, belt.paper.bottom()}});
  painter->restore();
}

void OrchestrionNotationPaintView::setHoveredSyncBeat(int beat)
{
  if (beat == m_hoveredSyncBeat)
    return;
  m_hoveredSyncBeat = beat;
  update();
}

void OrchestrionNotationPaintView::setSelectedSyncBeats(
    const QVariantList &selected)
{
  m_selectedSyncBeatList = selected;
  m_selectedSyncBeats.clear();
  for (const QVariant &beat : selected)
    m_selectedSyncBeats.insert(beat.toInt());
  emit syncBeatsChanged();
  update();
}

std::optional<QPointF>
OrchestrionNotationPaintView::syncBeatPoint(int beat) const
{
  const auto x = syncBeatX(m_syncBeatTicks[beat]);
  const auto notation = this->notation();
  const BeltGeometry belt = sampleBelt();
  if (!x || !notation || !belt.valid)
    return std::nullopt;
  // Just inside the parchment's edge.
  const double inset = 1.2 * notation->elements()->msScore()->style().spatium();
  return QPointF{*x, m_syncBeatLowLane[beat] ? belt.paper.bottom() - inset
                                             : belt.paper.top() + inset};
}

std::optional<double>
OrchestrionNotationPaintView::syncBeatX(int writtenTick) const
{
  const auto notation = this->notation();
  if (!notation)
    return std::nullopt;
  const mu::engraving::Score *score = notation->elements()->msScore();
  const auto tick = mu::engraving::Fraction::fromTicks(writtenTick);
  const mu::engraving::Measure *measure = score->tick2measureMM(tick);
  if (!measure)
    return std::nullopt;
  const mu::engraving::System *system = measure->system();
  if (!system || system->staves().empty())
    return std::nullopt;

  // Between the chords around it, as MuseScore places its loop markers.
  using mu::engraving::SegmentType;
  std::optional<double> x;
  for (const mu::engraving::Segment *s = measure->first(SegmentType::ChordRest);
       s && !x;)
  {
    const mu::engraving::Segment *next = s->next(SegmentType::ChordRest);
    while (next && !next->visible())
      next = next->next(SegmentType::ChordRest);
    mu::engraving::Fraction t2;
    double x2 = 0.0;
    if (next)
    {
      t2 = next->tick();
      x2 = next->canvasPos().x();
    }
    else
    {
      t2 = measure->endTick();
      const mu::engraving::Segment *barLine =
          measure->findSegment(SegmentType::EndBarLine, measure->endTick());
      x2 = barLine ? barLine->canvasPos().x()
                   : measure->canvasPos().x() + measure->width();
    }
    if (tick >= s->tick() && tick < t2)
    {
      const double x1 = s->canvasPos().x();
      x = x1 +
          (x2 - x1) * (tick - s->tick()).ticks() / (t2 - s->tick()).ticks();
    }
    s = next;
  }
  return x;
}

int OrchestrionNotationPaintView::syncBeatAt(const QPointF &logical) const
{
  const auto notation = this->notation();
  if (!notation)
    return -1;
  const double reach = 1.2 * notation->elements()->msScore()->style().spatium();
  int found = -1;
  for (int i = 0; i < static_cast<int>(m_syncBeatTicks.size()); ++i)
  {
    const auto point = syncBeatPoint(i);
    if (!point || std::abs(point->x() - logical.x()) > reach ||
        std::abs(point->y() - logical.y()) > reach)
      continue;
    // Beats of a repeat's passes share their place: the one nearest the
    // video's.
    const int anchor = std::max(m_activeSyncBeat, 0);
    if (found < 0 || std::abs(i - anchor) < std::abs(found - anchor))
      found = i;
  }
  return found;
}

void OrchestrionNotationPaintView::paintSyncBeats(QPainter *painter)
{
  const auto notation = this->notation();
  if (m_syncBeatTicks.empty() || !notation)
    return;
  const double spatium = notation->elements()->msScore()->style().spatium();
  const double grown =
      std::min(1.0, m_syncBeatSince.isValid()
                        ? m_syncBeatSince.elapsed() / double(kSyncBeatGrowMs)
                        : 1.0);
  const double ease = 1.0 - (1.0 - grown) * (1.0 - grown);

  const QColor accent =
      paletteColor(uiConfiguration()->currentTheme(), paletteKeys::highlight);
  QColor quiet = loopHandleColor();
  quiet.setAlpha(150);

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing);
  painter->setPen(Qt::NoPen);
  for (int i = 0; i < static_cast<int>(m_syncBeatTicks.size()); ++i)
  {
    const auto point = syncBeatPoint(i);
    if (!point)
      continue;
    double growth = 0.0;
    if (i == m_activeSyncBeat)
      growth = ease;
    else if (i == m_previousSyncBeat)
      growth = 1.0 - ease;
    if (i == m_hoveredSyncBeat)
      growth = std::max(growth, 0.5);
    const double radius = 0.45 * spatium * (1.0 + kSyncBeatGrowth * growth);
    painter->setBrush(i == m_activeSyncBeat || i == m_hoveredSyncBeat ? accent
                                                                      : quiet);
    painter->drawEllipse(*point, radius, radius);
    if (m_selectedSyncBeats.count(i))
    {
      QPen ring{accent};
      ring.setWidthF(0.15 * spatium);
      painter->setPen(ring);
      painter->setBrush(Qt::NoBrush);
      const double around = radius + 0.3 * spatium;
      painter->drawEllipse(*point, around, around);
      painter->setPen(Qt::NoPen);
    }
  }
  painter->restore();
}

void OrchestrionNotationPaintView::paintNotationUnderlay(QPainter *painter)
{
  // Called by the base view once the painter carries the score's world
  // transform and before the notation is drawn — so the highlight sits behind
  // the notes (but on top of the background), and we draw in logical
  // coordinates.
  paintBelt(painter);
  paintLoopRegionUnderlay(painter);
  paintBeatLines(painter);
  paintFollowSpan(painter);
  paintSyncBeats(painter);

  if ((m_boxes.empty() && m_fader.empty()) || !m_highlightNotes)
    return;

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing);
  painter->setPen(Qt::NoPen);
  painter->setOpacity(1.0);

  // Soft highlighter-style fill: a translucent rounded block behind the notes.
  // `opacity` scales the strength (1 while ringing/upcoming, ramping to 0 as a
  // just-ended note's highlight fades out).
  const auto fillBox = [painter](const Highlight &box, double opacity)
  {
    const QRectF &rect = box.rect;
    QColor fill = box.color;
    fill.setAlphaF(box.intensity * 0.3 * opacity);
    painter->setBrush(fill);
    qreal r = box.spatium * 1.5;
    r = std::min(r, rect.width() / 2);
    r = std::min(r, rect.height() / 2);
    painter->drawRoundedRect(rect, r, r);
  };

  for (const auto &entry : m_boxes)
    fillBox(entry.second, 1.0);

  m_fader.forEach(fillBox);
  painter->restore();
}

QColor OrchestrionNotationPaintView::loopHandleColor() const
{
  return paletteColor(uiConfiguration()->currentTheme(), paletteKeys::backdrop);
}

QColor OrchestrionNotationPaintView::loopAccentColor() const
{
  return paletteColor(uiConfiguration()->currentTheme(), paletteKeys::accent);
}

void OrchestrionNotationPaintView::paintLoopRegionUnderlay(QPainter *painter)
{
  const auto masterNotation = projectSession()->masterNotation();
  if (!masterNotation || !masterNotation->playback()->loopBoundaries().enabled)
    return;

  const auto inRect = loopInMarkerRect();
  const auto outRect = loopOutMarkerRect();
  // Shade only the simple case of both boundaries on the same system — always
  // true in Orchestrion's horizontal continuous view.
  if (inRect.isEmpty() || outRect.isEmpty() ||
      std::abs(inRect.top() - outRect.top()) > .5 ||
      outRect.left() <= inRect.left())
    return;

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing);
  painter->setPen(Qt::NoPen);
  // The score band is itself the accent colour, so shade the looped span
  // with a whisper of the handles' backdrop instead of the accent.
  QColor tint = loopHandleColor();
  tint.setAlpha(28);
  painter->setBrush(tint);
  const QRectF region{QPointF{inRect.left(), inRect.top()},
                      QPointF{outRect.left(), inRect.bottom()}};
  painter->drawRect(region);
  painter->restore();
}

void OrchestrionNotationPaintView::paintLoopMarkers(
    muse::draw::Painter *painter)
{
  const auto notation = this->notation();
  const auto masterNotation = projectSession()->masterNotation();
  if (!notation || !masterNotation ||
      !masterNotation->playback()->loopBoundaries().enabled)
    return;

  const double spatium =
      notation->style()->styleValue(mu::notation::StyleId::spatium).toDouble();
  if (spatium <= 0)
    return;

  const auto paintHandle = [&](const muse::RectF &rect, bool isLoopIn)
  {
    if (rect.isEmpty())
      return;

    painter->setNoPen();
    painter->setAntialiasing(true);
    painter->setBrush(loopHandleColor());

    // A slim vertical pill spanning the system...
    const double barWidth = 0.45 * spatium;
    const double x = rect.left();
    const muse::RectF bar{x - barWidth / 2, rect.top(), barWidth,
                          rect.height()};
    painter->drawRoundedRect(bar, barWidth / 2, barWidth / 2);

    // ...with a rounded tab at the top pointing into the loop...
    const double tabWidth = 1.9 * spatium;
    const double tabHeight = 1.4 * spatium;
    const muse::RectF tab{isLoopIn ? x - barWidth / 2
                                   : x + barWidth / 2 - tabWidth,
                          rect.top(), tabWidth, tabHeight};
    painter->drawRoundedRect(tab, 0.5 * spatium, 0.5 * spatium);

    // ...and the accent dot on the tab.
    painter->setBrush(loopAccentColor());
    const double dotRadius = 0.32 * spatium;
    painter->drawEllipse(tab.center(), dotRadius, dotRadius);
  };

  paintHandle(loopInMarkerRect(), true);
  paintHandle(loopOutMarkerRect(), false);
}

void OrchestrionNotationPaintView::paintContents(QPainter *painter)
{
  NotationPaintView::paint(painter);

  painter->setRenderHint(QPainter::Antialiasing);
  painter->setBrush(Qt::NoBrush);
  painter->setOpacity(1.0);

  const auto view = viewport();

  paintWrongNotes(painter);

  // Timing-judgment overlay (gauges next to the notes + box-plot HUD), on top
  // of the notation.
  if (sequencerConfiguration()->gradingEnabled())
    m_timingOverlay.paint(*painter, view.toQRectF(), currentScaling());
}

void OrchestrionNotationPaintView::paintWrongNotes(QPainter *painter)
{
  if (m_wrongChords.empty())
    return;
  // Drawn over in red, the score's own colours left as they are.
  const muse::draw::Color red = muse::draw::Color::fromQColor(wrongNoteColor);
  muse::draw::Painter musePainter(painter, "wrong-notes");
  for (const IChord *chord : m_wrongChords)
  {
    const mu::engraving::Chord *engraving = chord->GetEngravingChord();
    if (!engraving)
      continue;
    for (mu::engraving::Note *note : engraving->notes())
    {
      const muse::PointF position = note->pagePos();
      const muse::draw::Color saved = note->color();
      note->setColor(red);
      musePainter.translate(position);
      note->renderer()->drawItem(note, &musePainter,
                                 mu::engraving::rendering::PaintOptions{});
      musePainter.translate(-position);
      note->setColor(saved);
    }
  }
}

void OrchestrionNotationPaintView::paint(QPainter *painter)
{
  // Sampled once, just before the score is drawn, and used by everything
  // after it: see BeltGeometry for why that matters.
  // A theme change repaints the view, but the strips are carried between
  // frames and would keep the old parchment until something scrolled them
  // out: notice it here, where the one subscription the base view holds is
  // not in the way.
  const muse::ui::ThemeCode themeKey =
      uiConfiguration()->currentTheme().codeKey;
  if (themeKey != m_stripThemeKey)
  {
    m_stripThemeKey = themeKey;
    m_stripsDirty = true;
  }

  const BeltGeometry belt = sampleBelt();
  const double flatLeft = belt.tangent(true);
  const double flatRight = belt.tangent(false);

  painter->save();
  if (belt.valid)
  {
    // Only the band stops at the tangent points. Above and below it there is
    // nothing but wallpaper, which is stretched to the viewport and therefore
    // the same at both ends as in the middle — so the flat paint covers the
    // full width there, and the rolls need not carry it.
    const int bandTop = static_cast<int>(std::floor(belt.bandTop));
    const int bandBottom = static_cast<int>(std::ceil(belt.bandBottom));
    const int viewWidth = static_cast<int>(std::ceil(width()));
    const int viewHeight = static_cast<int>(std::ceil(height()));
    // Both edges rounded outwards, each in its own right: taking the width as
    // ceil(right - left) from a floored left can land short of the tangent
    // point by most of a pixel, and the roll only laps half a one over it —
    // which shows as a pale column at the crown, at the scroll positions
    // where the fractions line up that way.
    const int flatFrom = static_cast<int>(std::floor(flatLeft));
    const int flatTo = static_cast<int>(std::ceil(flatRight));
    QRegion flat{QRect{0, 0, viewWidth, bandTop}};
    flat += QRect{flatFrom, bandTop, flatTo - flatFrom, bandBottom - bandTop};
    flat += QRect{0, bandBottom, viewWidth, viewHeight - bandBottom};
    painter->setClipRegion(flat, Qt::IntersectClip);
  }
  paintContents(painter);
  painter->restore();

  if (!belt.valid)
    return;

  paintRoll(painter, belt, true);
  paintRoll(painter, belt, false);
  m_stripsDirty = false; // both strips have just been brought up to date
  paintRollers(painter, belt);
  paintStaffModes(painter, belt);
  // Where they are drawn moves with the score: the controls in QML follow.
  // Painted on the render thread maybe, so on the view's own.
  QMetaObject::invokeMethod(
      this,
      [this,
       parchmentHeight = belt.valid ? belt.viewY(belt.paper.bottom()) -
                                          belt.viewY(belt.paper.top())
                                    : m_parchmentHeight,
       parchmentTop =
           belt.valid ? belt.viewY(belt.paper.top()) : m_parchmentTop,
       // Its axis, where the flat run starts, and its radius (paintRollers)
       leftBarrelRight =
           belt.valid ? belt.tangent(true) + belt.core : m_leftBarrelRight]
      {
        updateStaffModeControls();
        if (!qFuzzyCompare(parchmentHeight, m_parchmentHeight))
        {
          m_parchmentHeight = parchmentHeight;
          emit parchmentHeightChanged();
        }
        if (parchmentTop != m_parchmentTop ||
            leftBarrelRight != m_leftBarrelRight)
        {
          m_parchmentTop = parchmentTop;
          m_leftBarrelRight = leftBarrelRight;
          emit parchmentGeometryChanged();
        }
      },
      Qt::QueuedConnection);

  // If the parchment is not where constrainScorePosition() would have put it,
  // the layout landed after the last time that ran — at startup it does —
  // so ask for it again, on the thread that owns the canvas. Once per
  // position, so that a centre the constraint cannot reach is not asked for
  // every frame.
  const double bandCentre =
      (belt.viewY(belt.paper.top()) + belt.viewY(belt.paper.bottom())) / 2;
  const double centreY =
      (m_titleClearance + height() - effectiveBottomClearance()) / 2;
  if (std::abs(bandCentre - centreY) > 1.0 &&
      !qFuzzyCompare(bandCentre, m_lastRecentreAt))
  {
    m_lastRecentreAt = bandCentre;
    QMetaObject::invokeMethod(
        this, [this] { constrainScorePosition(); }, Qt::QueuedConnection);
  }
}

void OrchestrionNotationPaintView::setRollRadiusRatio(double ratio)
{
  ratio = std::max(0.0, ratio);
  if (qFuzzyCompare(ratio, m_rollRadiusRatio))
    return;
  m_rollRadiusRatio = ratio;
  emit rollRadiusRatioChanged();
  m_stripsDirty = true;
  update();
}

void OrchestrionNotationPaintView::setTitleClearance(double clearance)
{
  clearance = std::max(0.0, clearance);
  if (qFuzzyCompare(clearance, m_titleClearance))
    return;
  m_titleClearance = clearance;
  emit titleClearanceChanged();
  // The parchment's place depends on it
  if (notation())
    constrainScorePosition();
}

void OrchestrionNotationPaintView::setBottomClearance(double clearance)
{
  clearance = std::max(0.0, clearance);
  if (qFuzzyCompare(clearance, m_bottomClearance))
    return;
  m_bottomClearance = clearance;
  emit bottomClearanceChanged();
  // The parchment's place depends on it
  if (notation())
    constrainScorePosition();
}

void OrchestrionNotationPaintView::setRestingParchmentHeight(double height)
{
  height = std::max(0.0, height);
  if (qFuzzyCompare(height, m_restingParchmentHeight))
    return;
  m_restingParchmentHeight = height;
  emit restingParchmentHeightChanged();
  // The default zoom depends on it
  if (notation())
    constrainScorePosition();
}

void OrchestrionNotationPaintView::setTightestTitleClearance(double clearance)
{
  clearance = std::max(0.0, clearance);
  if (qFuzzyCompare(clearance, m_tightestTitleClearance))
    return;
  m_tightestTitleClearance = clearance;
  emit tightestTitleClearanceChanged();
  // The largest zoom depends on it
  if (notation())
    constrainScorePosition();
}

void OrchestrionNotationPaintView::setTightestBottomClearance(double clearance)
{
  clearance = std::max(0.0, clearance);
  if (qFuzzyCompare(clearance, m_tightestBottomClearance))
    return;
  m_tightestBottomClearance = clearance;
  emit tightestBottomClearanceChanged();
  // The largest zoom depends on it
  if (notation())
    constrainScorePosition();
}

double OrchestrionNotationPaintView::effectiveBottomClearance() const
{
  return m_bottomClearance > 0 ? m_bottomClearance : m_titleClearance;
}

void OrchestrionNotationPaintView::setRollMargin(double margin)
{
  margin = std::max(0.0, margin);
  if (qFuzzyCompare(margin, m_rollMargin))
    return;
  m_rollMargin = margin;
  emit rollMarginChanged();
  update();
}

void OrchestrionNotationPaintView::setRollShadePower(double power)
{
  power = std::max(0.0, power);
  if (qFuzzyCompare(power, m_rollShadePower))
    return;
  m_rollShadePower = power;
  emit rollShadePowerChanged();
  update();
}

void OrchestrionNotationPaintView::setBeltPadding(double padding)
{
  padding = std::max(0.0, padding);
  if (qFuzzyCompare(padding, m_beltPadding))
    return;
  m_beltPadding = padding;
  emit beltPaddingChanged();
  update();
}

void OrchestrionNotationPaintView::setRollerOverhang(double overhang)
{
  overhang = std::max(0.0, overhang);
  if (qFuzzyCompare(overhang, m_rollerOverhang))
    return;
  m_rollerOverhang = overhang;
  emit rollerOverhangChanged();
  update();
}

std::optional<QRectF> OrchestrionNotationPaintView::beltRect() const
{
  const auto extent = scoreExtent();
  if (!extent)
    return std::nullopt;
  const double padding = m_beltPadding / std::max(currentScaling(), 1e-6);
  return extent->adjusted(-padding, -padding, padding, padding);
}

double OrchestrionNotationPaintView::staffHeight() const
{
  const auto notation = this->notation();
  const mu::engraving::Score *score =
      notation ? notation->elements()->msScore() : nullptr;
  if (!score || score->nstaves() == 0)
    return 0.0;
  return score->staff(0)->staffHeight();
}

std::optional<QPointF>
OrchestrionNotationPaintView::targetPosition(const QString &target) const
{
  if (target == u"Cylinder")
  {
    // The left one's outer half, level with the parchment's middle: where
    // the pointer uncovers the staves' modes (see pointerNearModes)
    const BeltGeometry belt = sampleBelt();
    if (!belt.valid)
      return std::nullopt;
    return mapToScene(QPointF(belt.edgeMargin(true) + belt.wrap(true) / 2,
                              (belt.bandTop + belt.bandBottom) / 2));
  }
  const QStringList parts = target.split('/');
  if (parts.size() != 3 || parts[0] != u"StaffMode")
    return std::nullopt;
  bool isNumber = false;
  const int staff = parts[1].toInt(&isNumber);
  std::optional<StaffModeSelector::Part> part;
  if (parts[2] == u"mode")
    part = StaffModeSelector::Part::sketch;
  else if (parts[2] == u"previous")
    part = StaffModeSelector::Part::previous;
  else if (parts[2] == u"next")
    part = StaffModeSelector::Part::next;
  if (!isNumber || !part)
    return std::nullopt;
  const StaffModeSelector::Layout layout = staffSelectorLayout();
  for (const StaffModeSelector::Staff &s : layout.staves)
    if (s.staff == staff)
      return mapToScene(StaffModeSelector::ArrowCentre(layout, s, *part));
  return std::nullopt;
}

StaffModeSelector::Layout
OrchestrionNotationPaintView::staffSelectorLayout() const
{
  StaffModeSelector::Layout layout;
  const auto extent = scoreExtent();
  const auto sequencer = orchestrion()->sequencer();
  const auto notation = this->notation();
  if (!extent || !sequencer || !notation)
    return layout;
  const mu::engraving::Score *score = notation->elements()->msScore();
  if (!score || score->systems().empty())
    return layout;
  const mu::engraving::System *system = score->systems().front();

  // The played staves, upper first: the right hand's, then the left's.
  std::vector<int> staves;
  for (const TrackIndex &track : sequencer->GetAllVoices())
    staves.push_back(track.staffIndex());
  std::sort(staves.begin(), staves.end());
  staves.erase(std::unique(staves.begin(), staves.end()), staves.end());

  // In view pixels
  const double unit = staffHeight() * currentScaling();
  layout.available = staffModes()->availableModes();
  const double x = rollBase().first + modesWidth() - staffSelectorInset * unit;
  for (size_t hand = 0; hand < staves.size() && hand < 2; ++hand)
  {
    const auto staffIdx = static_cast<mu::engraving::staff_idx_t>(staves[hand]);
    const mu::engraving::Staff *staff = score->staff(staffIdx);
    if (!staff)
      continue;
    const double middle =
        fromLogical(muse::PointF(0, system->staffYpage(staffIdx) +
                                        staff->staffHeight() / 2))
            .y();
    layout.staves.push_back({static_cast<int>(hand), QPointF{x, middle},
                             staffModes()->mode(static_cast<int>(hand))});
  }

  layout.size = staffSelectorSize * unit;
  return layout;
}

std::optional<QRectF> OrchestrionNotationPaintView::scoreExtent() const
{
  const auto notation = this->notation();
  if (!notation)
    return std::nullopt;
  const mu::engraving::Score *score = notation->elements()->msScore();
  if (!score)
    return std::nullopt;

  double left = std::numeric_limits<double>::max();
  double right = std::numeric_limits<double>::lowest();
  double top = std::numeric_limits<double>::max();
  double bottom = std::numeric_limits<double>::lowest();
  for (const mu::engraving::System *system : score->systems())
  {
    if (!system)
      continue;
    const muse::RectF rect = system->pageBoundingRect();
    left = std::min(left, rect.left());
    // The system's box leaves out what is drawn before its staves: the
    // brackets and braces, and the instrument names.
    for (const mu::engraving::Bracket *bracket : system->brackets())
      if (bracket)
        left = std::min(left, bracket->pageBoundingRect().left());
    for (const mu::engraving::SysStaff *staff : system->staves())
      if (staff)
        for (const auto &[role, name] : staff->instrumentNames())
          if (name && name->visible() && !name->ldata()->bbox().isEmpty())
            left = std::min(left, name->pageBoundingRect().left());
    right = std::max(right, rect.right());
    // minTop and minBottom are the distances the skyline asks for past the
    // staves — the fingerings and tempo text above, the pedal marks below.
    top = std::min(top, rect.top() - system->minTop());
    bottom = std::max(bottom, rect.bottom() + system->minBottom());
  }
  if (top > bottom || left > right)
    return std::nullopt;

  return QRectF{QPointF{left, top}, QPointF{right, bottom}};
}

std::pair<double, double> OrchestrionNotationPaintView::rollBase() const
{
  const double margin = std::clamp(m_rollMargin, 0.0, width() / 4);
  // The cylinder is sized to the parchment it carries, so the two hold their
  // proportions through a zoom.
  const auto paper = beltRect();
  const double paperHeight = paper ? paper->height() * currentScaling() : 0.0;
  const double radius =
      std::min(m_rollRadiusRatio * paperHeight, (width() - 2 * margin) / 3);
  return {margin, std::max(0.0, radius)};
}

std::pair<double, double> OrchestrionNotationPaintView::scalingLimits() const
{
  // Measured on what the parchment is actually sized to — the engraving's own
  // extent — not on the page it sits on, whose margins are not the paper's.
  const auto extent = scoreExtent();
  const double pad = m_beltPadding;
  const double margin = std::clamp(m_rollMargin, 0.0, width() / 4);
  const double ratio = m_rollRadiusRatio;
  if (!extent || extent->width() <= 0 || extent->height() <= 0)
    return {0.0, std::numeric_limits<double>::max()};
  const QRectF content = *extent;

  // Wound right out: the parchment lies between the two tangent points, so
  //   contentW * s + 2 pad  =  W - 2 margin - 2 radius,
  // with radius = ratio * (contentH * s + 2 pad).
  const double minScaling =
      (width() - 2 * margin - 2 * pad * (1 + 2 * ratio)) /
      std::max(1e-6, content.width() + 2 * ratio * content.height());

  // Wound in: the parchment pushes the title and what is under the score out
  // of its way (see Main.qml), until they can go no further, and reaches
  // neither. QML hands over where that is, so tightening or loosening the
  // headroom is a matter of what it passes.
  const double maxScaling = (height() - 2 * pad - m_tightestTitleClearance -
                             m_tightestBottomClearance) /
                            std::max(1e-6, content.height());

  // A view too flat for both: the parchment keeps clear of the title and
  // what is under the score rather than reach the cylinders. With no room at
  // all it isn't laid out yet, and a scaling must not be 0.
  if (maxScaling > 0 && maxScaling < minScaling)
    return {maxScaling, maxScaling};
  return {std::max(0.0, minScaling), std::max(minScaling, maxScaling)};
}

bool OrchestrionNotationPaintView::laidOutOnLine() const
{
  // Laid out in pages first, before the view mode is applied (see
  // updateNotation)
  const auto notation = this->notation();
  const mu::engraving::Score *score =
      notation ? notation->elements()->msScore() : nullptr;
  return score && score->systems().size() == 1;
}

void OrchestrionNotationPaintView::setScaling(qreal scaling,
                                              const muse::PointF &pos,
                                              bool overrideZoomType)
{
  // The user's zoom stands from then on. Not one set before the score is on
  // its line: MuseScore's own, on opening it.
  const auto [minScaling, maxScaling] = scalingLimits();
  const double clamped = std::clamp(scaling, minScaling, maxScaling);
  if (!m_zoomingItself && laidOutOnLine())
  {
    m_defaultZoom = false;
    m_chosenScaling = clamped;
  }
  NotationPaintView::setScaling(clamped, pos, overrideZoomType);
}

OrchestrionNotationPaintView::BeltGeometry
OrchestrionNotationPaintView::sampleBelt() const
{
  BeltGeometry belt;
  const auto [margin, core] = rollBase();
  belt.margin = margin;
  belt.leftInset = m_modesReveal * modesWidth();
  belt.core = core;
  belt.viewWidth = width();
  belt.viewHeight = height();
  // One read of the canvas matrix for the whole frame (see BeltGeometry).
  const muse::PointF origin = fromLogical(muse::PointF{0.0, 0.0});
  belt.originX = origin.x();
  belt.originY = origin.y();
  belt.scaling = currentScaling();

  const auto paper = beltRect();
  if (!paper || core < 1)
    return belt;
  belt.paper = *paper;
  belt.valid = true;
  // A pixel or two of slack, so the parchment's own edges are inside the
  // band rather than on its boundary.
  belt.bandTop = std::max(0.0, belt.viewY(belt.paper.top()) - 2);
  belt.bandBottom =
      std::min(belt.viewHeight, belt.viewY(belt.paper.bottom()) + 2);

  // Each end wraps around its own roll — the core plus whatever is already
  // wound on it, a paper's thickness a turn — so the two are rarely the same
  // size. The rod inside keeps its own, which is why a full roll stands
  // visibly proud of the metal above and below.
  for (const bool leftEnd : {true, false})
  {
    const double fat = core + paperThicknessPerTurn * woundTurns(belt, leftEnd);
    belt.radius[leftEnd ? 0 : 1] = std::min(fat, core * maxWrapGrowth);
  }
  return belt;
}

double OrchestrionNotationPaintView::paperEdgeX(const BeltGeometry &belt,
                                                bool leftEnd) const
{
  if (!belt.valid)
    return leftEnd ? -std::numeric_limits<double>::max()
                   : std::numeric_limits<double>::max();

  const double radius = belt.wrap(leftEnd);
  const double tangent = belt.tangent(leftEnd);
  const double flat = belt.flatEnd(leftEnd);
  // While the end of the parchment is still on the flat run it is where it
  // looks; past the tangent point it is being carried round the cylinder, and
  // stops at the silhouette, where the surface turns away from us.
  const double past = leftEnd ? tangent - flat : flat - tangent;
  if (past <= 0)
    return flat;
  const double turned = std::min(past, radius * M_PI / 2);
  const double onRoll = radius * std::sin(turned / radius);
  return leftEnd ? tangent - onRoll : tangent + onRoll;
}

void OrchestrionNotationPaintView::paintRollers(QPainter *painter,
                                                const BeltGeometry &belt)
{
  if (!belt.valid || m_rollerOverhang <= 0)
    return;

  const double radius = belt.core;
  const double beltTop = belt.viewY(belt.paper.top());
  const double beltBottom = belt.viewY(belt.paper.bottom());
  if (beltBottom <= beltTop)
    return;

  const auto &theme = uiConfiguration()->currentTheme();
  const QColor metal = paletteColor(theme, paletteKeys::metal);
  const QColor gloss = paletteColor(theme, paletteKeys::metalBright);
  const auto mix = [](const QColor &a, const QColor &b, double t)
  {
    return QColor{
        static_cast<int>(std::lround(a.red() + (b.red() - a.red()) * t)),
        static_cast<int>(std::lround(a.green() + (b.green() - a.green()) * t)),
        static_cast<int>(std::lround(a.blue() + (b.blue() - a.blue()) * t))};
  };

  const auto paintOne = [&](bool leftEnd)
  {
    // The rod is the core; the roll of parchment on it is fatter, and shares
    // its axis — which is why a full roll stands proud of the metal above and
    // below.
    const double wrap = belt.wrap(leftEnd);
    const double axis = belt.tangent(leftEnd);
    const QRectF barrel{axis - radius, beltTop - m_rollerOverhang, 2 * radius,
                        beltBottom - beltTop + 2 * m_rollerOverhang};

    // What of the cylinder is not hidden by the parchment on it: the overhang
    // at top and bottom, always...
    QPainterPath visible;
    // Winding, not the default odd-even: where the bare crown overlaps the
    // overhang the two would cancel out and cut the corners away.
    visible.setFillRule(Qt::WindingFill);
    visible.addRect(
        QRectF{barrel.left(), barrel.top(), barrel.width(), m_rollerOverhang});
    visible.addRect(QRectF{barrel.left(), barrel.bottom() - m_rollerOverhang,
                           barrel.width(), m_rollerOverhang});
    // ...and the bare crown the parchment has not reached, which is the whole
    // cylinder before the score starts and nothing once it has wound past.
    const double edge = paperEdgeX(belt, leftEnd);
    const double bareLeft =
        leftEnd ? barrel.left() : std::max(edge, barrel.left());
    const double bareRight =
        leftEnd ? std::min(edge, barrel.right()) : barrel.right();
    if (bareRight > bareLeft)
      visible.addRect(QRectF{bareLeft, barrel.top(), bareRight - bareLeft,
                             barrel.height()});

    // Barrel lighting: full on where the cylinder faces us, gone at either
    // silhouette, with a tight gloss along the crown.
    QLinearGradient light{QPointF{barrel.left(), 0},
                          QPointF{barrel.right(), 0}};
    for (int i = 0; i <= rollerShadeStops; ++i)
    {
      const double t = static_cast<double>(i) / rollerShadeStops;
      const double across = 2.0 * t - 1.0;
      const double lit = barrelLight(across);
      QColor shade = mix(QColor{0, 0, 0}, metal, lit);
      shade = mix(shade, gloss,
                  std::pow(lit, rollerGlossPower) * rollerGlossStrength);
      light.setColorAt(t, shade);
    }

    QPainterPath rounded;
    rounded.addRoundedRect(barrel, rollerCornerRadius, rollerCornerRadius);

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setClipPath(visible.intersected(rounded), Qt::IntersectClip);
    painter->fillRect(barrel, light);
    QBrush grain{grainTile()};
    grain.setTransform(QTransform::fromScale(grainPixelSize, grainPixelSize));
    painter->setOpacity(rollerGrainStrength);
    painter->fillRect(barrel, grain);
    painter->restore();

    // What holds the parchment's end to the cylinder: a row of tacks driven
    // through it a few pixels in from its edge. They are in the barrel, so
    // they are foreshortened with the surface they sit on and gone once it
    // has turned past the silhouette. Which is always a surface: the scroll
    // stops before the parchment could be pulled off its own fixing (see
    // clampLeftX).
    const double edgeAcross = std::clamp((edge - axis) / wrap, -1.0, 1.0);
    // Wound onto the cylinder, or still short of it: at a stop the
    // parchment's end rests *on* the crown, where those two meet, so a
    // sub-pixel wobble in the scroll must not decide between drawing this
    // and not drawing it at all. Short of the crown it is simply flat on,
    // facing us square.
    const bool wrapped = leftEnd ? edgeAcross <= 0.0 : edgeAcross >= 0.0;
    const double face =
        wrapped ? std::sqrt(std::max(0.0, 1.0 - edgeAcross * edgeAcross)) : 1.0;
    // Faded in over the first of the turn rather than popping at the
    // silhouette: thrown hard, the end of the roll crosses the barrel in a
    // frame or two, and small bright things doing that strobe.
    const double appearance = std::clamp(face / tackFadeIn, 0.0, 1.0);
    if (appearance <= 0.0)
      return;

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setClipPath(rounded, Qt::IntersectClip);
    painter->setPen(Qt::NoPen);
    painter->setOpacity(appearance);

    // The hardware is sized to the cylinder, so it scales with the zoom
    // along with everything else on the machine.
    const double tackRadius = tackRadiusRatio * radius;
    const double tackInset = tackInsetRatio * radius;
    const double paperEdgeShadow = paperEdgeShadowRatio * radius;

    // The paper has thickness, and its cut end throws a little shadow on the
    // bare rod beside it.
    const double shadowWidth = paperEdgeShadow * face;
    if (shadowWidth > 0.2)
    {
      const double outer = leftEnd ? edge - shadowWidth : edge + shadowWidth;
      QLinearGradient lip{QPointF{outer, 0}, QPointF{edge, 0}};
      lip.setColorAt(0.0, QColor{0, 0, 0, 0});
      lip.setColorAt(1.0, QColor{0, 0, 0, 90});
      painter->fillRect(QRectF{QPointF{std::min(outer, edge), beltTop},
                               QPointF{std::max(outer, edge), beltBottom}},
                        lip);
    }

    const double tackX = edge + (leftEnd ? tackInset : -tackInset) * face;
    const double tackLit = barrelLight((tackX - axis) / wrap);
    const double rx = tackRadius * face;
    // The first and last sit in the corners of the sheet — as far down from
    // its edge as they are in from its end — and the rest spread between.
    const double firstY = beltTop + tackInset;
    const double lastY = beltBottom - tackInset;
    for (int i = 0; i < tackCount; ++i)
    {
      const double y = tackCount > 1
                           ? firstY + (lastY - firstY) * i / (tackCount - 1.0)
                           : (firstY + lastY) / 2;
      // A domed head: lit from the same side as everything else, over the
      // small shadow it casts on the parchment.
      painter->setBrush(QColor{0, 0, 0, 70});
      painter->drawEllipse(QPointF{tackX + 0.7 * face, y + 0.8}, rx,
                           tackRadius);
      QRadialGradient head{QPointF{tackX - 0.3 * rx, y - 0.3 * tackRadius},
                           tackRadius * 1.6};
      head.setColorAt(0.0, mix(mix(QColor{0, 0, 0}, gloss, tackLit),
                               QColor{255, 255, 255}, 0.4));
      head.setColorAt(0.55, mix(QColor{0, 0, 0}, gloss, tackLit));
      head.setColorAt(1.0, mix(QColor{0, 0, 0}, metal, tackLit * 0.5));
      painter->setBrush(head);
      painter->drawEllipse(QPointF{tackX, y}, rx, tackRadius);
    }
    painter->restore();
  };

  paintOne(true);
  paintOne(false);
}

double OrchestrionNotationPaintView::woundTurns(const BeltGeometry &belt,
                                                bool leftEnd) const
{
  if (belt.core <= 0)
    return 0.0;
  // Measured before the wrap, where the belt is still flat: how much
  // parchment has gone past the tangent point and onto this cylinder. The
  // core, not the roll, sets the tangent here — the roll's own size is what
  // this is being used to work out.
  const double tangent = leftEnd ? belt.edgeMargin(true) + belt.core
                                 : belt.viewWidth - belt.margin - belt.core;
  const double end = belt.flatEnd(leftEnd);
  const double wound = std::max(0.0, leftEnd ? tangent - end : end - tangent);
  return wound / (2 * M_PI * belt.core);
}

double OrchestrionNotationPaintView::barrelLight(double across)
{
  across = std::clamp(across, -1.0, 1.0);
  return std::sqrt(std::max(0.0, 1.0 - across * across));
}

const QPixmap &OrchestrionNotationPaintView::grainTile()
{
  if (!m_grain.isNull())
    return m_grain;

  QImage tile{grainTileSize, grainTileSize,
              QImage::Format_ARGB32_Premultiplied};
  tile.fill(Qt::transparent);
  // A fixed seed: the flecks are part of the picture, not something that
  // shimmers differently every time the app starts.
  std::mt19937 noise{20260919u};
  std::uniform_int_distribution<int> roll{0, 255};
  for (int y = 0; y < grainTileSize; ++y)
    for (int x = 0; x < grainTileSize; ++x)
    {
      const int value = roll(noise);
      // Most of the tile stays clear; a fifth of it darkens, a tenth lifts.
      if (value < 52)
        tile.setPixelColor(x, y, QColor{0, 0, 0, grainDarkAlpha * value / 52});
      else if (value > 232)
        tile.setPixelColor(
            x, y, QColor{255, 255, 255, grainLightAlpha * (value - 232) / 23});
    }
  m_grain = QPixmap::fromImage(tile);
  return m_grain;
}

void OrchestrionNotationPaintView::paintBelt(QPainter *painter)
{
  const auto band = beltRect();
  if (!band)
    return;

  // Drawn across whatever is being painted: the flat run when the view is
  // painting itself, the whole stretch of belt when a roll's buffer is.
  const QRectF drawn = painter->clipBoundingRect();
  if (drawn.isEmpty())
    return;

  // The parchment's own ends, so it can run out on the cylinders.
  const double left = std::max(band->left(), drawn.left());
  const double right = std::min(band->right(), drawn.right());
  if (right <= left)
    return;
  const QRectF belt{left, band->top(), right - left, band->height()};
  const QColor accent =
      paletteColor(uiConfiguration()->currentTheme(), paletteKeys::accent);
  // A pixel of the view, in the logical units this paints in.
  const double px = 1.0 / std::max(currentScaling(), 1e-6);

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, false);
  painter->setPen(Qt::NoPen);
  painter->setBrush(accent.lighter(105));
  painter->drawRect(belt);
  // Its grain. Sized to the view rather than to the score, so it stays grain
  // instead of turning into blotches when the score is zoomed in.
  QBrush grain{grainTile()};
  grain.setTransform(
      QTransform::fromScale(grainPixelSize * px, grainPixelSize * px));
  painter->fillRect(belt, grain);
  // Its two edges, a shade darker: what makes it read as a thing lying on the
  // backdrop rather than a lighter patch of it.
  painter->setBrush(accent.darker(118));
  painter->drawRect(QRectF{belt.left(), belt.top(), belt.width(), px});
  painter->drawRect(QRectF{belt.left(), belt.bottom() - px, belt.width(), px});
  painter->restore();
}

void OrchestrionNotationPaintView::renderStrip(QImage &image, int originX,
                                               int originY, int logicalWidth,
                                               int logicalHeight, double dpr,
                                               const QRectF *clipItem)
{
  const QSize deviceSize{static_cast<int>(std::lround(logicalWidth * dpr)),
                         static_cast<int>(std::lround(logicalHeight * dpr))};
  if (image.size() != deviceSize)
  {
    image = QImage{deviceSize, QImage::Format_ARGB32_Premultiplied};
    clipItem = nullptr; // nothing to keep
  }
  if (!clipItem)
    image.fill(Qt::transparent);

  QPainter bufferPainter{&image};
  // Set up exactly as the item's own painter is: the device pixel ratio in
  // the world transform (the background is drawn in item pixels through it),
  // knowing that the base view then *replaces* that transform with the
  // score's matrix pre-scaled by the same ratio — guiScaling, see
  // AbstractNotationPaintView::paint(). Which is why the shift to the stretch
  // of belt this roll shows cannot live there either: it goes in the
  // window/viewport mapping, which survives the replacement because it
  // composes after it — and is therefore in device pixels.
  bufferPainter.setWindow(QRect{static_cast<int>(std::lround(originX * dpr)),
                                static_cast<int>(std::lround(originY * dpr)),
                                deviceSize.width(), deviceSize.height()});
  bufferPainter.setViewport(QRect{QPoint{0, 0}, deviceSize});
  bufferPainter.scale(dpr, dpr);
  // A painter with no clip reports an *empty* clipBoundingRect(), and the
  // base view reads that as "no rect" and falls back to painting the item's
  // own rectangle — which would leave the stretch of belt beyond the view's
  // edge, the whole point of the roll, unpainted.
  bufferPainter.setClipRect(clipItem
                                ? *clipItem
                                : QRectF{static_cast<double>(originX),
                                         static_cast<double>(originY),
                                         static_cast<double>(logicalWidth),
                                         static_cast<double>(logicalHeight)});
  paintContents(&bufferPainter);
}

OrchestrionNotationPaintView::StripCache &
OrchestrionNotationPaintView::updateStrip(bool leftEnd,
                                          const BeltGeometry &belt, int originX,
                                          int originY, int logicalWidth,
                                          int logicalHeight, double dpr)
{
  StripCache &cache = m_strip[leftEnd ? 0 : 1];
  const bool sameShape =
      cache.valid && cache.originX == originX && cache.originY == originY &&
      cache.logicalWidth == logicalWidth &&
      cache.logicalHeight == logicalHeight && qFuzzyCompare(cache.dpr, dpr) &&
      qFuzzyCompare(cache.scaling, belt.scaling);

  // How far the score has run since these pixels were painted, in whole
  // device pixels; the remainder stays in cache.travel for the blit to carry.
  const int deviceWidth = static_cast<int>(std::lround(logicalWidth * dpr));
  const double lag = sameShape ? belt.travel() - cache.travel : 0.0;
  const int shift = static_cast<int>(std::lround(lag * dpr));

  const bool full = !sameShape || m_stripsDirty ||
                    cache.age >= stripCacheMaxAge ||
                    std::abs(shift) >= deviceWidth;
  if (full)
  {
    renderStrip(cache.image, originX, originY, logicalWidth, logicalHeight,
                dpr);
    cache.valid = true;
    cache.originX = originX;
    cache.originY = originY;
    cache.logicalWidth = logicalWidth;
    cache.logicalHeight = logicalHeight;
    cache.dpr = dpr;
    cache.scaling = belt.scaling;
    cache.travel = belt.travel();
    cache.age = 0;
    return cache;
  }

  ++cache.age;
  if (shift == 0)
    return cache; // nothing has moved; the pixels still stand

  // Slide what is already painted, row by row — the rows are independent,
  // the move is horizontal — and paint only the sliver that has just come
  // into the strip behind it.
  const int rows = cache.image.height();
  const int keep = deviceWidth - std::abs(shift);
  constexpr int bpp = 4;
  for (int y = 0; y < rows; ++y)
  {
    uchar *row = cache.image.scanLine(y);
    if (shift > 0)
      std::memmove(row, row + std::size_t(shift) * bpp,
                   std::size_t(keep) * bpp);
    else
      std::memmove(row + std::size_t(-shift) * bpp, row,
                   std::size_t(keep) * bpp);
  }

  const double sliverDeviceLeft = shift > 0 ? keep : 0;
  const QRectF sliver{originX + sliverDeviceLeft / dpr,
                      static_cast<double>(originY), std::abs(shift) / dpr,
                      static_cast<double>(logicalHeight)};
  cache.travel += shift / dpr;
  renderStrip(cache.image, originX, originY, logicalWidth, logicalHeight, dpr,
              &sliver);
  return cache;
}

void OrchestrionNotationPaintView::ensureMarginBackdrop()
{
  const QSize viewSize{static_cast<int>(width()), static_cast<int>(height())};
  const QPixmap &wallpaper = configuration()->backgroundWallpaper();
  const bool useColor =
      configuration()->backgroundUseColor() || wallpaper.isNull();
  const QColor color = configuration()->backgroundColor();
  const qint64 sourceKey =
      useColor ? static_cast<qint64>(color.rgba()) : wallpaper.cacheKey();

  if (viewSize == m_marginBackdropViewSize &&
      sourceKey == m_marginBackdropSourceKey)
    return;

  m_marginBackdropViewSize = viewSize;
  m_marginBackdropSourceKey = sourceKey;
  m_marginBackdrop = {};
  m_marginBackdropColor.reset();
  if (useColor)
  {
    m_marginBackdropColor = color;
    return;
  }
  if (viewSize.isEmpty())
    return;
  // The backdrop as the base view lays it down — the wallpaper stretched to
  // the viewport, see AbstractNotationPaintView::paintBackground(). Anything
  // else would show as a seam against the run of it either side.
  m_marginBackdrop = wallpaper.scaled(viewSize, Qt::IgnoreAspectRatio,
                                      Qt::SmoothTransformation);
}

bool OrchestrionNotationPaintView::modesUncoveredAt(QPointF pos) const
{
  return m_modesReveal > 0 &&
         pos.x() < rollBase().first + m_modesReveal * modesWidth();
}

double OrchestrionNotationPaintView::modesWidth() const
{
  return staffSelectorLead * staffHeight() * currentScaling();
}

void OrchestrionNotationPaintView::revealModes(bool reveal)
{
  const double target = reveal ? 1.0 : 0.0;
  if (m_modesRevealAnimation.state() == QAbstractAnimation::Running
          ? m_modesRevealAnimation.endValue().toDouble() == target
          : m_modesReveal == target)
    return;
  m_modesRevealAnimation.stop();
  m_modesRevealAnimation.setStartValue(m_modesReveal);
  m_modesRevealAnimation.setEndValue(target);
  m_modesRevealAnimation.start();
}

void OrchestrionNotationPaintView::pointerNearModes(std::optional<QPointF> pos)
{
  const BeltGeometry belt = sampleBelt();
  // The modes, and the outer half of the cylinder, as high as the parchment
  const bool over = pos && belt.valid && pos->x() < belt.tangent(true) &&
                    pos->y() >= belt.bandTop && pos->y() <= belt.bandBottom;
  if (over == m_pointerOverModes)
    return;
  m_pointerOverModes = over;
  if (over)
  {
    m_modesHideTimer.stop();
    revealModes(true);
  }
  else if (!m_modesHideTimer.isActive())
    m_modesHideTimer.start(modesShownAfterLeavingMs);
}

void OrchestrionNotationPaintView::updateStaffModeControls()
{
  QVariantList controls;
  const StaffModeSelector::Layout layout = staffSelectorLayout();
  for (const StaffModeSelector::Staff &staff : layout.staves)
  {
    const auto rect = [&](StaffModeSelector::Part part)
    {
      const QPointF centre =
          StaffModeSelector::ArrowCentre(layout, staff, part);
      return QRectF{centre.x() - layout.size / 2, centre.y() - layout.size / 2,
                    layout.size, layout.size};
    };
    controls.push_back(QVariantMap{
        {"staff", staff.staff},
        {"mode", staffSelectorTooltip({staff.staff, staff.mode,
                                       StaffModeSelector::Part::sketch})},
        {"previous", rect(StaffModeSelector::Part::previous)},
        {"next", rect(StaffModeSelector::Part::next)}});
  }
  if (controls == m_staffModeControls)
    return;
  m_staffModeControls = controls;
  emit staffModeControlsChanged();
}

void OrchestrionNotationPaintView::stepStaffMode(int staff, bool next)
{
  const StaffModeSelector::Layout layout = staffSelectorLayout();
  for (const StaffModeSelector::Staff &s : layout.staves)
    if (s.staff == staff)
      staffModes()->setMode(
          staff,
          StaffModeSelector::Step(layout.available, s.mode,
                                  next ? StaffModeSelector::Part::next
                                       : StaffModeSelector::Part::previous));
}

void OrchestrionNotationPaintView::focusStaffModeArrow(int staff, bool next)
{
  const bool changed =
      staff < 0 ? m_staffSelector.setFocused(std::nullopt, std::nullopt)
                : m_staffSelector.setFocused(
                      staff, next ? StaffModeSelector::Part::next
                                  : StaffModeSelector::Part::previous);
  if (changed)
    update();
}

void OrchestrionNotationPaintView::holdModesUncovered(bool hold)
{
  m_modesHeld = hold;
  if (hold)
  {
    m_modesHideTimer.stop();
    revealModes(true);
  }
  else if (!m_pointerOverModes && !m_modesHideTimer.isActive())
    m_modesHideTimer.start(modesShownAfterLeavingMs);
}

void OrchestrionNotationPaintView::paintStaffModes(QPainter *painter,
                                                   const BeltGeometry &belt)
{
  if (m_modesReveal <= 0)
    return;
  painter->save();
  // Only what the cylinder has uncovered
  painter->setClipRect(QRectF{0, 0, belt.edgeMargin(true), height()},
                       Qt::IntersectClip);
  const auto &theme = uiConfiguration()->currentTheme();
  m_staffSelector.paint(*painter, staffSelectorLayout(),
                        paletteColor(theme, paletteKeys::accentInk),
                        paletteColor(theme, paletteKeys::metal));
  painter->restore();
}

void OrchestrionNotationPaintView::paintRoll(QPainter *painter,
                                             const BeltGeometry &belt,
                                             bool leftEnd)
{
  const double radius = belt.wrap(leftEnd);
  const double margin = belt.edgeMargin(leftEnd);
  if (radius < 1)
    return;

  // A quarter turn of the cylinder: `arc` pixels of belt disappear into
  // `radius` pixels of view, the last of them edge-on.
  const double arc = radius * M_PI / 2;
  const double dpr =
      window() ? window()->effectiveDevicePixelRatio() : qreal(1);
  // Where the turn starts, and which way it runs off the view.
  const double tangentX = belt.tangent(leftEnd);
  const double sign = leftEnd ? -1.0 : 1.0;
  // Item x of the buffer's left edge: the belt's far end at the left roll,
  // the tangent point at the right one. Floored, so the buffer's mapping is a
  // whole number of item pixels.
  const int originX =
      static_cast<int>(std::floor(std::min(tangentX, tangentX + sign * arc)));
  const int bufferWidth = static_cast<int>(std::ceil(arc)) + 2;
  // Only the band: the rows above and below it are wallpaper, which the flat
  // paint now covers across the full width.
  const int bandTop = static_cast<int>(std::floor(belt.bandTop));
  const int bandHeight = static_cast<int>(std::ceil(belt.bandBottom)) - bandTop;
  if (bandHeight <= 0)
    return;
  const StripCache &strip = updateStrip(leftEnd, belt, originX, bandTop,
                                        bufferWidth, bandHeight, dpr);
  // What the strip holds is up to half a device pixel behind the score, since
  // it is carried along in whole pixels: take that up here.
  const double lag = belt.travel() - strip.travel;
  painter->save();
  painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
  painter->setCompositionMode(QPainter::CompositionMode_SourceOver);

  // Where the belt goes edge-on: a margin short of the view's own edge.
  const double outerX = leftEnd ? margin : width() - margin;
  const double seam = 0.5 / dpr;

  // A slice of the turn at a time rather than a slice of the
  // view: equal steps of the angle turned through, so the pieces are as fine
  // where the belt is racing away from us as they are at the crown, and a
  // couple of dozen of them stand in for what used to be one blit per device
  // pixel — which cost more in per-call overhead than the whole rest of the
  // frame. Drawn from the silhouette inwards, each lapping a whisker over the
  // one before, so no rounding can leave a hairline between them or against
  // the flat run.
  const double quarter = M_PI / 2;
  // Linear interpolation over a slice strays from the sine by about
  // radius * step^2 / 8, so the step that keeps that within tolerance is
  // sqrt(8 * tolerance / radius) — and the count follows.
  const int segments =
      std::max(1, static_cast<int>(std::ceil(
                      quarter / std::sqrt(8 * rollWarpTolerance / radius))));
  for (int i = 0; i < segments; ++i)
  {
    const double turnOuter = quarter * (segments - i) / segments;
    const double turnInner = quarter * (segments - i - 1) / segments;
    // Screen x is the sine of the turn; the belt itself runs by its arc.
    const double outer = tangentX + sign * radius * std::sin(turnOuter);
    const double inner = tangentX + sign * radius * std::sin(turnInner);
    const double srcOuter =
        (tangentX + sign * radius * turnOuter - originX + lag) * dpr;
    const double srcInner =
        (tangentX + sign * radius * turnInner - originX + lag) * dpr;
    const QRectF target{
        std::min(outer, inner) - seam, static_cast<double>(bandTop),
        std::abs(inner - outer) + 2 * seam, static_cast<double>(bandHeight)};
    // The buffer holds the band and nothing else, so its own top row is the
    // band's.
    const QRectF source{std::min(srcOuter, srcInner), 0.0,
                        std::max(std::abs(srcInner - srcOuter), 1e-3),
                        bandHeight * dpr};
    painter->drawImage(target, strip.image, source);
  }

  // ...and the belt falls into shadow as it turns away, by the cosine of the
  // angle it has turned through. Only over the belt: the backdrop around it
  // is not on the treadmill and keeps its own light.
  {
    const double top = belt.viewY(belt.paper.top());
    const double bottom = belt.viewY(belt.paper.bottom());
    // The parchment is pressed against the cylinder, so it takes the
    // cylinder's surface: the same lighting, which is what makes the shading
    // run on from the bare rod above and below it.
    QLinearGradient shade{QPointF{outerX, 0}, QPointF{tangentX, 0}};
    for (int i = 0; i <= rollShadeStops; ++i)
    {
      const double t = static_cast<double>(i) / rollShadeStops;
      const double across = leftEnd ? t - 1.0 : 1.0 - t;
      const double lit = std::pow(barrelLight(across), m_rollShadePower);
      shade.setColorAt(
          t, QColor{0, 0, 0, static_cast<int>(std::lround((1.0 - lit) * 255))});
    }
    painter->fillRect(
        QRectF{std::min(outerX, tangentX), top, radius, bottom - top}, shade);
  }

  // Past the belt's end there is only backdrop, and nothing has painted it:
  // the flat run is clipped to itself and the roll stops at the edge-on line.
  ensureMarginBackdrop();
  const QRectF past{leftEnd ? 0.0 : width() - margin, 0.0, margin, height()};
  if (m_marginBackdropColor)
    painter->fillRect(past, *m_marginBackdropColor);
  else if (!m_marginBackdrop.isNull())
    painter->drawPixmap(past, m_marginBackdrop, past);
  painter->restore();
}
} // namespace dgk