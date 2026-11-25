/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "compositor/compositor.h"

#include <algorithm>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <graphics/graphics.h>
#include <graphics/vec4.h>
#include <obs-module.h>
#endif

namespace sm {

namespace {

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
constexpr const char *kCrossfadeEffectSource =
	"uniform float4x4 ViewProj;\n"
	"uniform texture2d tex_a;\n"
	"uniform texture2d tex_b;\n"
	"uniform float fade_val;\n"
	"sampler_state textureSampler {\n"
	"    Filter = Linear;\n"
	"    AddressU = Clamp;\n"
	"    AddressV = Clamp;\n"
	"};\n"
	"struct VertData {\n"
	"    float2 uv : TEXCOORD0;\n"
	"    float4 pos : POSITION;\n"
	"};\n"
	"struct FragData {\n"
	"    float2 uv : TEXCOORD0;\n"
	"};\n"
	"VertData VSDefault(VertData v_in)\n"
	"{\n"
	"    VertData v_out;\n"
	"    v_out.uv = v_in.uv;\n"
	"    v_out.pos = mul(float4(v_in.pos.xyz, 1.0), ViewProj);\n"
	"    return v_out;\n"
	"}\n"
	"float4 PSFade(FragData f_in) : TARGET\n"
	"{\n"
	"    float4 a_val = tex_a.Sample(textureSampler, f_in.uv);\n"
	"    float4 b_val = tex_b.Sample(textureSampler, f_in.uv);\n"
	"    return lerp(a_val, b_val, fade_val);\n"
	"}\n"
	"float4 PSDipToBlack(FragData f_in) : TARGET\n"
	"{\n"
	"    float4 a_val = tex_a.Sample(textureSampler, f_in.uv);\n"
	"    float4 b_val = tex_b.Sample(textureSampler, f_in.uv);\n"
	"    float t = clamp(fade_val, 0.0, 1.0);\n"
	"    if (t < 0.5) {\n"
	"        float k = 1.0 - (t * 2.0);\n"
	"        return float4(a_val.rgb * k, a_val.a);\n"
	"    }\n"
	"    float k = (t - 0.5) * 2.0;\n"
	"    return float4(b_val.rgb * k, b_val.a);\n"
	"}\n"
	"float4 PSSlideLeft(FragData f_in) : TARGET\n"
	"{\n"
	"    float t = clamp(fade_val, 0.0, 1.0);\n"
	"    float split = 1.0 - t;\n"
	"    if (f_in.uv.x < split) {\n"
	"        return tex_a.Sample(textureSampler, float2(f_in.uv.x + t, f_in.uv.y));\n"
	"    }\n"
	"    return tex_b.Sample(textureSampler, float2(f_in.uv.x - split, f_in.uv.y));\n"
	"}\n"
	"float4 PSWipeLeft(FragData f_in) : TARGET\n"
	"{\n"
	"    float4 a_val = tex_a.Sample(textureSampler, f_in.uv);\n"
	"    float4 b_val = tex_b.Sample(textureSampler, f_in.uv);\n"
	"    float t = clamp(fade_val, 0.0, 1.0);\n"
	"    float edge = t * 1.08 - 0.04;\n"
	"    float mask = 1.0 - smoothstep(edge - 0.04, edge + 0.04, f_in.uv.x);\n"
	"    return lerp(a_val, b_val, mask);\n"
	"}\n"
	"technique Fade\n"
	"{\n"
	"    pass\n"
	"    {\n"
	"        vertex_shader = VSDefault(v_in);\n"
	"        pixel_shader = PSFade(f_in);\n"
	"    }\n"
	"}\n"
	"technique DipToBlack\n"
	"{\n"
	"    pass\n"
	"    {\n"
	"        vertex_shader = VSDefault(v_in);\n"
	"        pixel_shader = PSDipToBlack(f_in);\n"
	"    }\n"
	"}\n"
	"technique SlideLeft\n"
	"{\n"
	"    pass\n"
	"    {\n"
	"        vertex_shader = VSDefault(v_in);\n"
	"        pixel_shader = PSSlideLeft(f_in);\n"
	"    }\n"
	"}\n"
	"technique WipeLeft\n"
	"{\n"
	"    pass\n"
	"    {\n"
	"        vertex_shader = VSDefault(v_in);\n"
	"        pixel_shader = PSWipeLeft(f_in);\n"
	"    }\n"
	"}\n";

const char *transition_technique_name(sm_transition_type_t type)
{
	switch (type) {
	case sm_transition_type_t::SM_TRANSITION_DIP_TO_BLACK:
		return "DipToBlack";
	case sm_transition_type_t::SM_TRANSITION_SLIDE_LEFT:
		return "SlideLeft";
	case sm_transition_type_t::SM_TRANSITION_WIPE_LEFT:
		return "WipeLeft";
	case sm_transition_type_t::SM_TRANSITION_CROSSFADE:
	default:
		return "Fade";
	}
}
#endif

} // namespace

sm_composition_plan_t sm_compositor_build_plan(const sm_composition_input_t &input)
{
	sm_composition_plan_t plan;
	plan.canvas_width = input.canvas_width > 0 ? input.canvas_width : SM_DEFAULT_CANVAS_WIDTH;
	plan.canvas_height = input.canvas_height > 0 ? input.canvas_height : SM_DEFAULT_CANVAS_HEIGHT;

	const bool suppressed_on_end = input.clear_video_on_end && input.video_ended_or_stopped;
	plan.render_video = input.has_video_source && !suppressed_on_end && input.video_width > 0 &&
			    input.video_height > 0;
	if (plan.render_video) {
		plan.video_transform = sm_canvas_compute_transform(
			plan.canvas_width, plan.canvas_height, input.video_width, input.video_height, input.scale_mode);
	}

	plan.transition_alpha = std::clamp(input.transition_alpha, 0.0f, 1.0f);
	plan.transition_type = input.transition_type;
	plan.render_crossfade = plan.render_video && input.has_fading_video && input.fading_video_width > 0 &&
				input.fading_video_height > 0 && plan.transition_alpha < 1.0f;
	if (plan.render_crossfade) {
		plan.fading_transform = sm_canvas_compute_transform(plan.canvas_width, plan.canvas_height,
								    input.fading_video_width, input.fading_video_height,
								    input.fading_scale_mode);
	}

	plan.render_browser = input.has_browser_source && input.browser_enabled && input.browser_visible;
	if (input.browser_auto_resolution) {
		plan.browser_width = plan.canvas_width;
		plan.browser_height = plan.canvas_height;
	} else {
		plan.browser_width = input.browser_manual_width > 0 ? input.browser_manual_width : plan.canvas_width;
		plan.browser_height = input.browser_manual_height > 0 ? input.browser_manual_height : plan.canvas_height;
	}

	return plan;
}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)

