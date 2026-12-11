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
#include <vector>

namespace dgk
{
/**
 * One note of a struck chord's unfolding, timed for the tempo it is struck
 * at.
 */
struct TimedOrnamentStep
{
  std::vector<int> pitches;
  /** Zero: held until the gesture that leaves the chord. */
  std::chrono::microseconds duration{0};
  /** How loud, relative to the strike. */
  float gain = 1.f;
};

/**
 * How a struck chord sounds, from the strike to the gesture that leaves it.
 */
struct OrnamentSchedule
{
  /**
   * From the strike, in order. The last step is held until the leaving
   * gesture, unless steps cycle.
   */
  std::vector<TimedOrnamentStep> steps;
  /**
   * The steps [cycleBegin, cycleEnd) repeat until the leaving gesture — a
   * trill; equal when none do. When cycling, cycleEnd == steps.size().
   */
  size_t cycleBegin = 0;
  size_t cycleEnd = 0;
  /**
   * Played at the leaving gesture, before what it moves on to (grace notes
   * after the chord). All timed.
   */
  std::vector<TimedOrnamentStep> closing;
  /**
   * How long the grace notes before the chord take: the chord's own note is
   * reached this long after the strike. For the player to anticipate — as
   * the automatic player does — by striking that much ahead of the beat, so
   * that the chord itself falls on it. Zero for an appoggiatura, which falls
   * on the beat and takes its time from the chord.
   */
  std::chrono::microseconds anticipation{0};
};

/** A chord with nothing to it: struck, held until the leaving gesture. */
OrnamentSchedule PlainChord(std::vector<int> pitches);

/**
 * Times the ornament of a chord of `mainPitches` and `nominalTicks` for a
 * performer playing at `ticksPerMs` (> 0). Ornament notes are 32nds, and
 * grace notes the values the score gives them (see Ornament), at that tempo
 * — playing slowly slows the ornaments too — down to a physical minimum
 * length. A figure the note has
 * room for is played at that speed, the main note then held; one the note
 * hasn't room for is compressed to fill it, running into the next note. A
 * trill is 32nds kept up until the leaving gesture; a note without room for
 * three of them gets the short trill's figure, compressed.
 */
OrnamentSchedule ScheduleOrnament(const Ornament &ornament,
                                  const std::vector<int> &mainPitches,
                                  int nominalTicks, double ticksPerMs);

/**
 * One note of an ornament written out for the player to strike note by note
 * (the manual mode), with its share of the chord's duration in ticks.
 */
struct WrittenNote
{
  std::vector<int> pitches;
  int ticks = 0;
  /**
   * Whether the note is one of a trill's: how many of those a performer
   * plays is theirs to choose.
   */
  bool trill = false;
};

/**
 * The ornament of a chord of `mainPitches` and `nominalTicks` written out for
 * the player, at the score's tempo `ticksPerMs`: the notes of the automatic
 * schedule with their durations in ticks, the last one taking what is left, a
 * trill as the odd number of 32nds, three at least, that divides its span.
 * The notes add up to `nominalTicks`. A chord with nothing to write out is
 * one note.
 */
std::vector<WrittenNote> WriteOutOrnament(const Ornament &ornament,
                                          const std::vector<int> &mainPitches,
                                          int nominalTicks, double ticksPerMs);

/**
 * The ornament of `chord`, if any, written out at the score's tempo as marked
 * (see above, IChord::GetMarkedBpm); a chord with nothing to write out is one
 * note.
 */
std::vector<WrittenNote> WriteOutOrnament(const IChord &chord);

/**
 * How far ahead of `chord` its ornament written out (see above) begins, in
 * ticks: its graces before it, played ahead of the beat (see
 * OrnamentSchedule::anticipation), not an appoggiatura's.
 */
int WrittenAnticipation(const IChord &chord);

/**
 * The time between the notes of a rolled chord (an arpeggio), in ticks: a
 * 64th, as quick grace notes.
 */
constexpr int arpeggioNoteTicks = 30;

/** The same at the performer's tempo, in milliseconds, never too quick. */
double ArpeggioNoteMs(double ticksPerMs);
} // namespace dgk
