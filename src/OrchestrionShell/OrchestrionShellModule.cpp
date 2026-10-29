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
#include "OrchestrionShellModule.h"
#include "OrchestrionCommon/OrchestrionIoc.h"
#include "interactive/iinteractiveuriregister.h"
#include "internal/ControllerMenuManager.h"
#include "internal/DemoCursor.h"
#include "internal/DemoKeys.h"
#include "internal/OpenRequests.h"
#include "internal/OrchestrionActionController.h"
#include "internal/OrchestrionCommands.h"
#include "internal/OrchestrionEventProcessor.h"
#include "internal/OrchestrionShortcutsResolver.h"
#include "internal/OrchestrionStartupScenario.h"
#include "internal/OrchestrionUiActions.h"
#include "internal/OrchestrionUiContextResolver.h"
#include "internal/PlaybackDeviceMenuManager.h"
#include "internal/RollsLibrary.h"
#include "internal/SleepInhibitor.h"
#include "internal/SynthesizerMenuManager.h"
#include "internal/Tutorials.h"
#include "modularity/ioc.h"
#include "rcommand/icommandsregister.h"
#include "rcommand/icommandsstate.h"
#include "ui/iuiactionsregister.h"
#include "view/GradingModel.h"
#include "view/KeyboardNavigationModel.h"
#ifdef Q_OS_MAC
#include "view/MacOSWindowChrome.h"
#endif
#include "view/MidiKeyboardIconModel.h"
#include "view/NotationPaintViewLoaderModel.h"
#include "view/OrchestrionTheme.h"
#include "view/PedalIndicatorModel.h"
#include "view/PlaybackButtonModel.h"
#include "view/TempoModel.h"
#include "view/ScoreAttributionModel.h"
#include "view/ScoreHeadingModel.h"
#include "view/ScoreShelfHintModel.h"
#include "view/ScoreShelfModel.h"
#include "view/ScoreRecordingsModel.h"
#include "view/TutorialOfferModel.h"
#include "view/VirtualKeyboardModel.h"

#include <QQmlEngine>

