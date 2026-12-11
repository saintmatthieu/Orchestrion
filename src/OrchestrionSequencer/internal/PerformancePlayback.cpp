/*
 * This file is part of Orchestrion.
 *
 * Copyright (C) 2026 Matthieu Hodgkinson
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
#include "PerformancePlayback.h"

#include <algorithm>
#include <log.h>
#include <cmath>

namespace dgk
{
namespace
{
/** Notes struck this close together are one step of an ornament. */
constexpr double kTogetherMs = 20.0;

/**
 * The score's stretches played straight through, by their events: where
 * the tick with repeats and the tick as written keep the same distance.
 * Each reaches the next one's start, the last its last event and a beat.
 */
std::vector<RecordingBar> Stretches(const std::vector<ScoreEvent> &events)
{
  std::vector<RecordingBar> stretches;
  for (size_t i = 0; i < events.size(); ++i)
  {
    const ScoreEvent &event = events[i];
    if (!stretches.empty() &&
        event.tick - event.writtenTick ==
            stretches.back().tick - stretches.back().writtenTick)
      continue;
    if (!stretches.empty())
      stretches.back().length = event.tick - stretches.back().tick;
    stretches.push_back({event.tick, event.writtenTick, 0});
  }
  if (!stretches.empty())
    stretches.back().length = events.back().tick - stretches.back().tick + 1;
  return stretches;
}
} // namespace

/**
 * The alignment with the score's notes left unplayed given the performed
 * notes it left aside of their very pitch (or, for an event of which
 * nothing was played, a semitone off), the nearest: within
 * `kChordMs` of their event, if it has a time; else between its
 * neighbours' (by `kRecoverMs` either side), where it falls between them.
 * Not for an event in a part the performer skipped (a repeat).
 * Notes the performer played out of the score's order
 * (a bass ahead of the melody it comes after, an ornament's note ahead of
 * its chord's other hand), which the alignment, going through the notes in
 * time order, can't go back for.
 */
PerformanceAlignment WithNotesRecovered(const std::vector<ScoreEvent> &events,
                                        const std::vector<PerformedNote> &notes,
                                        PerformanceAlignment alignment)
{
  constexpr double kRecoverMs = 200.0;
  /** As far as a hand may come after the other. */
  constexpr double kChordMs = 250.0;
  std::vector<size_t> &added = alignment.added;
  for (size_t e = 0; e < events.size(); ++e)
  {
    auto &aligned = alignment.events[e];
    if (std::find(aligned.notes.begin(), aligned.notes.end(),
                  PerformanceAlignment::none) == aligned.notes.end())
      continue;
    // The timed events around it.
    std::optional<size_t> before, after;
    for (size_t b = e; b-- > 0;)
      if (alignment.events[b].ms)
      {
        before = b;
        break;
      }
    for (size_t a = e + 1; a < events.size(); ++a)
      if (alignment.events[a].ms)
      {
        after = a;
        break;
      }
    double expectedMs = 0.0, lowMs = 0.0, highMs = 0.0;
    if (aligned.ms)
    {
      expectedMs = *aligned.ms;
      lowMs = expectedMs - kChordMs;
      highMs = expectedMs + kChordMs;
    }
    else
    {
      if (!before || !after)
        continue;
      // Not in a part the performer skipped (a repeat): between neighbours
      // further apart as played than as written, the score going on.
      const int writtenApart =
          events[*after].writtenTick - events[*before].writtenTick;
      if (writtenApart >= 0 &&
          events[*after].tick - events[*before].tick > writtenApart)
        continue;
      const double fromMs = *alignment.events[*before].ms;
      const double toMs = *alignment.events[*after].ms;
      const double fraction =
          static_cast<double>(events[e].tick - events[*before].tick) /
          std::max(1, events[*after].tick - events[*before].tick);
      expectedMs = fromMs + fraction * (toMs - fromMs);
      lowMs = fromMs - kRecoverMs;
      highMs = toMs + kRecoverMs;
    }
    for (size_t p = 0; p < aligned.notes.size() && p < events[e].pitches.size();
         ++p)
    {
      if (aligned.notes[p] != PerformanceAlignment::none)
        continue;
      // Of its very pitch; else, in an event of which nothing was played, a
      // semitone off: the same note in the performer's edition, or heard
      // wrong by the transcription.
      const auto find = [&](int semitones)
      {
        auto nearest = added.end();
        for (auto it = added.begin(); it != added.end(); ++it)
        {
          const PerformedNote &note = notes[*it];
          if (std::abs(note.pitch - events[e].pitches[p]) != semitones ||
              note.onsetMs < lowMs || note.onsetMs > highMs)
            continue;
          if (nearest == added.end() ||
              std::abs(note.onsetMs - expectedMs) <
                  std::abs(notes[*nearest].onsetMs - expectedMs))
            nearest = it;
        }
        return nearest;
      };
      auto nearest = find(0);
      if (nearest == added.end() && !aligned.ms)
        nearest = find(1);
      if (nearest == added.end())
        continue;
      aligned.notes[p] = *nearest;
      added.erase(nearest);
    }
  }
  return alignment;
}

