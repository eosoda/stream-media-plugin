/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "preview/cue-preview-widget.h"

#include "browser/browser-layer.h"
#include "canvas/canvas-manager.h"
#include "overlay/overlay-template.h"
#include "video/video-engine.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <utility>

#if defined(SM_HAS_OBS) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include "stream-media.h"
#include "ui/theme.h"

#include <graphics/graphics.h>
#include <obs-module.h>
#include <obs.h>

#include <QColor>
#include <QFrame>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QIcon>
#include <QLabel>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSizePolicy>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#endif

namespace sm {

sm_cue_audio_config_t sm_cue_compute_audio_config(bool monitor_enabled, int volume_percent)
{
	sm_cue_audio_config_t cfg;
	cfg.audio_mixers = 0; // Safety invariant: never route to live/recording tracks 1-6
	cfg.muted = !monitor_enabled;
	cfg.monitor_only = monitor_enabled;
	cfg.volume_scalar = static_cast<float>(sm_clamp_volume_percent(volume_percent) / 100.0);
	return cfg;
}

int sm_cue_compute_canvas_height_16_9(int available_width)
{
	if (available_width <= 0)
		return 136;
	const int h = static_cast<int>(std::lround(static_cast<double>(available_width) * 9.0 / 16.0));
	return std::clamp(h, 110, 220);
}

#if defined(SM_HAS_OBS) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

namespace {

// Native GPU-accelerated OBS display surface embedded inside a QWidget.
class sm_obs_preview_canvas_t : public QWidget {
public:
	explicit sm_obs_preview_canvas_t(QWidget *parent = nullptr) : QWidget(parent)
	{
		setAttribute(Qt::WA_PaintOnScreen);
		setAttribute(Qt::WA_StaticContents);
		setAttribute(Qt::WA_NoSystemBackground);
		setAttribute(Qt::WA_OpaquePaintEvent);
		setAttribute(Qt::WA_DontCreateNativeAncestors);
		setAttribute(Qt::WA_NativeWindow);
		setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		setFixedHeight(136);
	}

	~sm_obs_preview_canvas_t() override { destroy_display(); }

	QPaintEngine *paintEngine() const override { return nullptr; }

	void set_auto_aspect_16_9(bool enable)
	{
		auto_aspect_16_9_ = enable;
		if (auto_aspect_16_9_ && width() > 0) {
			const int target_h = sm_cue_compute_canvas_height_16_9(width());
			if (target_h != last_auto_height_) {
				last_auto_height_ = target_h;
				setFixedHeight(target_h);
			}
		}
	}

	void set_on_click_callback(std::function<void()> cb)
	{
		on_click_cb_ = std::move(cb);
		setCursor(on_click_cb_ ? Qt::PointingHandCursor : Qt::ArrowCursor);
	}

	void set_source(obs_source_t *src)
	{
		std::lock_guard<std::mutex> lock(source_mutex_);
		source_ = src;
	}

	void set_overlay_source(obs_source_t *ovl, bool visible)
	{
		std::lock_guard<std::mutex> lock(source_mutex_);
		overlay_source_ = ovl;
		overlay_visible_ = visible;
	}

	void ensure_display()
	{
		if (display_ || !isVisible() || width() <= 0 || height() <= 0)
			return;

		const qreal dpr = devicePixelRatioF();
		const uint32_t cx = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(width() * dpr)));
		const uint32_t cy = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(height() * dpr)));

		gs_init_data init_data{};
		init_data.cx = cx;
		init_data.cy = cy;
		init_data.format = GS_BGRA;
		init_data.zsformat = GS_ZS_NONE;
		init_data.adapter = 0;
		init_data.num_backbuffers = 1;
#ifdef _WIN32
		init_data.window.hwnd = reinterpret_cast<void *>(winId());
#elif defined(__APPLE__)
		init_data.window.view = reinterpret_cast<id>(winId());
#else
		init_data.window.id = static_cast<uint32_t>(winId());
#endif

		display_ = obs_display_create(&init_data, 0xFF14171D);
		if (display_)
			obs_display_add_draw_callback(display_, &sm_obs_preview_canvas_t::draw_callback, this);
	}

	void destroy_display()
	{
		if (!display_)
			return;
		obs_display_remove_draw_callback(display_, &sm_obs_preview_canvas_t::draw_callback, this);
		obs_display_destroy(display_);
		display_ = nullptr;
	}

protected:
	void showEvent(QShowEvent *event) override
	{
		QWidget::showEvent(event);
		if (auto_aspect_16_9_ && width() > 0) {
			const int target_h = sm_cue_compute_canvas_height_16_9(width());
			if (target_h != last_auto_height_) {
				last_auto_height_ = target_h;
				setFixedHeight(target_h);
			}
		}
		ensure_display();
	}

	void hideEvent(QHideEvent *event) override
	{
		destroy_display();
		QWidget::hideEvent(event);
	}

	void resizeEvent(QResizeEvent *event) override
	{
		QWidget::resizeEvent(event);
		if (auto_aspect_16_9_ && width() > 0) {
			const int target_h = sm_cue_compute_canvas_height_16_9(width());
			if (target_h != last_auto_height_) {
				last_auto_height_ = target_h;
				setFixedHeight(target_h);
			}
		}
		if (display_ && width() > 0 && height() > 0) {
			const qreal dpr = devicePixelRatioF();
			const uint32_t cx = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(width() * dpr)));
			const uint32_t cy = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(height() * dpr)));
			obs_display_resize(display_, cx, cy);
		} else if (isVisible()) {
			ensure_display();
		}
	}

	void paintEvent(QPaintEvent *) override
	{
		if (!display_ && isVisible())
			ensure_display();
	}

	void mousePressEvent(QMouseEvent *event) override
	{
		if (event && event->button() == Qt::LeftButton && on_click_cb_) {
			on_click_cb_();
			event->accept();
			return;
		}
		QWidget::mousePressEvent(event);
	}

private:
	static void draw_callback(void *param, uint32_t cx, uint32_t cy)
	{
		auto *self = static_cast<sm_obs_preview_canvas_t *>(param);
		if (!self || cx == 0 || cy == 0)
			return;

		obs_source_t *src = nullptr;
		obs_source_t *ovl = nullptr;
		bool ovl_visible = false;
		{
			std::lock_guard<std::mutex> lock(self->source_mutex_);
			if (self->source_)
				src = obs_source_get_ref(self->source_);
			if (self->overlay_source_ && self->overlay_visible_) {
				ovl = obs_source_get_ref(self->overlay_source_);
				ovl_visible = true;
			}
		}
		if (!src && !ovl)
			return;

		if (src) {
			const uint32_t src_w = obs_source_get_width(src);
			const uint32_t src_h = obs_source_get_height(src);
			if (src_w > 0 && src_h > 0) {
				const sm_transform_rect_t tr =
					sm_canvas_compute_transform(cx, cy, src_w, src_h, sm_scale_mode_t::SM_SCALE_FIT);
				gs_viewport_push();
				gs_projection_push();
				gs_ortho(0.0f, static_cast<float>(src_w), 0.0f, static_cast<float>(src_h), -100.0f,
					 100.0f);
				gs_set_viewport(static_cast<int>(std::lround(tr.x)), static_cast<int>(std::lround(tr.y)),
						std::max(1, static_cast<int>(std::lround(tr.draw_width))),
						std::max(1, static_cast<int>(std::lround(tr.draw_height))));
				obs_source_video_render(src);
				gs_projection_pop();
				gs_viewport_pop();
			}
			obs_source_release(src);
		}

		if (ovl && ovl_visible) {
			const uint32_t ow = obs_source_get_width(ovl);
			const uint32_t oh = obs_source_get_height(ovl);
			if (ow > 0 && oh > 0) {
				const sm_transform_rect_t otr =
					sm_canvas_compute_transform(cx, cy, ow, oh, sm_scale_mode_t::SM_SCALE_FIT);
				gs_viewport_push();
				gs_projection_push();
				gs_ortho(0.0f, static_cast<float>(ow), 0.0f, static_cast<float>(oh), -100.0f, 100.0f);
				gs_set_viewport(static_cast<int>(std::lround(otr.x)),
						static_cast<int>(std::lround(otr.y)),
						std::max(1, static_cast<int>(std::lround(otr.draw_width))),
						std::max(1, static_cast<int>(std::lround(otr.draw_height))));
				obs_source_video_render(ovl);
				gs_projection_pop();
				gs_viewport_pop();
			}
			obs_source_release(ovl);
		} else if (ovl) {
			obs_source_release(ovl);
		}
	}

	std::mutex source_mutex_;
	obs_source_t *source_ = nullptr;
	obs_source_t *overlay_source_ = nullptr;
	bool overlay_visible_ = false;
	obs_display_t *display_ = nullptr;
	bool auto_aspect_16_9_ = false;
	int last_auto_height_ = 136;
	std::function<void()> on_click_cb_;
};

