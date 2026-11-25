/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "settings/settings.h"

#include <atomic>
#include <cstdint>

namespace sm {

struct sm_canvas_size_t {
	uint32_t width = SM_DEFAULT_CANVAS_WIDTH;
	uint32_t height = SM_DEFAULT_CANVAS_HEIGHT;

	bool operator==(const sm_canvas_size_t &other) const
	{
		return width == other.width && height == other.height;
	}
	bool operator!=(const sm_canvas_size_t &other) const
	{
		return !(*this == other);
	}
};

struct sm_transform_rect_t {
	float x = 0.0f;
	float y = 0.0f;
	float scale_x = 1.0f;
	float scale_y = 1.0f;
	float draw_width = 0.0f;
	float draw_height = 0.0f;
	bool clip_enabled = false;
	int clip_x = 0;
	int clip_y = 0;
	int clip_w = 0;
	int clip_h = 0;
};

class sm_canvas_manager_t {
public:
	sm_canvas_manager_t() = default;
	explicit sm_canvas_manager_t(uint32_t initial_w, uint32_t initial_h);

	sm_canvas_size_t current_size() const;
	uint32_t width() const { return width_.load(std::memory_order_relaxed); }
	uint32_t height() const { return height_.load(std::memory_order_relaxed); }

	// Updates canvas dimensions manually (used both directly and in tests).
	// Returns true if the dimensions actually changed.
	bool set_size(uint32_t new_width, uint32_t new_height);

	// Queries OBS base canvas resolution (independent of streaming output resolution).
	// Returns true if the canvas size changed since the previous check.
	bool sync_with_obs();

private:
	std::atomic<uint32_t> width_{SM_DEFAULT_CANVAS_WIDTH};
	std::atomic<uint32_t> height_{SM_DEFAULT_CANVAS_HEIGHT};
};

// Queries OBS base resolution via obs_get_video_info (base_width/base_height).
// Output resolution remains independent.
bool sm_canvas_query_obs_base(uint32_t *out_width, uint32_t *out_height);

// Computes exact placement, scale factors, and clipping rectangle for FIT/COVER/STRETCH.
sm_transform_rect_t sm_canvas_compute_transform(uint32_t canvas_w, uint32_t canvas_h, uint32_t src_w, uint32_t src_h,
						sm_scale_mode_t mode);

} // namespace sm