struct PerformanceBuilder
{
  static PerformancePlayback Make(const std::vector<ScoreEvent> &events,
                                  const std::vector<PerformedNote> &notes,
                                  const PerformanceAlignment &alignment,
                                  const std::vector<PedalChange> &pedal);

  /**
   * The events of which nothing was performed, in a passage the performer
   * played, given the notes of their pitches (not an ornament's) a note
   * performed before still sounds over: struck when the timeline has them,
   * as loud as that note, ending with it. A note struck again while it
   * sounds (under the pedal) is one long note to the transcription.
   */
  static void StruckUnderHeldNotes(const std::vector<ScoreEvent> &events,
                                   PerformedScore &performed);
};

void PerformanceBuilder::StruckUnderHeldNotes(
    const std::vector<ScoreEvent> &events, PerformedScore &performed)
{
  /** How long the held note must have sounded before, and go on after. */
  constexpr double kHeldMs = 100.0;
  for (const ScoreEvent &event : events)
  {
    if (!performed.LeftOut(event.tick))
      continue;
    const double strikeMs = *performed.m_timeline->SecondsAt(event.tick) * 1000.0;
    PerformedScore::Event struck;
    for (const int pitch : event.pitches)
    {
      // An ornament's note is the performer's to leave out.
      if (std::count(event.ornamentPitches.begin(), event.ornamentPitches.end(),
                     pitch))
        continue;
      // The latest struck before.
      const PerformedNote *held = nullptr;
      for (const PerformedNote &note : performed.m_notes)
      {
        if (note.onsetMs > strikeMs - kHeldMs)
          break;
        if (note.pitch == pitch)
          held = &note;
      }
      if (!held || held->offsetMs < strikeMs + kHeldMs)
        continue;
      PerformedNote note = *held;
      note.onsetMs = strikeMs;
      struck.struck.push_back(note);
      struck.scorePitches.push_back(pitch);
    }
    if (struck.struck.empty())
      continue;
    struck.ms = strikeMs;
    performed.m_events[event.tick] = std::move(struck);
  }
}

const PerformedNote *PerformedScore::Struck(int tick, int pitch) const
{
  const auto event = m_events.find(tick);
  if (event == m_events.end())
    return nullptr;
  const Event &struck = event->second;
  for (size_t i = 0; i < struck.struck.size(); ++i)
    if (struck.scorePitches[i] == pitch)
      return &struck.struck[i];
  return nullptr;
}

std::optional<float> PerformedScore::Velocity(int tick, int pitch) const
{
  if (const PerformedNote *note = Struck(tick, pitch))
    return std::clamp(note->velocity / 127.f, 0.f, 1.f);
  return std::nullopt;
}

int PerformedScore::PlayedPitch(int tick, int pitch) const
{
  const PerformedNote *note = Struck(tick, pitch);
  return note ? note->pitch : pitch;
}

std::vector<PerformedNote>
PerformedScore::NotesBetween(int begin, int end, const std::set<int> &pitches,
                             int ahead) const
{
  std::vector<PerformedNote> notes;
  for (auto event = m_events.lower_bound(begin - ahead);
       event != m_events.end() && event->first < end; ++event)
  {
    const Event &struck = event->second;
    // A later chord's graces.
    if (struck.ahead && event->first >= begin)
      continue;
    for (size_t i = 0; i < struck.struck.size(); ++i)
      if (pitches.count(struck.scorePitches[i]))
        notes.push_back(struck.struck[i]);
    for (const PerformedNote &note : struck.trill)
      if (pitches.count(note.pitch))
        notes.push_back(note);
  }
  std::sort(notes.begin(), notes.end(),
            [](const PerformedNote &a, const PerformedNote &b)
            { return a.onsetMs < b.onsetMs; });
  return notes;
}

int PerformedScore::StruckFrom(int begin, int ahead) const
{
  const auto first = m_events.lower_bound(begin - ahead);
  return first != m_events.end() && first->first < begin && first->second.ahead
             ? first->first
             : begin;
}