// Shared isolated transparent browser_source manager for Cue & Trim GPU previews.
// Safety invariant: audio_mixers == 0 and muted == true so preview overlays never leak audio.
class sm_preview_overlay_helper_t {
public:
	~sm_preview_overlay_helper_t() { release(nullptr); }

	bool has_overlay() const { return ovl_source_ != nullptr; }
	bool needs_replay() const { return replay_ticks_left_ > 0 && !template_payload_.empty(); }
	bool is_visible() const { return visible_; }

	void set_visible(sm_obs_preview_canvas_t *canvas, bool visible)
	{
		visible_ = visible;
		if (canvas)
			canvas->set_overlay_source(ovl_source_, visible_ && ovl_source_ != nullptr);
	}

	void apply(const sm_playlist_item_t *item, const sm_browser_settings_t *source_browser,
		   sm_obs_preview_canvas_t *canvas)
	{
		release(canvas);
		if (!item)
			return;

		sm_browser_settings_t bs;
		if (source_browser)
			bs = *source_browser;

		bool use_browser = false;
		bool is_template = false;
		std::string tpl_id;
		switch (item->overlay_mode) {
		case sm_item_overlay_mode_t::SM_ITEM_OVERLAY_DISABLED:
			return;
		case sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER:
			if (!item->overlay_visible ||
			    (item->overlay_url.empty() && item->overlay_local_file.empty()))
				return;
			use_browser = true;
			bs.is_local_file = item->overlay_is_local_file;
			bs.url = item->overlay_url;
			bs.local_file = item->overlay_local_file;
			break;
		case sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE:
			is_template = true;
			tpl_id = !item->overlay_template_id.empty() ? item->overlay_template_id : bs.template_id;
			break;
		case sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT:
		default:
			if (item->use_custom_overlay) {
				if (!item->overlay_visible ||
				    (item->overlay_url.empty() && item->overlay_local_file.empty()))
					return;
				use_browser = true;
				bs.is_local_file = item->overlay_is_local_file;
				bs.url = item->overlay_url;
				bs.local_file = item->overlay_local_file;
			} else if (!source_browser || !bs.enabled) {
				return;
			} else if (bs.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE) {
				is_template = true;
				tpl_id = bs.template_id;
			} else if (bs.visible && (!bs.url.empty() || !bs.local_file.empty())) {
				use_browser = true;
			}
			break;
		}

		if (is_template) {
			if (tpl_id.empty())
				return;
			const auto reg = sm_get_all_overlay_templates();
			const sm_overlay_template_def_t *tpl_def = sm_template_find_by_id(reg, tpl_id);
			if (!tpl_def || tpl_def->html_path.empty())
				return;
			const bool item_has_entries = sm_template_data_total_entries(item->overlay_template_data) > 0;
			const bool src_has_entries =
				source_browser && sm_template_data_total_entries(source_browser->template_data) > 0;
			if (!item_has_entries && !src_has_entries)
				return;
			sm_template_data_t preview_data =
				item_has_entries ? item->overlay_template_data : source_browser->template_data;
			sm_template_show_armed_or_first(&preview_data, preview_data.links_enabled);
			const auto opts = sm_template_resolve_options(
				tpl_def, source_browser ? &source_browser->template_data : nullptr,
				&item->overlay_template_data);
			template_payload_ = sm_template_build_js_event_json(
				1, tpl_def->id, item->id, true, false, tpl_def, preview_data, opts);
			bs.is_local_file = true;
			bs.local_file = tpl_def->html_path;
			use_browser = true;
		} else {
			template_payload_.clear();
		}

		if (!use_browser)
			return;
		if (bs.is_local_file && bs.local_file.empty())
			return;
		if (!bs.is_local_file && bs.url.empty())
			return;

		const uint32_t target_w = bs.auto_resolution ? SM_DEFAULT_CANVAS_WIDTH
							     : std::max<uint32_t>(16, bs.width);
		const uint32_t target_h = bs.auto_resolution ? SM_DEFAULT_CANVAS_HEIGHT
							     : std::max<uint32_t>(16, bs.height);

		obs_data_t *s = obs_data_create();
		obs_data_set_bool(s, "is_local_file", bs.is_local_file);
		obs_data_set_string(s, "url", bs.url.empty() ? "about:blank" : bs.url.c_str());
		obs_data_set_string(s, "local_file", bs.local_file.c_str());
		obs_data_set_int(s, "width", target_w);
		obs_data_set_int(s, "height", target_h);
		obs_data_set_bool(s, "fps_custom", true);
		obs_data_set_int(s, "fps", sm_clamp_fps(bs.fps));
		obs_data_set_string(s, "css", sm_browser_build_css(true).c_str());
		obs_data_set_bool(s, "shutdown", false);
		obs_data_set_bool(s, "restart_when_active", false);
		obs_data_set_bool(s, "reroute_audio", false);
		ovl_source_ = obs_source_create_private("browser_source", "StreamMedia Preview Overlay", s);
		obs_data_release(s);
		if (!ovl_source_)
			return;

		obs_source_set_audio_mixers(ovl_source_, 0);
		obs_source_set_muted(ovl_source_, true);
		obs_source_set_monitoring_type(ovl_source_, OBS_MONITORING_TYPE_NONE);

		obs_source_inc_showing(ovl_source_);
		showing_inc_ = true;
		obs_source_inc_active(ovl_source_);
		active_inc_ = true;

		if (!template_payload_.empty()) {
			dispatch_template_js();
			replay_ticks_left_ = 6;
		}
		if (canvas)
			canvas->set_overlay_source(ovl_source_, visible_);
	}

	void tick_replay()
	{
		if (replay_ticks_left_ <= 0 || !ovl_source_ || template_payload_.empty())
			return;
		--replay_ticks_left_;
		dispatch_template_js();
	}

	void release(sm_obs_preview_canvas_t *canvas)
	{
		if (canvas)
			canvas->set_overlay_source(nullptr, false);
		replay_ticks_left_ = 0;
		template_payload_.clear();
		if (!ovl_source_)
			return;
		obs_source_set_monitoring_type(ovl_source_, OBS_MONITORING_TYPE_NONE);
		if (active_inc_) {
			obs_source_dec_active(ovl_source_);
			active_inc_ = false;
		}
		if (showing_inc_) {
			obs_source_dec_showing(ovl_source_);
			showing_inc_ = false;
		}
		obs_source_release(ovl_source_);
		ovl_source_ = nullptr;
	}

private:
	void dispatch_template_js()
	{
		if (!ovl_source_ || template_payload_.empty())
			return;
		proc_handler_t *ph = obs_source_get_proc_handler(ovl_source_);
		if (!ph)
			return;
		calldata_t cd{};
		calldata_set_string(&cd, "eventName", "streammedia:template");
		calldata_set_string(&cd, "jsonString", template_payload_.c_str());
		proc_handler_call(ph, "javascript_event", &cd);
		calldata_free(&cd);
	}

	obs_source_t *ovl_source_ = nullptr;
	bool showing_inc_ = false;
	bool active_inc_ = false;
	bool visible_ = true;
	int replay_ticks_left_ = 0;
	std::string template_payload_;
};

} // namespace

struct sm_cue_preview_panel_t::impl_t {
	QPointer<QFrame> card;
	QPointer<QLabel> badge_label;
	QPointer<QPushButton> gc_toggle_btn;
	QPointer<sm_obs_preview_canvas_t> canvas;
	QPointer<QLabel> title_label;
	QPointer<QPushButton> close_btn;
	QPointer<QWidget> seek_row_widget;
	QPointer<sm_click_slider_t> seek_slider;
	QPointer<QLabel> time_label;
	QPointer<QPushButton> play_pause_btn;
	QPointer<QPushButton> monitor_btn;
	QPointer<QPushButton> take_btn;
	QPointer<QPushButton> take_here_btn;
	QPointer<QWidget> vol_row_widget;
	QPointer<QLabel> vol_lbl;
	QPointer<sm_click_slider_t> volume_slider;
	QPointer<QLabel> volume_label;
	QPointer<QTimer> poll_timer;

