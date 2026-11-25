/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "settings/settings.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <obs.h>
#endif

namespace sm {

float sm_audio_volume_percent_to_linear(double volume_percent);
bool sm_audio_should_mute_browser(bool browser_audio_enabled);
float sm_audio_evaluate_fade_gain(int elapsed_ms, int duration_ms, bool fade_in);
float sm_audio_compute_peak(const float *samples, size_t count);
float sm_audio_linear_to_vu_meter(float linear_peak);

class sm_audio_manager_t {
public:
	sm_audio_manager_t() = default;

	void set_video_volume_percent(double volume_percent);
	double video_volume_percent() const { return video_volume_percent_.load(std::memory_order_relaxed); }

	void set_browser_audio_enabled(bool enabled);
	bool browser_audio_enabled() const { return browser_audio_enabled_.load(std::memory_order_relaxed); }

	void set_monitoring_mode(sm_audio_monitoring_t mode);
	sm_audio_monitoring_t monitoring_mode() const;

	void begin_fade_in(int duration_ms = 150);
	void begin_fade_out(int duration_ms = 150);
	float advance_fade_block(size_t frames, size_t sample_rate);
	float fade_gain() const;
	void reset_peak();
	void record_peak(float linear_peak);
	float current_peak_level() const;
	float consume_peak_level();

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	void sync_sources(obs_source_t *video_child, obs_source_t *fading_child, obs_source_t *browser_child) const;
	bool render_audio(obs_source_t *video_child, obs_source_t *fading_video_child, float transition_alpha,
			  obs_source_t *browser_child, uint64_t *ts_out, struct obs_source_audio_mix *audio_output,
			  uint32_t mixers, size_t channels, size_t sample_rate);
#endif

private:
	std::atomic<double> video_volume_percent_{100.0};
	std::atomic<bool> browser_audio_enabled_{false};

	mutable std::mutex fade_mutex_;
	bool fade_active_ = false;
	bool fade_in_ = true;
	double fade_elapsed_ms_ = 0.0;
	double fade_duration_ms_ = 150.0;
	float current_fade_gain_ = 1.0f;

	std::atomic<int> monitoring_mode_{static_cast<int>(sm_audio_monitoring_t::SM_AUDIO_MONITOR_OFF)};
	std::atomic<float> peak_level_{0.0f};
};

} // namespace sm
