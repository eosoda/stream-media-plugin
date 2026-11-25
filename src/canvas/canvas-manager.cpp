/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "canvas/canvas-manager.h"

#include <algorithm>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <obs.h>
#endif

namespace sm {

sm_canvas_manager_t::sm_canvas_manager_t(uint32_t initial_w, uint32_t initial_h)
{
	set_size(initial_w, initial_h);
}

sm_canvas_size_t sm_canvas_manager_t::current_size() const
{
	return {width_.load(std::memory_order_relaxed), height_.load(std::memory_order_relaxed)};
}

bool sm_canvas_manager_t::set_size(uint32_t new_width, uint32_t new_height)
{
	if (new_width == 0 || new_height == 0)
		return false;
	const uint32_t prev_w = width_.load(std::memory_order_relaxed);
	const uint32_t prev_h = height_.load(std::memory_order_relaxed);
	if (prev_w == new_width && prev_h == new_height)
		return false;
	width_.store(new_width, std::memory_order_relaxed);
	height_.store(new_height, std::memory_order_relaxed);
	return true;
}

bool sm_canvas_manager_t::sync_with_obs()
{
	uint32_t w = width_.load(std::memory_order_relaxed);
	uint32_t h = height_.load(std::memory_order_relaxed);
	if (!sm_canvas_query_obs_base(&w, &h))
		return false;
	return set_size(w, h);
}

bool sm_canvas_query_obs_base(uint32_t *out_width, uint32_t *out_height)
{
	if (!out_width || !out_height)
		return false;

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
	struct obs_video_info ovi {};
	if (obs_get_video_info(&ovi) && ovi.base_width > 0 && ovi.base_height > 0) {
		*out_width = ovi.base_width;
		*out_height = ovi.base_height;
		return true;
	}
#endif
	*out_width = SM_DEFAULT_CANVAS_WIDTH;
	*out_height = SM_DEFAULT_CANVAS_HEIGHT;
	return false;
}

sm_transform_rect_t sm_canvas_compute_transform(uint32_t canvas_w, uint32_t canvas_h, uint32_t src_w, uint32_t src_h,
						sm_scale_mode_t mode)
{
	sm_transform_rect_t rect{};
	if (canvas_w == 0 || canvas_h == 0)
		return rect;

	if (src_w == 0 || src_h == 0) {
		rect.draw_width = static_cast<float>(canvas_w);
		rect.draw_height = static_cast<float>(canvas_h);
		return rect;
	}

	const double cw = static_cast<double>(canvas_w);
	const double ch = static_cast<double>(canvas_h);
	const double sw = static_cast<double>(src_w);
	const double sh = static_cast<double>(src_h);

	switch (mode) {
	case sm_scale_mode_t::SM_SCALE_COVER: {
		const double scale = std::max(cw / sw, ch / sh);
		const double dw = sw * scale;
		const double dh = sh * scale;
		rect.scale_x = static_cast<float>(scale);
		rect.scale_y = static_cast<float>(scale);
		rect.draw_width = static_cast<float>(dw);
		rect.draw_height = static_cast<float>(dh);
		rect.x = static_cast<float>((cw - dw) * 0.5);
		rect.y = static_cast<float>((ch - dh) * 0.5);
		rect.clip_enabled = true;
		rect.clip_x = 0;
		rect.clip_y = 0;
		rect.clip_w = static_cast<int>(canvas_w);
		rect.clip_h = static_cast<int>(canvas_h);
		break;
	}
	case sm_scale_mode_t::SM_SCALE_STRETCH: {
		rect.scale_x = static_cast<float>(cw / sw);
		rect.scale_y = static_cast<float>(ch / sh);
		rect.draw_width = static_cast<float>(cw);
		rect.draw_height = static_cast<float>(ch);
		rect.x = 0.0f;
		rect.y = 0.0f;
		rect.clip_enabled = false;
		break;
	}
	case sm_scale_mode_t::SM_SCALE_FIT:
	default: {
		const double scale = std::min(cw / sw, ch / sh);
		const double dw = sw * scale;
		const double dh = sh * scale;
		rect.scale_x = static_cast<float>(scale);
		rect.scale_y = static_cast<float>(scale);
		rect.draw_width = static_cast<float>(dw);
		rect.draw_height = static_cast<float>(dh);
		rect.x = static_cast<float>((cw - dw) * 0.5);
		rect.y = static_cast<float>((ch - dh) * 0.5);
		rect.clip_enabled = false;
		break;
	}
	}

	return rect;
}

} // namespace sm
