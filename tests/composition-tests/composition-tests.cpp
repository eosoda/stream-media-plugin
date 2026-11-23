/*
StreamMedia Engine - Canvas, Scaling, Audio & Composition Unit Tests
*/

#include "audio/audio-manager.h"
#include "canvas/canvas-manager.h"
#include "compositor/compositor.h"

#include <cmath>
#include <iostream>

using namespace sm;

#define SM_CHECK(expr)                                                                                               \
	do {                                                                                                         \
		if (!(expr)) {                                                                                       \
			std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> " << #expr << "\n";           \
			return 1;                                                                                    \
		}                                                                                                    \
	} while (false)

namespace {

bool approx_eq(float a, float b, float eps = 0.01f)
{
	return std::fabs(a - b) <= eps;
}

} // namespace

int main()
{
	// 1. Canvas Manager defaults and updates
	sm_canvas_manager_t canvas;
	SM_CHECK(canvas.width() == 1920);
	SM_CHECK(canvas.height() == 1080);
	SM_CHECK(!canvas.set_size(0, 1080));
	SM_CHECK(!canvas.set_size(1920, 1080)); // unchanged
	SM_CHECK(canvas.set_size(1080, 1920));
	SM_CHECK(canvas.width() == 1080);
	SM_CHECK(canvas.height() == 1920);

	// 2. FIT mode: 1280x720 into 1920x1080 -> exact 1.5x scale, centered, no clip
	{
		const auto r = sm_canvas_compute_transform(1920, 1080, 1280, 720, sm_scale_mode_t::SM_SCALE_FIT);
		SM_CHECK(approx_eq(r.scale_x, 1.5f));
		SM_CHECK(approx_eq(r.scale_y, 1.5f));
		SM_CHECK(approx_eq(r.draw_width, 1920.0f));
		SM_CHECK(approx_eq(r.draw_height, 1080.0f));
		SM_CHECK(approx_eq(r.x, 0.0f));
		SM_CHECK(approx_eq(r.y, 0.0f));
		SM_CHECK(!r.clip_enabled);
	}

	// FIT mode: 1080x1920 vertical video into 1920x1080 -> pillarboxed horizontally
	{
		const auto r = sm_canvas_compute_transform(1920, 1080, 1080, 1920, sm_scale_mode_t::SM_SCALE_FIT);
		SM_CHECK(approx_eq(r.scale_x, 0.5625f));
		SM_CHECK(approx_eq(r.draw_height, 1080.0f));
		SM_CHECK(approx_eq(r.draw_width, 607.5f));
		SM_CHECK(approx_eq(r.x, 656.25f));
		SM_CHECK(approx_eq(r.y, 0.0f));
		SM_CHECK(!r.clip_enabled);
	}

	// 3. COVER mode: 1080x1920 vertical video into 1920x1080 -> fills width, crops top/bottom
	{
		const auto r = sm_canvas_compute_transform(1920, 1080, 1080, 1920, sm_scale_mode_t::SM_SCALE_COVER);
		const float expected_scale = 1920.0f / 1080.0f;
		SM_CHECK(approx_eq(r.scale_x, expected_scale));
		SM_CHECK(approx_eq(r.scale_y, expected_scale));
		SM_CHECK(approx_eq(r.draw_width, 1920.0f));
		SM_CHECK(r.draw_height > 1080.0f);
		SM_CHECK(approx_eq(r.x, 0.0f));
		SM_CHECK(r.y < 0.0f);
		SM_CHECK(r.clip_enabled);
		SM_CHECK(r.clip_w == 1920);
		SM_CHECK(r.clip_h == 1080);
	}

	// 4. STRETCH mode: 1080x1920 into 1920x1080 -> fills entire canvas
	{
		const auto r = sm_canvas_compute_transform(1920, 1080, 1080, 1920, sm_scale_mode_t::SM_SCALE_STRETCH);
		SM_CHECK(approx_eq(r.draw_width, 1920.0f));
		SM_CHECK(approx_eq(r.draw_height, 1080.0f));
		SM_CHECK(approx_eq(r.scale_x, 1920.0f / 1080.0f));
		SM_CHECK(approx_eq(r.scale_y, 1080.0f / 1920.0f));
		SM_CHECK(!r.clip_enabled);
	}

	// 5. Compositor layer independence
	{
		sm_composition_input_t input;
		input.canvas_width = 1920;
		input.canvas_height = 1080;
		input.has_video_source = true;
		input.video_width = 1920;
		input.video_height = 1080;
		input.has_browser_source = true;
		input.browser_enabled = true;
		input.browser_visible = false; // hiding browser must NOT disable video

		auto plan = sm_compositor_build_plan(input);
		SM_CHECK(plan.render_video);
		SM_CHECK(!plan.render_browser);
		SM_CHECK(plan.browser_width == 1920);
		SM_CHECK(plan.browser_height == 1080);

		// Missing video must NOT disable browser layer
		input.has_video_source = false;
		input.browser_visible = true;
		plan = sm_compositor_build_plan(input);
		SM_CHECK(!plan.render_video);
		SM_CHECK(plan.render_browser);

		// End behavior: FREEZE keeps video rendered when ended; CLEAR hides video while keeping browser active
		input.has_video_source = true;
		input.video_ended_or_stopped = true;
		input.clear_video_on_end = false;
		plan = sm_compositor_build_plan(input);
		SM_CHECK(plan.render_video);
		SM_CHECK(plan.render_browser);

		input.clear_video_on_end = true;
		plan = sm_compositor_build_plan(input);
		SM_CHECK(!plan.render_video);
		SM_CHECK(plan.render_browser);

		// Crossfade double-buffer plan
		input.clear_video_on_end = false;
		input.video_ended_or_stopped = false;
		input.has_fading_video = true;
		input.fading_video_width = 1280;
		input.fading_video_height = 720;
		input.fading_scale_mode = sm_scale_mode_t::SM_SCALE_FIT;
		input.transition_alpha = 0.4f;
		plan = sm_compositor_build_plan(input);
		SM_CHECK(plan.render_video);
		SM_CHECK(plan.render_crossfade);
		SM_CHECK(approx_eq(plan.transition_alpha, 0.4f));
		SM_CHECK(approx_eq(plan.fading_transform.draw_width, 1920.0f));

		input.transition_alpha = 1.0f;
		plan = sm_compositor_build_plan(input);
		SM_CHECK(!plan.render_crossfade);

		// Extra GPU transition styles propagate into composition plan
		const sm_transition_type_t all_styles[] = {
			sm_transition_type_t::SM_TRANSITION_CROSSFADE,
			sm_transition_type_t::SM_TRANSITION_DIP_TO_BLACK,
			sm_transition_type_t::SM_TRANSITION_SLIDE_LEFT,
			sm_transition_type_t::SM_TRANSITION_WIPE_LEFT,
		};
		for (sm_transition_type_t st : all_styles) {
			input.transition_alpha = 0.5f;
			input.transition_type = st;
			plan = sm_compositor_build_plan(input);
			SM_CHECK(plan.render_crossfade);
			SM_CHECK(plan.transition_type == st);
			SM_CHECK(sm_transition_type_from_string(sm_transition_type_to_string(st)) == st);
		}
	}

	// 6. Audio Manager, anti-pop fade & VU peak checks
	{
		SM_CHECK(approx_eq(sm_audio_volume_percent_to_linear(100.0), 1.0f));
		SM_CHECK(approx_eq(sm_audio_volume_percent_to_linear(50.0), 0.5f));
		SM_CHECK(approx_eq(sm_audio_volume_percent_to_linear(0.0), 0.0f));
		SM_CHECK(approx_eq(sm_audio_volume_percent_to_linear(250.0), 1.0f));
		SM_CHECK(sm_audio_should_mute_browser(false));
		SM_CHECK(!sm_audio_should_mute_browser(true));

		SM_CHECK(approx_eq(sm_audio_evaluate_fade_gain(0, 150, true), 0.0f));
		SM_CHECK(approx_eq(sm_audio_evaluate_fade_gain(75, 150, true), 0.5f));
		SM_CHECK(approx_eq(sm_audio_evaluate_fade_gain(150, 150, true), 1.0f));
		SM_CHECK(approx_eq(sm_audio_evaluate_fade_gain(75, 150, false), 0.5f));
		SM_CHECK(approx_eq(sm_audio_evaluate_fade_gain(150, 150, false), 0.0f));

		const float samples[] = {-0.75f, 0.5f, 0.25f};
		SM_CHECK(approx_eq(sm_audio_compute_peak(samples, 3), 0.75f));
		SM_CHECK(approx_eq(sm_audio_compute_peak(nullptr, 0), 0.0f));
		SM_CHECK(approx_eq(sm_audio_linear_to_vu_meter(0.0f), 0.0f));
		SM_CHECK(approx_eq(sm_audio_linear_to_vu_meter(1.0f), 1.0f));
		SM_CHECK(sm_audio_linear_to_vu_meter(0.125f) > 0.65f && sm_audio_linear_to_vu_meter(0.125f) < 0.75f);

		sm_audio_manager_t audio;
		audio.begin_fade_in(150);
		SM_CHECK(approx_eq(audio.fade_gain(), 0.0f));
		audio.advance_fade_block(4800, 48000); // 100ms
		SM_CHECK(audio.fade_gain() > 0.5f && audio.fade_gain() < 1.0f);
		audio.advance_fade_block(4800, 48000); // +100ms -> 200ms total
		SM_CHECK(approx_eq(audio.fade_gain(), 1.0f));
		audio.begin_fade_out(100);
		audio.advance_fade_block(4800, 48000); // 100ms
		SM_CHECK(approx_eq(audio.fade_gain(), 0.0f));
		audio.reset_peak();
		SM_CHECK(approx_eq(audio.current_peak_level(), 0.0f));

		SM_CHECK(sm_audio_monitoring_from_int(0) == sm_audio_monitoring_t::SM_AUDIO_MONITOR_OFF);
		SM_CHECK(sm_audio_monitoring_from_int(1) == sm_audio_monitoring_t::SM_AUDIO_MONITOR_ONLY);
		SM_CHECK(sm_audio_monitoring_from_int(2) == sm_audio_monitoring_t::SM_AUDIO_MONITOR_AND_OUTPUT);
		SM_CHECK(sm_audio_monitoring_from_int(99) == sm_audio_monitoring_t::SM_AUDIO_MONITOR_OFF);
		SM_CHECK(audio.monitoring_mode() == sm_audio_monitoring_t::SM_AUDIO_MONITOR_OFF);
		audio.set_monitoring_mode(sm_audio_monitoring_t::SM_AUDIO_MONITOR_AND_OUTPUT);
		SM_CHECK(audio.monitoring_mode() == sm_audio_monitoring_t::SM_AUDIO_MONITOR_AND_OUTPUT);
		audio.set_monitoring_mode(sm_audio_monitoring_t::SM_AUDIO_MONITOR_ONLY);
		SM_CHECK(audio.monitoring_mode() == sm_audio_monitoring_t::SM_AUDIO_MONITOR_ONLY);
	}

	std::cout << "[PASS] composition-tests\n";
	return 0;
}
