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

#include "AutomaticOrchestrionPlayer.h"
#include "FollowPlayer.h"
#include "IModifiableItemRegistry.h"
#include "IOrchestrion.h"
#include "IOrchestrionSequencerConfiguration.h"
#include "ITempoMultiplier.h"
#include "OrchestrionSequencer.h"
#include "PlayThread.h"
#include "ScoreAnimation/ISegmentRegistry.h"
#include "playback/iplaybackcontroller.h"
#include <async/asyncable.h>
#include <mutex>
#include <optional>
#include <project/iprojectsession.h>

#include "OrchestrionCommon/OrchestrionIoc.h"
namespace mu::engraving
{
class MasterScore;
}

namespace dgk
{
class Orchestrion : public IOrchestrion,
                    public muse::async::Asyncable,
                    public dgk::Injectable
{
  dgk::Inject<mu::playback::IPlaybackController> playbackController{this};
  dgk::Inject<mu::project::IProjectSession> projectSession{this};
  dgk::Inject<ISegmentRegistry> segmentRegistry{this};
  dgk::Inject<IOrchestrionSequencerConfiguration> sequencerConfig{this};
  dgk::Inject<ITempoMultiplier> tempoMultiplier{this};

public:
  ~Orchestrion();
  void init();

  /** What the sequencer plays on (see ../threading.md); from init() on. */
  PlayThread &GetPlayThread() { return *m_playThread; }
  /** On the play thread: the sequencer, none if there is none. */
  OrchestrionSequencer *PlayThreadSequencer() const
  {
    return m_playThreadSequencer.get();
  }

private:
  IOrchestrionSequencerPtr sequencer() override;
  muse::async::Notification sequencerChanged() const override;
  IModifiableItemRegistryPtr modifiableItemRegistry() const override;
  IOrchestrionPlayerPtr player() override;
  PlayMode playMode() const override;
  void setPlayMode(PlayMode mode) override;
  muse::async::Notification playModeChanged() const override;

  void setSequencer(IOrchestrionSequencerPtr sequencer);
  /**
   * Builds the sequencer for the current notation — none if there is none —
   * resuming at `resumeTick` if given.
   */
  void rebuildSequencer(std::optional<int> resumeTick = std::nullopt);
  /** Where the sequencer is to resume after a rebuild: its next chord. */
  std::optional<int> resumeTick() const;

private:
  /** What the sequencer and its players play on (see ../threading.md). */
  std::shared_ptr<PlayThread> m_playThread;
  /** The sequencer's proxy, the main thread's way to it. */
  IOrchestrionSequencerPtr m_sequencer;
  /**
   * The audio engine's and the input devices' threads ask for the sequencer
   * too (sequencer()), while the main thread replaces it.
   */
  mutable std::mutex m_sequencerMutex;
  IModifiableItemRegistryPtr m_modifiableItemRegistry;
  std::shared_ptr<AutomaticOrchestrionPlayer> m_autoPlayer;
  /** Created and destroyed on the play thread, where it lives. */
  std::unique_ptr<FollowPlayer> m_followPlayer;
  /** The play thread's (see PlayThreadSequencer). */
  std::shared_ptr<OrchestrionSequencer> m_playThreadSequencer;
  muse::async::Notification m_sequencerChanged;
  // The master score whose unroll decision was already taken: the choice is
  // made once per loaded score (mid-session unrolling would pull engraved
  // items out from under the review marks), and re-fires of the handler
  // must not revisit it.
  const mu::engraving::MasterScore *m_unrollDecided = nullptr;
  PlayMode m_playMode = PlayMode::replayPerformance;
  // Whether the sequencer was built with the ornaments written out (the
  // manual mode): switching that on or off means rebuilding it.
  bool m_ornamentsWrittenOut = false;
  muse::async::Notification m_playModeChanged;
};
} // namespace dgk