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
#include "Orchestrion.h"
#include "IChord.h"
#include "OrchestrionCommon/OfflineRendering.h"
#include "OrchestrionPlayerStub.h"
#include "OrchestrionSequencerFactory.h" // NotationProducts
#include "SequencerProxy.h"
#include <async/async.h>
#include <cassert>
#include <climits>
#include <engraving/dom/masterscore.h>
#include <engraving/editing/transaction/undostack.h>
#include <notation/imasternotation.h>

namespace dgk
{
Orchestrion::~Orchestrion()
{
  // Where it lives
  if (m_playThread)
    m_playThread->Wait(
        [this]
        {
          m_followPlayer.reset();
          m_playThreadSequencer.reset();
        });
}

void Orchestrion::init()
{
  // Rendering offline, time is virtual on the main thread only: the play
  // thread is the main thread.
  m_playThread =
      std::make_shared<PlayThread>(!offlineRendering.audioPath.empty());

  // Unrolling repeats only serves the grading visuals (ribbon, beat grid,
  // layout warp), so for now it is not a choice of its own: it follows the
  // grading switch. The setting survives as the place to make it
  // configurable again — drop this sync and give it back its menu item.
  const auto syncUnrollRepeats = [this]
  {
    sequencerConfig()->setUnrollRepeatsEnabled(
        sequencerConfig()->gradingEnabled());
  };
  sequencerConfig()->gradingEnabledChanged().onNotify(this, syncUnrollRepeats);
  syncUnrollRepeats();

  playbackController()->isPlayAllowedChanged().onReceive(
      this, [this](bool) { rebuildSequencer(); });

  // The manual mode writes the ornaments out as gestures of their own, in the
  // sequences the sequencer is built from: switching it on or off rebuilds
  // the sequencer, resuming where the player was.
  sequencerConfig()->ornamentModeChanged().onNotify(
      this,
      [this]
      {
        const bool writtenOut =
            sequencerConfig()->ornamentMode() == OrnamentMode::manual;
        if (writtenOut == m_ornamentsWrittenOut || !m_sequencer)
          return;
        rebuildSequencer(resumeTick());
      });

  // The written-out ornaments are as many notes as fit at the tempo they were
  // written out at. (Played as gestures, they are timed as they are struck.)
  tempoMultiplier()->multiplierChanged().onNotify(
      this,
      [this]
      {
        if (m_ornamentsWrittenOut && m_sequencer)
          rebuildSequencer(resumeTick());
      });
}

std::optional<int> Orchestrion::resumeTick() const
{
  std::optional<int> tick;
  for (const auto &[track, transition] : m_sequencer->GetCurrentTransitions())
    if (const IChord *future = GetFutureChord(transition))
      tick = std::min(tick.value_or(INT_MAX),
                      future->GetBeginTick().withoutRepeats);
  return tick;
}

void Orchestrion::rebuildSequencer(std::optional<int> resumeTick)
{
  const auto masterNotation = projectSession()->masterNotation();
  if (!masterNotation)
  {
    // The score is gone: so are those playing it, whose chords are its.
    m_playThread->Wait(
        [this]
        {
          m_followPlayer.reset();
          m_playThreadSequencer.reset();
        });
    m_autoPlayer.reset();
    setSequencer(nullptr);
    return;
  }

  // Unroll the score's repeats into the score itself, so every pass is
  // its own engraved passage: the deviation ribbon, beat grid and
  // layout warp then carry through repeats without folding passes onto
  // the same bars. Decided once per loaded score, before the sequencer
  // reads it (so switching grading applies at the next loaded score).
  if (mu::engraving::MasterScore *const master = masterNotation->masterScore();
      master && master != m_unrollDecided)
  {
    m_unrollDecided = master;
    if (sequencerConfig()->unrollRepeatsEnabled())
      master->unrollRepeatsInPlace();
  }

  const NotationProducts products =
      OrchestrionSequencerFactory{}.CreateSequencer(*masterNotation,
                                                    *m_playThread);
  m_ornamentsWrittenOut =
      sequencerConfig()->ornamentMode() == OrnamentMode::manual;

  m_modifiableItemRegistry = products.modifiableItemRegistry;
  // It plays on the sequencer and the player it follows: gone before them.
  m_playThread->Wait(
      [this]
      {
        m_followPlayer.reset();
        m_playThreadSequencer.reset();
      });
  IOrchestrionSequencerPtr proxy;
  if (products.sequencer)
  {
    // Before the sequencer is used on the play thread
    proxy = DestroyedOnMainThread(
        new SequencerProxy(products.sequencer, m_playThread));
    m_autoPlayer = std::make_shared<AutomaticOrchestrionPlayer>(
        products.sequencer, m_playThread);
    m_playThread->Wait(
        [this, sequencer = products.sequencer]
        {
          m_followPlayer = std::make_unique<FollowPlayer>(
              *sequencer, *m_autoPlayer, *m_playThread);
          m_playThreadSequencer = sequencer;
        });
  }
  else
    m_autoPlayer.reset();
  if (proxy && resumeTick)
    proxy->GoToTick(*resumeTick, JumpReason::Rewind);
  setSequencer(proxy);

  // Unrolling the repeats is not a modification of the user's score.
  if (const auto notation = projectSession()->masterNotation())
    notation->masterScore()->undoStack()->markClean();
}

void Orchestrion::setSequencer(IOrchestrionSequencerPtr sequencer)
{
  {
    std::scoped_lock lock{m_sequencerMutex};
    if (sequencer == m_sequencer)
      return;
    // The old one is let go of out of the lock (by `sequencer`, swapped).
    std::swap(m_sequencer, sequencer);
  }

  m_sequencerChanged.notify();
}

IOrchestrionSequencerPtr Orchestrion::sequencer()
{
  std::scoped_lock lock{m_sequencerMutex};
  return m_sequencer;
}

muse::async::Notification Orchestrion::sequencerChanged() const
{
  return m_sequencerChanged;
}

IModifiableItemRegistryPtr Orchestrion::modifiableItemRegistry() const
{
  return m_modifiableItemRegistry;
}

IOrchestrionPlayerPtr Orchestrion::player()
{
  if (m_autoPlayer)
    return m_autoPlayer;
  // No player before a score is loaded — normal, the stub covers it. But a
  // live sequencer without its player is a broken invariant (they are
  // created and destroyed together).
  assert(!m_sequencer);
  static const IOrchestrionPlayerPtr stub =
      std::make_shared<OrchestrionPlayerStub>();
  return stub;
}

PlayMode Orchestrion::playMode() const { return m_playMode; }

void Orchestrion::setPlayMode(PlayMode mode)
{
  if (mode == m_playMode)
    return;
  m_playMode = mode;
  m_playModeChanged.notify();
}

muse::async::Notification Orchestrion::playModeChanged() const
{
  return m_playModeChanged;
}
} // namespace dgk