/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "preview/cue-preview-widget.h"

#include "canvas/canvas-manager.h"
#include "video/video-engine.h"

#include <algorithm>
#include <cmath>
#include <mutex>

#if defined(SM_HAS_OBS) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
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
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSizePolicy>
#include <QSlider>
#include <QStyle>
#include <QStyleOptionSlider>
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

#if defined(SM_HAS_OBS) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

namespace {

enum class sm_cue_icon_t { Play, Pause, Headphones, Close };

QIcon make_cue_icon(sm_cue_icon_t kind, const QColor &color, int size = 16)
{
	const int scale = 2;
	QPixmap pm(size * scale, size * scale);
	pm.setDevicePixelRatio(static_cast<qreal>(scale));
	pm.fill(Qt::transparent);

	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing, true);
	const qreal s = static_cast<qreal>(size);

	switch (kind) {
	case sm_cue_icon_t::Play: {
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		QPainterPath path;
		path.moveTo(s * 0.30, s * 0.18);
		path.lineTo(s * 0.80, s * 0.50);
		path.lineTo(s * 0.30, s * 0.82);
		path.closeSubpath();
		p.drawPath(path);
		break;
	}
	case sm_cue_icon_t::Pause: {
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		p.drawRoundedRect(QRectF(s * 0.25, s * 0.20, s * 0.19, s * 0.60), 1.0, 1.0);
		p.drawRoundedRect(QRectF(s * 0.56, s * 0.20, s * 0.19, s * 0.60), 1.0, 1.0);
		break;
	}
	case sm_cue_icon_t::Headphones: {
		QPen pen(color, std::max(1.5, s * 0.10), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
		p.setPen(pen);
		p.setBrush(Qt::NoBrush);
		p.drawArc(QRectF(s * 0.18, s * 0.18, s * 0.64, s * 0.64), 0, 180 * 16);
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		p.drawRoundedRect(QRectF(s * 0.14, s * 0.48, s * 0.18, s * 0.34), 2.0, 2.0);
		p.drawRoundedRect(QRectF(s * 0.68, s * 0.48, s * 0.18, s * 0.34), 2.0, 2.0);
		break;
	}
	case sm_cue_icon_t::Close: {
		QPen pen(color, std::max(1.5, s * 0.11), Qt::SolidLine, Qt::RoundCap);
		p.setPen(pen);
		p.drawLine(QPointF(s * 0.26, s * 0.26), QPointF(s * 0.74, s * 0.74));
		p.drawLine(QPointF(s * 0.74, s * 0.26), QPointF(s * 0.26, s * 0.74));
		break;
	}
	}

	p.end();
	return QIcon(pm);
}

QString format_cue_ms(int64_t ms)
{
	if (ms < 0)
		ms = 0;
	const int64_t total_sec = ms / 1000;
	const int64_t mins = total_sec / 60;
	const int64_t secs = total_sec % 60;
	return QString("%1:%2").arg(mins, 2, 10, QChar('0')).arg(secs, 2, 10, QChar('0'));
}

QString make_cue_slider_style()
{
	return "QSlider::groove:horizontal { height: 4px; border-radius: 2px; background: rgba(255, 255, 255, 0.12); }"
	       "QSlider::sub-page:horizontal { height: 4px; border-radius: 2px; background: #2f9e5a; }"
	       "QSlider::handle:horizontal { width: 10px; height: 10px; margin: -3px 0; "
	       "border-radius: 5px; background: #e8ecf3; border: 1px solid rgba(0, 0, 0, 0.45); }"
	       "QSlider::handle:horizontal:hover { background: #ffffff; }";
}

class sm_cue_click_slider_t : public QSlider {
public:
	using QSlider::QSlider;

