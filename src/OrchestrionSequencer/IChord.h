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

#include "IMelodySegment.h"
#include "OrchestrionTypes.h"

#include <optional>

namespace mu::engraving
{
class Chord;
class Note;
} // namespace mu::engraving

namespace dgk
{
class IChord : public IMelodySegment
{
public:
  virtual ~IChord() = default;
  virtual std::vector<int> GetPitches() const = 0;
  /** Any thread: the sequencer's reads it. */
  virtual float GetVelocity() const = 0;
  /**
   * On the main thread: it marks the score's notes as modified (see
   * IModifiableItem).
   */
  virtual void SetVelocity(float) = 0;

  //! The playback velocity (0..1) implied by the score's dynamic markings
  //! (p, mf, f, …) in effect at this chord, or std::nullopt if no dynamic
  //! applies. Pre-recorded note velocities take precedence over this.
  virtual std::optional<float> GetDynamicVelocity() const = 0;

  /**
   * How the chord unfolds from the gesture that strikes it when it carries an
   * ornament (a trill, a mordent, a turn, grace notes, ...); null for a plain
   * chord.
   */
  virtual const Ornament *GetOrnament() const = 0;

  /**
   * The score's tempo at this chord, in quarter notes per minute, times the
   * tempo multiplier (see ITempoMultiplier): what an ornament is timed with
   * until the performer's own tempo is known.
   */
  virtual double GetNominalBpm() const = 0;
  /**
   * The score's tempo at this chord, in quarter notes per minute, as marked:
   * what its ornament is written out with (see WriteOutOrnament), the same
   * whatever the tempo multiplier.
   */
  virtual double GetMarkedBpm() const = 0;

  //! The underlying engraving chord this represents (e.g. to map a hovered
  //! on-screen element back to its chord), or nullptr if it no longer
  //! resolves.
  virtual const mu::engraving::Chord *GetEngravingChord() const = 0;

  /**
   * The engraved notes the chord strikes, for showing it: its engraving
   * chord's, or the part of them it was split into (see SplitChord). Empty if
   * it has no notes of its own to show.
   */
  virtual std::vector<mu::engraving::Note *> GetEngravingNotes() const
  {
    return {};
  }

  /**
   * The other staves' engraved chords this chord plays too — an arpeggio
   * across both hands' staves, played by one: shown with it.
   */
  virtual std::vector<const mu::engraving::Chord *> GetGatheredChords() const
  {
    return {};
  }

  /** How the chord is rolled, if it is arpeggiated. */
  virtual std::optional<RollDirection> GetRoll() const { return std::nullopt; }

  /**
   * How much of its written value the chord sounds for when the machine plays
   * it (the automatic player, a Follow staff): 1 but for a staccato (1/2) or a
   * staccatissimo (1/4), which an accent, a marcato or a tenuto with it
   * tempers (an accented staccato, a portato: 3/4).
   */
  virtual double GetSoundingFraction() const { return 1.0; }

  /**
   * When the machine lets go of the chord: its end, or before it as its
   * articulation says (see GetSoundingFraction), though never before a 64th
   * note has sounded. Where the chord ends in the score is still its end.
   */
  Tick GetReleaseTick() const;
};
} // namespace dgk