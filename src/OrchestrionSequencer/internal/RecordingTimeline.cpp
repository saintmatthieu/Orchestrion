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
#include "RecordingTimeline.h"

#include <algorithm>

namespace dgk
{
namespace
{
/** A last beat whose pace nothing tells: about a slow beat's. */
constexpr double kDefaultBeatSeconds = 0.6;
} // namespace

std::vector<RecordingBeat> SmoothBeats(std::vector<RecordingBeat> beats,
                                       int passes)
{
  for (int pass = 0; pass < passes; ++pass)
  {
    std::vector<double> seconds(beats.size());
    for (size_t i = 0; i < beats.size(); ++i)
    {
      seconds[i] = beats[i].seconds;
      // Between two beats it is played on from and to.
      if (i == 0 || i + 1 == beats.size() || beats[i].afterSkip ||
          beats[i + 1].afterSkip)
        continue;
      const RecordingBeat &before = beats[i - 1];
      const RecordingBeat &after = beats[i + 1];
      const double between =
          before.seconds + (after.seconds - before.seconds) *
                               (beats[i].tick - before.tick) /
                               (after.tick - before.tick);
      seconds[i] = (beats[i].seconds + 2.0 * between) / 3.0;
    }
    for (size_t i = 0; i < beats.size(); ++i)
      beats[i].seconds = seconds[i];
  }
  return beats;
}

namespace
{
/** The pace from beat `i` to the next, if they are played one after the other.
 */
std::optional<double> Pace(const std::vector<RecordingBeat> &beats, size_t i)
{
  if (i + 1 >= beats.size() || beats[i + 1].afterSkip)
    return std::nullopt;
  return (beats[i + 1].seconds - beats[i].seconds) /
         (beats[i + 1].tick - beats[i].tick);
}

/** The median of the paces between beats played one after the other. */
std::optional<double> MedianPace(const std::vector<RecordingBeat> &beats)
{
  std::vector<double> paces;
  for (size_t i = 0; i < beats.size(); ++i)
    if (const auto pace = Pace(beats, i))
      paces.push_back(*pace);
  if (paces.empty())
    return std::nullopt;
  const auto middle = paces.begin() + paces.size() / 2;
  std::nth_element(paces.begin(), middle, paces.end());
  return *middle;
}

/** How long the music played from beat `i` lasts until the next beat. */
double SegmentSeconds(const std::vector<RecordingBeat> &beats, size_t i)
{
  if (i + 1 < beats.size())
    return beats[i + 1].seconds - beats[i].seconds;
  // The last: at the pace of the beat before, if it led to it.
  if (i > 0)
    if (const auto pace = Pace(beats, i - 1))
      return *pace * beats[i].beatTicks;
  return kDefaultBeatSeconds;
}
} // namespace

RecordingTimeline::RecordingTimeline(std::vector<RecordingBeat> beats,
                                     std::vector<RecordingBar> bars)
    : m_beats{std::move(beats)}, m_bars{std::move(bars)}
{
  for (size_t i = 1; i < m_beats.size(); ++i)
    if (m_beats[i].seconds <= m_beats[i - 1].seconds ||
        m_beats[i].tick <= m_beats[i - 1].tick)
    {
      m_beats.clear();
      return;
    }
  m_usualPace = MedianPace(m_beats);
}

int RecordingTimeline::ReachedTicks(size_t i) const
{
  if (i + 1 < m_beats.size() && !m_beats[i + 1].afterSkip)
    return m_beats[i + 1].tick - m_beats[i].tick;
  // Before a skip, or at the end: the beat itself.
  return m_beats[i].beatTicks;
}

std::optional<RecordingTimeline::Position>
RecordingTimeline::PositionAt(double seconds) const
{
  const auto after = std::upper_bound(m_beats.begin(), m_beats.end(), seconds,
                                      [](double s, const RecordingBeat &beat)
                                      { return s < beat.seconds; });
  if (after == m_beats.begin())
    return std::nullopt;
  const auto i = static_cast<size_t>(after - m_beats.begin() - 1);
  const RecordingBeat &beat = m_beats[i];
  const double duration = SegmentSeconds(m_beats, i);
  const double fraction =
      duration > 0.0 ? std::min((seconds - beat.seconds) / duration, 1.0) : 0.0;
  const int ticks = static_cast<int>(fraction * ReachedTicks(i));
  return Position{beat.tick + ticks, beat.writtenTick + ticks};
}

std::optional<double> RecordingTimeline::SecondsAt(int tick) const
{
  const auto after = std::upper_bound(m_beats.begin(), m_beats.end(), tick,
                                      [](int t, const RecordingBeat &beat)
                                      { return t < beat.tick; });

  // Within a beat before one the recording starts or goes on at (grace
  // notes, due before the beat): back from it, at its pace.
  if (after != m_beats.end() &&
      (after == m_beats.begin() || after->afterSkip) &&
      after->tick - tick <= after->beatTicks)
  {
    const auto i = static_cast<size_t>(after - m_beats.begin());
    const double pace =
        Pace(m_beats, i).value_or(kDefaultBeatSeconds / after->beatTicks);
    return after->seconds - (after->tick - tick) * pace;
  }
  if (after == m_beats.begin())
    return std::nullopt;

  const auto i = static_cast<size_t>(after - m_beats.begin() - 1);
  const RecordingBeat &beat = m_beats[i];
  const int reached = ReachedTicks(i);
  if (tick - beat.tick > reached)
    return std::nullopt; // skipped, or past the end
  return beat.seconds +
         SegmentSeconds(m_beats, i) * (tick - beat.tick) / reached;
}

std::optional<double> RecordingTimeline::PlayedPace(int tick) const
{
  const auto after = std::upper_bound(m_beats.begin(), m_beats.end(), tick,
                                      [](int t, const RecordingBeat &beat)
                                      { return t < beat.tick; });
  if (after == m_beats.begin() || after == m_beats.end())
    return std::nullopt;
  return Pace(m_beats, static_cast<size_t>(after - m_beats.begin() - 1));
}

std::optional<double> RecordingTimeline::SecondsPerTick(int tick) const
{
  if (const auto pace = PlayedPace(tick))
    return pace;
  // The same place in the score as written, in the passes played: their
  // pace, on average.
  const auto bar =
      std::find_if(m_bars.begin(), m_bars.end(), [tick](const RecordingBar &b)
                   { return tick >= b.tick && tick < b.tick + b.length; });
  if (bar != m_bars.end())
  {
    const int written = bar->writtenTick + tick - bar->tick;
    double sum = 0.0;
    int passes = 0;
    for (const RecordingBar &other : m_bars)
      if (&other != &*bar && written >= other.writtenTick &&
          written < other.writtenTick + other.length)
        if (const auto pace =
                PlayedPace(other.tick + written - other.writtenTick))
        {
          sum += *pace;
          ++passes;
        }
    if (passes > 0)
      return sum / passes;
  }
  return m_usualPace;
}

bool RecordingTimeline::Skips(int tick) const
{
  if (m_beats.empty() || tick <= m_beats.front().tick)
    return false;
  const auto after = std::upper_bound(m_beats.begin(), m_beats.end(), tick,
                                      [](int t, const RecordingBeat &beat)
                                      { return t < beat.tick; });
  const auto before = static_cast<size_t>(after - m_beats.begin() - 1);
  // Up to where the beat before reaches, its end excluded: what comes there
  // comes after the skip.
  if (tick < m_beats[before].tick + ReachedTicks(before))
    return false;
  if (after != m_beats.end())
    // Unless played on to it, or within a beat before it (grace notes).
    return after->afterSkip && after->tick - tick > after->beatTicks;
  // Past the end: a pass of a bar whose written beats were played.
  const auto bar =
      std::find_if(m_bars.begin(), m_bars.end(), [tick](const RecordingBar &b)
                   { return tick >= b.tick && tick < b.tick + b.length; });
  if (bar == m_bars.end())
    return false;
  const int written = bar->writtenTick + tick - bar->tick;
  return std::any_of(m_beats.begin(), m_beats.end(),
                     [written](const RecordingBeat &beat)
                     {
                       return written >= beat.writtenTick &&
                              written < beat.writtenTick + beat.beatTicks;
                     });
}

const RecordingBeat *RecordingTimeline::NextPlayed(int tick) const
{
  const auto it = std::lower_bound(m_beats.begin(), m_beats.end(), tick,
                                   [](const RecordingBeat &beat, int t)
                                   { return beat.tick < t; });
  return it == m_beats.end() ? nullptr : &*it;
}
} // namespace dgk