	void set_timeline_markers(int64_t duration_ms, int64_t trim_in_ms, int64_t trim_out_ms,
				  int64_t cue_remaining_ms)
	{
		if (duration_ms_ == duration_ms && trim_in_ms_ == trim_in_ms && trim_out_ms_ == trim_out_ms &&
		    cue_remaining_ms_ == cue_remaining_ms) {
			return;
		}
		duration_ms_ = duration_ms;
		trim_in_ms_ = trim_in_ms;
		trim_out_ms_ = trim_out_ms;
		cue_remaining_ms_ = cue_remaining_ms;
		update();
	}

protected:
	void paintEvent(QPaintEvent *event) override
	{
		QSlider::paintEvent(event);
		if (duration_ms_ <= 0 || orientation() != Qt::Horizontal)
			return;

		const bool has_trim = (trim_in_ms_ > 0 || (trim_out_ms_ > 0 && trim_out_ms_ < duration_ms_));
		const bool has_cue = (cue_remaining_ms_ > 0);
		if (!has_trim && !has_cue)
			return;

		QStyleOptionSlider opt;
		initStyleOption(&opt);
		const QRect groove = style()->subControlRect(QStyle::CC_Slider, &opt, QStyle::SC_SliderGroove, this);
		if (groove.width() <= 4)
			return;

		const int64_t eff_in = std::clamp<int64_t>(trim_in_ms_, 0, duration_ms_);
		const int64_t eff_out =
			(trim_out_ms_ > eff_in) ? std::min<int64_t>(trim_out_ms_, duration_ms_) : duration_ms_;

		auto x_for_ms = [&](int64_t ms) -> int {
			const double ratio = std::clamp(static_cast<double>(ms) / static_cast<double>(duration_ms_),
							0.0, 1.0);
			return groove.left() + static_cast<int>(std::lround(ratio * groove.width()));
		};

		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing, false);

		const int gy = groove.center().y() - 2;
		const int gh = 4;

		if (has_trim) {
			const int in_x = x_for_ms(eff_in);
			const int out_x = x_for_ms(eff_out);
			if (in_x > groove.left())
				p.fillRect(QRect(groove.left(), gy, in_x - groove.left(), gh), QColor(8, 10, 14, 175));
			if (out_x < groove.right()) {
				p.fillRect(QRect(out_x, gy, groove.right() - out_x + 1, gh), QColor(8, 10, 14, 175));
			}
			if (eff_in > 0)
				p.fillRect(QRect(in_x - 1, gy - 3, 2, gh + 6), QColor("#48bb78"));
			if (eff_out < duration_ms_)
				p.fillRect(QRect(out_x - 1, gy - 3, 2, gh + 6), QColor("#ed8936"));
		}

		if (has_cue) {
			const int64_t cue_ms = std::clamp<int64_t>(eff_out - cue_remaining_ms_, eff_in, eff_out);
			const int cue_x = x_for_ms(cue_ms);
			p.fillRect(QRect(cue_x - 1, gy - 4, 2, gh + 8), QColor("#f6e05e"));
		}
	}

	void mousePressEvent(QMouseEvent *event) override
	{
		if (event && event->button() == Qt::LeftButton && orientation() == Qt::Horizontal) {
			QStyleOptionSlider opt;
			initStyleOption(&opt);
			const QRect groove =
				style()->subControlRect(QStyle::CC_Slider, &opt, QStyle::SC_SliderGroove, this);
			if (groove.width() > 0) {
				const int x = std::clamp(event->pos().x() - groove.x(), 0, groove.width());
				const int val = QStyle::sliderValueFromPosition(minimum(), maximum(), x, groove.width(),
										invertedAppearance());
				setSliderDown(true);
				setSliderPosition(val);
				setValue(val);
				event->accept();
				return;
			}
		}
		QSlider::mousePressEvent(event);
	}

	void mouseMoveEvent(QMouseEvent *event) override
	{
		if (event && (event->buttons() & Qt::LeftButton) && isSliderDown() && orientation() == Qt::Horizontal) {
			QStyleOptionSlider opt;
			initStyleOption(&opt);
			const QRect groove =
				style()->subControlRect(QStyle::CC_Slider, &opt, QStyle::SC_SliderGroove, this);
			if (groove.width() > 0) {
				const int x = std::clamp(event->pos().x() - groove.x(), 0, groove.width());
				const int val = QStyle::sliderValueFromPosition(minimum(), maximum(), x, groove.width(),
										invertedAppearance());
				setSliderPosition(val);
				setValue(val);
				event->accept();
				return;
			}
		}
		QSlider::mouseMoveEvent(event);
	}