	obs_source_t *cue_source = nullptr;
	sm_preview_overlay_helper_t overlay;
	bool is_image_item = false;
	bool showing_incremented = false;
	bool active_incremented = false;
	std::string current_item_id;
	int64_t trim_in_ms = 0;
	int64_t trim_out_ms = 0;
	int64_t cue_remaining_ms = 0;
	int64_t cached_duration_ms = 0;
	bool trim_seek_done = false;
	bool seeking = false;
	bool monitor_enabled = false;
	int volume_percent = 100;
	bool is_playing_icon = false;
	bool shut_down = false;

	std::function<void(const std::string &)> on_take_cb;
	std::function<void(const std::string &, int64_t)> on_take_at_cb;

	void persist_global_volume(int vol)
	{
		const int clamped = static_cast<int>(sm_clamp_volume_percent(vol));
		sm_global_config_t cfg = sm_global_config_get();
		if (cfg.cue_preview_volume != clamped) {
			cfg.cue_preview_volume = clamped;
			sm_global_config_set(cfg);
			sm_global_config_save_default();
		}
	}

	void apply_audio_policy()
	{
		if (!cue_source || is_image_item)
			return;
		const sm_cue_audio_config_t policy = sm_cue_compute_audio_config(monitor_enabled, volume_percent);
		obs_source_set_audio_mixers(cue_source, policy.audio_mixers);
		obs_source_set_volume(cue_source, policy.volume_scalar);
		obs_source_set_muted(cue_source, policy.muted);
		obs_source_set_monitoring_type(cue_source, policy.monitor_only ? OBS_MONITORING_TYPE_MONITOR_ONLY
									       : OBS_MONITORING_TYPE_NONE);
	}