bool PerformedScore::LeftOut(int tick) const
{
  return !m_events.count(tick) && m_timeline &&
         m_timeline->SecondsAt(tick).has_value();
}

std::optional<double> PerformedScore::Onset(int tick, int pitch) const
{
  if (const PerformedNote *note = Struck(tick, pitch))
    return note->onsetMs;
  return std::nullopt;
}

std::optional<double> PerformedScore::StrikeMs(int tick) const
{
  if (m_timeline)
    if (const auto seconds = m_timeline->SecondsAt(tick))
      return *seconds * 1000.0;
  const auto event = m_events.find(tick);
  return event == m_events.end() ? std::nullopt : event->second.ms;
}

std::optional<int>
PerformedScore::ReleaseTick(int begin, int end, int minTick,
                            const std::set<int> &pitches) const
{
  const std::vector<PerformedNote> notes = NotesBetween(begin, end, pitches);
  if (notes.empty() || !m_timeline)
    return std::nullopt;
  double offMs = notes.front().offsetMs;
  for (const PerformedNote &note : notes)
    offMs = std::max(offMs, note.offsetMs);
  // The same pitches struck again while the chord lasts, which the
  // alignment may have given to no event: the chord sounds on through them.
  if (const auto endSeconds = m_timeline->SecondsAt(end))
  {
    const double fromMs = notes.front().onsetMs;
    const double toMs = *endSeconds * 1000.0;
    for (auto note = std::lower_bound(m_notes.begin(), m_notes.end(), fromMs,
                                      [](const PerformedNote &n, double ms)
                                      { return n.onsetMs < ms; });
         note != m_notes.end() && note->onsetMs < toMs; ++note)
      if (pitches.count(note->pitch))
        offMs = std::max(offMs, note->offsetMs);
  }
  const auto position = m_timeline->PositionAt(offMs / 1000.0);
  if (!position)
    return std::nullopt;
  return std::clamp(position->tick, std::min(minTick, end), end);
}

std::optional<double> PerformedScore::TicksPerMsAt(int tick) const
{
  const auto secondsPerTick =
      m_timeline ? m_timeline->SecondsPerTick(tick) : std::nullopt;
  if (!secondsPerTick || *secondsPerTick <= 0.0)
    return std::nullopt;
  return 1.0 / (*secondsPerTick * 1000.0);
}

PerformancePlayback
PerformanceBuilder::Make(const std::vector<ScoreEvent> &events,
                         const std::vector<PerformedNote> &notes,
                         const PerformanceAlignment &given,
                         const std::vector<PedalChange> &pedal)
{
  PerformancePlayback playback;
  if (given.events.size() != events.size())
    return playback;
  const PerformanceAlignment alignment =
      WithNotesRecovered(events, notes, given);

  auto performed = std::make_shared<PerformedScore>();
  performed->m_notes = notes;
  std::sort(performed->m_notes.begin(), performed->m_notes.end(),
            [](const PerformedNote &a, const PerformedNote &b)
            { return a.onsetMs < b.onsetMs; });
  std::vector<RecordingBeat> beats;
  std::optional<size_t> last; // the last event timed
  for (size_t i = 0; i < events.size(); ++i)
  {
    const ScoreEvent &event = events[i];
    const PerformanceAlignment::Event &aligned = alignment.events[i];
    PerformedScore::Event struck;
    // Each as played, and the score's note it plays (a note a semitone
    // off, recovered, another pitch).
    for (size_t p = 0; p < aligned.notes.size() && p < event.pitches.size();
         ++p)
      if (aligned.notes[p] < notes.size())
      {
        struck.struck.push_back(notes[aligned.notes[p]]);
        struck.scorePitches.push_back(event.pitches[p]);
      }
    for (const size_t n : aligned.trillNotes)
      if (n < notes.size())
        struck.trill.push_back(notes[n]);
    // Struck with its earliest note.
    struck.ms = aligned.ms;
    for (const PerformedNote &note : struck.struck)
      struck.ms = std::min(struck.ms.value_or(note.onsetMs), note.onsetMs);
    const std::optional<double> strikeMs = struck.ms;
    struck.ahead = event.ahead;
    if (!struck.struck.empty() || !struck.trill.empty())
      performed->m_events[event.tick] = std::move(struck);

    // Times in order only: one at or before the last is the alignment's
    // doubt, and the timeline wants them rising.
    if (!strikeMs ||
        (!beats.empty() && *strikeMs / 1000.0 <= beats.back().seconds))
      continue;
    const int next = i + 1 < events.size() ? events[i + 1].tick : event.tick;
    const int beatTicks =
        next > event.tick
            ? next - event.tick
            : (beats.empty() ? 1 : event.tick - beats.back().tick);
    // Skipped: further on as played than as written, though going on in
    // the score as written, with nothing played in between (a repeat).
    bool afterSkip = false;
    if (last && *last + 1 < i)
    {
      const ScoreEvent &before = events[*last];
      const int written = event.writtenTick - before.writtenTick;
      afterSkip = written > 0 && event.tick - before.tick > written;
    }
    beats.push_back({event.tick, event.writtenTick, beatTicks,
                     *strikeMs / 1000.0, afterSkip});
    last = i;
  }

  if (!beats.empty())
  {
    auto timeline = std::make_shared<const RecordingTimeline>(
        std::move(beats), Stretches(events));
    if (!timeline->Empty())
      playback.timeline = std::move(timeline);
  }
  // The pedal where it was changed in the score: before the first event,
  // at it; a change no later in the score than the one before, with it
  // (the last of them stands).
  if (playback.timeline)
    for (const PedalChange &change : pedal)
    {
      const auto position = playback.timeline->PositionAt(change.ms / 1000.0);
      const int tick =
          position ? position->tick : playback.timeline->Beats().front().tick;
      auto &changes = performed->m_pedal;
      if (!changes.empty() && changes.back().tick >= tick)
        changes.back().down = change.down;
      else
        changes.push_back({tick, change.down});
    }
  if (!performed->m_events.empty())
  {
    performed->m_timeline = playback.timeline;
    if (playback.timeline)
      StruckUnderHeldNotes(events, *performed);
    playback.performed = std::move(performed);
  }
  return playback;
}

