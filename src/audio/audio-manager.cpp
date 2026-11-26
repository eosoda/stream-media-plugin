/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "audio/audio-manager.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <media-io/audio-io.h>
#endif

namespace sm {

float sm_audio_volume_percent_to_linear(double volume_percent)
{
	return static_cast<float>(sm_clamp_volume_percent(volume_percent) / 100.0);
}

bool sm_audio_should_mute_browser(bool browser_audio_enabled)
{
	return !browser_audio_enabled;
}

float sm_audio_evaluate_fade_gain(int elapsed_ms, int duration_ms, bool fade_in)
{
	if (duration_ms <= 0)
		return fade_in ? 1.0f : 0.0f;
	const float t = std::clamp(static_cast<float>(elapsed_ms) / static_cast<float>(duration_ms), 0.0f, 1.0f);
	return fade_in ? t : (1.0f - t);
}

float sm_audio_compute_peak(const float *samples, size_t count)
{
	if (!samples || count == 0)
		return 0.0f;
	float peak = 0.0f;
	for (size_t i = 0; i < count; ++i) {
		const float mag = std::fabs(samples[i]);
		if (mag > peak)
			peak = mag;
	}
	return std::clamp(peak, 0.0f, 1.0f);
}

float sm_audio_linear_to_vu_meter(float linear_peak)
{
	if (linear_peak <= 0.001f)
		return 0.0f;
	const float clamped = std::clamp(linear_peak, 0.001f, 1.0f);
	const float db = 20.0f * std::log10(clamped);
	return std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
}

void sm_audio_manager_t::set_video_volume_percent(double volume_percent)
{
	video_volume_percent_ = sm_clamp_volume_percent(volume_percent);
}

void sm_audio_manager_t::set_browser_audio_enabled(bool enabled)
{
	browser_audio_enabled_ = enabled;
}

void sm_audio_manager_t::set_monitoring_mode(sm_audio_monitoring_t mode)
{
	monitoring_mode_.store(static_cast<int>(mode));
}

sm_audio_monitoring_t sm_audio_manager_t::monitoring_mode() const
{
	return sm_audio_monitoring_from_int(monitoring_mode_.load());
}

void sm_audio_manager_t::begin_fade_in(int duration_ms)
{
	std::lock_guard<std::mutex> lock(fade_mutex_);
	if (duration_ms <= 0) {
		fade_active_ = false;
		fade_in_ = true;
		current_fade_gain_ = 1.0f;
		return;
	}
	fade_active_ = true;
	fade_in_ = true;
	fade_elapsed_ms_ = 0.0;
	fade_duration_ms_ = static_cast<double>(duration_ms);
	current_fade_gain_ = 0.0f;
}

void sm_audio_manager_t::begin_fade_out(int duration_ms)
{
	std::lock_guard<std::mutex> lock(fade_mutex_);
	if (duration_ms <= 0) {
		fade_active_ = false;
		fade_in_ = false;
		current_fade_gain_ = 0.0f;
		return;
	}
	fade_active_ = true;
	fade_in_ = false;
	fade_elapsed_ms_ = 0.0;
	fade_duration_ms_ = static_cast<double>(duration_ms);
	current_fade_gain_ = 1.0f;
}

float sm_audio_manager_t::advance_fade_block(size_t frames, size_t sample_rate)
{
	std::lock_guard<std::mutex> lock(fade_mutex_);
	if (!fade_active_)
		return current_fade_gain_;

	const double rate = sample_rate > 0 ? static_cast<double>(sample_rate) : 48000.0;
	const double block_ms = (static_cast<double>(frames) * 1000.0) / rate;
	fade_elapsed_ms_ += block_ms;

	current_fade_gain_ = sm_audio_evaluate_fade_gain(static_cast<int>(fade_elapsed_ms_),
							 static_cast<int>(fade_duration_ms_), fade_in_);
	if (fade_elapsed_ms_ >= fade_duration_ms_) {
		fade_active_ = false;
		current_fade_gain_ = fade_in_ ? 1.0f : 0.0f;
	}
	return current_fade_gain_;
}

float sm_audio_manager_t::fade_gain() const
{
	std::lock_guard<std::mutex> lock(fade_mutex_);
	return current_fade_gain_;
}

void sm_audio_manager_t::reset_peak()
{
	peak_level_.store(0.0f);
}

void sm_audio_manager_t::record_peak(float linear_peak)
{
	const float clamped = std::clamp(linear_peak, 0.0f, 1.0f);
	float prev = peak_level_.load(std::memory_order_relaxed);
	while (clamped > prev &&
	       !peak_level_.compare_exchange_weak(prev, clamped, std::memory_order_relaxed)) {
	}
}

float sm_audio_manager_t::current_peak_level() const
{
	return peak_level_.load(std::memory_order_relaxed);
}

float sm_audio_manager_t::consume_peak_level()
{
	return peak_level_.exchange(0.0f, std::memory_order_relaxed);
}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)

void sm_audio_manager_t::sync_sources(obs_source_t *video_child, obs_source_t *fading_child,
				      obs_source_t *browser_child) const
{
	const float vol = sm_audio_volume_percent_to_linear(video_volume_percent_);
	if (video_child) {
		obs_source_set_volume(video_child, vol);
		obs_source_set_monitoring_type(video_child, OBS_MONITORING_TYPE_NONE);
	}
	if (fading_child) {
		obs_source_set_volume(fading_child, vol);
		obs_source_set_monitoring_type(fading_child, OBS_MONITORING_TYPE_NONE);
	}
	if (browser_child) {
		obs_source_set_muted(browser_child, sm_audio_should_mute_browser(browser_audio_enabled_));
		obs_source_set_monitoring_type(browser_child, OBS_MONITORING_TYPE_NONE);
	}
}

#endif

} // namespace sm