	void update_monitor_btn_style()
	{
		if (!monitor_btn || !card)
			return;
		const sm_theme_tokens_t th = sm_theme_from_widget(card);
		if (monitor_enabled) {
			monitor_btn->setIcon(make_dock_icon(sm_dock_icon_t::Headphones, QColor("#ffffff"), 16));
			monitor_btn->setStyleSheet(
				QString("QPushButton { padding: 0px; min-width: 0px; min-height: 0px; border-radius: 4px; "
					"background-color: %1; border: 1px solid %2; }")
					.arg(sm_qs(th.prv), sm_qs(th.prv_border)));
		} else {
			monitor_btn->setIcon(
				make_dock_icon(sm_dock_icon_t::Headphones, QColor(sm_qs(th.icon_muted)), 16));
			monitor_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; min-height: 0px; }");
		}
	}

	void apply_theme()
	{
		if (!card)
			return;
		const sm_theme_tokens_t th = sm_theme_from_widget(card);
		card->setStyleSheet(QString("QFrame { border: 1px solid %1; border-top: 3px solid %2; "
					    "border-radius: 6px; background-color: %3; }")
					    .arg(sm_qs(th.border), sm_qs(th.prv), sm_qs(th.prv_bg)));
		if (badge_label) {
			badge_label->setStyleSheet(
				QString("border: none; padding: 2px 6px; border-radius: 3px; font-size: 10px; "
					"font-weight: 700; background-color: %1; color: %2;")
					.arg(sm_qs(th.prv_soft_bg), sm_qs(th.prv_soft_text)));
		}
		if (title_label) {
			title_label->setStyleSheet(
				QString("border: none; background: transparent; font-size: 11px; "
					"font-weight: 600; color: %1;")
					.arg(sm_qs(th.text_primary)));
		}
		if (close_btn)
			close_btn->setIcon(make_dock_icon(sm_dock_icon_t::Close, QColor(sm_qs(th.icon_muted)), 14));
		if (seek_slider)
			seek_slider->setStyleSheet(make_slim_slider_style(sm_qs(th.prv), th));
		if (volume_slider)
			volume_slider->setStyleSheet(make_slim_slider_style(sm_qs(th.prv), th));
		if (time_label) {
			time_label->setStyleSheet(
				QString("border: none; background: transparent; font-size: 10px; color: %1; "
					"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
					.arg(sm_qs(th.text_secondary)));
		}
		if (vol_lbl) {
			vol_lbl->setStyleSheet(
				QString("border: none; background: transparent; font-size: 10px; color: %1;")
					.arg(sm_qs(th.text_muted)));
		}
		if (volume_label) {
			volume_label->setStyleSheet(
				QString("border: none; background: transparent; font-size: 10px; color: %1; "
					"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
					.arg(sm_qs(th.text_secondary)));
		}
		if (play_pause_btn) {
			play_pause_btn->setIcon(make_dock_icon(
				is_playing_icon ? sm_dock_icon_t::Pause : sm_dock_icon_t::Play,
				QColor(sm_qs(th.icon_primary)), 16));
		}
		if (take_btn) {
			take_btn->setStyleSheet(
				QString("QPushButton { background-color: %1; color: #ffffff; font-weight: 700; "
					"font-size: 11px; padding: 0px 8px; min-width: 0px; min-height: 0px; border-radius: 4px; }"
					"QPushButton:hover { background-color: %2; }")
					.arg(sm_qs(th.pgm), sm_qs(th.pgm_hover)));
		}
		if (take_here_btn) {
			take_here_btn->setStyleSheet(
				QString("QPushButton { background-color: %1; color: #ffffff; font-weight: 700; "
					"font-size: 11px; padding: 0px 8px; min-width: 0px; min-height: 0px; border-radius: 4px; }"
					"QPushButton:hover { background-color: %2; }")
					.arg(sm_qs(th.accent), sm_qs(th.accent_hover)));
		}
		if (gc_toggle_btn) {
			const bool gc_on = overlay.is_visible();
			gc_toggle_btn->setStyleSheet(
				QString("QPushButton { padding: 1px 6px; min-width: 0px; min-height: 0px; "
					"border-radius: 3px; font-size: 10px; font-weight: 700; "
					"background-color: %1; border: 1px solid %2; color: %3; }")
					.arg(sm_qs(gc_on ? th.accent_bg : th.surface_pill),
					     sm_qs(gc_on ? th.accent_border : th.border_subtle),
					     sm_qs(gc_on ? th.accent_text : th.text_muted)));
		}
		update_monitor_btn_style();
	}

	void toggle_play_pause()
	{
		if (!cue_source || is_image_item)
			return;
		const enum obs_media_state st = obs_source_media_get_state(cue_source);
		if (st == OBS_MEDIA_STATE_ENDED || st == OBS_MEDIA_STATE_STOPPED) {
			trim_seek_done = false;
			obs_source_media_restart(cue_source);
		} else {
			obs_source_media_play_pause(cue_source, st == OBS_MEDIA_STATE_PLAYING);
		}
	}

	void release_source()
	{
		overlay.release(canvas);
		if (canvas)
			canvas->set_source(nullptr);
		if (!cue_source)
			return;
		if (!is_image_item) {
			obs_source_media_stop(cue_source);
			obs_source_set_monitoring_type(cue_source, OBS_MONITORING_TYPE_NONE);
		}
		if (active_incremented) {
			obs_source_dec_active(cue_source);
			active_incremented = false;
		}
		if (showing_incremented) {
			obs_source_dec_showing(cue_source);
			showing_incremented = false;
		}
		obs_source_release(cue_source);
		cue_source = nullptr;
	}

	void poll_tick()
	{
		overlay.tick_replay();
		if (is_image_item) {
			if (!overlay.needs_replay() && poll_timer && poll_timer->isActive())
				poll_timer->stop();
			return;
		}
		if (!cue_source || !card || !card->isVisible())
			return;

		const enum obs_media_state st = obs_source_media_get_state(cue_source);
		const int64_t pos_ms = std::max<int64_t>(0, obs_source_media_get_time(cue_source));
		const int64_t dur_ms = std::max<int64_t>(0, obs_source_media_get_duration(cue_source));
		cached_duration_ms = dur_ms;

		if (!trim_seek_done && trim_in_ms > 0 && dur_ms > 0 &&
		    (st == OBS_MEDIA_STATE_PLAYING || st == OBS_MEDIA_STATE_PAUSED)) {
			trim_seek_done = true;
			if (pos_ms + 250 < trim_in_ms)
				obs_source_media_set_time(cue_source, std::min(trim_in_ms, dur_ms));
		}

		if (st == OBS_MEDIA_STATE_PLAYING && trim_out_ms > 0 && dur_ms > 0) {
			const int64_t eff_out = std::min(trim_out_ms, dur_ms);
			if (pos_ms >= eff_out)
				obs_source_media_play_pause(cue_source, true);
		}

		const bool playing = (st == OBS_MEDIA_STATE_PLAYING);
		if (playing != is_playing_icon && play_pause_btn && card) {
			is_playing_icon = playing;
			const sm_theme_tokens_t th = sm_theme_from_widget(card);
			play_pause_btn->setIcon(make_dock_icon(playing ? sm_dock_icon_t::Pause : sm_dock_icon_t::Play,
							      QColor(sm_qs(th.icon_primary)), 16));
		}

		if (time_label)
			time_label->setText(QString("%1 / %2").arg(format_ms(pos_ms), format_ms(dur_ms)));

		if (seek_slider) {
			seek_slider->set_timeline_markers(dur_ms, trim_in_ms, trim_out_ms, cue_remaining_ms);
			if (!seeking) {
				int slider_pos = 0;
				if (dur_ms > 0) {
					slider_pos = static_cast<int>(
						std::clamp<int64_t>((pos_ms * 1000) / dur_ms, 0, 1000));
				}
				seek_slider->setValue(slider_pos);
			}
		}
	}
};

sm_cue_preview_panel_t::sm_cue_preview_panel_t(QWidget *parent) : impl_(new impl_t())
{
	auto *card = new QFrame(parent);
	card->setFrameShape(QFrame::StyledPanel);
	card->setVisible(false);
	impl_->card = card;

	auto *root = new QVBoxLayout(card);
	root->setContentsMargins(6, 6, 6, 6);
	root->setSpacing(5);

	// Header: PRV · CUE badge + title + close button
	auto *hdr = new QHBoxLayout();
	hdr->setSpacing(6);

	impl_->badge_label = new QLabel(QString::fromUtf8(obs_module_text("DockCueBadge")), card);
	hdr->addWidget(impl_->badge_label);

	impl_->gc_toggle_btn = new QPushButton("GC", card);
	impl_->gc_toggle_btn->setCheckable(true);
	impl_->gc_toggle_btn->setChecked(true);
	impl_->gc_toggle_btn->setFixedHeight(18);
	impl_->gc_toggle_btn->setCursor(Qt::PointingHandCursor);
	impl_->gc_toggle_btn->setToolTip(QString::fromUtf8(obs_module_text("DockCueOverlayToggleTooltip")));
	impl_->gc_toggle_btn->setVisible(false);
	QObject::connect(impl_->gc_toggle_btn, &QPushButton::toggled, [this](bool checked) {
		if (!impl_)
			return;
		impl_->overlay.set_visible(impl_->canvas, checked);
		impl_->apply_theme();
	});
	hdr->addWidget(impl_->gc_toggle_btn);

	impl_->title_label = new QLabel("", card);
	impl_->title_label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	impl_->title_label->setMinimumWidth(0);
	hdr->addWidget(impl_->title_label, 1);

	impl_->close_btn = new QPushButton(card);
	impl_->close_btn->setFixedSize(22, 22);
	impl_->close_btn->setIconSize(QSize(12, 12));
	impl_->close_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; min-height: 0px; }");
	impl_->close_btn->setToolTip(QString::fromUtf8(obs_module_text("DockCueCloseTooltip")));
	QObject::connect(impl_->close_btn, &QPushButton::clicked, [this]() { clear_and_hide(); });
	hdr->addWidget(impl_->close_btn);
	root->addLayout(hdr);

	// Adaptive 16:9 GPU Preview Canvas (click to Play/Pause for videos)
	impl_->canvas = new sm_obs_preview_canvas_t(card);
	impl_->canvas->set_auto_aspect_16_9(true);
	root->addWidget(impl_->canvas);

	// Seek slider + monospace time
	impl_->seek_row_widget = new QWidget(card);
	impl_->seek_row_widget->setStyleSheet("background: transparent;");
	auto *seek_row = new QHBoxLayout(impl_->seek_row_widget);
	seek_row->setContentsMargins(0, 0, 0, 0);
	seek_row->setSpacing(6);
	impl_->seek_slider = new sm_click_slider_t(Qt::Horizontal, impl_->seek_row_widget);
	impl_->seek_slider->setRange(0, 1000);
	QObject::connect(impl_->seek_slider, &QSlider::sliderPressed, [this]() {
		if (impl_)
			impl_->seeking = true;
	});
	QObject::connect(impl_->seek_slider, &QSlider::sliderReleased, [this]() {
		if (!impl_)
			return;
		impl_->seeking = false;
		if (impl_->cue_source && !impl_->is_image_item && impl_->cached_duration_ms > 0) {
			const int64_t target_ms =
				(static_cast<int64_t>(impl_->seek_slider->value()) * impl_->cached_duration_ms) / 1000;
			obs_source_media_set_time(impl_->cue_source, target_ms);
		}
	});
	seek_row->addWidget(impl_->seek_slider, 1);

	impl_->time_label = new QLabel("00:00 / 00:00", impl_->seek_row_widget);
	seek_row->addWidget(impl_->time_label);
	root->addWidget(impl_->seek_row_widget);

	// Controls: Play/Pause + Headphone Monitor + Quick [In] / [Out] + Take to Program
	auto *ctrl_row = new QHBoxLayout();
	ctrl_row->setSpacing(4);

	impl_->play_pause_btn = new QPushButton(card);
	impl_->play_pause_btn->setFixedSize(26, 24);
	impl_->play_pause_btn->setIconSize(QSize(14, 14));
	impl_->play_pause_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; min-height: 0px; }");
	QObject::connect(impl_->play_pause_btn, &QPushButton::clicked, [this]() {
		if (impl_)
			impl_->toggle_play_pause();
	});
	ctrl_row->addWidget(impl_->play_pause_btn);

	impl_->monitor_btn = new QPushButton(card);
	impl_->monitor_btn->setFixedSize(26, 24);
	impl_->monitor_btn->setCheckable(true);
	impl_->monitor_btn->setChecked(false);
	impl_->monitor_btn->setIconSize(QSize(14, 14));
	impl_->monitor_btn->setToolTip(QString::fromUtf8(obs_module_text("DockCueMonitorTooltip")));
	QObject::connect(impl_->monitor_btn, &QPushButton::clicked, [this](bool checked) {
		if (!impl_)
			return;
		impl_->monitor_enabled = checked;
		impl_->apply_audio_policy();
		impl_->update_monitor_btn_style();
	});
	ctrl_row->addWidget(impl_->monitor_btn);

	impl_->take_btn = new QPushButton(QString::fromUtf8(obs_module_text("DockCueTakeBtn")), card);
	impl_->take_btn->setFixedHeight(24);
	QObject::connect(impl_->take_btn, &QPushButton::clicked, [this]() {
		if (!impl_ || impl_->current_item_id.empty())
			return;
		const std::string item_id = impl_->current_item_id;
		const auto cb = impl_->on_take_cb;
		clear_and_hide();
		if (cb)
			cb(item_id);
	});
	ctrl_row->addWidget(impl_->take_btn, 1);

	impl_->take_here_btn = new QPushButton(QString::fromUtf8(obs_module_text("DockCueTakeHereBtn")), card);
	impl_->take_here_btn->setFixedHeight(24);
	impl_->take_here_btn->setToolTip(QString::fromUtf8(obs_module_text("DockCueTakeHereBtnTooltip")));
	QObject::connect(impl_->take_here_btn, &QPushButton::clicked, [this]() {
		if (!impl_ || impl_->current_item_id.empty())
			return;
		const std::string item_id = impl_->current_item_id;
		int64_t pos_ms = 0;
		if (impl_->cue_source)
			pos_ms = obs_source_media_get_time(impl_->cue_source);
		const auto cb = impl_->on_take_at_cb;
		clear_and_hide();
		if (cb)
			cb(item_id, pos_ms);
	});
	ctrl_row->addWidget(impl_->take_here_btn, 1);
	root->addLayout(ctrl_row);

	// Global preview volume row
	impl_->vol_row_widget = new QWidget(card);
	impl_->vol_row_widget->setStyleSheet("background: transparent;");
	auto *vol_row = new QHBoxLayout(impl_->vol_row_widget);
	vol_row->setContentsMargins(0, 0, 0, 0);
	vol_row->setSpacing(6);
	impl_->vol_lbl = new QLabel("Vol", impl_->vol_row_widget);
	vol_row->addWidget(impl_->vol_lbl);

	impl_->volume_percent = static_cast<int>(sm_clamp_volume_percent(sm_global_config_get().cue_preview_volume));
	impl_->volume_slider = new sm_click_slider_t(Qt::Horizontal, impl_->vol_row_widget);
	impl_->volume_slider->setRange(0, 100);
	impl_->volume_slider->setValue(impl_->volume_percent);
	QObject::connect(impl_->volume_slider, &QSlider::valueChanged, [this](int val) {
		if (!impl_)
			return;
		impl_->volume_percent = static_cast<int>(sm_clamp_volume_percent(val));
		if (impl_->volume_label)
			impl_->volume_label->setText(QString("%1%").arg(impl_->volume_percent));
		if (impl_->cue_source && !impl_->is_image_item)
			obs_source_set_volume(impl_->cue_source, static_cast<float>(impl_->volume_percent) / 100.0f);
	});
	QObject::connect(impl_->volume_slider, &QSlider::sliderReleased, [this]() {
		if (impl_)
			impl_->persist_global_volume(impl_->volume_percent);
	});
	vol_row->addWidget(impl_->volume_slider, 1);

	impl_->volume_label = new QLabel(QString("%1%").arg(impl_->volume_percent), impl_->vol_row_widget);
	impl_->volume_label->setMinimumWidth(30);
	impl_->volume_label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	vol_row->addWidget(impl_->volume_label);
	root->addWidget(impl_->vol_row_widget);

	impl_->poll_timer = new QTimer(card);
	impl_->poll_timer->setInterval(120);
	QObject::connect(impl_->poll_timer, &QTimer::timeout, [this]() {
		if (impl_)
			impl_->poll_tick();
	});

	impl_->apply_theme();
}

