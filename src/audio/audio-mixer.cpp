/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "audio/audio-mixer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <util/platform.h>
#endif

namespace sm {

float sm_audio_soft_clip(float sample)
{
	constexpr float kThreshold = 0.95f;
	constexpr float kHeadroom = 0.05f;
	const float mag = std::fabs(sample);
	if (mag <= kThreshold)
		return sample;
	const float excess = (mag - kThreshold) / kHeadroom;
	const float shaped = kThreshold + kHeadroom * std::tanh(excess);
	return (sample < 0.0f) ? -shaped : shaped;
}

sm_lockfree_audio_ring_t::sm_lockfree_audio_ring_t() : data_(kMaxChannels * kCapacityFrames, 0.0f) {}

uint32_t sm_lockfree_audio_ring_t::push(const float *const *planes, size_t channels, uint32_t frames)
{
	if (!planes || channels == 0 || frames == 0)
		return 0;

	const size_t ch_count = std::min(channels, kMaxChannels);
	const uint64_t w = write_pos_.load(std::memory_order_relaxed);
	const uint64_t r = read_pos_.load(std::memory_order_acquire);
	const uint64_t used = (w >= r) ? (w - r) : 0;
	const uint32_t free_space = (used < kCapacityFrames) ? static_cast<uint32_t>(kCapacityFrames - used) : 0;
	const uint32_t to_write = std::min(frames, free_space);
	if (to_write == 0)
		return 0;

	const uint32_t start = static_cast<uint32_t>(w & kCapacityMask);
	const uint32_t first_part = std::min(to_write, kCapacityFrames - start);
	const uint32_t second_part = to_write - first_part;

	for (size_t ch = 0; ch < ch_count; ++ch) {
		float *ch_buf = channel_ptr(ch);
		const float *src = planes[ch];
		if (!src) {
			std::memset(ch_buf + start, 0, first_part * sizeof(float));
			if (second_part > 0)
				std::memset(ch_buf, 0, second_part * sizeof(float));
			continue;
		}
		std::memcpy(ch_buf + start, src, first_part * sizeof(float));
		if (second_part > 0)
			std::memcpy(ch_buf, src + first_part, second_part * sizeof(float));
	}

	write_pos_.store(w + to_write, std::memory_order_release);
	return to_write;
}

uint32_t sm_lockfree_audio_ring_t::pop_add(float *const *dst_planes, size_t channels, uint32_t frames, float gain)
{
	if (!dst_planes || channels == 0 || frames == 0)
		return 0;

	const size_t ch_count = std::min(channels, kMaxChannels);
	const uint64_t r = read_pos_.load(std::memory_order_relaxed);
	const uint64_t w = write_pos_.load(std::memory_order_acquire);
	const uint64_t avail = (w >= r) ? (w - r) : 0;
	const uint32_t to_read = static_cast<uint32_t>(std::min<uint64_t>(frames, avail));
	if (to_read == 0)
		return 0;

	const uint32_t start = static_cast<uint32_t>(r & kCapacityMask);
	const uint32_t first_part = std::min(to_read, kCapacityFrames - start);
	const uint32_t second_part = to_read - first_part;

	if (gain != 0.0f) {
		for (size_t ch = 0; ch < ch_count; ++ch) {
			float *dst = dst_planes[ch];
			if (!dst)
				continue;
			const float *ch_buf = channel_ptr(ch);
			const float *src1 = ch_buf + start;
			for (uint32_t i = 0; i < first_part; ++i)
				dst[i] += src1[i] * gain;
			if (second_part > 0) {
				const float *src2 = ch_buf;
				float *dst2 = dst + first_part;
				for (uint32_t i = 0; i < second_part; ++i)
					dst2[i] += src2[i] * gain;
			}
		}
	}

	read_pos_.store(r + to_read, std::memory_order_release);
	return to_read;
}

void sm_lockfree_audio_ring_t::clear()
{
	const uint64_t w = write_pos_.load(std::memory_order_acquire);
	read_pos_.store(w, std::memory_order_release);
}

uint32_t sm_lockfree_audio_ring_t::available() const
{
	const uint64_t w = write_pos_.load(std::memory_order_acquire);
	const uint64_t r = read_pos_.load(std::memory_order_acquire);
	return (w >= r) ? static_cast<uint32_t>(std::min<uint64_t>(w - r, kCapacityFrames)) : 0;
}

sm_audio_mixer_t::sm_audio_mixer_t()
	: scratch_active_(kMaxChannels * kMaxBlockFrames, 0.0f),
	  scratch_mix_(kMaxChannels * kMaxBlockFrames, 0.0f)
{
}

uint32_t sm_audio_mixer_t::push_fading(const float *const *planes, size_t channels, uint32_t frames)
{
	return fading_ring_.push(planes, channels, frames);
}

uint32_t sm_audio_mixer_t::push_browser(const float *const *planes, size_t channels, uint32_t frames)
{
	return browser_ring_.push(planes, channels, frames);
}

void sm_audio_mixer_t::set_active_gain(float manual_gain_lin, float lufs_gain_lin)
{
	active_manual_gain_lin_.store(std::clamp(manual_gain_lin, 0.0f, 16.0f), std::memory_order_release);
	active_lufs_gain_lin_.store(std::clamp(lufs_gain_lin, 0.0f, 16.0f), std::memory_order_release);
}

void sm_audio_mixer_t::set_realtime_lufs(bool enabled, float target_lufs, float max_gain_db)
{
	rt_target_lufs_.store(static_cast<float>(sm_clamp_target_lufs(target_lufs)), std::memory_order_relaxed);
	rt_max_gain_db_.store(static_cast<float>(sm_clamp_max_gain_db(max_gain_db)), std::memory_order_relaxed);
	const bool prev = rt_lufs_enabled_.exchange(enabled, std::memory_order_acq_rel);
	if (enabled && !prev)
		rt_reset_requested_.store(true, std::memory_order_release);
}

void sm_audio_mixer_t::reset_realtime_lufs()
{
	rt_reset_requested_.store(true, std::memory_order_release);
}

void sm_audio_mixer_t::snapshot_active_to_fading_gain()
{
	fading_total_gain_lin_.store(last_effective_active_gain_.load(std::memory_order_acquire),
				     std::memory_order_release);
}

void sm_audio_mixer_t::set_trim_fade_gain(float gain_lin)
{
	trim_fade_gain_lin_.store(std::clamp(gain_lin, 0.0f, 1.0f), std::memory_order_release);
}

void sm_audio_mixer_t::begin_stop_fade_out(uint32_t total_frames)
{
	const uint32_t clamped = std::max<uint32_t>(1, total_frames);
	stop_fade_total_frames_.store(clamped, std::memory_order_release);
	stop_fade_remaining_frames_.store(clamped, std::memory_order_release);
}

void sm_audio_mixer_t::cancel_stop_fade_out()
{
	stop_fade_total_frames_.store(0, std::memory_order_release);
	stop_fade_remaining_frames_.store(0, std::memory_order_release);
}

bool sm_audio_mixer_t::is_stop_fade_out_finished() const
{
	const uint32_t tot = stop_fade_total_frames_.load(std::memory_order_acquire);
	const uint32_t rem = stop_fade_remaining_frames_.load(std::memory_order_acquire);
	return (tot > 0 && rem == 0);
}

void sm_audio_mixer_t::mix_block(const float *const *active_planes, float *const *out_planes, size_t channels,
				 uint32_t frames, float transition_alpha, bool crossfade_active, float *out_peak,
				 uint32_t samples_per_sec)
{
	if (!out_planes || channels == 0 || frames == 0) {
		if (out_peak)
			*out_peak = 0.0f;
		return;
	}

	const size_t ch_count = std::min(channels, kMaxChannels);
	const float clamped_alpha = std::clamp(transition_alpha, 0.0f, 1.0f);
	const bool use_crossfade = crossfade_active && clamped_alpha < 1.0f;
	const float active_weight = use_crossfade ? clamped_alpha : 1.0f;
	const float fading_weight = use_crossfade ? (1.0f - clamped_alpha) : 0.0f;

	if (rt_reset_requested_.exchange(false, std::memory_order_acq_rel))
		rt_leveler_.reset();

	const float manual_gain = active_manual_gain_lin_.load(std::memory_order_acquire);
	const float static_lufs_gain = active_lufs_gain_lin_.load(std::memory_order_acquire);
	const bool rt_enabled = rt_lufs_enabled_.load(std::memory_order_acquire);
	float lufs_gain = static_lufs_gain;
	if (rt_enabled && active_planes) {
		rt_leveler_.configure(std::max<uint32_t>(8000, samples_per_sec), ch_count);
		lufs_gain = rt_leveler_.process_block_and_get_gain(
			active_planes, ch_count, frames, rt_target_lufs_.load(std::memory_order_relaxed),
			rt_max_gain_db_.load(std::memory_order_relaxed));
	}

	const float program_gain = manual_gain * lufs_gain;
	last_effective_active_gain_.store(program_gain, std::memory_order_release);

	const float trim_gain = trim_fade_gain_lin_.load(std::memory_order_acquire);
	const float target_gain = program_gain * trim_gain;

	const uint32_t stop_total = stop_fade_total_frames_.load(std::memory_order_acquire);
	const uint32_t stop_rem = stop_fade_remaining_frames_.load(std::memory_order_acquire);

	const float sr_f = static_cast<float>(std::max<uint32_t>(8000, samples_per_sec));
	const float gain_slew = 1.0f - std::exp(-1.0f / (0.010f * sr_f));
	const bool gain_is_unity = (std::fabs(target_gain - 1.0f) < 1e-4f &&
				    std::fabs(smoothed_active_gain_ - 1.0f) < 1e-4f && stop_total == 0);

	if (gain_is_unity && active_weight == 1.0f) {
		smoothed_active_gain_ = target_gain;
		for (size_t ch = 0; ch < ch_count; ++ch) {
			float *dst = out_planes[ch];
			if (!dst)
				continue;
			const float *src = active_planes ? active_planes[ch] : nullptr;
			if (src)
				std::memcpy(dst, src, frames * sizeof(float));
			else
				std::memset(dst, 0, frames * sizeof(float));
		}
	} else {
		float end_smoothed = smoothed_active_gain_;
		const float inv_stop_total = (stop_total > 0) ? (1.0f / static_cast<float>(stop_total)) : 0.0f;

		for (size_t ch = 0; ch < ch_count; ++ch) {
			float *dst = out_planes[ch];
			if (!dst)
				continue;
			const float *src = active_planes ? active_planes[ch] : nullptr;
			if (!src) {
				std::memset(dst, 0, frames * sizeof(float));
				continue;
			}
			float g = smoothed_active_gain_;
			for (uint32_t i = 0; i < frames; ++i) {
				g += (target_gain - g) * gain_slew;
				float stop_mult = 1.0f;
				if (stop_total > 0) {
					if (stop_rem > i)
						stop_mult = static_cast<float>(stop_rem - i) * inv_stop_total;
					else
						stop_mult = 0.0f;
				}
				dst[i] = src[i] * (g * active_weight * stop_mult);
			}
			end_smoothed = g;
		}
		if (!active_planes) {
			for (uint32_t i = 0; i < frames; ++i)
				end_smoothed += (target_gain - end_smoothed) * gain_slew;
		}
		smoothed_active_gain_ = end_smoothed;

		if (stop_total > 0 && stop_rem > 0) {
			const uint32_t next_rem = (stop_rem > frames) ? (stop_rem - frames) : 0;
			stop_fade_remaining_frames_.store(next_rem, std::memory_order_release);
		}
	}

	if (use_crossfade && fading_weight > 0.0f) {
		const float fading_gain = fading_total_gain_lin_.load(std::memory_order_acquire);
		fading_ring_.pop_add(out_planes, ch_count, frames, fading_weight * fading_gain);
	} else if (fading_ring_.available() > 0) {
		fading_ring_.clear();
	}

	if (browser_ring_.available() > 0) {
		browser_ring_.pop_add(out_planes, ch_count, frames, 1.0f);
	}

	float peak = 0.0f;
	for (size_t ch = 0; ch < ch_count; ++ch) {
		float *dst = out_planes[ch];
		if (!dst)
			continue;
		for (uint32_t i = 0; i < frames; ++i) {
			const float s = sm_audio_soft_clip(dst[i]);
			dst[i] = s;
			const float mag = std::fabs(s);
			if (mag > peak)
				peak = mag;
		}
	}

	if (out_peak)
		*out_peak = std::clamp(peak, 0.0f, 1.0f);
}

uint64_t sm_audio_mixer_t::ensure_monotonic_timestamp(uint64_t candidate_ts)
{
	uint64_t prev = last_output_ts_ns_.load(std::memory_order_relaxed);
	while (true) {
		const uint64_t next = (candidate_ts > prev) ? candidate_ts : (prev + 1);
		if (last_output_ts_ns_.compare_exchange_weak(prev, next, std::memory_order_acq_rel,
							     std::memory_order_relaxed)) {
			return next;
		}
	}
}

uint64_t sm_audio_mixer_t::compute_output_timestamp(uint64_t reference_ts_ns, uint32_t frames, uint32_t samples_per_sec)
{
	const uint32_t sr = std::max<uint32_t>(8000u, samples_per_sec);
	const uint64_t block_dur_ns =
		std::max<uint64_t>(1ULL, (static_cast<uint64_t>(std::max<uint32_t>(1u, frames)) * 1000000000ULL) / sr);
	constexpr uint64_t kMaxGapResyncNs = 250ULL * 1000ULL * 1000ULL;
	constexpr uint64_t kMaxLeadResyncNs = 400ULL * 1000ULL * 1000ULL;

	uint64_t prev_end = next_output_ts_ns_.load(std::memory_order_relaxed);
	while (true) {
		uint64_t chosen = reference_ts_ns;
		if (prev_end != 0) {
			if (reference_ts_ns >= prev_end) {
				chosen = ((reference_ts_ns - prev_end) > kMaxGapResyncNs) ? reference_ts_ns : prev_end;
			} else {
				chosen = ((prev_end - reference_ts_ns) > kMaxLeadResyncNs) ? reference_ts_ns : prev_end;
			}
		}
		const uint64_t next_end = chosen + block_dur_ns;
		if (next_output_ts_ns_.compare_exchange_weak(prev_end, next_end, std::memory_order_acq_rel,
							     std::memory_order_relaxed)) {
			last_output_ts_ns_.store(chosen, std::memory_order_relaxed);
			return chosen;
		}
	}
}

void sm_audio_mixer_t::reset_rings()
{
	fading_ring_.clear();
	browser_ring_.clear();
}

void sm_audio_mixer_t::reset_timestamps()
{
	last_active_ts_ns_.store(0, std::memory_order_relaxed);
	last_output_ts_ns_.store(0, std::memory_order_relaxed);
	next_output_ts_ns_.store(0, std::memory_order_relaxed);
}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)