sm_compositor_t::~sm_compositor_t()
{
	release_graphics();
}

void sm_compositor_t::release_graphics()
{
	if (!cover_texrender_ && !fade_tex_a_ && !fade_tex_b_ && !fade_effect_)
		return;
	obs_enter_graphics();
	if (cover_texrender_) {
		gs_texrender_destroy(cover_texrender_);
		cover_texrender_ = nullptr;
	}
	if (fade_tex_a_) {
		gs_texrender_destroy(fade_tex_a_);
		fade_tex_a_ = nullptr;
	}
	if (fade_tex_b_) {
		gs_texrender_destroy(fade_tex_b_);
		fade_tex_b_ = nullptr;
	}
	if (fade_effect_) {
		gs_effect_destroy(fade_effect_);
		fade_effect_ = nullptr;
		fade_param_a_ = nullptr;
		fade_param_b_ = nullptr;
		fade_param_val_ = nullptr;
	}
	fade_effect_failed_ = false;
	obs_leave_graphics();
}

void sm_compositor_t::ensure_crossfade_effect()
{
	if (fade_effect_ || fade_effect_failed_)
		return;
	char *errors = nullptr;
	fade_effect_ = gs_effect_create(kCrossfadeEffectSource, "stream_media_crossfade", &errors);
	if (!fade_effect_) {
		fade_effect_failed_ = true;
		blog(LOG_ERROR, "[StreamMedia] Failed to compile crossfade GPU shader: %s",
		     errors ? errors : "(unknown error)");
	}
	if (errors)
		bfree(errors);
	if (fade_effect_) {
		fade_param_a_ = gs_effect_get_param_by_name(fade_effect_, "tex_a");
		fade_param_b_ = gs_effect_get_param_by_name(fade_effect_, "tex_b");
		fade_param_val_ = gs_effect_get_param_by_name(fade_effect_, "fade_val");
	}
}

