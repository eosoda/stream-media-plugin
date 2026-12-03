/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sm {

inline constexpr double SM_LUFS_INVALID = -999.0;
inline constexpr size_t SM_LOUDNESS_MAX_CHANNELS = 8;

double sm_db_to_linear(double db);
double sm_linear_to_db(double linear);
double sm_clamp_gain_db(double db);
double sm_clamp_target_lufs(double lufs);
double sm_clamp_max_gain_db(double db);
int sm_clamp_fade_out_ms(int ms);
double sm_compute_lufs_gain_db(double measured_lufs, double target_lufs, double max_gain_db);

// ITU-R BS.1770-4 2-stage K-weighting biquad filter (Stage 1 high-shelf + Stage 2 RLB high-pass).
// Fixed-size state for up to 8 channels; zero heap allocations.
class sm_k_weighting_filter_t {
public:
	sm_k_weighting_filter_t() { configure(48000, 2); }

	void configure(uint32_t sample_rate, size_t channels);
	void reset();
	float process_sample(size_t channel, float sample);
	uint32_t sample_rate() const { return sample_rate_; }
	size_t channels() const { return channels_; }

private:
	struct biquad_coeff_t {
		double b0 = 1.0;
		double b1 = 0.0;
		double b2 = 0.0;
		double a1 = 0.0;
		double a2 = 0.0;
	};
	struct channel_state_t {
		double s1_z1 = 0.0;
		double s1_z2 = 0.0;
		double s2_z1 = 0.0;
		double s2_z2 = 0.0;
	};

	uint32_t sample_rate_ = 48000;
	size_t channels_ = 2;
	biquad_coeff_t stage1_;
	biquad_coeff_t stage2_;
	std::array<channel_state_t, SM_LOUDNESS_MAX_CHANNELS> states_{};
};

// ITU-R BS.1770-4 integrated LUFS meter (400ms blocks with 75% overlap / 100ms hop + dual gating).
class sm_lufs_integrator_t {
public:
	sm_lufs_integrator_t() { reset(48000, 2); }

	void reset(uint32_t sample_rate, size_t channels);
	void process_interleaved(const float *samples, size_t frames);
	void process_planar(const float *const *planes, size_t frames);
	void start_new_segment(); // resets filter & current partial sub-block (used for multi-seek sampling)
	double finalize_lufs() const;
	size_t total_subblocks() const { return subblocks_.size(); }

private:
	void push_frame_weighted(const float *frame_samples);
	double channel_weight(size_t ch) const;

	sm_k_weighting_filter_t filter_;
	uint32_t sample_rate_ = 48000;
	size_t channels_ = 2;
	uint32_t hop_frames_ = 4800; // 100 ms
	uint32_t hop_pos_ = 0;
	double accum_weighted_sq_ = 0.0;
	std::vector<double> subblocks_;
};

// Lock-free real-time LUFS fallback leveler for containers that Media Foundation cannot decode
// offline (e.g. MKV/WebM/FLV) or while an offline scan is still in flight.
// Zero heap allocations and zero mutexes during process_block_and_get_gain().
class sm_realtime_lufs_leveler_t {
public:
	sm_realtime_lufs_leveler_t() { configure(48000, 2); }

	void configure(uint32_t sample_rate, size_t channels);
	void reset();

	// Processes the incoming block and returns the smoothly slewed linear multiplier.
	float process_block_and_get_gain(const float *const *planes, size_t channels, uint32_t frames,
					 float target_lufs, float max_gain_db);

	float current_gain_linear() const { return current_gain_lin_; }

private:
	static constexpr size_t kWindowSubblocks = 30; // ~3.0 seconds (30 x 100ms)

	sm_k_weighting_filter_t filter_;
	uint32_t sample_rate_ = 48000;
	size_t channels_ = 2;
	uint32_t hop_frames_ = 4800;
	uint32_t hop_pos_ = 0;
	double accum_weighted_sq_ = 0.0;
	std::array<double, kWindowSubblocks> ring_energies_{};
	std::array<bool, kWindowSubblocks> ring_gated_{};
	size_t ring_write_ = 0;
	size_t ring_count_ = 0;
	float target_gain_lin_ = 1.0f;
	float current_gain_lin_ = 1.0f;
};

} // namespace sm