	void mouseReleaseEvent(QMouseEvent *event) override
	{
		if (event && event->button() == Qt::LeftButton && isSliderDown()) {
			setSliderDown(false);
			event->accept();
			return;
		}
		QSlider::mouseReleaseEvent(event);
	}

private:
	int64_t duration_ms_ = 0;
	int64_t trim_in_ms_ = 0;
	int64_t trim_out_ms_ = 0;
	int64_t cue_remaining_ms_ = 0;
};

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

	void set_source(obs_source_t *src)
	{
		std::lock_guard<std::mutex> lock(source_mutex_);
		source_ = src;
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

private:
	static void draw_callback(void *param, uint32_t cx, uint32_t cy)
	{
		auto *self = static_cast<sm_obs_preview_canvas_t *>(param);
		if (!self || cx == 0 || cy == 0)
			return;

		obs_source_t *src = nullptr;
		{
			std::lock_guard<std::mutex> lock(self->source_mutex_);
			if (self->source_)
				src = obs_source_get_ref(self->source_);
		}
		if (!src)
			return;

		const uint32_t src_w = obs_source_get_width(src);
		const uint32_t src_h = obs_source_get_height(src);
		if (src_w > 0 && src_h > 0) {
			const sm_transform_rect_t tr =
				sm_canvas_compute_transform(cx, cy, src_w, src_h, sm_scale_mode_t::SM_SCALE_FIT);
			gs_viewport_push();
			gs_projection_push();
			gs_ortho(0.0f, static_cast<float>(src_w), 0.0f, static_cast<float>(src_h), -100.0f, 100.0f);
			gs_set_viewport(static_cast<int>(std::lround(tr.x)), static_cast<int>(std::lround(tr.y)),
					std::max(1, static_cast<int>(std::lround(tr.draw_width))),
					std::max(1, static_cast<int>(std::lround(tr.draw_height))));
			obs_source_video_render(src);
			gs_projection_pop();
			gs_viewport_pop();
		}

		obs_source_release(src);
	}

	std::mutex source_mutex_;
	obs_source_t *source_ = nullptr;
	obs_display_t *display_ = nullptr;
};

} // namespace

struct sm_cue_preview_panel_t::impl_t {
	QPointer<QFrame> card;
	QPointer<sm_obs_preview_canvas_t> canvas;
	QPointer<QLabel> title_label;
	QPointer<sm_cue_click_slider_t> seek_slider;
	QPointer<QLabel> time_label;
	QPointer<QPushButton> play_pause_btn;
	QPointer<QPushButton> monitor_btn;
	QPointer<QSlider> volume_slider;
	QPointer<QLabel> volume_label;
	QPointer<QTimer> poll_timer;

	obs_source_t *cue_source = nullptr;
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
		if (!cue_source)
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
		if (!monitor_btn)
			return;
		if (monitor_enabled) {
			monitor_btn->setIcon(make_cue_icon(sm_cue_icon_t::Headphones, QColor("#ffffff"), 16));
			monitor_btn->setStyleSheet(
				"QPushButton { padding: 0px; min-width: 0px; border-radius: 4px; "
				"background-color: #2f9e5a; border: 1px solid #48bb78; }");
		} else {
			monitor_btn->setIcon(make_cue_icon(sm_cue_icon_t::Headphones, QColor("#9aa3b2"), 16));
			monitor_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
		}
	}

	void release_source()
	{
		if (canvas)
			canvas->set_source(nullptr);
		if (!cue_source)
			return;
		obs_source_media_stop(cue_source);
		obs_source_set_monitoring_type(cue_source, OBS_MONITORING_TYPE_NONE);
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
		if (!cue_source || !card || !card->isVisible())
			return;

		const enum obs_media_state st = obs_source_media_get_state(cue_source);
		const int64_t pos_ms = std::max<int64_t>(0, obs_source_media_get_time(cue_source));
		const int64_t dur_ms = std::max<int64_t>(0, obs_source_media_get_duration(cue_source));
		cached_duration_ms = dur_ms;

		// Apply initial Trim In once duration is known
		if (!trim_seek_done && trim_in_ms > 0 && dur_ms > 0 &&
		    (st == OBS_MEDIA_STATE_PLAYING || st == OBS_MEDIA_STATE_PAUSED)) {
			trim_seek_done = true;
			if (pos_ms + 250 < trim_in_ms)
				obs_source_media_set_time(cue_source, std::min(trim_in_ms, dur_ms));
		}

		// Pause automatically at Trim Out if configured
		if (st == OBS_MEDIA_STATE_PLAYING && trim_out_ms > 0 && dur_ms > 0) {
			const int64_t eff_out = std::min(trim_out_ms, dur_ms);
			if (pos_ms >= eff_out)
				obs_source_media_play_pause(cue_source, true);
		}

		const bool playing = (st == OBS_MEDIA_STATE_PLAYING);
		if (playing != is_playing_icon && play_pause_btn) {
			is_playing_icon = playing;
			play_pause_btn->setIcon(make_cue_icon(playing ? sm_cue_icon_t::Pause : sm_cue_icon_t::Play,
							      QColor("#e8ecf3"), 16));
		}

		if (time_label)
			time_label->setText(QString("%1 / %2").arg(format_cue_ms(pos_ms), format_cue_ms(dur_ms)));

		if (seek_slider) {
			seek_slider->set_timeline_markers(dur_ms, trim_in_ms, trim_out_ms, cue_remaining_ms);
			if (!seeking) {
				int slider_pos = 0;
				if (dur_ms > 0)
					slider_pos = static_cast<int>(
						std::clamp<int64_t>((pos_ms * 1000) / dur_ms, 0, 1000));
				seek_slider->setValue(slider_pos);
			}
		}
	}
};

