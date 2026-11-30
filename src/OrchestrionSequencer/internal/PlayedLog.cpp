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
#include "PlayedLog.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace dgk
{
namespace
{
std::string PitchName(int pitch)
{
  static const char *names[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                "F#", "G",  "G#", "A",  "A#", "B"};
  return names[pitch % 12] + std::to_string(pitch / 12 - 1);
}

long Round(double ms) { return std::lround(ms); }
} // namespace

std::optional<std::string> PlayedLog::PathFromEnvironment()
{
  const char *path = std::getenv("ORCHESTRION_PLAYED_LOG");
  if (!path || !*path)
    return std::nullopt;
  return std::string{path};
}

double PlayedLog::Ms(Clock::time_point when) const
{
  return std::chrono::duration<double, std::milli>(when - *m_start).count();
}

void PlayedLog::Struck(int tick, int track, bool isLeftHand,
                       Clock::time_point when)
{
  std::scoped_lock lock{m_mutex};
  if (!m_start)
    m_start = when;
  m_strikes.emplace(tick, Ms(when));
  m_trackTicks[track] = {tick, isLeftHand};
}

void PlayedLog::Sent(const NoteEvents &events, Clock::time_point when)
{
  std::scoped_lock lock{m_mutex};
  if (!m_start)
    return;
  const double ms = Ms(when);
  for (const NoteEvent &event : events)
  {
    const std::pair<int, int> key{event.track.value, event.pitch};
    if (const auto sounding = m_sounding.find(key); sounding != m_sounding.end())
    {
      // Released, or struck again.
      m_notes[sounding->second].offMs = ms;
      m_sounding.erase(sounding);
    }
    if (event.type != NoteEventType::noteOn)
      continue;
    // Not struck by a chord: a note sent with no strike (none so far).
    const auto struck = m_trackTicks.find(event.track.value);
    if (struck == m_trackTicks.end())
      continue;
    m_notes.push_back({struck->second.first, event.track.value,
                       struck->second.second, event.pitch, ms, std::nullopt,
                       static_cast<int>(std::lround(event.velocity * 127))});
    m_sounding[key] = m_notes.size() - 1;
  }
}

void PlayedLog::Pedal(bool down, Clock::time_point when)
{
  std::scoped_lock lock{m_mutex};
  if (m_start)
    m_pedal.emplace_back(Ms(when), down);
}

void PlayedLog::Write(const std::string &path,
                      const std::vector<Bar> &bars) const
{
  std::scoped_lock lock{m_mutex};
  // Nothing played (a sequencer replaced before playing): not to overwrite
  // what one that played wrote.
  if (m_notes.empty())
    return;
  // A tick's bar: the last starting at or before it.
  const auto barOf = [&](int tick) -> const Bar *
  {
    const auto it = std::upper_bound(bars.begin(), bars.end(), tick,
                                     [](int t, const Bar &bar)
                                     { return t < bar.startTick; });
    return it == bars.begin() ? nullptr : &*std::prev(it);
  };
  const auto placeText = [&](int tick)
  {
    const Bar *bar = barOf(tick);
    // In quarters from the bar's start, the first being 1.
    constexpr double ticksPerQuarter = 480.0;
    char text[32];
    std::snprintf(text, sizeof text, "%4d %6.3f", bar ? bar->number : 0,
                  1.0 + (tick - (bar ? bar->startTick : 0)) / ticksPerQuarter);
    return std::string{text};
  };

  if (FILE *f = std::fopen((path + ".notes.txt").c_str(), "w"))
  {
    std::fprintf(f, "# The notes played: bar, beat (in quarters), hand, pitch, "
                    "ms after the chord's strike, ms long, velocity.\n");
    std::vector<Note> notes = m_notes;
    std::stable_sort(notes.begin(), notes.end(),
                     [&](const Note &a, const Note &b)
                     {
                       return std::tie(a.tick, a.isLeftHand, a.onMs, a.pitch) <
                              std::tie(b.tick, b.isLeftHand, b.onMs, b.pitch);
                     });
    for (const Note &note : notes)
    {
      const auto strike = m_strikes.find(note.tick);
      const double from = strike == m_strikes.end() ? note.onMs : strike->second;
      std::fprintf(f, "%s %s %-4s %+5ld ", placeText(note.tick).c_str(),
                   note.isLeftHand ? "L" : "R",
                   PitchName(note.pitch).c_str(), Round(note.onMs - from));
      if (note.offMs)
        std::fprintf(f, "%5ld", Round(*note.offMs - note.onMs));
      else
        std::fprintf(f, "    -");
      std::fprintf(f, " v%d\n", note.velocity);
    }
    std::fprintf(f, "# The pedal: where in the score, down or up, ms after "
                    "that strike.\n");
    for (const auto &[ms, down] : m_pedal)
    {
      // Of the last strike before it.
      std::optional<std::pair<int, double>> last;
      for (const auto &[tick, struck] : m_strikes)
        if (struck <= ms && (!last || struck >= last->second))
          last = std::make_pair(tick, struck);
      if (!last)
        continue;
      std::fprintf(f, "pedal %s %s %+5ld\n", placeText(last->first).c_str(),
                   down ? "down" : "up  ", Round(ms - last->second));
    }
    std::fclose(f);
  }

  if (FILE *f = std::fopen((path + ".timing.txt").c_str(), "w"))
  {
    std::fprintf(f, "# The strikes, in the order played: bar, beat (in "
                    "quarters), ms since the previous strike.\n");
    std::vector<std::pair<double, int>> strikes; // ms, tick
    for (const auto &[tick, ms] : m_strikes)
      strikes.emplace_back(ms, tick);
    std::sort(strikes.begin(), strikes.end());
    for (size_t i = 0; i < strikes.size(); ++i)
      std::fprintf(f, "%s %6ld\n", placeText(strikes[i].second).c_str(),
                   i == 0 ? 0 : Round(strikes[i].first - strikes[i - 1].first));
    std::fclose(f);
  }
}
} // namespace dgk