void sm_audio_mixer_t::on_fading_video_audio(const struct audio_data *audio_data, size_t channels)
{
	if (!audio_data || audio_data->frames == 0 || channels == 0)
		return;
	const size_t ch_count = std::min<size_t>(channels, std::min<size_t>(kMaxChannels, MAX_AV_PLANES));
	const float *planes[kMaxChannels]{};
	for (size_t ch = 0; ch < ch_count; ++ch)
		planes[ch] = reinterpret_cast<const float *>(audio_data->data[ch]);
	fading_ring_.push(planes, ch_count, audio_data->frames);
}

float sm_audio_mixer_t::on_active_video_audio(obs_source_t *owner, const struct audio_data *audio_data,
					      enum speaker_layout speakers, uint32_t samples_per_sec, size_t channels,
					      float transition_alpha, bool crossfade_active,
					      std::atomic<uint32_t> &fade_remaining_frames,
					      const std::atomic<uint32_t> &fade_total_frames)
{
	if (!owner || !audio_data || audio_data->frames == 0 || channels == 0)
		return 0.0f;

	const uint64_t now_ns = os_gettime_ns();
	last_active_ts_ns_.store(now_ns, std::memory_order_release);

	const size_t ch_count = std::min<size_t>(channels, std::min<size_t>(kMaxChannels, MAX_AV_PLANES));
	const uint32_t frames = audio_data->frames;

	// Fast zero-copy path when no anti-pop fade, no crossfade, no queued browser audio, and no gain/LUFS/fade-out DSP
	const uint32_t rem = fade_remaining_frames.load(std::memory_order_relaxed);
	const uint32_t total = fade_total_frames.load(std::memory_order_relaxed);
	const bool need_antipop = (rem > 0 && total > 0 && frames <= kMaxBlockFrames);
	const bool need_crossfade = (crossfade_active && transition_alpha < 1.0f && frames <= kMaxBlockFrames);
	const bool need_browser_mix = (browser_ring_.available() > 0 && frames <= kMaxBlockFrames);
	const bool need_dsp =
		frames <= kMaxBlockFrames &&
		(std::fabs(active_manual_gain_lin_.load(std::memory_order_relaxed) - 1.0f) > 1e-4f ||
		 std::fabs(active_lufs_gain_lin_.load(std::memory_order_relaxed) - 1.0f) > 1e-4f ||
		 std::fabs(trim_fade_gain_lin_.load(std::memory_order_relaxed) - 1.0f) > 1e-4f ||
		 std::fabs(smoothed_active_gain_ - 1.0f) > 1e-4f ||
		 rt_lufs_enabled_.load(std::memory_order_relaxed) ||
		 stop_fade_total_frames_.load(std::memory_order_relaxed) > 0);

	struct obs_source_audio out {};
	out.frames = frames;
	out.speakers = speakers;
	out.format = AUDIO_FORMAT_FLOAT_PLANAR;
	out.samples_per_sec = samples_per_sec;
	out.timestamp = compute_output_timestamp(now_ns, frames, samples_per_sec);

	if (!need_antipop && !need_crossfade && !need_browser_mix && !need_dsp) {
		if (fading_ring_.available() > 0)
			fading_ring_.clear();
		float peak = 0.0f;
		for (size_t ch = 0; ch < ch_count; ++ch) {
			out.data[ch] = audio_data->data[ch];
			if (!audio_data->data[ch])
				continue;
			const auto *samples = reinterpret_cast<const float *>(audio_data->data[ch]);
			for (uint32_t i = 0; i < frames; ++i) {
				const float mag = std::fabs(samples[i]);
				if (mag > peak)
					peak = mag;
			}
		}
		obs_source_output_audio(owner, &out);
		return std::clamp(peak, 0.0f, 1.0f);
	}

	const float *active_ptrs[kMaxChannels]{};
	float *mix_ptrs[kMaxChannels]{};

	if (need_antipop) {
		const uint32_t start_elapsed = (total > rem) ? (total - rem) : 0;
		const float inv_total = 1.0f / static_cast<float>(total);
		for (size_t ch = 0; ch < ch_count; ++ch) {
			const auto *src = reinterpret_cast<const float *>(audio_data->data[ch]);
			if (!src) {
				active_ptrs[ch] = nullptr;
			} else {
				float *dst = scratch_active_ptr(ch);
				for (uint32_t i = 0; i < frames; ++i) {
					const float gain =
						std::min(1.0f, static_cast<float>(start_elapsed + i) * inv_total);
					dst[i] = src[i] * gain;
				}
				active_ptrs[ch] = dst;
			}
			mix_ptrs[ch] = scratch_mix_ptr(ch);
		}
		const uint32_t next_rem = (rem > frames) ? (rem - frames) : 0;
		fade_remaining_frames.store(next_rem, std::memory_order_relaxed);
	} else {
		for (size_t ch = 0; ch < ch_count; ++ch) {
			active_ptrs[ch] = reinterpret_cast<const float *>(audio_data->data[ch]);
			mix_ptrs[ch] = scratch_mix_ptr(ch);
		}
	}

	float peak = 0.0f;
	mix_block(active_ptrs, mix_ptrs, ch_count, frames, transition_alpha, need_crossfade, &peak, samples_per_sec);

	for (size_t ch = 0; ch < ch_count; ++ch)
		out.data[ch] = reinterpret_cast<const uint8_t *>(scratch_mix_ptr(ch));
	obs_source_output_audio(owner, &out);
	return peak;
}

