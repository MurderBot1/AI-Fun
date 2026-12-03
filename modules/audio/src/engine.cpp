#ifndef NOMINMAX
#define NOMINMAX // keep windows.h from defining min/max macros
#endif
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

#include "audio/engine.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace audio {

struct Engine::Impl {
    ma_engine engine{};
    ma_waveform waveform{};
    ma_sound toneSound{};
    bool engineReady = false;
    bool toneReady = false;
    bool toneOn = false;
    std::vector<float> chimePcm; // interleaved, engine channel count
    ma_audio_buffer chimeBuffer{};
    ma_sound chimeSound{};
    bool chimeReady = false;
    float volume = 1.0f;
};

Engine::Engine() : m_impl(std::make_unique<Impl>()) {
    if (ma_engine_init(nullptr, &m_impl->engine) != MA_SUCCESS)
        return;
    m_impl->engineReady = true;

    ma_waveform_config cfg = ma_waveform_config_init(
        ma_format_f32, ma_engine_get_channels(&m_impl->engine),
        ma_engine_get_sample_rate(&m_impl->engine), ma_waveform_type_sine, 0.2, 440.0);
    if (ma_waveform_init(&cfg, &m_impl->waveform) != MA_SUCCESS)
        return;
    if (ma_sound_init_from_data_source(&m_impl->engine, &m_impl->waveform, 0, nullptr,
                                       &m_impl->toneSound) == MA_SUCCESS)
        m_impl->toneReady = true;

    // Two decaying sine notes (E6 then A6), synthesised once.
    const ma_uint32 channels = ma_engine_get_channels(&m_impl->engine);
    const ma_uint32 rate = ma_engine_get_sample_rate(&m_impl->engine);
    const ma_uint32 frames = rate * 6 / 10;
    m_impl->chimePcm.assign(static_cast<size_t>(frames) * channels, 0.0f);
    for (ma_uint32 i = 0; i < frames; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(rate);
        float v = 0.0f;
        for (int note = 0; note < 2; ++note) {
            const float start = note * 0.12f, hz = note == 0 ? 1318.5f : 1760.0f;
            if (t >= start) {
                const float age = t - start;
                v += std::sin(6.2831853f * hz * age) * std::exp(-age * 9.0f);
            }
        }
        const float attack = std::min(1.0f, static_cast<float>(i) / (rate * 0.003f));
        for (ma_uint32 c = 0; c < channels; ++c)
            m_impl->chimePcm[static_cast<size_t>(i) * channels + c] = 0.25f * v * attack;
    }
    ma_audio_buffer_config bcfg = ma_audio_buffer_config_init(ma_format_f32, channels, frames,
                                                              m_impl->chimePcm.data(), nullptr);
    if (ma_audio_buffer_init(&bcfg, &m_impl->chimeBuffer) != MA_SUCCESS)
        return;
    if (ma_sound_init_from_data_source(&m_impl->engine, &m_impl->chimeBuffer, 0, nullptr,
                                       &m_impl->chimeSound) == MA_SUCCESS)
        m_impl->chimeReady = true;
    else
        ma_audio_buffer_uninit(&m_impl->chimeBuffer);
}

Engine::~Engine() {
    if (m_impl->chimeReady) {
        ma_sound_uninit(&m_impl->chimeSound);
        ma_audio_buffer_uninit(&m_impl->chimeBuffer);
    }
    if (m_impl->toneReady)
        ma_sound_uninit(&m_impl->toneSound);
    if (m_impl->engineReady)
        ma_engine_uninit(&m_impl->engine);
}

bool Engine::ok() const {
    return m_impl->engineReady;
}

void Engine::setMasterVolume(float volume) {
    m_impl->volume = std::min(1.0f, std::max(0.0f, volume));
    if (m_impl->engineReady)
        ma_engine_set_volume(&m_impl->engine, m_impl->volume);
}

float Engine::masterVolume() const {
    return m_impl->volume;
}

bool Engine::playFile(const std::string& path) {
    if (!m_impl->engineReady)
        return false;
    return ma_engine_play_sound(&m_impl->engine, path.c_str(), nullptr) == MA_SUCCESS;
}

void Engine::setTone(bool enabled, float frequencyHz, float amplitude) {
    m_impl->toneOn = enabled;
    if (!m_impl->toneReady)
        return;
    ma_waveform_set_frequency(&m_impl->waveform, std::max(1.0f, frequencyHz));
    ma_waveform_set_amplitude(&m_impl->waveform, std::min(1.0f, std::max(0.0f, amplitude)));
    if (enabled)
        ma_sound_start(&m_impl->toneSound);
    else
        ma_sound_stop(&m_impl->toneSound);
}

bool Engine::playChime() {
    if (!m_impl->chimeReady)
        return false;
    ma_sound_stop(&m_impl->chimeSound);
    ma_sound_seek_to_pcm_frame(&m_impl->chimeSound, 0);
    return ma_sound_start(&m_impl->chimeSound) == MA_SUCCESS;
}

bool Engine::toneEnabled() const {
    return m_impl->toneOn;
}

} // namespace audio
