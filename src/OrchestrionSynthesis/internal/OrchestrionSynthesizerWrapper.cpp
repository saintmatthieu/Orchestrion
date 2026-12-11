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
#include "OrchestrionSynthesizerWrapper.h"
#include "OrchestrionCommon/LatencyTrace.h"
#include "OrchestrionCommon/OfflineRendering.h"

#include <log.h>

#include <algorithm>
#ifdef _WIN32
#include <malloc.h> // alloca
#else
#include <alloca.h>
#endif

namespace dgk
{
namespace
{
bool noteoffsAreBeforeNoteons(const NoteEvents &notes)
{
  const auto firstNoteOff =
      std::find_if(notes.begin(), notes.end(), [](const auto &evt)
                   { return evt.type == NoteEventType::noteOff; });
  const auto firstNoteOn =
      std::find_if(notes.begin(), notes.end(), [](const auto &evt)
                   { return evt.type == NoteEventType::noteOn; });
  return firstNoteOff == notes.end() || firstNoteOff < firstNoteOn;
}
} // namespace

OrchestrionSynthesizerWrapper::OrchestrionSynthesizerWrapper(
    SynthFactory factory, muse::audio::AudioInputParams params)
    : m_params{std::move(params)}, m_synthFactory{std::move(factory)},
      m_events{synthesizerFeed() ? synthesizerFeed()->connect() : nullptr}
{
}

void OrchestrionSynthesizerWrapper::processEvent(const EventVariant &event)
{
  if (!m_synthesizer)
    return;
  if (std::holds_alternative<NoteEvents>(event))
  {
    static bool firstNoteLogged = false;
    if (!firstNoteLogged)
    {
      firstNoteLogged = true;
      LOGI() << "First note event received by the Orchestrion synthesizer";
    }
    const NoteEvents &notes = std::get<NoteEvents>(event);
    IF_ASSERT_FAILED(noteoffsAreBeforeNoteons(notes)) { return; }
    const int noteonOffset =
        std::find_if(notes.begin(), notes.end(), [](const auto &evt)
                     { return evt.type == NoteEventType::noteOn; }) -
        notes.begin();
    sendNoteoffs(notes.data(), noteonOffset);
    sendNoteons(notes.data() + noteonOffset, notes.size() - noteonOffset);
    if (LatencyTrace *const trace = LatencyTrace::instance())
    {
      const auto now = LatencyTrace::now();
      for (const NoteEvent &note : notes)
        trace->stamp(note.traceId, LatencyTrace::received, now);
    }
  }
  else if (std::holds_alternative<PedalEvent>(event))
  {
    const auto &pedalEvent = std::get<PedalEvent>(event);
    m_synthesizer->onPedal(pedalEvent.on);
  }
  else if (std::holds_alternative<AllNotesOffEvent>(event))
    // A jump
    m_synthesizer->allNotesOff();
}

void OrchestrionSynthesizerWrapper::sendNoteoffs(const NoteEvent *noteoffs,
                                                 size_t numNoteoffs)
{
  if (numNoteoffs == 0)
    return;
  TrackIndex *const channels =
      (TrackIndex *)alloca(numNoteoffs * sizeof(TrackIndex));
  int *const pitches = (int *)alloca(numNoteoffs * sizeof(int));
  for (auto i = 0u; i < numNoteoffs; ++i)
  {
    channels[i] = noteoffs[i].track.track();
    pitches[i] = noteoffs[i].pitch;
  }
  m_synthesizer->onNoteOffs(numNoteoffs, channels, pitches);
}

void OrchestrionSynthesizerWrapper::sendNoteons(const NoteEvent *noteons,
                                                size_t numNoteons)
{
  if (numNoteons == 0)
    return;
  TrackIndex *const channels =
      (TrackIndex *)alloca(numNoteons * sizeof(TrackIndex));
  int *const pitches = (int *)alloca(numNoteons * sizeof(int));
  float *const velocities = (float *)alloca(numNoteons * sizeof(float));
  for (auto i = 0u; i < numNoteons; ++i)
  {
    channels[i] = noteons[i].track.track();
    pitches[i] = noteons[i].pitch;
    velocities[i] = noteons[i].velocity;
  }
  m_synthesizer->onNoteOns(numNoteons, channels, pitches, velocities);
}

muse::audio::samples_t
OrchestrionSynthesizerWrapper::process(float *buffer,
                                       muse::audio::samples_t samplesPerChannel)
{
  // Not read for a long while, events were dropped
  if (m_events && m_events->skipIfOverflowed() && m_synthesizer)
    m_synthesizer->allNotesOff();
  if (!m_synthesizer)
  {
    if (m_events)
      while (m_events->front())
        m_events->pop();
    return 0;
  }
  static bool renderingLogged = false;
  if (!renderingLogged)
  {
    renderingLogged = true;
    LOGI() << "The audio engine is rendering the Orchestrion synthesizer";
  }

  // Where the block lies: rendering offline, on the main thread's clock.
  using Clock = AudioBlockClock::Clock;
  const Clock::time_point now =
      offlineRendering.audioPath.empty()
          ? Clock::now()
          : Clock::time_point{Clock::duration{offlineRendering.blockStart}};
  const double sampleRate = m_outputSpec.sampleRate;
  const Clock::time_point blockStart =
      m_clock.Begin(now, samplesPerChannel, sampleRate);
  const Clock::duration delay = m_clock.Delay();

  // The block rendered up to each event, which is then taken: what the
  // sequencer sent since the last block, at its start; or, if it was due at
  // a time, at the frame it is due, `delay` later (one due after this block
  // waits, and so does what was sent after it).
  constexpr auto channels = IOrchestrionSynthesizer::numChannels;
  muse::audio::samples_t rendered = 0;
  bool produced = false;
  const auto renderUpTo = [&](muse::audio::samples_t frame)
  {
    if (frame <= rendered)
      return;
    float *const at = buffer + rendered * channels;
    const auto count = frame - rendered;
    const auto done = m_synthesizer->process(at, count);
    if (done < count)
      std::fill(at + done * channels, at + count * channels, 0.f);
    produced |= done > 0;
    rendered = frame;
  };
  while (const TimedEvent *const next = m_events ? m_events->front() : nullptr)
  {
    muse::audio::samples_t frame = rendered;
    if (next->when)
    {
      const double offset =
          std::chrono::duration<double>(*next->when + delay - blockStart)
              .count() *
          sampleRate;
      if (offset >= samplesPerChannel)
        break;
      frame = std::max(rendered, static_cast<muse::audio::samples_t>(
                                     std::max(0.0, std::floor(offset))));
    }
    renderUpTo(frame);
    processEvent(next->event);
    m_events->pop();
  }
  renderUpTo(samplesPerChannel);
  return produced ? samplesPerChannel : 0;
}

std::string OrchestrionSynthesizerWrapper::name() const
{
  return "Orchestrion";
}

muse::audio::AudioSourceType OrchestrionSynthesizerWrapper::type() const
{
  return m_params.type();
}

bool OrchestrionSynthesizerWrapper::isValid() const { return true; }

void OrchestrionSynthesizerWrapper::setMode(const muse::audio::ProcessMode mode)
{
  // Orchestrion's synthesizers sound on gestures, whatever the engine's
  // playback state; the mode is only remembered.
  m_mode = mode;
}

muse::audio::ProcessMode OrchestrionSynthesizerWrapper::mode() const
{
  return m_mode;
}

void OrchestrionSynthesizerWrapper::setOutputSpec(
    const muse::audio::OutputSpec &spec)
{
  if (!spec.isValid() || spec == m_outputSpec)
    return;
  const bool sampleRateChanged = spec.sampleRate != m_outputSpec.sampleRate;
  m_outputSpec = spec;
  if (!m_synthesizer || sampleRateChanged)
  {
    m_synthesizer = m_synthFactory(spec);
    LOGI() << "Orchestrion synthesizer "
           << (m_synthesizer ? "created" : "not available") << " (sample rate "
           << spec.sampleRate << ")";
  }
}

void OrchestrionSynthesizerWrapper::setup(const muse::mpe::PlaybackData &)
{
  // The events come from Orchestrion's sequencer, not from the score's
  // playback data.
}

const muse::mpe::PlaybackData &
OrchestrionSynthesizerWrapper::playbackData() const
{
  static muse::mpe::PlaybackData data;
  return data;
}

const muse::audio::AudioInputParams &
OrchestrionSynthesizerWrapper::params() const
{
  return m_params;
}

muse::async::Channel<muse::audio::AudioInputParams>
OrchestrionSynthesizerWrapper::paramsChanged() const
{
  return m_paramsChanged;
}

muse::audio::TimePosition
OrchestrionSynthesizerWrapper::playbackPosition() const
{
  return m_playbackPosition;
}

void OrchestrionSynthesizerWrapper::setPlaybackPosition(
    const muse::audio::TimePosition &position)
{
  m_playbackPosition = position;
}

void OrchestrionSynthesizerWrapper::prepareToPlay() {}

bool OrchestrionSynthesizerWrapper::readyToPlay() const { return true; }

muse::async::Notification
OrchestrionSynthesizerWrapper::readyToPlayChanged() const
{
  return m_readyToPlayChanged;
}

void OrchestrionSynthesizerWrapper::flushSound()
{
  if (m_synthesizer)
    m_synthesizer->allNotesOff();
}

bool OrchestrionSynthesizerWrapper::hasPendingChunks() const { return false; }

void OrchestrionSynthesizerWrapper::processInput() {}

muse::audio::InputProcessingProgress
OrchestrionSynthesizerWrapper::inputProcessingProgress() const
{
  return {};
}

void OrchestrionSynthesizerWrapper::clearCache() {}
} // namespace dgk
