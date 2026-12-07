/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "audio/audio-loudness.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <obs.h>
#endif

namespace sm {

// Smooth soft-clipper: bit-exact passthrough for |x| <= 0.95f,
// smooth hyperbolic saturation asymptotically approaching +/-1.0f above 0.95f.
float sm_audio_soft_clip(float sample);

// Lock-free Single-Producer Single-Consumer (SPSC) planar float ring buffer.
// Zero heap allocations and zero mutexes on push/pop paths.
class sm_lockfree_audio_ring_t {
public:
	static constexpr size_t kMaxChannels = 8;
	static constexpr uint32_t kCapacityFrames = 16384; // power of two (~341ms @ 48kHz)
	static constexpr uint32_t kCapacityMask = kCapacityFrames - 1;

	sm_lockfree_audio_ring_t();

	// Producer: push planar float samples. Returns frames written.
	uint32_t push(const float *const *planes, size_t channels, uint32_t frames);

	// Consumer: pop up to `frames`, scaling by `gain` and accumulating (+=) into `dst_planes`.
	// Returns actual frames popped.
	uint32_t pop_add(float *const *dst_planes, size_t channels, uint32_t frames, float gain);

	// Consumer: discard all currently queued frames.
	void clear();

	// Available readable frames.
	uint32_t available() const;

private:
	float *channel_ptr(size_t ch) { return data_.data() + (ch * kCapacityFrames); }
	const float *channel_ptr(size_t ch) const { return data_.data() + (ch * kCapacityFrames); }

	std::vector<float> data_;
	std::atomic<uint64_t> write_pos_{0};
	std::atomic<uint64_t> read_pos_{0};
};

// Unified lock-free Audio Mixer for StreamMedia sources:
// - Sums Active video + Fading video (weighted by crossfade alpha) + Browser Layer audio
// - Applies soft-clipping above 0.95f to prevent harsh clipping when streams sum
// - Enforces strictly monotonic OBS audio timestamps on the single output path
class sm_audio_mixer_t {
public:
	static constexpr size_t kMaxChannels = sm_lockfree_audio_ring_t::kMaxChannels;
	static constexpr uint32_t kMaxBlockFrames = 4096;

	sm_audio_mixer_t();

	// Pure C++ API (exercised by standalone unit tests without OBS)
	uint32_t push_fading(const float *const *planes, size_t channels, uint32_t frames);
	uint32_t push_browser(const float *const *planes, size_t channels, uint32_t frames);

	// Mixes active_planes + queued fading_ring (when crossfade_active) + queued browser_ring
	// into out_planes, applying per-slot gains, optional real-time LUFS leveling, fade-out ramps,
	// and soft-clipping, then computing peak level.
	void mix_block(const float *const *active_planes, float *const *out_planes, size_t channels, uint32_t frames,
		       float transition_alpha, bool crossfade_active, float *out_peak = nullptr,
		       uint32_t samples_per_sec = 48000);

	// Lock-free Broadcast DSP & Fade controls (safe to call from any thread)
	void set_active_gain(float manual_gain_lin, float lufs_gain_lin);
	void set_realtime_lufs(bool enabled, float target_lufs, float max_gain_db);
	void reset_realtime_lufs();
	void snapshot_active_to_fading_gain();
	void set_trim_fade_gain(float gain_lin);
	void begin_stop_fade_out(uint32_t total_frames);
	void cancel_stop_fade_out();
	bool is_stop_fade_out_finished() const;

	uint64_t ensure_monotonic_timestamp(uint64_t candidate_ts);
	uint64_t compute_output_timestamp(uint64_t reference_ts_ns, uint32_t frames, uint32_t samples_per_sec);
	void reset_rings();
	void reset_timestamps();

	uint32_t fading_available() const { return fading_ring_.available(); }
	uint32_t browser_available() const { return browser_ring_.available(); }

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	// OBS audio-thread entry points (zero mutexes, zero heap allocations)
	void on_fading_video_audio(const struct audio_data *audio_data, size_t channels);

	// Mixes active video (with optional anti-pop ramp) + fading ring + browser ring,
	// outputs a single unified block via obs_source_output_audio, and returns peak [0..1].
	float on_active_video_audio(obs_source_t *owner, const struct audio_data *audio_data,
				    enum speaker_layout speakers, uint32_t samples_per_sec, size_t channels,
				    float transition_alpha, bool crossfade_active,
				    std::atomic<uint32_t> &fade_remaining_frames,
				    const std::atomic<uint32_t> &fade_total_frames);

	// Handles Browser Layer audio: queues into browser_ring_ when video is actively clocking,
	// or outputs directly (with monotonic timestamp & soft-clip) when video is idle/stopped/image.
	void on_browser_audio(obs_source_t *owner, const struct audio_data *audio_data, enum speaker_layout speakers,
			      uint32_t samples_per_sec, size_t channels);
#endif

private:
	sm_lockfree_audio_ring_t fading_ring_;
	sm_lockfree_audio_ring_t browser_ring_;

	std::atomic<uint64_t> last_active_ts_ns_{0};
	std::atomic<uint64_t> last_output_ts_ns_{0};
	std::atomic<uint64_t> next_output_ts_ns_{0};

	// Lock-free per-slot gain, hybrid LUFS normalization & fade-out state
	std::atomic<float> active_manual_gain_lin_{1.0f};
	std::atomic<float> active_lufs_gain_lin_{1.0f};
	std::atomic<float> last_effective_active_gain_{1.0f};
	std::atomic<float> fading_total_gain_lin_{1.0f};
	std::atomic<float> trim_fade_gain_lin_{1.0f};
	std::atomic<bool> rt_lufs_enabled_{false};
	std::atomic<float> rt_target_lufs_{-16.0f};
	std::atomic<float> rt_max_gain_db_{12.0f};
	std::atomic<bool> rt_reset_requested_{false};
	std::atomic<uint32_t> stop_fade_total_frames_{0};
	std::atomic<uint32_t> stop_fade_remaining_frames_{0};
	float smoothed_active_gain_{1.0f};
	sm_realtime_lufs_leveler_t rt_leveler_;

	// Pre-allocated scratch buffers used on OBS audio thread (allocated once in ctor, zero audio-thread allocs)
	float *scratch_active_ptr(size_t ch) { return scratch_active_.data() + (ch * kMaxBlockFrames); }
	float *scratch_mix_ptr(size_t ch) { return scratch_mix_.data() + (ch * kMaxBlockFrames); }

	std::vector<float> scratch_active_;
	std::vector<float> scratch_mix_;
};

} // namespace sm