bool sm_compositor_t::render_slot_to_texrender(gs_texrender_t *&target, obs_source_t *child,
						const sm_transform_rect_t &tr, uint32_t canvas_w, uint32_t canvas_h)
{
	if (!child)
		return false;
	if (!target)
		target = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	if (!target)
		return false;

	gs_texrender_reset(target);
	if (!gs_texrender_begin(target, canvas_w, canvas_h))
		return false;

	struct vec4 clear_color {};
	vec4_zero(&clear_color);
	gs_clear(GS_CLEAR_COLOR, &clear_color, 0.0f, 0);
	gs_ortho(0.0f, static_cast<float>(canvas_w), 0.0f, static_cast<float>(canvas_h), -100.0f, 100.0f);

	gs_matrix_push();
	gs_matrix_translate3f(tr.x, tr.y, 0.0f);
	gs_matrix_scale3f(tr.scale_x, tr.scale_y, 1.0f);
	obs_source_video_render(child);
	gs_matrix_pop();

	gs_texrender_end(target);
	return true;
}

void sm_compositor_t::render_single_video_layer(obs_source_t *child, const sm_transform_rect_t &tr, uint32_t canvas_w,
						uint32_t canvas_h)
{
	if (!child)
		return;
	if (tr.clip_enabled) {
		if (render_slot_to_texrender(cover_texrender_, child, tr, canvas_w, canvas_h)) {
			gs_texture_t *tex = gs_texrender_get_texture(cover_texrender_);
			if (tex)
				obs_source_draw(tex, 0, 0, canvas_w, canvas_h, false);
		}
	} else {
		gs_matrix_push();
		gs_matrix_translate3f(tr.x, tr.y, 0.0f);
		gs_matrix_scale3f(tr.scale_x, tr.scale_y, 1.0f);
		obs_source_video_render(child);
		gs_matrix_pop();
	}
}

void sm_compositor_t::render(obs_source_t *video_child, obs_source_t *fading_video_child, obs_source_t *browser_child,
			     const sm_composition_plan_t &plan)
{
	// Bottom layer: Video Engine (supports Zero-Black-Frame Crossfade across slots A/B)
	if (video_child && plan.render_video) {
		bool drew_crossfade = false;
		if (plan.render_crossfade && fading_video_child) {
			ensure_crossfade_effect();
			if (fade_effect_ && fade_param_a_ && fade_param_b_ && fade_param_val_ &&
			    render_slot_to_texrender(fade_tex_a_, fading_video_child, plan.fading_transform,
						     plan.canvas_width, plan.canvas_height) &&
			    render_slot_to_texrender(fade_tex_b_, video_child, plan.video_transform, plan.canvas_width,
						     plan.canvas_height)) {
				gs_texture_t *tex_a = gs_texrender_get_texture(fade_tex_a_);
				gs_texture_t *tex_b = gs_texrender_get_texture(fade_tex_b_);
				if (tex_a && tex_b) {
					gs_effect_set_texture(fade_param_a_, tex_a);
					gs_effect_set_texture(fade_param_b_, tex_b);
					gs_effect_set_float(fade_param_val_, plan.transition_alpha);
					const char *tech = transition_technique_name(plan.transition_type);
					while (gs_effect_loop(fade_effect_, tech))
						gs_draw_sprite(nullptr, 0, plan.canvas_width, plan.canvas_height);
					drew_crossfade = true;
				}
			}
		}

		if (!drew_crossfade) {
			render_single_video_layer(video_child, plan.video_transform, plan.canvas_width,
						  plan.canvas_height);
		}
	}

	// Top layer: Transparent Browser Layer (independent of video playback state)
	if (browser_child && plan.render_browser) {
		const uint32_t bw = obs_source_get_width(browser_child);
		const uint32_t bh = obs_source_get_height(browser_child);
		if (bw > 0 && bh > 0 && (bw != plan.canvas_width || bh != plan.canvas_height)) {
			gs_matrix_push();
			gs_matrix_scale3f(static_cast<float>(plan.canvas_width) / static_cast<float>(bw),
					  static_cast<float>(plan.canvas_height) / static_cast<float>(bh), 1.0f);
			obs_source_video_render(browser_child);
			gs_matrix_pop();
		} else {
			obs_source_video_render(browser_child);
		}
	}
}

#endif

} // namespace sm