sm_cue_preview_panel_t::~sm_cue_preview_panel_t()
{
	shutdown();
	delete impl_;
	impl_ = nullptr;
}

QWidget *sm_cue_preview_panel_t::widget() const
{
	return impl_ ? impl_->card.data() : nullptr;
}

void sm_cue_preview_panel_t::set_on_take_callback(std::function<void(const std::string &item_id)> cb)
{
	if (impl_)
		impl_->on_take_cb = std::move(cb);
}

void sm_cue_preview_panel_t::set_on_take_at_callback(std::function<void(const std::string &item_id, int64_t position_ms)> cb)
{
	if (impl_)
		impl_->on_take_at_cb = std::move(cb);
}

void sm_cue_preview_panel_t::refresh_theme()
{
	if (impl_)
		impl_->apply_theme();
}

void sm_cue_preview_panel_t::load_item(const sm_playlist_item_t &item, const sm_browser_settings_t *source_browser)
{
	if (!impl_ || impl_->shut_down || item.file_path.empty())
		return;

	impl_->release_source();

	impl_->current_item_id = item.id;
	impl_->is_image_item = (item.item_type == sm_item_type_t::SM_ITEM_IMAGE);
	impl_->trim_in_ms = impl_->is_image_item ? 0 : std::max<int64_t>(0, item.trim_in_ms);
	impl_->trim_out_ms = impl_->is_image_item ? 0 : std::max<int64_t>(0, item.trim_out_ms);
	impl_->cue_remaining_ms = impl_->is_image_item ? 0 : std::max<int64_t>(0, item.cue_remaining_ms);
	impl_->cached_duration_ms = 0;
	impl_->trim_seek_done = false;
	impl_->is_playing_icon = false;

	impl_->monitor_enabled = false;
	impl_->volume_percent = static_cast<int>(sm_clamp_volume_percent(sm_global_config_get().cue_preview_volume));
	if (impl_->volume_slider) {
		impl_->volume_slider->blockSignals(true);
		impl_->volume_slider->setValue(impl_->volume_percent);
		impl_->volume_slider->blockSignals(false);
	}
	if (impl_->volume_label)
		impl_->volume_label->setText(QString("%1%").arg(impl_->volume_percent));
	if (impl_->monitor_btn)
		impl_->monitor_btn->setChecked(false);
	impl_->update_monitor_btn_style();

	if (impl_->badge_label) {
		impl_->badge_label->setText(
			impl_->is_image_item
				? QString("%1 · %2")
					  .arg(QString::fromUtf8(obs_module_text("DockCueBadge")),
					       QString::fromUtf8(obs_module_text("ItemImageChip")))
				: QString::fromUtf8(obs_module_text("DockCueBadge")));
	}

	if (impl_->title_label)
		impl_->title_label->setText(QString::fromUtf8(item.title.c_str()));
	if (impl_->time_label)
		impl_->time_label->setText("00:00 / 00:00");
	if (impl_->seek_slider)
		impl_->seek_slider->setValue(0);

	const bool show_video_ctrls = !impl_->is_image_item;
	if (impl_->seek_row_widget)
		impl_->seek_row_widget->setVisible(show_video_ctrls);
	if (impl_->play_pause_btn)
		impl_->play_pause_btn->setVisible(show_video_ctrls);
	if (impl_->monitor_btn)
		impl_->monitor_btn->setVisible(show_video_ctrls);
	if (impl_->vol_row_widget)
		impl_->vol_row_widget->setVisible(show_video_ctrls);

	obs_data_t *s = obs_data_create();
	if (impl_->is_image_item) {
		obs_data_set_string(s, "file", item.file_path.c_str());
		obs_data_set_bool(s, "unload", false);
		impl_->cue_source = obs_source_create_private("image_source", "StreamMedia Cue Image Preview", s);
	} else {
		obs_data_set_bool(s, "is_local_file", true);
		obs_data_set_string(s, "local_file", item.file_path.c_str());
		obs_data_set_bool(s, "looping", false);
		obs_data_set_bool(s, "restart_on_activate", false);
		obs_data_set_bool(s, "clear_on_media_end", false);
		obs_data_set_bool(s, "close_when_inactive", false);
		obs_data_set_bool(s, "hw_decode", true);
		impl_->cue_source = obs_source_create_private("ffmpeg_source", "StreamMedia Cue Preview", s);
	}
	obs_data_release(s);

	if (!impl_->cue_source)
		return;

	impl_->apply_audio_policy();
	obs_source_inc_showing(impl_->cue_source);
	impl_->showing_incremented = true;
	obs_source_inc_active(impl_->cue_source);
	impl_->active_incremented = true;

	impl_->overlay.set_visible(impl_->canvas, true);
	impl_->overlay.apply(&item, source_browser, impl_->canvas);
	if (impl_->gc_toggle_btn) {
		const bool has_ovl = impl_->overlay.has_overlay();
		impl_->gc_toggle_btn->blockSignals(true);
		impl_->gc_toggle_btn->setChecked(true);
		impl_->gc_toggle_btn->blockSignals(false);
		impl_->gc_toggle_btn->setVisible(has_ovl);
	}
	impl_->apply_theme();

	if (impl_->card)
		impl_->card->setVisible(true);
	if (impl_->canvas) {
		if (impl_->is_image_item) {
			impl_->canvas->set_on_click_callback(nullptr);
			impl_->canvas->setToolTip(QString());
		} else {
			impl_->canvas->set_on_click_callback([this]() {
				if (impl_)
					impl_->toggle_play_pause();
			});
			impl_->canvas->setToolTip(QString::fromUtf8(obs_module_text("DockCueCanvasPlayTooltip")));
		}
		impl_->canvas->set_source(impl_->cue_source);
		impl_->canvas->ensure_display();
	}

	if (!impl_->is_image_item) {
		obs_source_media_restart(impl_->cue_source);
		if (impl_->poll_timer && !impl_->poll_timer->isActive())
			impl_->poll_timer->start();
	} else if (impl_->overlay.needs_replay()) {
		if (impl_->poll_timer && !impl_->poll_timer->isActive())
			impl_->poll_timer->start();
	} else if (impl_->poll_timer && impl_->poll_timer->isActive()) {
		impl_->poll_timer->stop();
	}
}

void sm_cue_preview_panel_t::clear_and_hide()
{
	if (!impl_)
		return;
	if (impl_->poll_timer && impl_->poll_timer->isActive())
		impl_->poll_timer->stop();

	impl_->current_item_id.clear();
	impl_->cached_duration_ms = 0;

	if (impl_->canvas) {
		impl_->canvas->set_on_click_callback(nullptr);
		impl_->canvas->destroy_display();
	}
	impl_->release_source();

	if (impl_->card)
		impl_->card->setVisible(false);
}

void sm_cue_preview_panel_t::shutdown()
{
	if (!impl_ || impl_->shut_down)
		return;
	impl_->shut_down = true;
	clear_and_hide();
}

bool sm_cue_preview_panel_t::is_open() const
{
	return impl_ && impl_->card && impl_->card->isVisible() && !impl_->current_item_id.empty();
}

// ---- Reusable Trim Preview Panel for Item Configuration Dialog ----

struct sm_trim_preview_panel_t::impl_t {
	QPointer<QFrame> card;
	QPointer<sm_obs_preview_canvas_t> canvas;
	QPointer<sm_click_slider_t> seek_slider;
	QPointer<QLabel> time_label;
	QPointer<QPushButton> play_pause_btn;
	QPointer<QPushButton> monitor_btn;
	QPointer<QPushButton> test_btn;
	std::vector<QPointer<QPushButton>> jump_btns;
	QPointer<QLabel> vol_lbl;
	QPointer<sm_click_slider_t> volume_slider;
	QPointer<QLabel> volume_label;
	QPointer<QTimer> poll_timer;

