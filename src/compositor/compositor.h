/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "canvas/canvas-manager.h"
#include "settings/settings.h"

#include <cstdint>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <graphics/graphics.h>
#include <obs.h>
#endif

namespace sm {

struct sm_composition_input_t {
	uint32_t canvas_width = SM_DEFAULT_CANVAS_WIDTH;
	uint32_t canvas_height = SM_DEFAULT_CANVAS_HEIGHT;
	bool has_video_source = false;
	uint32_t video_width = 0;
	uint32_t video_height = 0;
	sm_scale_mode_t scale_mode = sm_scale_mode_t::SM_SCALE_FIT;
	bool clear_video_on_end = false;
	bool video_ended_or_stopped = false;

	// Optional double-buffer crossfade/transition layer
	bool has_fading_video = false;
	uint32_t fading_video_width = 0;
	uint32_t fading_video_height = 0;
	sm_scale_mode_t fading_scale_mode = sm_scale_mode_t::SM_SCALE_FIT;
	float transition_alpha = 1.0f;
	sm_transition_type_t transition_type = sm_transition_type_t::SM_TRANSITION_CROSSFADE;

	bool has_browser_source = false;
	bool browser_enabled = true;
	bool browser_visible = true;
	bool browser_auto_resolution = true;
	uint32_t browser_manual_width = SM_DEFAULT_CANVAS_WIDTH;
	uint32_t browser_manual_height = SM_DEFAULT_CANVAS_HEIGHT;
};

struct sm_composition_plan_t {
	uint32_t canvas_width = SM_DEFAULT_CANVAS_WIDTH;
	uint32_t canvas_height = SM_DEFAULT_CANVAS_HEIGHT;
	bool render_video = false;
	sm_transform_rect_t video_transform{};
	bool render_crossfade = false;
	sm_transform_rect_t fading_transform{};
	float transition_alpha = 1.0f;
	sm_transition_type_t transition_type = sm_transition_type_t::SM_TRANSITION_CROSSFADE;
	bool render_browser = false;
	uint32_t browser_width = SM_DEFAULT_CANVAS_WIDTH;
	uint32_t browser_height = SM_DEFAULT_CANVAS_HEIGHT;
};

// Builds a deterministic composition plan from current canvas, video, and browser states.
// Browser and video visibility/playback are strictly decoupled.
sm_composition_plan_t sm_compositor_build_plan(const sm_composition_input_t &input);

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
class sm_compositor_t {
public:
	sm_compositor_t() = default;
	~sm_compositor_t();

	sm_compositor_t(const sm_compositor_t &) = delete;
	sm_compositor_t &operator=(const sm_compositor_t &) = delete;

	void release_graphics();
	void render(obs_source_t *video_child, obs_source_t *fading_video_child, obs_source_t *browser_child,
		    const sm_composition_plan_t &plan);

private:
	void render_single_video_layer(obs_source_t *child, const sm_transform_rect_t &tr, uint32_t canvas_w,
				       uint32_t canvas_h);
	bool render_slot_to_texrender(gs_texrender_t *&target, obs_source_t *child, const sm_transform_rect_t &tr,
				      uint32_t canvas_w, uint32_t canvas_h);
	void ensure_crossfade_effect();

	gs_texrender_t *cover_texrender_ = nullptr;
	gs_texrender_t *fade_tex_a_ = nullptr;
	gs_texrender_t *fade_tex_b_ = nullptr;
	gs_effect_t *fade_effect_ = nullptr;
	gs_eparam_t *fade_param_a_ = nullptr;
	gs_eparam_t *fade_param_b_ = nullptr;
	gs_eparam_t *fade_param_val_ = nullptr;
	bool fade_effect_failed_ = false;
};
#endif

} // namespace sm