PerformancePlayback
MakePerformancePlayback(const std::vector<ScoreEvent> &events,
                        const std::vector<PerformedNote> &notes,
                        const PerformanceAlignment &alignment,
                        const std::vector<PedalChange> &pedal)
{
  return PerformanceBuilder::Make(events, notes, alignment, pedal);
}

bool StruckAtOnce(const std::vector<PerformedNote> &notes)
{
  return !notes.empty() &&
         std::all_of(notes.begin(), notes.end(),
                     [&](const PerformedNote &note)
                     {
                       return std::abs(note.onsetMs - notes.front().onsetMs) <=
                              kTogetherMs;
                     });
}

std::optional<OrnamentSchedule>
PerformedOrnament(const std::vector<PerformedNote> &notes, double strikeMs,
                  double msScale, float reference)
{
  if (reference <= 0.f || msScale <= 0.0)
    return std::nullopt;
  struct Step
  {
    double onsetMs = 0.0;
    std::vector<int> pitches;
    int velocity = 0;
  };
  std::vector<Step> steps;
  for (const PerformedNote &note : notes)
  {
    if (steps.empty() || note.onsetMs - steps.back().onsetMs > kTogetherMs)
      steps.push_back({note.onsetMs, {}, 0});
    Step &step = steps.back();
    if (std::find(step.pitches.begin(), step.pitches.end(), note.pitch) ==
        step.pitches.end())
      step.pitches.push_back(note.pitch);
    step.velocity = std::max(step.velocity, note.velocity);
  }
  // The step under way at the strike, or the first if it comes later.
  size_t first = 0;
  while (first + 1 < steps.size() && steps[first + 1].onsetMs <= strikeMs)
    ++first;
  if (steps.size() - first < 2)
    return std::nullopt;

  OrnamentSchedule schedule;
  // Begun after the strike: waited for, silently.
  const bool waited = steps[first].onsetMs - strikeMs > kTogetherMs;
  if (waited)
    schedule.steps.push_back(
        {{},
         std::chrono::microseconds{std::llround(
             (steps[first].onsetMs - strikeMs) * msScale * 1000.0)}});
  for (size_t i = first; i < steps.size(); ++i)
  {
    TimedOrnamentStep step;
    step.pitches = steps[i].pitches;
    std::sort(step.pitches.begin(), step.pitches.end());
    // From the strike, the first, unless waited for; then from its own start.
    const double start =
        i == first && !waited ? strikeMs : steps[i].onsetMs;
    if (i + 1 < steps.size())
      step.duration = std::chrono::microseconds{
          std::llround((steps[i + 1].onsetMs - start) * msScale * 1000.0)};
    step.gain = steps[i].velocity / 127.f / reference;
    schedule.steps.push_back(std::move(step));
  }
  return schedule;
}
} // namespace dgk
