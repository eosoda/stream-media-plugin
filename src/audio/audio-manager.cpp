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

bool sm_audio_manager_t::render_audio(obs_source_t *video_child, obs_source_t *fading_video_child,
				      float transition_alpha, obs_source_t *browser_child, uint64_t *ts_out,
				      struct obs_source_audio_mix *audio_output, uint32_t mixers, size_t channels,
				      size_t sample_rate)
{
	if (!ts_out || !audio_output) {
		peak_level_.store(0.0f);
		return false;
	}

	const bool has_video_audio = video_child && obs_source_active(video_child) &&
				     !obs_source_audio_pending(video_child) &&
				     obs_source_get_audio_timestamp(video_child) != 0;
	const bool has_fading_audio = fading_video_child && transition_alpha < 1.0f &&
				      obs_source_active(fading_video_child) &&
				      !obs_source_audio_pending(fading_video_child) &&
				      obs_source_get_audio_timestamp(fading_video_child) != 0;
	const bool has_browser_audio = browser_audio_enabled_ && browser_child && obs_source_active(browser_child) &&
				       !obs_source_audio_pending(browser_child) &&
				       obs_source_get_audio_timestamp(browser_child) != 0;

	if (!has_video_audio && !has_fading_audio && !has_browser_audio) {
		// Smooth decay when silent
		peak_level_.store(peak_level_.load() * 0.6f);
		return false;
	}

	const float gain_block = advance_fade_block(AUDIO_OUTPUT_FRAMES, sample_rate);
	const float clamped_alpha = std::clamp(transition_alpha, 0.0f, 1.0f);
	const float active_weight = has_fading_audio ? clamped_alpha : 1.0f;
	const float fading_weight = has_fading_audio ? (1.0f - clamped_alpha) : 0.0f;

	for (size_t mix = 0; mix < MAX_AUDIO_MIXES; ++mix) {
		if ((mixers & (1u << mix)) == 0)
			continue;
		for (size_t ch = 0; ch < channels; ++ch) {
			if (audio_output->output[mix].data[ch])
				std::memset(audio_output->output[mix].data[ch], 0,
					    AUDIO_OUTPUT_FRAMES * sizeof(float));
		}
	}

	uint64_t chosen_ts = 0;
	if (has_video_audio) {
		struct obs_source_audio_mix video_mix {};
		obs_source_get_audio_mix(video_child, &video_mix);
		chosen_ts = obs_source_get_audio_timestamp(video_child);
		const float mul = active_weight * gain_block;
		for (size_t mix = 0; mix < MAX_AUDIO_MIXES; ++mix) {
			if ((mixers & (1u << mix)) == 0)
				continue;
			for (size_t ch = 0; ch < channels; ++ch) {
				float *dst = audio_output->output[mix].data[ch];
				const float *src = video_mix.output[mix].data[ch];
				if (!dst || !src)
					continue;
				for (size_t frame = 0; frame < AUDIO_OUTPUT_FRAMES; ++frame)
					dst[frame] += src[frame] * mul;
			}
		}
	}

	if (has_fading_audio) {
		struct obs_source_audio_mix fade_mix {};
		obs_source_get_audio_mix(fading_video_child, &fade_mix);
		if (chosen_ts == 0)
			chosen_ts = obs_source_get_audio_timestamp(fading_video_child);
		for (size_t mix = 0; mix < MAX_AUDIO_MIXES; ++mix) {
			if ((mixers & (1u << mix)) == 0)
				continue;
			for (size_t ch = 0; ch < channels; ++ch) {
				float *dst = audio_output->output[mix].data[ch];
				const float *src = fade_mix.output[mix].data[ch];
				if (!dst || !src)
					continue;
				for (size_t frame = 0; frame < AUDIO_OUTPUT_FRAMES; ++frame)
					dst[frame] += src[frame] * fading_weight;
			}
		}
	}

	if (has_browser_audio) {
		struct obs_source_audio_mix browser_mix {};
		obs_source_get_audio_mix(browser_child, &browser_mix);
		if (chosen_ts == 0)
			chosen_ts = obs_source_get_audio_timestamp(browser_child);
		for (size_t mix = 0; mix < MAX_AUDIO_MIXES; ++mix) {
			if ((mixers & (1u << mix)) == 0)
				continue;
			for (size_t ch = 0; ch < channels; ++ch) {
				float *dst = audio_output->output[mix].data[ch];
				const float *src = browser_mix.output[mix].data[ch];
				if (!dst || !src)
					continue;
				for (size_t frame = 0; frame < AUDIO_OUTPUT_FRAMES; ++frame)
					dst[frame] += src[frame];
			}
		}
	}

	if (chosen_ts == 0)
		return false;

	*ts_out = chosen_ts;

	// Measure rendered peak across active mix/channels for VU Meter
	float frame_peak = 0.0f;
	for (size_t mix = 0; mix < MAX_AUDIO_MIXES; ++mix) {
		if ((mixers & (1u << mix)) == 0)
			continue;
		for (size_t ch = 0; ch < channels; ++ch) {
			const float *dst = audio_output->output[mix].data[ch];
			if (dst)
				frame_peak = std::max(frame_peak, sm_audio_compute_peak(dst, AUDIO_OUTPUT_FRAMES));
		}
		break;
	}
	record_peak(frame_peak);

	// In Monitor-Only mode, libobs routes child audio to the Monitoring Device;
	// suppress output to stream/recording mixers here.
	if (monitoring_mode() == sm_audio_monitoring_t::SM_AUDIO_MONITOR_ONLY) {
		for (size_t mix = 0; mix < MAX_AUDIO_MIXES; ++mix) {
			if ((mixers & (1u << mix)) == 0)
				continue;
			for (size_t ch = 0; ch < channels; ++ch) {
				if (audio_output->output[mix].data[ch])
					std::memset(audio_output->output[mix].data[ch], 0,
						    AUDIO_OUTPUT_FRAMES * sizeof(float));
			}
		}
		return false;
	}

	return true;
}

#endif

} // namespace sm
