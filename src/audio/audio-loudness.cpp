/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "audio/audio-loudness.h"

#include <algorithm>
#include <cmath>

namespace sm {

namespace {
inline constexpr double kPi = 3.14159265358979323846;
inline constexpr double kLufsOffset = -0.691;
inline constexpr double kAbsoluteGateLufs = -70.0;
inline constexpr double kRelativeGateOffsetLu = 10.0;
inline constexpr double kRealtimeSilenceGateLufs = -55.0;
} // namespace

double sm_db_to_linear(double db)
{
	if (!std::isfinite(db))
		return 1.0;
	if (db <= -120.0)
		return 0.0;
	return std::pow(10.0, db / 20.0);
}

double sm_linear_to_db(double linear)
{
	if (!std::isfinite(linear) || linear <= 1e-9)
		return -120.0;
	return 20.0 * std::log10(linear);
}

double sm_clamp_gain_db(double db)
{
	if (!std::isfinite(db))
		return 0.0;
	return std::clamp(db, -24.0, 12.0);
}

double sm_clamp_target_lufs(double lufs)
{
	if (!std::isfinite(lufs))
		return -16.0;
	return std::clamp(lufs, -30.0, -8.0);
}

double sm_clamp_max_gain_db(double db)
{
	if (!std::isfinite(db))
		return 12.0;
	return std::clamp(db, 0.0, 24.0);
}

int sm_clamp_fade_out_ms(int ms)
{
	return std::clamp(ms, 0, 2000);
}

double sm_compute_lufs_gain_db(double measured_lufs, double target_lufs, double max_gain_db)
{
	if (!std::isfinite(measured_lufs) || measured_lufs <= -90.0)
		return 0.0;
	const double target = sm_clamp_target_lufs(target_lufs);
	const double max_boost = sm_clamp_max_gain_db(max_gain_db);
	return std::clamp(target - measured_lufs, -24.0, max_boost);
}

void sm_k_weighting_filter_t::configure(uint32_t sample_rate, size_t channels)
{
	sample_rate_ = std::max<uint32_t>(8000, sample_rate);
	channels_ = std::clamp<size_t>(channels, 1, SM_LOUDNESS_MAX_CHANNELS);
	const double fs = static_cast<double>(sample_rate_);

	// Stage 1: ITU-R BS.1770-4 pre-filter (high-shelf +4 dB)
	constexpr double f0_1 = 1681.974450955533;
	constexpr double g_1 = 3.999843853973347;
	constexpr double q_1 = 0.7071752369554196;
	const double k1 = std::tan(kPi * f0_1 / fs);
	const double vh = std::pow(10.0, g_1 / 20.0);
	const double vb = std::pow(vh, 0.4996667741545416);
	const double a0_1 = 1.0 + (k1 / q_1) + (k1 * k1);
	stage1_.b0 = (vh + (vb * k1 / q_1) + (k1 * k1)) / a0_1;
	stage1_.b1 = 2.0 * ((k1 * k1) - vh) / a0_1;
	stage1_.b2 = (vh - (vb * k1 / q_1) + (k1 * k1)) / a0_1;
	stage1_.a1 = 2.0 * ((k1 * k1) - 1.0) / a0_1;
	stage1_.a2 = (1.0 - (k1 / q_1) + (k1 * k1)) / a0_1;

	// Stage 2: RLB weighting (2nd-order high-pass)
	constexpr double f0_2 = 38.13547087602444;
	constexpr double q_2 = 0.5003270373238773;
	const double k2 = std::tan(kPi * f0_2 / fs);
	const double a0_2 = 1.0 + (k2 / q_2) + (k2 * k2);
	stage2_.b0 = 1.0 / a0_2;
	stage2_.b1 = -2.0 / a0_2;
	stage2_.b2 = 1.0 / a0_2;
	stage2_.a1 = 2.0 * ((k2 * k2) - 1.0) / a0_2;
	stage2_.a2 = (1.0 - (k2 / q_2) + (k2 * k2)) / a0_2;

	reset();
}

void sm_k_weighting_filter_t::reset()
{
	states_.fill(channel_state_t{});
}

float sm_k_weighting_filter_t::process_sample(size_t channel, float sample)
{
	if (channel >= SM_LOUDNESS_MAX_CHANNELS)
		return sample;
	channel_state_t &st = states_[channel];
	const double x = std::isfinite(sample) ? static_cast<double>(sample) : 0.0;

	// Direct Form II Transposed for numerical stability
	const double y1 = stage1_.b0 * x + st.s1_z1;
	st.s1_z1 = stage1_.b1 * x - stage1_.a1 * y1 + st.s1_z2;
	st.s1_z2 = stage1_.b2 * x - stage1_.a2 * y1;

	const double y2 = stage2_.b0 * y1 + st.s2_z1;
	st.s2_z1 = stage2_.b1 * y1 - stage2_.a1 * y2 + st.s2_z2;
	st.s2_z2 = stage2_.b2 * y1 - stage2_.a2 * y2;

	return static_cast<float>(y2);
}

void sm_lufs_integrator_t::reset(uint32_t sample_rate, size_t channels)
{
	sample_rate_ = std::max<uint32_t>(8000, sample_rate);
	channels_ = std::clamp<size_t>(channels, 1, SM_LOUDNESS_MAX_CHANNELS);
	filter_.configure(sample_rate_, channels_);
	hop_frames_ = std::max<uint32_t>(1, sample_rate_ / 10);
	hop_pos_ = 0;
	accum_weighted_sq_ = 0.0;
	subblocks_.clear();
}

void sm_lufs_integrator_t::start_new_segment()
{
	filter_.reset();
	hop_pos_ = 0;
	accum_weighted_sq_ = 0.0;
}

double sm_lufs_integrator_t::channel_weight(size_t ch) const
{
	// ITU-R BS.1770-4 channel weighting (L, R, C = 1.0; LFE = 0.0; Ls, Rs = 1.41)
	if (channels_ >= 6) {
		if (ch == 3) // LFE in 5.1 / 7.1
			return 0.0;
		if (ch == 4 || ch == 5)
			return 1.41;
	}
	return 1.0;
}

void sm_lufs_integrator_t::push_frame_weighted(const float *frame_samples)
{
	double weighted_sq = 0.0;
	for (size_t ch = 0; ch < channels_; ++ch) {
		const double w = channel_weight(ch);
		if (w <= 0.0)
			continue;
		const float y = filter_.process_sample(ch, frame_samples[ch]);
		weighted_sq += w * static_cast<double>(y) * static_cast<double>(y);
	}
	accum_weighted_sq_ += weighted_sq;
	++hop_pos_;
	if (hop_pos_ >= hop_frames_) {
		subblocks_.push_back(accum_weighted_sq_ / static_cast<double>(hop_frames_));
		accum_weighted_sq_ = 0.0;
		hop_pos_ = 0;
	}
}

void sm_lufs_integrator_t::process_interleaved(const float *samples, size_t frames)
{
	if (!samples || frames == 0)
		return;
	float frame_buf[SM_LOUDNESS_MAX_CHANNELS]{};
	for (size_t i = 0; i < frames; ++i) {
		const float *in = samples + (i * channels_);
		for (size_t ch = 0; ch < channels_; ++ch)
			frame_buf[ch] = in[ch];
		push_frame_weighted(frame_buf);
	}
}

void sm_lufs_integrator_t::process_planar(const float *const *planes, size_t frames)
{
	if (!planes || frames == 0)
		return;
	float frame_buf[SM_LOUDNESS_MAX_CHANNELS]{};
	for (size_t i = 0; i < frames; ++i) {
		for (size_t ch = 0; ch < channels_; ++ch)
			frame_buf[ch] = planes[ch] ? planes[ch][i] : 0.0f;
		push_frame_weighted(frame_buf);
	}
}

double sm_lufs_integrator_t::finalize_lufs() const
{
	std::vector<double> all_sub = subblocks_;
	// Include final partial subblock only if it holds at least 200ms equivalent or no full blocks exist
	if (all_sub.size() < 4 && hop_pos_ > 0) {
		all_sub.push_back(accum_weighted_sq_ / static_cast<double>(hop_pos_));
	}
	if (all_sub.empty())
		return SM_LUFS_INVALID;

	std::vector<double> blocks;
	if (all_sub.size() < 4) {
		double sum = 0.0;
		for (double v : all_sub)
			sum += v;
		blocks.push_back(sum / static_cast<double>(all_sub.size()));
	} else {
		blocks.reserve(all_sub.size() - 3);
		for (size_t i = 0; i + 3 < all_sub.size(); ++i) {
			const double mean_e = (all_sub[i] + all_sub[i + 1] + all_sub[i + 2] + all_sub[i + 3]) * 0.25;
			blocks.push_back(mean_e);
		}
	}

	const double abs_thresh = std::pow(10.0, (kAbsoluteGateLufs - kLufsOffset) / 10.0);
	double abs_sum = 0.0;
	size_t abs_count = 0;
	for (double e : blocks) {
		if (e > abs_thresh) {
			abs_sum += e;
			++abs_count;
		}
	}
	if (abs_count == 0)
		return SM_LUFS_INVALID;

	const double mean_abs = abs_sum / static_cast<double>(abs_count);
	const double gamma_a = kLufsOffset + 10.0 * std::log10(mean_abs);
	const double rel_thresh = std::pow(10.0, ((gamma_a - kRelativeGateOffsetLu) - kLufsOffset) / 10.0);

	double rel_sum = 0.0;
	size_t rel_count = 0;
	for (double e : blocks) {
		if (e > abs_thresh && e > rel_thresh) {
			rel_sum += e;
			++rel_count;
		}
	}
	if (rel_count == 0)
		return SM_LUFS_INVALID;

	const double final_energy = rel_sum / static_cast<double>(rel_count);
	if (final_energy <= 1e-12)
		return SM_LUFS_INVALID;
	return kLufsOffset + 10.0 * std::log10(final_energy);
}

void sm_realtime_lufs_leveler_t::configure(uint32_t sample_rate, size_t channels)
{
	const uint32_t clamped_sr = std::max<uint32_t>(8000, sample_rate);
	const size_t clamped_ch = std::clamp<size_t>(channels, 1, SM_LOUDNESS_MAX_CHANNELS);
	if (sample_rate_ == clamped_sr && channels_ == clamped_ch && hop_frames_ > 0)
		return;
	sample_rate_ = clamped_sr;
	channels_ = clamped_ch;
	filter_.configure(sample_rate_, channels_);
	hop_frames_ = std::max<uint32_t>(1, sample_rate_ / 10);
	reset();
}

void sm_realtime_lufs_leveler_t::reset()
{
	filter_.reset();
	hop_pos_ = 0;
	accum_weighted_sq_ = 0.0;
	ring_energies_.fill(0.0);
	ring_gated_.fill(false);
	ring_write_ = 0;
	ring_count_ = 0;
	target_gain_lin_ = 1.0f;
	current_gain_lin_ = 1.0f;
}

float sm_realtime_lufs_leveler_t::process_block_and_get_gain(const float *const *planes, size_t channels, uint32_t frames,
							     float target_lufs, float max_gain_db)
{
	if (!planes || channels == 0 || frames == 0)
		return current_gain_lin_;

	const size_t ch_count = std::clamp<size_t>(channels, 1, SM_LOUDNESS_MAX_CHANNELS);
	if (ch_count != channels_)
		configure(sample_rate_, ch_count);

	const double min_gate_energy = std::pow(10.0, (kRealtimeSilenceGateLufs - kLufsOffset) / 10.0);

	for (uint32_t i = 0; i < frames; ++i) {
		double frame_sq = 0.0;
		for (size_t ch = 0; ch < ch_count; ++ch) {
			const float s = planes[ch] ? planes[ch][i] : 0.0f;
			const float y = filter_.process_sample(ch, s);
			const double w = (ch_count >= 6 && ch == 3) ? 0.0
					 : (ch_count >= 6 && (ch == 4 || ch == 5)) ? 1.41
										   : 1.0;
			frame_sq += w * static_cast<double>(y) * static_cast<double>(y);
		}
		accum_weighted_sq_ += frame_sq;
		++hop_pos_;

		if (hop_pos_ >= hop_frames_) {
			const double sub_e = accum_weighted_sq_ / static_cast<double>(hop_frames_);
			accum_weighted_sq_ = 0.0;
			hop_pos_ = 0;

			ring_energies_[ring_write_] = sub_e;
			ring_gated_[ring_write_] = (sub_e > min_gate_energy);
			ring_write_ = (ring_write_ + 1) % kWindowSubblocks;
			if (ring_count_ < kWindowSubblocks)
				++ring_count_;

			double gated_sum = 0.0;
			size_t gated_n = 0;
			for (size_t k = 0; k < ring_count_; ++k) {
				if (ring_gated_[k]) {
					gated_sum += ring_energies_[k];
					++gated_n;
				}
			}

			if (gated_n >= 3) {
				const double avg_e = gated_sum / static_cast<double>(gated_n);
				const double est_lufs = kLufsOffset + 10.0 * std::log10(avg_e);
				const double gain_db = sm_compute_lufs_gain_db(est_lufs, target_lufs, max_gain_db);
				target_gain_lin_ = static_cast<float>(sm_db_to_linear(gain_db));
			}
		}
	}

	// Smooth slew rate based on block duration (faster down, gentle up to prevent pumping)
	const float dt_sec = static_cast<float>(frames) / static_cast<float>(std::max<uint32_t>(8000, sample_rate_));
	const float tau_sec = (target_gain_lin_ < current_gain_lin_) ? 0.8f : 2.5f;
	const float alpha = 1.0f - std::exp(-dt_sec / tau_sec);
	current_gain_lin_ += (target_gain_lin_ - current_gain_lin_) * std::clamp(alpha, 0.0f, 1.0f);
	return current_gain_lin_;
}

} // namespace sm
