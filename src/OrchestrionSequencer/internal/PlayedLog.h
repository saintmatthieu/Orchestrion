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
#pragma once

#include "OrchestrionTypes.h"

#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace dgk
{
/**
 * What the sequencer played, for references of how a piece plays (see
 * tools/performance_reference.sh): each note, where in the score the chord
 * striking it is, and when, how long and how loud it sounded; the pedal; the
 * time between strikes. Written as text that a diff reads well: a note's time
 * from its chord's strike, a strike's from the previous one, so that a change
 * in one place shows there only.
 *
 * Any thread.
 */
class PlayedLog
{
public:
  using Clock = std::chrono::steady_clock;

  /** Where to write it, from ORCHESTRION_PLAYED_LOG; none: no log. */
  static std::optional<std::string> PathFromEnvironment();

  /** A chord of `track` struck, at `tick` (with repeats). */
  void Struck(int tick, int track, bool isLeftHand, Clock::time_point when);
  /** Notes sent to the synthesizers: of the chord last struck on their track. */
  void Sent(const NoteEvents &, Clock::time_point when);
  void Pedal(bool down, Clock::time_point when);

  /** A bar, as played (repeats unrolled). */
  struct Bar
  {
    /** With repeats. */
    int startTick = 0;
    /** As numbered in the score. */
    int number = 0;
  };
  /**
   * `<path>.notes.txt`, the notes and the pedal, and `<path>.timing.txt`,
   * the strikes. `bars` in order.
   */
  void Write(const std::string &path, const std::vector<Bar> &bars) const;

private:
  struct Note
  {
    int tick = 0;
    int track = 0;
    bool isLeftHand = false;
    int pitch = 0;
    double onMs = 0.0;
    std::optional<double> offMs;
    int velocity = 0;
  };

  double Ms(Clock::time_point) const;

  mutable std::mutex m_mutex;
  std::optional<Clock::time_point> m_start;
  /** When each tick was first struck. */
  std::map<int, double> m_strikes;
  /** The chord last struck on each track: its tick, and whose. */
  std::map<int, std::pair<int, bool>> m_trackTicks;
  std::vector<Note> m_notes;
  /** Of m_notes, those sounding, by track and pitch. */
  std::map<std::pair<int, int>, size_t> m_sounding;
  std::vector<std::pair<double, bool>> m_pedal;
};
} // namespace dgk