namespace dgk
{
OrchestrionShellModule::OrchestrionShellModule()
    : m_midiControllerMenuManager{std::make_shared<ControllerMenuManager>()},
      m_midiSynthesizerMenuManager{std::make_shared<SynthesizerMenuManager>()},
      m_playbackDeviceMenuManager{
          std::make_shared<PlaybackDeviceMenuManager>()},
      m_orchestrionEventProcessor{
          std::make_shared<OrchestrionEventProcessor>()},
      m_orchestrionUiActions{std::make_shared<OrchestrionUiActions>(
          m_midiControllerMenuManager, m_midiSynthesizerMenuManager,
          m_playbackDeviceMenuManager)},
      m_orchestrionActionController{
          std::make_shared<OrchestrionActionController>()},
      m_orchestrionStartupScenario{
          std::make_shared<OrchestrionStartupScenario>()},
      m_demoCursor{std::make_shared<DemoCursor>()},
      m_demoKeys{std::make_shared<DemoKeys>()},
      m_tutorials{std::make_shared<Tutorials>(m_demoCursor, m_demoKeys)},
      m_orchestrionCommands{
          std::make_shared<OrchestrionCommands>(m_demoCursor, m_demoKeys)},
      m_sleepInhibitor{std::make_shared<SleepInhibitor>()},
      m_rollsLibrary{std::make_shared<RollsLibrary>()}
{
}

std::string OrchestrionShellModule::moduleName() const
{
  return "OrchestrionShell";
}

void OrchestrionShellModule::registerExports()
{
  globalIoc()->registerExport<IOrchestrionUiActions>(moduleName(),
                                                     m_orchestrionUiActions);
  globalIoc()->registerExport<IOrchestrionStartupScenario>(
      moduleName(), m_orchestrionStartupScenario);
  globalIoc()->registerExport<IRollsLibrary>(moduleName(), m_rollsLibrary);
  globalIoc()->registerExport<IOpenRequests>(moduleName(),
                                             std::make_shared<OpenRequests>());
  globalIoc()->registerExport<ITutorials>(moduleName(), m_tutorials);
}

void OrchestrionShellModule::registerUiTypes()
{
  qmlRegisterType<NotationPaintViewLoaderModel>(
      "Orchestrion.OrchestrionShell", 1, 0, "NotationPaintViewLoaderModel");
  qmlRegisterType<ScoreHeadingModel>("Orchestrion.OrchestrionShell", 1, 0,
                                     "ScoreHeadingModel");
  qmlRegisterType<PlaybackButtonModel>("Orchestrion.OrchestrionShell", 1, 0,
                                       "PlaybackButtonModel");
  qmlRegisterType<TempoModel>("Orchestrion.OrchestrionShell", 1, 0,
                              "TempoModel");
  qmlRegisterType<GradingModel>("Orchestrion.OrchestrionShell", 1, 0,
                                "GradingModel");
  qmlRegisterType<MidiKeyboardIconModel>("Orchestrion.OrchestrionShell", 1, 0,
                                         "MidiKeyboardIconModel");
  qmlRegisterType<VirtualKeyboardModel>("Orchestrion.OrchestrionShell", 1, 0,
                                        "VirtualKeyboardModel");
  qmlRegisterType<PedalIndicatorModel>("Orchestrion.OrchestrionShell", 1, 0,
                                       "PedalIndicatorModel");
  qmlRegisterType<ScoreAttributionModel>("Orchestrion.OrchestrionShell", 1, 0,
                                         "ScoreAttributionModel");
  qmlRegisterType<ScoreShelfModel>("Orchestrion.OrchestrionShell", 1, 0,
                                   "ScoreShelfModel");
  // The one demo cursor, which DemoCursorOverlay.qml draws
  qmlRegisterSingletonInstance("Orchestrion.OrchestrionShell", 1, 0,
                               "DemoCursor", m_demoCursor.get());
  // The demo's number keys and caption, which DemoKeysOverlay.qml draws
  qmlRegisterSingletonInstance("Orchestrion.OrchestrionShell", 1, 0, "DemoKeys",
                               m_demoKeys.get());
  qmlRegisterSingletonInstance("Orchestrion.OrchestrionShell", 1, 0,
                               "Tutorials", m_tutorials.get());
  qmlRegisterType<KeyboardNavigationModel>("Orchestrion.OrchestrionShell", 1, 0,
                                           "KeyboardNavigationModel");
  qmlRegisterType<TutorialOfferModel>("Orchestrion.OrchestrionShell", 1, 0,
                                      "TutorialOfferModel");
  qmlRegisterType<ScoreRecordingsModel>("Orchestrion.OrchestrionShell", 1, 0,
                                        "ScoreRecordingsModel");
  qmlRegisterType<ScoreShelfHintModel>("Orchestrion.OrchestrionShell", 1, 0,
                                       "ScoreShelfHintModel");
  // The palette, which the `Theme` QML singleton forwards to. A singleton
  // rather than a type: every binding on it has to see the same instance so
  // that one theme switch re-evaluates them all.
  qmlRegisterSingletonType<OrchestrionTheme>(
      "Orchestrion.OrchestrionShell", 1, 0, "OrchestrionTheme",
      [](QQmlEngine *, QJSEngine *) -> QObject *
      { return new OrchestrionTheme(); });
#ifdef Q_OS_MAC
  qmlRegisterType<MacOSWindowChrome>("Orchestrion.OrchestrionShell", 1, 0,
                                     "MacOSWindowChrome");
#endif
}

void OrchestrionShellModule::resolveImports()
{
  // MuseScore's standard dialogs (question, info, warning, error) are replaced
  // with Orchestrion's, which draw their own title bar on Windows and Linux
  // (see OrchestrionStandardDialog.qml). Unregistered first: the register
  // asserts on a duplicate.
  auto ir = globalIoc()->resolve<muse::interactive::IInteractiveUriRegister>(
      moduleName());
  if (ir)
  {
    const muse::Uri uri("muse://interactive/standard");
    ir->unregisterUri(uri);
    ir->registerQmlUri(uri, "Orchestrion", "OrchestrionStandardDialog");
    // Which of the session's takes to keep (see TakeRecorder).
    ir->registerQmlUri(muse::Uri("orchestrion://takes/keep"), "Orchestrion",
                       "TakesDialog");
  }

  // The commands that carry Orchestrion's keyboard shortcuts.
  if (auto cr =
          globalIoc()->resolve<muse::rcommand::ICommandsRegister>(moduleName()))
    cr->reg(std::make_shared<OrchestrionCommandsRegister>());
}

muse::modularity::IContextSetup *OrchestrionShellModule::newContext(
    const muse::modularity::ContextPtr &ctx) const
{
  ModuleContextSetup::Hooks hooks;
  hooks.registerExports = [this] { onContextRegisterExports(); };
  hooks.resolveImports = [this] { onContextResolveImports(); };
  hooks.onPreInit = [this](const muse::IApplication::RunMode &mode)
  { onContextPreInit(mode); };
  hooks.onInit = [this](const muse::IApplication::RunMode &mode)
  { onContextInit(mode); };
  return new ModuleContextSetup(ctx, std::move(hooks));
}

void OrchestrionShellModule::onContextRegisterExports() const
{
  // Which of the commands bound to the same keys a key press runs (MuseScore's
  // shortcuts controller otherwise takes the first enabled one).
  muse::modularity::ioc(iocContext())
      ->registerExport<muse::shortcuts::IShortcutsResolver>(
          moduleName(), std::make_shared<OrchestrionShortcutsResolver>());
  // Which UI actions (the menus' items) are enabled
  muse::modularity::ioc(iocContext())
      ->registerExport<muse::ui::IUiContextResolver>(
          moduleName(), std::make_shared<OrchestrionUiContextResolver>());
}

void OrchestrionShellModule::onContextResolveImports() const
{
  // The UI actions register is context-scoped.
  auto ar = muse::modularity::ioc(iocContext())
                ->resolve<muse::ui::IUiActionsRegister>(moduleName());
  if (ar)
    ar->reg(m_orchestrionUiActions);
  // So are the commands' states.
  auto cs = muse::modularity::ioc(iocContext())
                ->resolve<muse::rcommand::ICommandsState>(moduleName());
  if (cs)
    cs->reg(m_orchestrionCommands);
}

void OrchestrionShellModule::onContextPreInit(
    const muse::IApplication::RunMode &) const
{
  m_orchestrionActionController->preInit();
}

void OrchestrionShellModule::onContextInit(
    const muse::IApplication::RunMode &mode) const
{
  if (mode == muse::IApplication::RunMode::AudioPluginRegistration)
    return;
  m_orchestrionEventProcessor->init();
  m_orchestrionUiActions->init();
  m_orchestrionActionController->init();
  m_orchestrionStartupScenario->init();
  m_orchestrionCommands->registerHandlers();
  m_demoKeys->init();
  m_sleepInhibitor->init();
}
} // namespace dgk
