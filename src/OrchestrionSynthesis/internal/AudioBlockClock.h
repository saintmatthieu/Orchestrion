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

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace dgk
{
/**
 * Where the audio blocks rendered one after the other lie on the steady
 * clock: one after the other, by the frames rendered, from an origin that
 * follows when the blocks are asked for, slowly, since they may be asked for
 * in bursts (several engine blocks in one device callback) and the device's
 * clock drifts from the steady clock. And how long after it is due an event
 * can be sounded at its very frame, however early its block is asked for:
 * the delay.
 */
class AudioBlockClock
{
public:
  using Clock = std::chrono::steady_clock;

  /**
   * A block of `frames` frames is asked for at `now`: where its first frame
   * lies.
   */
  Clock::time_point Begin(Clock::time_point now, std::int64_t frames,
                          double sampleRate)
  {
    const double nowNs = static_cast<double>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            now.time_since_epoch())
            .count());
    if (sampleRate != m_sampleRate)
    {
      m_sampleRate = sampleRate;
      m_started = false;
    }
    const double renderedNs = m_frames * 1e9 / m_sampleRate;
    const double error = nowNs - (m_originNs + renderedNs);
    if (!m_started || std::abs(error) > kResyncNs)
    {
      // From the start, or after the blocks stopped coming for a while.
      m_originNs = nowNs - renderedNs;
      m_aheadNs = 0.0;
      m_settledAt = m_frames + static_cast<std::int64_t>(
                                   kSettlingSeconds * m_sampleRate);
      m_started = true;
    }
    else
      m_originNs += kFollow * error;
    const double startNs = m_originNs + renderedNs;
    // Once the origin has settled, how far ahead the blocks are asked for
    // from then on: before, it was off.
    const bool settled = m_frames >= m_settledAt;
    if (settled && !m_wasSettled)
      m_aheadNs = startNs - nowNs;
    m_wasSettled = settled;
    m_aheadNs = std::max(startNs - nowNs, m_aheadNs - kAheadDecayNs);
    m_blockNs = frames * 1e9 / m_sampleRate;
    m_frames += frames;
    return Clock::time_point{
        std::chrono::duration_cast<Clock::duration>(
            std::chrono::nanoseconds{std::llround(startNs)})};
  }

  /**
   * How long after it is due an event sounds: a block, and as much as a
   * block was asked for ahead of where it lies, lately, and a little more.
   */
  Clock::duration Delay() const
  {
    return std::chrono::duration_cast<Clock::duration>(
        std::chrono::nanoseconds{std::llround(
            m_blockNs + std::max(0.0, m_aheadNs) + kMarginNs)});
  }

private:
  /** Further off than this, the origin is set again. */
  static constexpr double kResyncNs = 100e6;
  /** How much of how far off a block is asked for the origin moves by. */
  static constexpr double kFollow = 0.01;
  /** How fast a block asked for ahead is forgotten, per block. */
  static constexpr double kAheadDecayNs = 2e3;
  static constexpr double kMarginNs = 0.5e6;
  /** How long the origin takes to settle, after it is set. */
  static constexpr double kSettlingSeconds = 2.0;

  bool m_started = false;
  bool m_wasSettled = false;
  /** The frames rendered once the origin has settled. */
  std::int64_t m_settledAt = 0;
  double m_sampleRate = 0.0;
  double m_originNs = 0.0;
  double m_aheadNs = 0.0;
  double m_blockNs = 0.0;
  std::int64_t m_frames = 0;
};
} // namespace dgk