sm_cue_preview_panel_t::sm_cue_preview_panel_t(QWidget *parent) : impl_(new impl_t())
{
	auto *card = new QFrame(parent);
	card->setFrameShape(QFrame::StyledPanel);
	card->setStyleSheet(
		"QFrame { border: 1px solid #2e3340; border-top: 3px solid #2f9e5a; border-radius: 6px; "
		"background-color: rgba(47, 158, 90, 0.06); }");
	card->setVisible(false);
	impl_->card = card;

	auto *root = new QVBoxLayout(card);
	root->setContentsMargins(6, 6, 6, 6);
	root->setSpacing(5);

	// Header: PRV · CUE badge + title + close button
	auto *hdr = new QHBoxLayout();
	hdr->setSpacing(6);

	auto *badge = new QLabel(QString::fromUtf8(obs_module_text("DockCueBadge")), card);
	badge->setStyleSheet(
		"border: none; padding: 2px 6px; border-radius: 3px; font-size: 10px; font-weight: 700; "
		"background-color: rgba(47, 158, 90, 0.38); color: #c7f0d6;");
	hdr->addWidget(badge);

	impl_->title_label = new QLabel("", card);
	impl_->title_label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	impl_->title_label->setMinimumWidth(0);
	impl_->title_label->setStyleSheet("border: none; background: transparent; font-size: 11px; font-weight: 600;");
	hdr->addWidget(impl_->title_label, 1);

	auto *close_btn = new QPushButton(card);
	close_btn->setFixedSize(22, 22);
	close_btn->setIcon(make_cue_icon(sm_cue_icon_t::Close, QColor("#cfd6e2"), 14));
	close_btn->setIconSize(QSize(12, 12));
	close_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
	close_btn->setToolTip(QString::fromUtf8(obs_module_text("DockCueCloseTooltip")));
	QObject::connect(close_btn, &QPushButton::clicked, [this]() { clear_and_hide(); });
	hdr->addWidget(close_btn);
	root->addLayout(hdr);

	// GPU Preview Canvas
	impl_->canvas = new sm_obs_preview_canvas_t(card);
	root->addWidget(impl_->canvas);

	// Seek slider + monospace time
	auto *seek_row = new QHBoxLayout();
	seek_row->setSpacing(6);
	impl_->seek_slider = new sm_cue_click_slider_t(Qt::Horizontal, card);
	impl_->seek_slider->setRange(0, 1000);
	impl_->seek_slider->setStyleSheet(make_cue_slider_style());
	QObject::connect(impl_->seek_slider, &QSlider::sliderPressed, [this]() {
		if (impl_)
			impl_->seeking = true;
	});
	QObject::connect(impl_->seek_slider, &QSlider::sliderReleased, [this]() {
		if (!impl_)
			return;
		impl_->seeking = false;
		if (impl_->cue_source && impl_->cached_duration_ms > 0) {
			const int64_t target_ms =
				(static_cast<int64_t>(impl_->seek_slider->value()) * impl_->cached_duration_ms) / 1000;
			obs_source_media_set_time(impl_->cue_source, target_ms);
		}
	});
	seek_row->addWidget(impl_->seek_slider, 1);

	impl_->time_label = new QLabel("00:00 / 00:00", card);
	impl_->time_label->setStyleSheet(
		"border: none; background: transparent; font-size: 10px; color: #cfd6e2; "
		"font-family: \"Cascadia Mono\", \"Consolas\", monospace;");
	seek_row->addWidget(impl_->time_label);
	root->addLayout(seek_row);

	// Controls: Play/Pause + Headphone Monitor + Take to Program
	auto *ctrl_row = new QHBoxLayout();
	ctrl_row->setSpacing(4);

	impl_->play_pause_btn = new QPushButton(card);
	impl_->play_pause_btn->setFixedSize(26, 24);
	impl_->play_pause_btn->setIcon(make_cue_icon(sm_cue_icon_t::Play, QColor("#e8ecf3"), 16));
	impl_->play_pause_btn->setIconSize(QSize(14, 14));
	impl_->play_pause_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
	QObject::connect(impl_->play_pause_btn, &QPushButton::clicked, [this]() {
		if (!impl_ || !impl_->cue_source)
			return;
		const enum obs_media_state st = obs_source_media_get_state(impl_->cue_source);
		if (st == OBS_MEDIA_STATE_ENDED || st == OBS_MEDIA_STATE_STOPPED) {
			impl_->trim_seek_done = false;
			obs_source_media_restart(impl_->cue_source);
		} else {
			obs_source_media_play_pause(impl_->cue_source, st == OBS_MEDIA_STATE_PLAYING);
		}
	});
	ctrl_row->addWidget(impl_->play_pause_btn);

	impl_->monitor_btn = new QPushButton(card);
	impl_->monitor_btn->setFixedSize(26, 24);
	impl_->monitor_btn->setCheckable(true);
	impl_->monitor_btn->setChecked(false);
	impl_->monitor_btn->setIconSize(QSize(14, 14));
	impl_->monitor_btn->setToolTip(QString::fromUtf8(obs_module_text("DockCueMonitorTooltip")));
	impl_->update_monitor_btn_style();
	QObject::connect(impl_->monitor_btn, &QPushButton::clicked, [this](bool checked) {
		if (!impl_)
			return;
		impl_->monitor_enabled = checked;
		impl_->apply_audio_policy();
		impl_->update_monitor_btn_style();
	});
	ctrl_row->addWidget(impl_->monitor_btn);

	auto *take_btn = new QPushButton(QString::fromUtf8(obs_module_text("DockCueTakeBtn")), card);
	take_btn->setFixedHeight(24);
	take_btn->setStyleSheet(
		"QPushButton { background-color: #c93b2b; color: #ffffff; font-weight: 700; "
		"font-size: 11px; padding: 0px 10px; min-width: 0px; border-radius: 4px; }"
		"QPushButton:hover { background-color: #dc4635; }");
	QObject::connect(take_btn, &QPushButton::clicked, [this]() {
		if (!impl_ || impl_->current_item_id.empty())
			return;
		const std::string item_id = impl_->current_item_id;
		const auto cb = impl_->on_take_cb;
		clear_and_hide();
		if (cb)
			cb(item_id);
	});
	ctrl_row->addWidget(take_btn, 1);
	root->addLayout(ctrl_row);

	// Global preview volume row (shared & persisted across Cue and Trim previews)
	auto *vol_row = new QHBoxLayout();
	vol_row->setSpacing(6);
	auto *vol_lbl = new QLabel("Vol", card);
	vol_lbl->setStyleSheet("border: none; background: transparent; font-size: 10px; color: #9aa3b2;");
	vol_row->addWidget(vol_lbl);

	impl_->volume_percent = static_cast<int>(sm_clamp_volume_percent(sm_global_config_get().cue_preview_volume));
	impl_->volume_slider = new sm_cue_click_slider_t(Qt::Horizontal, card);
	impl_->volume_slider->setRange(0, 100);
	impl_->volume_slider->setValue(impl_->volume_percent);
	impl_->volume_slider->setStyleSheet(make_cue_slider_style());
	QObject::connect(impl_->volume_slider, &QSlider::valueChanged, [this](int val) {
		if (!impl_)
			return;
		impl_->volume_percent = static_cast<int>(sm_clamp_volume_percent(val));
		if (impl_->volume_label)
			impl_->volume_label->setText(QString("%1%").arg(impl_->volume_percent));
		if (impl_->cue_source)
			obs_source_set_volume(impl_->cue_source, static_cast<float>(impl_->volume_percent) / 100.0f);
	});
	QObject::connect(impl_->volume_slider, &QSlider::sliderReleased, [this]() {
		if (impl_)
			impl_->persist_global_volume(impl_->volume_percent);
	});
	vol_row->addWidget(impl_->volume_slider, 1);

	impl_->volume_label = new QLabel(QString("%1%").arg(impl_->volume_percent), card);
	impl_->volume_label->setMinimumWidth(30);
	impl_->volume_label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	impl_->volume_label->setStyleSheet(
		"border: none; background: transparent; font-size: 10px; color: #cfd6e2; "
		"font-family: \"Cascadia Mono\", \"Consolas\", monospace;");
	vol_row->addWidget(impl_->volume_label);
	root->addLayout(vol_row);

	impl_->poll_timer = new QTimer(card);
	impl_->poll_timer->setInterval(120);
	QObject::connect(impl_->poll_timer, &QTimer::timeout, [this]() {
		if (impl_)
			impl_->poll_tick();
	});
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

void sm_cue_preview_panel_t::load_item(const sm_playlist_item_t &item)
{
	if (!impl_ || impl_->shut_down || item.file_path.empty())
		return;

	impl_->release_source();

	impl_->current_item_id = item.id;
	impl_->trim_in_ms = std::max<int64_t>(0, item.trim_in_ms);
	impl_->trim_out_ms = std::max<int64_t>(0, item.trim_out_ms);
	impl_->cue_remaining_ms = std::max<int64_t>(0, item.cue_remaining_ms);
	impl_->cached_duration_ms = 0;
	impl_->trim_seek_done = false;
	impl_->is_playing_icon = false;

	// Always start Cue Preview muted for broadcast safety, syncing saved global volume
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

	if (impl_->title_label)
		impl_->title_label->setText(QString::fromUtf8(item.title.c_str()));
	if (impl_->time_label)
		impl_->time_label->setText("00:00 / 00:00");
	if (impl_->seek_slider)
		impl_->seek_slider->setValue(0);

	obs_data_t *s = obs_data_create();
	obs_data_set_bool(s, "is_local_file", true);
	obs_data_set_string(s, "local_file", item.file_path.c_str());
	obs_data_set_bool(s, "looping", false);
	obs_data_set_bool(s, "restart_on_activate", false);
	obs_data_set_bool(s, "clear_on_media_end", false);
	obs_data_set_bool(s, "close_when_inactive", false);
	obs_data_set_bool(s, "hw_decode", true);

	impl_->cue_source = obs_source_create_private("ffmpeg_source", "StreamMedia Cue Preview", s);
	obs_data_release(s);

	if (!impl_->cue_source)
		return;

	impl_->apply_audio_policy();
	obs_source_inc_showing(impl_->cue_source);
	impl_->showing_incremented = true;
	obs_source_inc_active(impl_->cue_source);
	impl_->active_incremented = true;

	if (impl_->card)
		impl_->card->setVisible(true);
	if (impl_->canvas) {
		impl_->canvas->set_source(impl_->cue_source);
		impl_->canvas->ensure_display();
	}

	obs_source_media_restart(impl_->cue_source);

	if (impl_->poll_timer && !impl_->poll_timer->isActive())
		impl_->poll_timer->start();
}

void sm_cue_preview_panel_t::clear_and_hide()
{
	if (!impl_)
		return;
	if (impl_->poll_timer && impl_->poll_timer->isActive())
		impl_->poll_timer->stop();

	impl_->current_item_id.clear();
	impl_->cached_duration_ms = 0;

	if (impl_->canvas)
		impl_->canvas->destroy_display();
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

namespace {

QString format_trim_ms_precise(int64_t ms)
{
	if (ms < 0)
		ms = 0;
	const int64_t total_sec = ms / 1000;
	const int64_t mins = total_sec / 60;
	const int64_t secs = total_sec % 60;
	const int64_t tenths = (ms % 1000) / 100;
	return QString("%1:%2.%3").arg(mins, 2, 10, QChar('0')).arg(secs, 2, 10, QChar('0')).arg(tenths);
}

} // namespace

struct sm_trim_preview_panel_t::impl_t {
	QPointer<QFrame> card;
	QPointer<sm_obs_preview_canvas_t> canvas;
	QPointer<sm_cue_click_slider_t> seek_slider;
	QPointer<QLabel> time_label;
	QPointer<QPushButton> play_pause_btn;
	QPointer<QPushButton> monitor_btn;
	QPointer<QSlider> volume_slider;
	QPointer<QLabel> volume_label;
	QPointer<QTimer> poll_timer;

	obs_source_t *source = nullptr;
	bool showing_incremented = false;
	bool active_incremented = false;
	std::string loaded_file;
	int64_t trim_in_ms = 0;
	int64_t trim_out_ms = 0;
	int64_t cue_remaining_ms = 0;
	int64_t cached_duration_ms = 0;
	int64_t last_reported_duration_ms = -1;
	int64_t cached_pos_ms = 0;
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
		if (!monitor_btn)
			return;
		if (monitor_enabled) {
			monitor_btn->setIcon(make_cue_icon(sm_cue_icon_t::Headphones, QColor("#ffffff"), 16));
			monitor_btn->setStyleSheet(
				"QPushButton { padding: 0px; min-width: 0px; border-radius: 4px; "
				"background-color: #2f9e5a; border: 1px solid #48bb78; }");
		} else {
			monitor_btn->setIcon(make_cue_icon(sm_cue_icon_t::Headphones, QColor("#9aa3b2"), 16));
			monitor_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
		}
	}

	void release_source()
	{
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

		// When testing a trim segment, pause cleanly at Trim Out
		if (testing_segment && st == OBS_MEDIA_STATE_PLAYING && trim_out_ms > 0 && dur_ms > 0) {
			const int64_t eff_out = std::min(trim_out_ms, dur_ms);
			if (pos_ms >= eff_out) {
				obs_source_media_play_pause(source, true);
				testing_segment = false;
			}
		}

		const bool playing = (st == OBS_MEDIA_STATE_PLAYING);
		if (playing != is_playing_icon && play_pause_btn) {
			is_playing_icon = playing;
			play_pause_btn->setIcon(make_cue_icon(playing ? sm_cue_icon_t::Pause : sm_cue_icon_t::Play,
							      QColor("#e8ecf3"), 16));
		}

		if (time_label) {
			time_label->setText(QString("%1 / %2").arg(format_trim_ms_precise(pos_ms),
								   format_trim_ms_precise(dur_ms)));
		}

		if (seek_slider) {
			seek_slider->set_timeline_markers(dur_ms, trim_in_ms, trim_out_ms, cue_remaining_ms);
			if (!seeking) {
				int slider_pos = 0;
				if (dur_ms > 0)
					slider_pos = static_cast<int>(
						std::clamp<int64_t>((pos_ms * 1000) / dur_ms, 0, 1000));
				seek_slider->setValue(slider_pos);
			}
		}
	}
};

sm_trim_preview_panel_t::sm_trim_preview_panel_t(QWidget *parent) : impl_(new impl_t())
{
	auto *card = new QFrame(parent);
	card->setFrameShape(QFrame::StyledPanel);
	card->setStyleSheet(
		"QFrame { border: 1px solid #2e3340; border-radius: 6px; "
		"background-color: rgba(255, 255, 255, 0.025); }");
	impl_->card = card;

	auto *root = new QVBoxLayout(card);
	root->setContentsMargins(6, 6, 6, 6);
	root->setSpacing(6);

	impl_->canvas = new sm_obs_preview_canvas_t(card);
	impl_->canvas->setFixedHeight(168);
	root->addWidget(impl_->canvas);

	auto *seek_row = new QHBoxLayout();
	seek_row->setSpacing(6);
	impl_->seek_slider = new sm_cue_click_slider_t(Qt::Horizontal, card);
	impl_->seek_slider->setRange(0, 1000);
	impl_->seek_slider->setStyleSheet(make_cue_slider_style());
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
	impl_->time_label->setStyleSheet(
		"border: none; background: transparent; font-size: 11px; color: #cfd6e2; "
		"font-family: \"Cascadia Mono\", \"Consolas\", monospace;");
	seek_row->addWidget(impl_->time_label);
	root->addLayout(seek_row);

	auto *ctrl_row = new QHBoxLayout();
	ctrl_row->setSpacing(4);

	impl_->play_pause_btn = new QPushButton(card);
	impl_->play_pause_btn->setFixedSize(26, 26);
	impl_->play_pause_btn->setIcon(make_cue_icon(sm_cue_icon_t::Play, QColor("#e8ecf3"), 16));
	impl_->play_pause_btn->setIconSize(QSize(14, 14));
	impl_->play_pause_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
	QObject::connect(impl_->play_pause_btn, &QPushButton::clicked, [this]() {
		if (!impl_ || !impl_->source)
			return;
		impl_->testing_segment = false;
		const enum obs_media_state st = obs_source_media_get_state(impl_->source);
		if (st == OBS_MEDIA_STATE_ENDED || st == OBS_MEDIA_STATE_STOPPED)
			obs_source_media_restart(impl_->source);
		else
			obs_source_media_play_pause(impl_->source, st == OBS_MEDIA_STATE_PLAYING);
	});
	ctrl_row->addWidget(impl_->play_pause_btn);

	impl_->monitor_btn = new QPushButton(card);
	impl_->monitor_btn->setFixedSize(26, 26);
	impl_->monitor_btn->setCheckable(true);
	impl_->monitor_btn->setChecked(false);
	impl_->monitor_btn->setIconSize(QSize(14, 14));
	impl_->monitor_btn->setToolTip(QString::fromUtf8(obs_module_text("DockCueMonitorTooltip")));
	impl_->update_monitor_btn_style();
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
	mark_in_btn->setStyleSheet("QPushButton { padding: 0px 8px; min-width: 0px; font-size: 11px; }");
	QObject::connect(mark_in_btn, &QPushButton::clicked, [this]() {
		if (impl_ && impl_->on_mark_in_cb)
			impl_->on_mark_in_cb(impl_->cached_pos_ms);
	});
	ctrl_row->addWidget(mark_in_btn);

	auto *mark_out_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemTrimMarkOutBtn")), card);
	mark_out_btn->setFixedHeight(26);
	mark_out_btn->setStyleSheet("QPushButton { padding: 0px 8px; min-width: 0px; font-size: 11px; }");
	QObject::connect(mark_out_btn, &QPushButton::clicked, [this]() {
		if (impl_ && impl_->on_mark_out_cb)
			impl_->on_mark_out_cb(impl_->cached_pos_ms);
	});
	ctrl_row->addWidget(mark_out_btn);

	auto *test_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemTrimTestBtn")), card);
	test_btn->setFixedHeight(26);
	test_btn->setStyleSheet(
		"QPushButton { background-color: rgba(47, 158, 90, 0.28); border: 1px solid rgba(72, 187, 120, 0.55); "
		"border-radius: 4px; color: #c7f0d6; font-weight: 600; font-size: 11px; padding: 0px 8px; min-width: 0px; }"
		"QPushButton:hover { background-color: rgba(47, 158, 90, 0.44); }");
	QObject::connect(test_btn, &QPushButton::clicked, [this]() { test_trim_segment(); });
	ctrl_row->addWidget(test_btn, 1);

	root->addLayout(ctrl_row);

	// Quick-jump navigation row: In, Cue, Out-3s
	auto *jump_row = new QHBoxLayout();
	jump_row->setSpacing(4);
	auto make_jump_btn = [&](const char *key, auto slot) {
		auto *jb = new QPushButton(QString::fromUtf8(obs_module_text(key)), card);
		jb->setFixedHeight(22);
		jb->setStyleSheet(
			"QPushButton { background-color: rgba(255,255,255,0.04); "
			"border: 1px solid rgba(255,255,255,0.10); border-radius: 3px; "
			"color: #cfd6e2; font-size: 10px; font-weight: 600; padding: 0px 8px; min-width: 0px; }"
			"QPushButton:hover { background-color: rgba(255,255,255,0.12); color: #ffffff; }");
		QObject::connect(jb, &QPushButton::clicked, std::move(slot));
		return jb;
	};
	jump_row->addWidget(make_jump_btn("ItemTrimJumpInBtn", [this]() { jump_to_in(); }), 1);
	jump_row->addWidget(make_jump_btn("ItemTrimJumpCueBtn", [this]() { jump_to_cue(); }), 1);
	jump_row->addWidget(make_jump_btn("ItemTrimJumpOut3sBtn", [this]() { jump_to_out_preview(); }), 1);
	root->addLayout(jump_row);

	// Global preview volume row (shared & persisted across Cue and Trim previews)
	auto *vol_row = new QHBoxLayout();
	vol_row->setSpacing(6);
	auto *vol_lbl = new QLabel("Vol", card);
	vol_lbl->setStyleSheet("border: none; background: transparent; font-size: 10px; color: #9aa3b2;");
	vol_row->addWidget(vol_lbl);

	impl_->volume_percent = static_cast<int>(sm_clamp_volume_percent(sm_global_config_get().cue_preview_volume));
	impl_->volume_slider = new sm_cue_click_slider_t(Qt::Horizontal, card);
	impl_->volume_slider->setRange(0, 100);
	impl_->volume_slider->setValue(impl_->volume_percent);
	impl_->volume_slider->setStyleSheet(make_cue_slider_style());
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
	impl_->volume_label->setStyleSheet(
		"border: none; background: transparent; font-size: 10px; color: #cfd6e2; "
		"font-family: \"Cascadia Mono\", \"Consolas\", monospace;");
	vol_row->addWidget(impl_->volume_label);
	root->addLayout(vol_row);

	impl_->poll_timer = new QTimer(card);
	impl_->poll_timer->setInterval(80);
	QObject::connect(impl_->poll_timer, &QTimer::timeout, [this]() {
		if (impl_)
			impl_->poll_tick();
	});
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

void sm_trim_preview_panel_t::load_file(const std::string &file_path, int64_t trim_in_ms, int64_t trim_out_ms,
					int64_t cue_remaining_ms)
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
	impl_->testing_segment = false;
	impl_->is_playing_icon = false;

	// Always start muted for broadcast safety, syncing saved global volume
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
	if (impl_->canvas)
		impl_->canvas->destroy_display();
	impl_->release_source();
}

#endif

} // namespace sm
