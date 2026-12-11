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
#include <gtest/gtest.h>

#include "IChord.h"
#include "internal/VoiceSequencer.h"

#include <memory>
#include <vector>

namespace dgk
{
namespace
{
constexpr int bar = 1920;

class FakeChord : public IChord
{
public:
  FakeChord(int begin, int end) : m_begin{begin}, m_end{end} {}

  const IChord *AsChord() const override { return this; }
  IChord *AsChord() override { return this; }
  const IRest *AsRest() const override { return nullptr; }
  IRest *AsRest() override { return nullptr; }
  Tick GetBeginTick() const override { return {m_begin, m_begin}; }
  Tick GetEndTick() const override { return {m_end, m_end}; }
  std::vector<int> GetPitches() const override { return {60}; }
  float GetVelocity() const override { return 0.f; }
  void SetVelocity(float) override {}
  std::optional<float> GetDynamicVelocity() const override
  {
    return std::nullopt;
  }
  const Ornament *GetOrnament() const override { return nullptr; }
  double GetNominalBpm() const override { return 60.0; }
  double GetMarkedBpm() const override { return 60.0; }
  const mu::engraving::Chord *GetEngravingChord() const override
  {
    return nullptr;
  }

private:
  const int m_begin;
  const int m_end;
};
} // namespace

TEST(VoiceSequencerTests, GoesPastItsLastChordWhenJumpingBeyondIt)
{
  // A voice that only has a chord in bars 2 and 3, gone to before the first.
  VoiceSequencer voice{TrackIndex{0, 1},
                       {std::make_shared<FakeChord>(bar, 2 * bar),
                        std::make_shared<FakeChord>(2 * bar, 3 * bar)}};
  voice.GoToTickWithRepeats(0);
  ASSERT_NE(voice.GetFutureChord(), nullptr);
  EXPECT_EQ(voice.GetFutureChord()->GetBeginTick().withRepeats, bar);

  // Jumping beyond its last chord, nothing is to come: it isn't left behind,
  // with a chord in the past still to strike.
  voice.GoToTickWithRepeats(10 * bar);
  EXPECT_EQ(voice.GetFutureChord(), nullptr);
  EXPECT_FALSE(
      voice.GetNextMatchingTick(NoteEventType::noteOn, std::nullopt));
}
} // namespace dgk