	obs_source_t *source = nullptr;
	sm_preview_overlay_helper_t overlay;
	bool showing_incremented = false;
	bool active_incremented = false;
	std::string loaded_file;
	int64_t trim_in_ms = 0;
	int64_t trim_out_ms = 0;
	int64_t cue_remaining_ms = 0;
	int64_t cached_duration_ms = 0;
	int64_t last_reported_duration_ms = -1;
	int64_t cached_pos_ms = 0;
	bool trim_seek_done = false;
	bool testing_segment = false;
	bool seeking = false;
	bool monitor_enabled = false;
	int volume_percent = 100;
	bool is_playing_icon = false;

	std::function<void(int64_t)> on_mark_in_cb;
	std::function<void(int64_t)> on_mark_out_cb;
	std::function<void(int64_t)> on_duration_cb;

	void persist_global_volume(int vol)
	{
		const int clamped = static_cast<int>(sm_clamp_volume_percent(vol));
		sm_global_config_t cfg = sm_global_config_get();
		if (cfg.cue_preview_volume != clamped) {
			cfg.cue_preview_volume = clamped;
			sm_global_config_set(cfg);
			sm_global_config_save_default();
		}
	}

	void apply_audio_policy()
	{
		if (!source)
			return;
		const sm_cue_audio_config_t policy = sm_cue_compute_audio_config(monitor_enabled, volume_percent);
		obs_source_set_audio_mixers(source, policy.audio_mixers);
		obs_source_set_volume(source, policy.volume_scalar);
		obs_source_set_muted(source, policy.muted);
		obs_source_set_monitoring_type(source, policy.monitor_only ? OBS_MONITORING_TYPE_MONITOR_ONLY
									   : OBS_MONITORING_TYPE_NONE);
	}

	void update_monitor_btn_style()
	{
		if (!monitor_btn || !card)
			return;
		const sm_theme_tokens_t th = sm_theme_from_widget(card);
		if (monitor_enabled) {
			monitor_btn->setIcon(make_dock_icon(sm_dock_icon_t::Headphones, QColor("#ffffff"), 16));
			monitor_btn->setStyleSheet(
				QString("QPushButton { padding: 0px; min-width: 0px; min-height: 0px; border-radius: 4px; "
					"background-color: %1; border: 1px solid %2; }")
					.arg(sm_qs(th.prv), sm_qs(th.prv_border)));
		} else {
			monitor_btn->setIcon(
				make_dock_icon(sm_dock_icon_t::Headphones, QColor(sm_qs(th.icon_muted)), 16));
			monitor_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; min-height: 0px; }");
		}
	}

	void apply_theme()
	{
		if (!card)
			return;
		const sm_theme_tokens_t th = sm_theme_from_widget(card);
		card->setStyleSheet(QString("QFrame { border: 1px solid %1; border-radius: 6px; "
					    "background-color: %2; }")
					    .arg(sm_qs(th.border), sm_qs(th.surface_card_alt)));
		if (seek_slider)
			seek_slider->setStyleSheet(make_slim_slider_style(sm_qs(th.prv), th));
		if (volume_slider)
			volume_slider->setStyleSheet(make_slim_slider_style(sm_qs(th.prv), th));
		if (time_label) {
			time_label->setStyleSheet(
				QString("border: none; background: transparent; font-size: 11px; color: %1; "
					"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
					.arg(sm_qs(th.text_secondary)));
		}
		if (vol_lbl) {
			vol_lbl->setStyleSheet(
				QString("border: none; background: transparent; font-size: 10px; color: %1;")
					.arg(sm_qs(th.text_muted)));
		}
		if (volume_label) {
			volume_label->setStyleSheet(
				QString("border: none; background: transparent; font-size: 10px; color: %1; "
					"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
					.arg(sm_qs(th.text_secondary)));
		}
		if (play_pause_btn) {
			play_pause_btn->setIcon(make_dock_icon(
				is_playing_icon ? sm_dock_icon_t::Pause : sm_dock_icon_t::Play,
				QColor(sm_qs(th.icon_primary)), 16));
		}
		if (test_btn) {
			test_btn->setStyleSheet(
				QString("QPushButton { background-color: %1; border: 1px solid %2; "
					"border-radius: 4px; color: %3; font-weight: 600; font-size: 11px; "
					"padding: 0px 8px; min-width: 0px; min-height: 0px; }"
					"QPushButton:hover { background-color: %4; }")
					.arg(sm_qs(th.prv_soft_bg), sm_qs(th.prv_border), sm_qs(th.prv_soft_text),
					     sm_qs(th.prv_bg_hover)));
		}
		const QString jump_style =
			QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 3px; "
				"color: %3; font-size: 10px; font-weight: 600; padding: 0px 8px; min-width: 0px; min-height: 0px; }"
				"QPushButton:hover { background-color: %4; color: %5; }")
				.arg(sm_qs(th.surface_pill), sm_qs(th.border_subtle), sm_qs(th.text_secondary),
				     sm_qs(th.surface_pill_hover), sm_qs(th.text_primary));
		for (const auto &jb : jump_btns) {
			if (jb)
				jb->setStyleSheet(jump_style);
		}
		update_monitor_btn_style();
	}

	void toggle_play_pause()
	{
		if (!source)
			return;
		testing_segment = false;
		const enum obs_media_state st = obs_source_media_get_state(source);
		if (st == OBS_MEDIA_STATE_ENDED || st == OBS_MEDIA_STATE_STOPPED)
			obs_source_media_restart(source);
		else
			obs_source_media_play_pause(source, st == OBS_MEDIA_STATE_PLAYING);
	}

	void release_source()
	{
		overlay.release(canvas);
		if (canvas)
			canvas->set_source(nullptr);
		if (!source)
			return;
		obs_source_media_stop(source);
		obs_source_set_monitoring_type(source, OBS_MONITORING_TYPE_NONE);
		if (active_incremented) {
			obs_source_dec_active(source);
			active_incremented = false;
		}
		if (showing_incremented) {
			obs_source_dec_showing(source);
			showing_incremented = false;
		}
		obs_source_release(source);
		source = nullptr;
		loaded_file.clear();
	}

	void poll_tick()
	{
		overlay.tick_replay();
		if (!source || !card || !card->isVisible())
			return;

		const enum obs_media_state st = obs_source_media_get_state(source);
		const int64_t pos_ms = std::max<int64_t>(0, obs_source_media_get_time(source));
		const int64_t dur_ms = std::max<int64_t>(0, obs_source_media_get_duration(source));
		cached_pos_ms = pos_ms;
		cached_duration_ms = dur_ms;

		if (dur_ms > 0 && dur_ms != last_reported_duration_ms) {
			last_reported_duration_ms = dur_ms;
			if (on_duration_cb)
				on_duration_cb(dur_ms);
		}
		if (!trim_seek_done && dur_ms > 0 && trim_in_ms > 0 &&
		    (st == OBS_MEDIA_STATE_PLAYING || st == OBS_MEDIA_STATE_PAUSED)) {
			trim_seek_done = true;
			const int64_t target_ms = std::min(trim_in_ms, dur_ms);
			if (std::abs(pos_ms - target_ms) > 250)
				obs_source_media_set_time(source, target_ms);
		}

		if (testing_segment && st == OBS_MEDIA_STATE_PLAYING && trim_out_ms > 0 && dur_ms > 0) {
			const int64_t eff_out = std::min(trim_out_ms, dur_ms);
			if (pos_ms >= eff_out) {
				obs_source_media_play_pause(source, true);
				testing_segment = false;
			}
		}

		const bool playing = (st == OBS_MEDIA_STATE_PLAYING);
		if (playing != is_playing_icon && play_pause_btn && card) {
			is_playing_icon = playing;
			const sm_theme_tokens_t th = sm_theme_from_widget(card);
			play_pause_btn->setIcon(make_dock_icon(playing ? sm_dock_icon_t::Pause : sm_dock_icon_t::Play,
							      QColor(sm_qs(th.icon_primary)), 16));
		}

		if (time_label) {
			time_label->setText(
				QString("%1 / %2").arg(format_ms_precise(pos_ms), format_ms_precise(dur_ms)));
		}

		if (seek_slider) {
			seek_slider->set_timeline_markers(dur_ms, trim_in_ms, trim_out_ms, cue_remaining_ms);
			if (!seeking) {
				int slider_pos = 0;
				if (dur_ms > 0) {
					slider_pos = static_cast<int>(
						std::clamp<int64_t>((pos_ms * 1000) / dur_ms, 0, 1000));
				}
				seek_slider->setValue(slider_pos);
			}
		}
	}
};

