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

#include "DemoCursor.h"
#include "DemoKeys.h"
#include "ExternalDevices/IMidiDeviceService.h"
#include "ExternalDevices/IVirtualMidiKeyboard.h"
#include "OrchestrionCommon/OrchestrionIoc.h"
#include "OrchestrionSequencer/IOrchestrion.h"
#include "OrchestrionSequencer/IStaffModes.h"
#include "OrchestrionShell/IRollsLibrary.h"
#include "OrchestrionShell/ITutorials.h"
#include "OrchestrionSynthesis/IOutputLatency.h"

#include <actions/iactionsdispatcher.h>
#include <async/asyncable.h>
#include <global/iglobalconfiguration.h>
#include <project/iprojectsession.h>
#include <rcommand/commandable.h>
#include <rcommand/icommanddispatcher.h>
#include <rcommand/imodulecommandsregister.h>
#include <rcommand/imodulecommandsstate.h>
#include <ui/imainwindow.h>

#include <functional>

namespace dgk
{
/**
 * Orchestrion's commands: the ones that carry its keyboard shortcuts, and the
 * ones scripts (testflow) drive it with.
 *
 * MuseScore's shortcuts (v2) only trigger commands, and Orchestrion's
 * handlers are still actions: most of these commands dispatch the action of
 * the same name. A command whose handler moves off actions just changes its
 * registration in OrchestrionCommands.
 */
class OrchestrionCommandsRegister
    : public muse::rcommand::IModuleCommandsRegister
{
public:
  std::string moduleName() const override;
  const std::vector<muse::rcommand::Command> &commandList() const override;
  const std::vector<muse::rcommand::CommandInfo> &
  commandInfoList() const override;
};

/**
 * The state (always enabled, like the actions behind them) and the handlers
 * of the commands of OrchestrionCommandsRegister.
 */
class OrchestrionCommands : public muse::rcommand::IModuleCommandsState,
                            public muse::rcommand::Commandable,
                            public muse::async::Asyncable,
                            public dgk::Injectable
{
  dgk::Inject<muse::rcommand::ICommandDispatcher> commandDispatcher{this};
  dgk::Inject<muse::actions::IActionsDispatcher> actionsDispatcher{this};
  dgk::Inject<muse::IGlobalConfiguration> globalConfiguration{this};
  dgk::Inject<mu::project::IProjectSession> projectSession{this};
  dgk::Inject<muse::ui::IMainWindow> mainWindow{this};
  dgk::Inject<IOrchestrion> orchestrion{this};
  dgk::Inject<IStaffModes> staffModes{this};
  dgk::Inject<IVirtualMidiKeyboard> virtualMidiKeyboard{this};
  dgk::Inject<IMidiDeviceService> midiDeviceService{this};
  dgk::Inject<ITutorials> tutorials{this};
  dgk::Inject<IOutputLatency> outputLatency{this};
  dgk::Inject<IRollsLibrary> rollsLibrary{this};

public:
  OrchestrionCommands(std::shared_ptr<DemoCursor> demoCursor,
                      std::shared_ptr<DemoKeys> demoKeys);

  /**
   * Registers the handlers; call once the context's dispatchers exist.
   */
  void registerHandlers();

  // IModuleCommandsState
  std::string moduleName() const override;
  void init() override {}
  void deinit() override {}
  muse::rcommand::CommandState
  commandState(const muse::rcommand::Command &) const override;
  muse::async::Channel<muse::rcommand::Command, muse::rcommand::CommandState>
  commandStateChanged() const override;

private:
  using Handler = std::function<muse::Ret(const muse::rcommand::Params &)>;
  using Done = std::function<void(const muse::Ret &)>;
  /** Calls `done` once it's done, which answers the command. */
  using AsyncHandler =
      std::function<void(const muse::rcommand::Params &, Done done)>;

  /**
   * Registers a handler that runs from the Qt event loop, the command being
   * answered once it has. Commands are dispatched while the thread's async
   * queues are being processed, which locks them: a handler that joins a
   * thread sending to the main one (opening a score rebuilds the sequencer)
   * would wait for that thread while the thread waits for the lock.
   */
  void onRequest(const muse::rcommand::Command &command,
                 const Handler &handler);
  void onRequestAsync(const muse::rcommand::Command &command,
                      const AsyncHandler &handler);

  /**
   * command://orchestrion/open-score?path=...: responds once the score is the
   * current one, so that a script needn't wait for it.
   */
  muse::Ret openScore(const muse::rcommand::Params &params);

  void waitUntilStopped(Done done);

  const std::shared_ptr<DemoCursor> m_demoCursor;
  const std::shared_ptr<DemoKeys> m_demoKeys;
  muse::async::Channel<muse::rcommand::Command, muse::rcommand::CommandState>
      m_commandStateChanged;
};
} // namespace dgk