void sm_audio_mixer_t::on_browser_audio(obs_source_t *owner, const struct audio_data *audio_data,
					enum speaker_layout speakers, uint32_t samples_per_sec, size_t channels)
{
	if (!owner || !audio_data || audio_data->frames == 0 || channels == 0)
		return;

	const size_t ch_count = std::min<size_t>(channels, std::min<size_t>(kMaxChannels, MAX_AV_PLANES));
	const uint64_t last_vid = last_active_ts_ns_.load(std::memory_order_acquire);
	const uint64_t now_ns = os_gettime_ns();

	// If active video audio clocked within the last 80ms, enqueue into browser_ring_
	// so active video's callback sums both cleanly into a single obs_source_output_audio() call.
	constexpr uint64_t kVideoActiveWindowNs = 80ULL * 1000ULL * 1000ULL;
	const bool video_clocking = (last_vid > 0) && (now_ns >= last_vid ? (now_ns - last_vid) < kVideoActiveWindowNs
									  : (last_vid - now_ns) < kVideoActiveWindowNs);

	if (video_clocking) {
		const float *planes[kMaxChannels]{};
		for (size_t ch = 0; ch < ch_count; ++ch)
			planes[ch] = reinterpret_cast<const float *>(audio_data->data[ch]);
		browser_ring_.push(planes, ch_count, audio_data->frames);
		return;
	}

	// Video is idle/stopped/image: output browser audio directly with continuous wall-clock timeline.
	if (browser_ring_.available() > 0)
		browser_ring_.clear();

	struct obs_source_audio out {};
	for (size_t ch = 0; ch < ch_count; ++ch)
		out.data[ch] = audio_data->data[ch];
	out.frames = audio_data->frames;
	out.speakers = speakers;
	out.format = AUDIO_FORMAT_FLOAT_PLANAR;
	out.samples_per_sec = samples_per_sec;
	out.timestamp = compute_output_timestamp(now_ns, audio_data->frames, samples_per_sec);
	obs_source_output_audio(owner, &out);
}

#endif

} // namespace sm