sm_trim_preview_panel_t::sm_trim_preview_panel_t(QWidget *parent) : impl_(new impl_t())
{
	auto *card = new QFrame(parent);
	card->setFrameShape(QFrame::StyledPanel);
	impl_->card = card;

	auto *root = new QVBoxLayout(card);
	root->setContentsMargins(6, 6, 6, 6);
	root->setSpacing(6);

	impl_->canvas = new sm_obs_preview_canvas_t(card);
	impl_->canvas->set_auto_aspect_16_9(false);
	impl_->canvas->setFixedHeight(168);
	impl_->canvas->set_on_click_callback([this]() {
		if (impl_)
			impl_->toggle_play_pause();
	});
	root->addWidget(impl_->canvas);

	auto *seek_row = new QHBoxLayout();
	seek_row->setSpacing(6);
	impl_->seek_slider = new sm_click_slider_t(Qt::Horizontal, card);
	impl_->seek_slider->set_precise_tooltip(true);
	impl_->seek_slider->setRange(0, 1000);
	QObject::connect(impl_->seek_slider, &QSlider::sliderPressed, [this]() {
		if (impl_) {
			impl_->seeking = true;
			impl_->testing_segment = false;
		}
	});
	QObject::connect(impl_->seek_slider, &QSlider::sliderReleased, [this]() {
		if (!impl_)
			return;
		impl_->seeking = false;
		if (impl_->source && impl_->cached_duration_ms > 0) {
			const int64_t target_ms =
				(static_cast<int64_t>(impl_->seek_slider->value()) * impl_->cached_duration_ms) / 1000;
			impl_->cached_pos_ms = target_ms;
			obs_source_media_set_time(impl_->source, target_ms);
		}
	});
	seek_row->addWidget(impl_->seek_slider, 1);

	impl_->time_label = new QLabel("00:00.0 / 00:00.0", card);
	seek_row->addWidget(impl_->time_label);
	root->addLayout(seek_row);

	auto *ctrl_row = new QHBoxLayout();
	ctrl_row->setSpacing(4);

	impl_->play_pause_btn = new QPushButton(card);
	impl_->play_pause_btn->setFixedSize(26, 26);
	impl_->play_pause_btn->setIconSize(QSize(14, 14));
	impl_->play_pause_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; min-height: 0px; }");
	QObject::connect(impl_->play_pause_btn, &QPushButton::clicked, [this]() {
		if (impl_)
			impl_->toggle_play_pause();
	});
	ctrl_row->addWidget(impl_->play_pause_btn);

	impl_->monitor_btn = new QPushButton(card);
	impl_->monitor_btn->setFixedSize(26, 26);
	impl_->monitor_btn->setCheckable(true);
	impl_->monitor_btn->setChecked(false);
	impl_->monitor_btn->setIconSize(QSize(14, 14));
	impl_->monitor_btn->setToolTip(QString::fromUtf8(obs_module_text("DockCueMonitorTooltip")));
	QObject::connect(impl_->monitor_btn, &QPushButton::clicked, [this](bool checked) {
		if (!impl_)
			return;
		impl_->monitor_enabled = checked;
		impl_->apply_audio_policy();
		impl_->update_monitor_btn_style();
	});
	ctrl_row->addWidget(impl_->monitor_btn);

	auto *mark_in_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemTrimMarkInBtn")), card);
	mark_in_btn->setFixedHeight(26);
	mark_in_btn->setStyleSheet("QPushButton { padding: 0px 8px; min-width: 0px; min-height: 0px; font-size: 11px; }");
	QObject::connect(mark_in_btn, &QPushButton::clicked, [this]() {
		if (impl_ && impl_->on_mark_in_cb)
			impl_->on_mark_in_cb(impl_->cached_pos_ms);
	});
	ctrl_row->addWidget(mark_in_btn);

	auto *mark_out_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemTrimMarkOutBtn")), card);
	mark_out_btn->setFixedHeight(26);
	mark_out_btn->setStyleSheet("QPushButton { padding: 0px 8px; min-width: 0px; min-height: 0px; font-size: 11px; }");
	QObject::connect(mark_out_btn, &QPushButton::clicked, [this]() {
		if (impl_ && impl_->on_mark_out_cb)
			impl_->on_mark_out_cb(impl_->cached_pos_ms);
	});
	ctrl_row->addWidget(mark_out_btn);

	impl_->test_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemTrimTestBtn")), card);
	impl_->test_btn->setFixedHeight(26);
	QObject::connect(impl_->test_btn, &QPushButton::clicked, [this]() { test_trim_segment(); });
	ctrl_row->addWidget(impl_->test_btn, 1);

	root->addLayout(ctrl_row);

	auto *jump_row = new QHBoxLayout();
	jump_row->setSpacing(4);
	auto make_jump_btn = [&](const char *key, auto slot) {
		auto *jb = new QPushButton(QString::fromUtf8(obs_module_text(key)), card);
		jb->setFixedHeight(22);
		QObject::connect(jb, &QPushButton::clicked, std::move(slot));
		impl_->jump_btns.push_back(jb);
		return jb;
	};
	jump_row->addWidget(make_jump_btn("ItemTrimJumpInBtn", [this]() { jump_to_in(); }), 1);
	jump_row->addWidget(make_jump_btn("ItemTrimJumpCueBtn", [this]() { jump_to_cue(); }), 1);
	jump_row->addWidget(make_jump_btn("ItemTrimJumpOut3sBtn", [this]() { jump_to_out_preview(); }), 1);
	root->addLayout(jump_row);

	auto *vol_row = new QHBoxLayout();
	vol_row->setSpacing(6);
	impl_->vol_lbl = new QLabel("Vol", card);
	vol_row->addWidget(impl_->vol_lbl);

	impl_->volume_percent = static_cast<int>(sm_clamp_volume_percent(sm_global_config_get().cue_preview_volume));
	impl_->volume_slider = new sm_click_slider_t(Qt::Horizontal, card);
	impl_->volume_slider->setRange(0, 100);
	impl_->volume_slider->setValue(impl_->volume_percent);
	QObject::connect(impl_->volume_slider, &QSlider::valueChanged, [this](int val) {
		if (!impl_)
			return;
		impl_->volume_percent = static_cast<int>(sm_clamp_volume_percent(val));
		if (impl_->volume_label)
			impl_->volume_label->setText(QString("%1%").arg(impl_->volume_percent));
		if (impl_->source)
			obs_source_set_volume(impl_->source, static_cast<float>(impl_->volume_percent) / 100.0f);
	});
	QObject::connect(impl_->volume_slider, &QSlider::sliderReleased, [this]() {
		if (impl_)
			impl_->persist_global_volume(impl_->volume_percent);
	});
	vol_row->addWidget(impl_->volume_slider, 1);

	impl_->volume_label = new QLabel(QString("%1%").arg(impl_->volume_percent), card);
	impl_->volume_label->setMinimumWidth(30);
	impl_->volume_label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	vol_row->addWidget(impl_->volume_label);
	root->addLayout(vol_row);

	impl_->poll_timer = new QTimer(card);
	impl_->poll_timer->setInterval(80);
	QObject::connect(impl_->poll_timer, &QTimer::timeout, [this]() {
		if (impl_)
			impl_->poll_tick();
	});

	impl_->apply_theme();
}

sm_trim_preview_panel_t::~sm_trim_preview_panel_t()
{
	stop_and_release();
	delete impl_;
	impl_ = nullptr;
}

QWidget *sm_trim_preview_panel_t::widget() const
{
	return impl_ ? impl_->card.data() : nullptr;
}

void sm_trim_preview_panel_t::set_on_mark_in(std::function<void(int64_t pos_ms)> cb)
{
	if (impl_)
		impl_->on_mark_in_cb = std::move(cb);
}

void sm_trim_preview_panel_t::set_on_mark_out(std::function<void(int64_t pos_ms)> cb)
{
	if (impl_)
		impl_->on_mark_out_cb = std::move(cb);
}

void sm_trim_preview_panel_t::set_on_duration_known(std::function<void(int64_t duration_ms)> cb)
{
	if (impl_)
		impl_->on_duration_cb = std::move(cb);
}

void sm_trim_preview_panel_t::refresh_theme()
{
	if (impl_)
		impl_->apply_theme();
}

void sm_trim_preview_panel_t::load_file(const std::string &file_path, int64_t trim_in_ms, int64_t trim_out_ms,
					int64_t cue_remaining_ms, const sm_playlist_item_t *overlay_item,
					const sm_browser_settings_t *source_browser)
{
	if (!impl_)
		return;
	impl_->trim_in_ms = std::max<int64_t>(0, trim_in_ms);
	impl_->trim_out_ms = std::max<int64_t>(0, trim_out_ms);
	impl_->cue_remaining_ms = std::max<int64_t>(0, cue_remaining_ms);
	if (impl_->seek_slider) {
		impl_->seek_slider->set_timeline_markers(impl_->cached_duration_ms, impl_->trim_in_ms,
							 impl_->trim_out_ms, impl_->cue_remaining_ms);
	}

	if (file_path.empty()) {
		stop_and_release();
		return;
	}

	if (impl_->source && impl_->loaded_file == file_path) {
		impl_->overlay.apply(overlay_item, source_browser, impl_->canvas);
		if (impl_->canvas)
			impl_->canvas->ensure_display();
		if (impl_->poll_timer && !impl_->poll_timer->isActive())
			impl_->poll_timer->start();
		return;
	}

	impl_->release_source();
	impl_->cached_duration_ms = 0;
	impl_->last_reported_duration_ms = -1;
	impl_->cached_pos_ms = 0;
	impl_->trim_seek_done = (impl_->trim_in_ms <= 0);
	impl_->testing_segment = false;
	impl_->is_playing_icon = false;

	impl_->monitor_enabled = false;
	impl_->volume_percent = static_cast<int>(sm_clamp_volume_percent(sm_global_config_get().cue_preview_volume));
	if (impl_->volume_slider) {
		impl_->volume_slider->blockSignals(true);
		impl_->volume_slider->setValue(impl_->volume_percent);
		impl_->volume_slider->blockSignals(false);
	}
	if (impl_->volume_label)
		impl_->volume_label->setText(QString("%1%").arg(impl_->volume_percent));
	if (impl_->monitor_btn)
		impl_->monitor_btn->setChecked(false);
	impl_->update_monitor_btn_style();

	obs_data_t *s = obs_data_create();
	obs_data_set_bool(s, "is_local_file", true);
	obs_data_set_string(s, "local_file", file_path.c_str());
	obs_data_set_bool(s, "looping", false);
	obs_data_set_bool(s, "restart_on_activate", false);
	obs_data_set_bool(s, "clear_on_media_end", false);
	obs_data_set_bool(s, "close_when_inactive", false);
	obs_data_set_bool(s, "hw_decode", true);

	impl_->source = obs_source_create_private("ffmpeg_source", "StreamMedia Trim Preview", s);
	obs_data_release(s);
	if (!impl_->source)
		return;

	impl_->loaded_file = file_path;
	impl_->apply_audio_policy();
	obs_source_inc_showing(impl_->source);
	impl_->showing_incremented = true;
	obs_source_inc_active(impl_->source);
	impl_->active_incremented = true;

	impl_->overlay.apply(overlay_item, source_browser, impl_->canvas);

	if (impl_->canvas) {
		impl_->canvas->set_source(impl_->source);
		impl_->canvas->ensure_display();
	}

	obs_source_media_restart(impl_->source);
	if (impl_->trim_in_ms > 0)
		obs_source_media_set_time(impl_->source, impl_->trim_in_ms);

	if (impl_->poll_timer && !impl_->poll_timer->isActive())
		impl_->poll_timer->start();
}

void sm_trim_preview_panel_t::set_overlay_preview(const sm_playlist_item_t *overlay_item,
						  const sm_browser_settings_t *source_browser)
{
	if (!impl_)
		return;
	impl_->overlay.apply(overlay_item, source_browser, impl_->canvas);
}

void sm_trim_preview_panel_t::update_trim_bounds(int64_t trim_in_ms, int64_t trim_out_ms, int64_t cue_remaining_ms)
{
	if (!impl_)
		return;
	impl_->trim_in_ms = std::max<int64_t>(0, trim_in_ms);
	impl_->trim_out_ms = std::max<int64_t>(0, trim_out_ms);
	impl_->cue_remaining_ms = std::max<int64_t>(0, cue_remaining_ms);
	if (impl_->seek_slider) {
		impl_->seek_slider->set_timeline_markers(impl_->cached_duration_ms, impl_->trim_in_ms,
							 impl_->trim_out_ms, impl_->cue_remaining_ms);
	}
}

void sm_trim_preview_panel_t::test_trim_segment()
{
	if (!impl_ || !impl_->source)
		return;
	impl_->testing_segment = true;
	const enum obs_media_state st = obs_source_media_get_state(impl_->source);
	if (st == OBS_MEDIA_STATE_ENDED || st == OBS_MEDIA_STATE_STOPPED)
		obs_source_media_restart(impl_->source);
	else if (st == OBS_MEDIA_STATE_PAUSED)
		obs_source_media_play_pause(impl_->source, false);

	const int64_t start_ms =
		(impl_->cached_duration_ms > 0) ? std::min(impl_->trim_in_ms, impl_->cached_duration_ms) : impl_->trim_in_ms;
	obs_source_media_set_time(impl_->source, std::max<int64_t>(0, start_ms));
}

void sm_trim_preview_panel_t::jump_to_in()
{
	if (!impl_ || !impl_->source)
		return;
	impl_->testing_segment = false;
	const enum obs_media_state st = obs_source_media_get_state(impl_->source);
	if (st == OBS_MEDIA_STATE_ENDED || st == OBS_MEDIA_STATE_STOPPED)
		obs_source_media_restart(impl_->source);
	else if (st == OBS_MEDIA_STATE_PAUSED)
		obs_source_media_play_pause(impl_->source, false);
	const int64_t target_ms =
		(impl_->cached_duration_ms > 0) ? std::min(impl_->trim_in_ms, impl_->cached_duration_ms) : impl_->trim_in_ms;
	obs_source_media_set_time(impl_->source, std::max<int64_t>(0, target_ms));
}

void sm_trim_preview_panel_t::jump_to_cue()
{
	if (!impl_ || !impl_->source)
		return;
	impl_->testing_segment = true;
	const enum obs_media_state st = obs_source_media_get_state(impl_->source);
	if (st == OBS_MEDIA_STATE_ENDED || st == OBS_MEDIA_STATE_STOPPED)
		obs_source_media_restart(impl_->source);
	else if (st == OBS_MEDIA_STATE_PAUSED)
		obs_source_media_play_pause(impl_->source, false);

	const int64_t eff_end =
		(impl_->trim_out_ms > 0 && impl_->cached_duration_ms > 0)
			? std::min(impl_->trim_out_ms, impl_->cached_duration_ms)
			: (impl_->trim_out_ms > 0 ? impl_->trim_out_ms : impl_->cached_duration_ms);
	const int64_t min_start = std::max<int64_t>(0, impl_->trim_in_ms);
	const int64_t target_ms =
		(eff_end > 0) ? std::max(min_start, eff_end - std::max<int64_t>(0, impl_->cue_remaining_ms)) : min_start;
	obs_source_media_set_time(impl_->source, target_ms);
}

void sm_trim_preview_panel_t::jump_to_out_preview()
{
	if (!impl_ || !impl_->source)
		return;
	impl_->testing_segment = true;
	const enum obs_media_state st = obs_source_media_get_state(impl_->source);
	if (st == OBS_MEDIA_STATE_ENDED || st == OBS_MEDIA_STATE_STOPPED)
		obs_source_media_restart(impl_->source);
	else if (st == OBS_MEDIA_STATE_PAUSED)
		obs_source_media_play_pause(impl_->source, false);

	const int64_t eff_end =
		(impl_->trim_out_ms > 0 && impl_->cached_duration_ms > 0)
			? std::min(impl_->trim_out_ms, impl_->cached_duration_ms)
			: (impl_->trim_out_ms > 0 ? impl_->trim_out_ms : impl_->cached_duration_ms);
	const int64_t min_start = std::max<int64_t>(0, impl_->trim_in_ms);
	const int64_t target_ms = (eff_end > 0) ? std::max(min_start, eff_end - 3000) : min_start;
	obs_source_media_set_time(impl_->source, target_ms);
}

void sm_trim_preview_panel_t::stop_and_release()
{
	if (!impl_)
		return;
	if (impl_->poll_timer && impl_->poll_timer->isActive())
		impl_->poll_timer->stop();
	impl_->testing_segment = false;
	if (impl_->canvas) {
		impl_->canvas->set_on_click_callback(nullptr);
		impl_->canvas->destroy_display();
	}
	impl_->release_source();
}

#endif

} // namespace sm
