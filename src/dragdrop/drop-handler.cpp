/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "dragdrop/drop-handler.h"
#include "automation/stream-automation.h"
#include "media/media-probe-cache.h"
#include "media/watch-folder.h"
#include "stream-media.h"
#include "video/video-engine.h"

#if defined(SM_ENABLE_CUE_PREVIEW)
#include "preview/cue-preview-widget.h"
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <functional>
#include <memory>
#include <unordered_map>
#include <unordered_set>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <obs-frontend-api.h>
#include <obs-module.h>
#endif

#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QObject>
#include <QPaintEvent>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QPointer>
#include <QPolygonF>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QStringList>
#include <QTabWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QWidget>
#endif

namespace sm {

namespace {

std::string to_lower_str(std::string s)
{
	std::transform(s.begin(), s.end(), s.begin(),
		       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
	return s;
}

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
std::string build_unique_ffmpeg_source_name(const std::string &base_name)
{
	std::string candidate = base_name.empty() ? std::string("Media") : base_name;
	obs_source_t *existing = obs_get_source_by_name(candidate.c_str());
	if (!existing)
		return candidate;
	obs_source_release(existing);

	for (int i = 2; i < 1000; ++i) {
		std::string numbered = candidate + " (" + std::to_string(i) + ")";
		existing = obs_get_source_by_name(numbered.c_str());
		if (!existing)
			return numbered;
		obs_source_release(existing);
	}
	return candidate + "-" + sm_generate_uuid().substr(0, 8);
}
#endif

} // namespace

bool sm_drop_is_compatible_video_file(const std::string &file_path)
{
	if (file_path.empty())
		return false;

	static constexpr std::array<const char *, 11> kVideoExtensions = {
		".mp4", ".mov", ".mkv", ".avi", ".mpeg", ".mpg", ".webm", ".flv", ".m4v", ".ts", ".wmv",
	};

	const std::filesystem::path p = sm_path_from_utf8(file_path);
	const std::string ext = to_lower_str(sm_path_to_utf8(p.extension()));
	return std::find(kVideoExtensions.begin(), kVideoExtensions.end(), ext) != kVideoExtensions.end();
}

bool sm_drop_is_compatible_image_file(const std::string &file_path)
{
	return sm_is_supported_image_extension(file_path);
}

bool sm_drop_is_compatible_media_file(const std::string &file_path)
{
	return sm_drop_is_compatible_video_file(file_path) || sm_drop_is_compatible_image_file(file_path);
}

std::vector<std::string> sm_drop_filter_compatible_videos(const std::vector<std::string> &paths)
{
	std::vector<std::string> result;
	for (const auto &p : paths) {
		if (sm_drop_is_compatible_video_file(p))
			result.push_back(p);
	}
	return result;
}

std::vector<std::string> sm_drop_filter_compatible_media(const std::vector<std::string> &paths)
{
	std::vector<std::string> result;
	for (const auto &p : paths) {
		if (sm_drop_is_compatible_media_file(p))
			result.push_back(p);
	}
	return result;
}

bool sm_drop_is_preview_widget_descriptor(const std::string &class_name, const std::string &object_name)
{
	const std::string cls = to_lower_str(class_name);
	const std::string obj = to_lower_str(object_name);

	if (cls.find("obsbasicpreview") != std::string::npos || cls.find("obsqtdisplay") != std::string::npos)
		return true;
	if (obj.find("preview") != std::string::npos && cls.find("dock") == std::string::npos)
		return true;
	return false;
}

sm_drop_action_t sm_drop_decide_action(sm_drop_mode_t mode, bool prefer_stream_media, bool has_compatible_video)
{
	if (!has_compatible_video)
		return sm_drop_action_t::SM_DROP_ACTION_PASS_THROUGH;
	if (!prefer_stream_media || mode == sm_drop_mode_t::SM_DROP_MODE_PRESERVE_OBS)
		return sm_drop_action_t::SM_DROP_ACTION_PASS_THROUGH;
	if (mode == sm_drop_mode_t::SM_DROP_MODE_ASK)
		return sm_drop_action_t::SM_DROP_ACTION_ASK_USER;
	return sm_drop_action_t::SM_DROP_ACTION_CREATE_STREAM_MEDIA;
}

sm_row_play_action_t sm_decide_row_play_action(bool is_active_item, bool is_playing_or_opening, bool is_paused)
{
	if (is_active_item && (is_playing_or_opening || is_paused))
		return sm_row_play_action_t::SM_ROW_ACTION_TOGGLE_PLAY_PAUSE;
	return sm_row_play_action_t::SM_ROW_ACTION_PLAY_ITEM;
}

sm_row_tally_state_t sm_compute_row_tally_state(bool is_active_item, bool is_playing_or_opening, bool is_paused,
						bool in_program)
{
	if (!is_active_item || (!is_playing_or_opening && !is_paused))
		return sm_row_tally_state_t::SM_ROW_TALLY_IDLE;
	return in_program ? sm_row_tally_state_t::SM_ROW_TALLY_PROGRAM : sm_row_tally_state_t::SM_ROW_TALLY_PREVIEW;
}

bool sm_drop_create_source_in_current_scene(const std::string &file_path, bool use_fallback_ffmpeg)
{
#if defined(SM_HAS_OBS) && defined(SM_HAS_FRONTEND) && !defined(SM_STANDALONE_TESTS)
	if (!sm_drop_is_compatible_video_file(file_path))
		return false;

	if (!use_fallback_ffmpeg) {
		const sm_global_config_t cfg = sm_global_config_get();
		const bool play_now = (cfg.preview_drop_action == sm_preview_drop_action_t::SM_PREVIEW_DROP_ADD_AND_PLAY);
		return sm_active_scene_add_videos({file_path}, play_now);
	}

	obs_source_t *scene_source = nullptr;
	if (obs_frontend_preview_program_mode_active())
		scene_source = obs_frontend_get_current_preview_scene();
	if (!scene_source)
		scene_source = obs_frontend_get_current_scene();
	if (!scene_source)
		return false;

	obs_scene_t *scene = obs_scene_from_source(scene_source);
	if (!scene) {
		obs_source_release(scene_source);
		return false;
	}

	const std::filesystem::path p = sm_path_from_utf8(file_path);
	const std::string source_name = build_unique_ffmpeg_source_name(sm_path_to_utf8(p.stem()));

	obs_data_t *settings = obs_data_create();
	obs_data_set_bool(settings, "is_local_file", true);
	obs_data_set_string(settings, "local_file", file_path.c_str());
	obs_source_t *new_source = obs_source_create("ffmpeg_source", source_name.c_str(), settings, nullptr);
	obs_data_release(settings);

	bool ok = false;
	if (new_source) {
		obs_sceneitem_t *item = obs_scene_add(scene, new_source);
		ok = (item != nullptr);
		obs_source_release(new_source);
	}

	obs_source_release(scene_source);
	return ok;
#else
	(void)file_path;
	(void)use_fallback_ffmpeg;
	return false;
#endif
}

#if defined(SM_HAS_OBS) && defined(SM_HAS_FRONTEND) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

namespace {

std::vector<std::string> extract_local_paths(const QMimeData *mime)
{
	std::vector<std::string> paths;
	if (!mime || !mime->hasUrls())
		return paths;
	const QList<QUrl> urls = mime->urls();
	for (const QUrl &url : urls) {
		if (url.isLocalFile()) {
			const QString local = url.toLocalFile();
			if (!local.isEmpty())
				paths.push_back(local.toUtf8().constData());
		}
	}
	return paths;
}

QString format_ms(int64_t ms)
{
	if (ms < 0)
		ms = 0;
	const int64_t total_sec = ms / 1000;
	const int64_t mins = total_sec / 60;
	const int64_t secs = total_sec % 60;
	return QString("%1:%2").arg(mins, 2, 10, QChar('0')).arg(secs, 2, 10, QChar('0'));
}

enum class sm_dock_icon_t {
	Play,
	Pause,
	Stop,
	Restart,
	Prev,
	Next,
	Up,
	Down,
	Gear,
	Close,
	More,
	Eye,
	Plus,
	Pencil,
	Pin,
};

QIcon make_dock_icon(sm_dock_icon_t type, const QColor &color, int size = 16)
{
	const int scale = 2;
	QPixmap pm(size * scale, size * scale);
	pm.fill(Qt::transparent);
	pm.setDevicePixelRatio(static_cast<qreal>(scale));

	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing, true);

	const qreal s = static_cast<qreal>(size);
	QPen stroke_pen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);

	switch (type) {
	case sm_dock_icon_t::Play: {
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		QPolygonF tri;
		tri << QPointF(s * 0.28, s * 0.18) << QPointF(s * 0.28, s * 0.82) << QPointF(s * 0.80, s * 0.50);
		p.drawPolygon(tri);
		break;
	}
	case sm_dock_icon_t::Pause: {
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		p.drawRoundedRect(QRectF(s * 0.24, s * 0.20, s * 0.18, s * 0.60), 1.0, 1.0);
		p.drawRoundedRect(QRectF(s * 0.58, s * 0.20, s * 0.18, s * 0.60), 1.0, 1.0);
		break;
	}
	case sm_dock_icon_t::Stop: {
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		p.drawRoundedRect(QRectF(s * 0.24, s * 0.24, s * 0.52, s * 0.52), 1.5, 1.5);
		break;
	}
	case sm_dock_icon_t::Restart: {
		p.setPen(stroke_pen);
		p.setBrush(Qt::NoBrush);
		p.drawArc(QRectF(s * 0.22, s * 0.22, s * 0.56, s * 0.56), 45 * 16, 280 * 16);
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		QPolygonF arrow;
		arrow << QPointF(s * 0.60, s * 0.16) << QPointF(s * 0.84, s * 0.20) << QPointF(s * 0.72, s * 0.40);
		p.drawPolygon(arrow);
		break;
	}
	case sm_dock_icon_t::Prev: {
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		p.drawRoundedRect(QRectF(s * 0.20, s * 0.22, s * 0.12, s * 0.56), 0.8, 0.8);
		QPolygonF tri;
		tri << QPointF(s * 0.78, s * 0.22) << QPointF(s * 0.78, s * 0.78) << QPointF(s * 0.36, s * 0.50);
		p.drawPolygon(tri);
		break;
	}
	case sm_dock_icon_t::Next: {
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		QPolygonF tri;
		tri << QPointF(s * 0.22, s * 0.22) << QPointF(s * 0.22, s * 0.78) << QPointF(s * 0.64, s * 0.50);
		p.drawPolygon(tri);
		p.drawRoundedRect(QRectF(s * 0.68, s * 0.22, s * 0.12, s * 0.56), 0.8, 0.8);
		break;
	}
	case sm_dock_icon_t::Up: {
		p.setPen(stroke_pen);
		p.setBrush(Qt::NoBrush);
		QPolygonF line;
		line << QPointF(s * 0.22, s * 0.64) << QPointF(s * 0.50, s * 0.34) << QPointF(s * 0.78, s * 0.64);
		p.drawPolyline(line);
		break;
	}
	case sm_dock_icon_t::Down: {
		p.setPen(stroke_pen);
		p.setBrush(Qt::NoBrush);
		QPolygonF line;
		line << QPointF(s * 0.22, s * 0.36) << QPointF(s * 0.50, s * 0.66) << QPointF(s * 0.78, s * 0.36);
		p.drawPolyline(line);
		break;
	}
	case sm_dock_icon_t::Gear: {
		const qreal cx = s * 0.50;
		const qreal cy = s * 0.50;
		QPen tooth_pen(color, 2.0, Qt::SolidLine, Qt::RoundCap);
		p.setPen(tooth_pen);
		constexpr double kPi = 3.14159265358979323846;
		for (int i = 0; i < 8; ++i) {
			const double angle = (static_cast<double>(i) * kPi) / 4.0;
			const qreal x1 = cx + std::cos(angle) * (s * 0.25);
			const qreal y1 = cy + std::sin(angle) * (s * 0.25);
			const qreal x2 = cx + std::cos(angle) * (s * 0.36);
			const qreal y2 = cy + std::sin(angle) * (s * 0.36);
			p.drawLine(QPointF(x1, y1), QPointF(x2, y2));
		}
		p.setPen(QPen(color, 1.9));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(QPointF(cx, cy), s * 0.22, s * 0.22);
		break;
	}
	case sm_dock_icon_t::Close: {
		p.setPen(stroke_pen);
		p.setBrush(Qt::NoBrush);
		p.drawLine(QPointF(s * 0.26, s * 0.26), QPointF(s * 0.74, s * 0.74));
		p.drawLine(QPointF(s * 0.74, s * 0.26), QPointF(s * 0.26, s * 0.74));
		break;
	}
	case sm_dock_icon_t::More: {
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		const qreal r = s * 0.095;
		const qreal cy = s * 0.50;
		p.drawEllipse(QPointF(s * 0.24, cy), r, r);
		p.drawEllipse(QPointF(s * 0.50, cy), r, r);
		p.drawEllipse(QPointF(s * 0.76, cy), r, r);
		break;
	}
	case sm_dock_icon_t::Eye: {
		p.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(Qt::NoBrush);
		p.drawEllipse(QRectF(s * 0.14, s * 0.27, s * 0.72, s * 0.46));
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		p.drawEllipse(QPointF(s * 0.50, s * 0.50), s * 0.13, s * 0.13);
		break;
	}
	case sm_dock_icon_t::Plus: {
		p.setPen(QPen(color, 1.9, Qt::SolidLine, Qt::RoundCap));
		p.drawLine(QPointF(s * 0.50, s * 0.22), QPointF(s * 0.50, s * 0.78));
		p.drawLine(QPointF(s * 0.22, s * 0.50), QPointF(s * 0.78, s * 0.50));
		break;
	}
	case sm_dock_icon_t::Pencil: {
		p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(Qt::NoBrush);
		QPolygonF body;
		body << QPointF(s * 0.68, s * 0.18) << QPointF(s * 0.82, s * 0.32)
		     << QPointF(s * 0.36, s * 0.78) << QPointF(s * 0.20, s * 0.80) << QPointF(s * 0.22, s * 0.64);
		p.drawPolygon(body);
		p.drawLine(QPointF(s * 0.56, s * 0.30), QPointF(s * 0.70, s * 0.44));
		break;
	}
	case sm_dock_icon_t::Pin: {
		p.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(Qt::NoBrush);
		p.drawLine(QPointF(s * 0.34, s * 0.22), QPointF(s * 0.66, s * 0.22));
		p.drawLine(QPointF(s * 0.40, s * 0.22), QPointF(s * 0.36, s * 0.48));
		p.drawLine(QPointF(s * 0.60, s * 0.22), QPointF(s * 0.64, s * 0.48));
		p.drawLine(QPointF(s * 0.26, s * 0.54), QPointF(s * 0.74, s * 0.54));
		p.drawLine(QPointF(s * 0.50, s * 0.54), QPointF(s * 0.50, s * 0.84));
		break;
	}
	}

	p.end();
	return QIcon(pm);
}

QString make_slim_slider_style(const QString &accent_color);

QIcon make_color_swatch_icon(sm_item_color_t color)
{
	QPixmap pm(24, 24);
	pm.setDevicePixelRatio(2.0);
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing, true);
	const char *hex = sm_item_color_hex(color);
	if (hex && hex[0] != '\0') {
		p.setPen(QPen(QColor(255, 255, 255, 70), 1.0));
		p.setBrush(QColor(QString::fromLatin1(hex)));
		p.drawRoundedRect(QRectF(1.5, 1.5, 9.0, 9.0), 2.5, 2.5);
	} else {
		p.setPen(QPen(QColor("#6e7787"), 1.0, Qt::DashLine));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(QRectF(1.5, 1.5, 9.0, 9.0), 2.5, 2.5);
	}
	p.end();
	return QIcon(pm);
}

void populate_color_tag_combo(QComboBox *combo)
{
	if (!combo)
		return;
	struct entry_t {
		sm_item_color_t color;
		const char *key;
	};
	static constexpr entry_t kEntries[] = {
		{sm_item_color_t::SM_COLOR_NONE, "ColorTagNone"},
		{sm_item_color_t::SM_COLOR_BLUE, "ColorTagBlue"},
		{sm_item_color_t::SM_COLOR_PURPLE, "ColorTagPurple"},
		{sm_item_color_t::SM_COLOR_RED, "ColorTagRed"},
		{sm_item_color_t::SM_COLOR_GREEN, "ColorTagGreen"},
		{sm_item_color_t::SM_COLOR_AMBER, "ColorTagAmber"},
	};
	for (const auto &e : kEntries) {
		combo->addItem(make_color_swatch_icon(e.color), QString::fromUtf8(obs_module_text(e.key)),
			       static_cast<int>(e.color));
	}
}

void populate_transition_type_combo(QComboBox *combo)
{
	if (!combo)
		return;
	combo->addItem(QString::fromUtf8(obs_module_text("TransitionCrossfade")),
		       static_cast<int>(sm_transition_type_t::SM_TRANSITION_CROSSFADE));
	combo->addItem(QString::fromUtf8(obs_module_text("TransitionDipToBlack")),
		       static_cast<int>(sm_transition_type_t::SM_TRANSITION_DIP_TO_BLACK));
	combo->addItem(QString::fromUtf8(obs_module_text("TransitionSlideLeft")),
		       static_cast<int>(sm_transition_type_t::SM_TRANSITION_SLIDE_LEFT));
	combo->addItem(QString::fromUtf8(obs_module_text("TransitionWipeLeft")),
		       static_cast<int>(sm_transition_type_t::SM_TRANSITION_WIPE_LEFT));
}

QString format_target_scene_display(const std::string &target_scene)
{
	if (target_scene.empty())
		return {};
	if (target_scene == SM_TARGET_SCENE_PREVIOUS)
		return QString::fromUtf8(obs_module_text("ItemTargetScenePrevious"));
	return QString::fromUtf8(target_scene.c_str());
}

QString build_rich_row_tooltip(const sm_playlist_item_t &item, const sm_media_probe_result_t &probe,
			       bool is_queued_next)
{
	QStringList lines;
	lines << QString::fromUtf8(item.title.c_str());
	if (!item.file_path.empty()) {
		lines << QString("%1 %2").arg(QString::fromUtf8(obs_module_text("DockTooltipFile")),
					      QString::fromUtf8(item.file_path.c_str()));
	}
	const int64_t eff_ms = sm_compute_item_effective_duration_ms(
		probe.duration_ms, item.trim_in_ms, item.trim_out_ms, item.speed_percent, item.item_type,
		item.still_duration_ms);
	if (item.item_type == sm_item_type_t::SM_ITEM_IMAGE) {
		const QString dur = (eff_ms > 0) ? format_ms(eff_ms)
						 : QString::fromUtf8(obs_module_text("ItemStillManualBtn"));
		lines << QString("%1 %2 (%3)")
				 .arg(QString::fromUtf8(obs_module_text("DockTooltipDuration")), dur,
				      QString::fromUtf8(obs_module_text("ItemImageChip")));
	} else if (eff_ms > 0) {
		QString dur_line = QString("%1 %2").arg(QString::fromUtf8(obs_module_text("DockTooltipDuration")),
							format_ms(eff_ms));
		const int spd = sm_clamp_speed_percent(item.speed_percent);
		if (spd != 100)
			dur_line += QString(" (%1%)").arg(spd);
		lines << dur_line;
	}
	if (item.item_type == sm_item_type_t::SM_ITEM_VIDEO && (item.trim_in_ms > 0 || item.trim_out_ms > 0)) {
		const QString out_str = item.trim_out_ms > 0 ? format_ms(item.trim_out_ms) : QString("END");
		lines << QString("%1 %2 → %3")
				 .arg(QString::fromUtf8(obs_module_text("DockTooltipTrim")),
				      format_ms(item.trim_in_ms), out_str);
	}
	QStringList on_end;
	if (item.stop_stream_on_end)
		on_end << QString::fromUtf8(obs_module_text("ItemStopStreamCheck"));
	if (!item.target_scene_on_end.empty())
		on_end << QString("→ %1").arg(format_target_scene_display(item.target_scene_on_end));
	if (item.loop)
		on_end << "LOOP";
	if (!on_end.isEmpty()) {
		lines << QString("%1 %2").arg(QString::fromUtf8(obs_module_text("DockTooltipOnEnd")),
					      on_end.join(" · "));
	}
	if (!item.note.empty()) {
		lines << QString("%1 %2").arg(QString::fromUtf8(obs_module_text("DockTooltipNote")),
					      QString::fromUtf8(item.note.c_str()));
	}
	if (is_queued_next)
		lines << QString::fromUtf8(obs_module_text("DockTooltipQueuedNext"));
	return lines.join("\n");
}

class sm_elided_label_t : public QLabel {
public:
	explicit sm_elided_label_t(const QString &text = QString(), QWidget *parent = nullptr) : QLabel(text, parent)
	{
		setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		setMinimumWidth(0);
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		const QRect cr = contentsRect();
		if (cr.width() <= 0 || cr.height() <= 0)
			return;
		p.setFont(font());
		p.setPen(palette().color(foregroundRole()));
		const QString elided = fontMetrics().elidedText(text(), Qt::ElideRight, cr.width());
		p.drawText(cr, static_cast<int>(alignment()) | Qt::TextSingleLine, elided);
	}
};

class sm_click_slider_t : public QSlider {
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

void open_browser_target_in_system(bool is_local, const QString &url_text, const QString &file_text)
{
	if (is_local) {
		const QString path = file_text.trimmed();
		if (path.isEmpty())
			return;
		const QFileInfo fi(path);
		if (fi.exists())
			QDesktopServices::openUrl(QUrl::fromLocalFile(fi.absoluteFilePath()));
		return;
	}
	const QString url_str = url_text.trimmed();
	if (url_str.isEmpty())
		return;
	const QUrl url = QUrl::fromUserInput(url_str);
	if (url.isValid())
		QDesktopServices::openUrl(url);
}

bool can_open_browser_target(bool is_local, const QString &url_text, const QString &file_text)
{
	if (is_local) {
		const QString path = file_text.trimmed();
		return !path.isEmpty() && QFileInfo::exists(path);
	}
	return !url_text.trimmed().isEmpty();
}

using sm_item_nav_cb_t = std::function<bool(int delta, const sm_playlist_item_t &saved_item,
					    sm_playlist_item_t *out_next, bool *out_has_prev, bool *out_has_next)>;

QString make_dialog_seg_btn_style()
{
	return QString("QPushButton { background-color: rgba(255, 255, 255, 0.04); "
		       "border: 1px solid rgba(255, 255, 255, 0.12); border-radius: 4px; "
		       "color: #cfd6e2; font-size: 11px; font-weight: 600; padding: 2px 10px; min-width: 0px; }"
		       "QPushButton:hover { background-color: rgba(255, 255, 255, 0.10); }"
		       "QPushButton:checked { background-color: rgba(59, 130, 246, 0.35); "
		       "border: 1px solid #60a5fa; color: #ffffff; }");
}

QString make_dialog_primary_btn_style()
{
	return QString("QPushButton { background-color: rgba(43, 108, 176, 0.45); "
		       "border: 1px solid rgba(96, 165, 250, 0.65); border-radius: 4px; "
		       "color: #ffffff; font-weight: 700; padding: 4px 16px; min-width: 0px; }"
		       "QPushButton:hover { background-color: rgba(43, 108, 176, 0.65); }"
		       "QPushButton:disabled { background-color: rgba(255, 255, 255, 0.06); "
		       "border-color: rgba(255, 255, 255, 0.12); color: #6e7787; }");
}

QString role_description_text(sm_source_role_t role)
{
	switch (role) {
	case sm_source_role_t::SM_ROLE_INDIVIDUAL:
		return QString::fromUtf8(obs_module_text("SourceProfileRoleDescSegments"));
	case sm_source_role_t::SM_ROLE_SEQUENCES:
		return QString::fromUtf8(obs_module_text("SourceProfileRoleDescIntervals"));
	case sm_source_role_t::SM_ROLE_CUSTOM:
	default:
		return QString::fromUtf8(obs_module_text("SourceProfileRoleDescCustom"));
	}
}

QHBoxLayout *create_color_pills_row(QWidget *parent, QButtonGroup *group, sm_item_color_t initial_color,
				    int pill_size = 20)
{
	auto *row = new QHBoxLayout();
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(5);
	struct color_opt_t {
		sm_item_color_t color;
		const char *key;
	};
	static constexpr color_opt_t kColorOpts[] = {
		{sm_item_color_t::SM_COLOR_NONE, "ColorTagNone"},
		{sm_item_color_t::SM_COLOR_BLUE, "ColorTagBlue"},
		{sm_item_color_t::SM_COLOR_PURPLE, "ColorTagPurple"},
		{sm_item_color_t::SM_COLOR_RED, "ColorTagRed"},
		{sm_item_color_t::SM_COLOR_GREEN, "ColorTagGreen"},
		{sm_item_color_t::SM_COLOR_AMBER, "ColorTagAmber"},
	};
	const int rad = pill_size / 2;
	for (const auto &opt : kColorOpts) {
		auto *cb = new QPushButton(parent);
		cb->setCheckable(true);
		cb->setFixedSize(pill_size, pill_size);
		cb->setCursor(Qt::PointingHandCursor);
		cb->setToolTip(QString::fromUtf8(obs_module_text(opt.key)));
		const char *hex = sm_item_color_hex(opt.color);
		if (hex && hex[0] != '\0') {
			cb->setStyleSheet(
				QString("QPushButton { background-color: %1; border: 2px solid rgba(255,255,255,0.18); "
					"border-radius: %2px; padding: 0px; min-width: 0px; }"
					"QPushButton:hover { border: 2px solid rgba(255,255,255,0.65); }"
					"QPushButton:checked { border: 2px solid #ffffff; }"
					"QPushButton:disabled { opacity: 0.35; }")
					.arg(hex)
					.arg(rad));
		} else {
			cb->setText("×");
			cb->setStyleSheet(
				QString("QPushButton { background-color: rgba(255,255,255,0.06); color: #9aa3b2; "
					"border: 1px dashed #6e7787; border-radius: %1px; padding: 0px; min-width: 0px; "
					"font-size: 10px; font-weight: 700; }"
					"QPushButton:checked { border: 2px solid #ffffff; color: #ffffff; }")
					.arg(rad));
		}
		group->addButton(cb, static_cast<int>(opt.color));
		if (opt.color == initial_color)
			cb->setChecked(true);
		row->addWidget(cb);
	}
	return row;
}

class sm_playlist_item_dialog_t : public QDialog {
public:
	explicit sm_playlist_item_dialog_t(const sm_playlist_item_t &item, QWidget *parent = nullptr,
					   bool has_prev = false, bool has_next = false,
					   sm_item_nav_cb_t on_navigate = {})
		: QDialog(parent), item_(item), on_navigate_(std::move(on_navigate))
	{
		setWindowTitle(QString::fromUtf8(obs_module_text("ItemModalTitle")));
		setMinimumWidth(560);

		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(12, 12, 12, 12);
		root->setSpacing(10);

		// ---- Persistent Identity Header (always visible across all 3 tabs) ----
		auto *identity_card = new QFrame(this);
		identity_card->setFrameShape(QFrame::StyledPanel);
		identity_card->setStyleSheet(
			"QFrame { border: 1px solid #2e3340; border-radius: 6px; "
			"background-color: rgba(255, 255, 255, 0.03); }");
		auto *id_root = new QHBoxLayout(identity_card);
		id_root->setContentsMargins(10, 8, 10, 8);
		id_root->setSpacing(10);

		// Left: 88x50 Thumbnail + Status Badge stacked
		auto *thumb_col = new QVBoxLayout();
		thumb_col->setContentsMargins(0, 0, 0, 0);
		thumb_col->setSpacing(4);

		header_thumb_label_ = new QLabel(identity_card);
		header_thumb_label_->setFixedSize(88, 50);
		header_thumb_label_->setAlignment(Qt::AlignCenter);
		header_thumb_label_->setStyleSheet(
			"border: 1px solid rgba(255, 255, 255, 0.12); border-radius: 4px; background-color: #14171d;");
		thumb_col->addWidget(header_thumb_label_);

		file_status_label_ = new QLabel(identity_card);
		file_status_label_->setAlignment(Qt::AlignCenter);
		file_status_label_->setStyleSheet(
			"border: none; background: transparent; font-size: 10px; font-weight: 700;");
		thumb_col->addWidget(file_status_label_);

		file_meta_label_ = new QLabel(identity_card);
		file_meta_label_->setAlignment(Qt::AlignCenter);
		file_meta_label_->setStyleSheet(
			"border: none; background: transparent; font-size: 10px; color: #9aa3b2; "
			"font-family: \"Cascadia Mono\", \"Consolas\", monospace;");
		thumb_col->addWidget(file_meta_label_);
		id_root->addLayout(thumb_col);

		// Right: Title + Color Pills + Note (Row 1-2) and File Path + Browse + Open Folder (Row 3)
		auto *id_fields = new QVBoxLayout();
		id_fields->setContentsMargins(0, 0, 0, 0);
		id_fields->setSpacing(6);

		auto *title_row = new QHBoxLayout();
		title_row->setSpacing(6);
		title_edit_ = new QLineEdit(QString::fromUtf8(item_.title.c_str()), identity_card);
		title_edit_->setPlaceholderText(QString::fromUtf8(obs_module_text("ItemTitleLabel")));
		title_edit_->setStyleSheet("font-weight: 600;");
		title_row->addWidget(title_edit_, 1);

		color_group_ = new QButtonGroup(this);
		color_group_->setExclusive(true);
		title_row->addLayout(create_color_pills_row(identity_card, color_group_, item_.color_tag, 20));
		id_fields->addLayout(title_row);

		auto *file_row = new QHBoxLayout();
		file_row->setSpacing(4);
		file_edit_ = new QLineEdit(QString::fromUtf8(item_.file_path.c_str()), identity_card);
		auto *file_browse = new QPushButton(QString::fromUtf8(obs_module_text("ItemBrowseBtn")), identity_card);
		file_browse->setFixedHeight(24);
		file_browse->setStyleSheet("QPushButton { padding: 0px 10px; min-width: 0px; font-size: 11px; }");
		QObject::connect(file_browse, &QPushButton::clicked, [this]() {
			const QString chosen = QFileDialog::getOpenFileName(
				this, QString::fromUtf8(obs_module_text("VideoFile")), file_edit_->text(),
				QString::fromUtf8(obs_module_text("MediaFileFilter")));
			if (!chosen.isEmpty()) {
				file_edit_->setText(chosen);
				if (title_edit_->text().trimmed().isEmpty())
					title_edit_->setText(QFileInfo(chosen).completeBaseName());
			}
		});
		open_folder_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("ItemOpenFolderBtn")), identity_card);
		open_folder_btn_->setFixedHeight(24);
		open_folder_btn_->setStyleSheet("QPushButton { padding: 0px 8px; min-width: 0px; font-size: 11px; }");
		QObject::connect(open_folder_btn_, &QPushButton::clicked, [this]() {
			const QFileInfo fi(file_edit_->text().trimmed());
			const QString dir = fi.absolutePath();
			if (!dir.isEmpty() && QFileInfo::exists(dir))
				QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
		});
		file_row->addWidget(file_edit_, 1);
		file_row->addWidget(file_browse);
		file_row->addWidget(open_folder_btn_);
		id_fields->addLayout(file_row);

		note_edit_ = new QLineEdit(QString::fromUtf8(item_.note.c_str()), identity_card);
		note_edit_->setMaxLength(48);
		note_edit_->setPlaceholderText(QString::fromUtf8(obs_module_text("ItemNotePlaceholder")));
		id_fields->addWidget(note_edit_);

		id_root->addLayout(id_fields, 1);
		root->addWidget(identity_card);

		// ---- Silent Inline Validation Banner ----
		validation_banner_ = new QLabel(this);
		validation_banner_->setWordWrap(true);
		validation_banner_->setVisible(false);
		root->addWidget(validation_banner_);

		// ---- 3-Tab Layout ----
		tabs_ = new QTabWidget(this);

		// ======== Tab 1: Video & Playback ========
		auto *tab_video = new QWidget(tabs_);
		auto *video_layout = new QVBoxLayout(tab_video);
		video_layout->setSpacing(10);

		const QString seg_style = make_dialog_seg_btn_style();

		auto *playback_group = new QGroupBox(QString::fromUtf8(obs_module_text("ItemGroupPlayback")), tab_video);
		auto *pform = new QFormLayout(playback_group);
		pform->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		pform->setSpacing(8);

		// Segmented Scale Mode buttons
		auto *scale_row = new QHBoxLayout();
		scale_row->setSpacing(4);
		scale_group_ = new QButtonGroup(this);
		scale_group_->setExclusive(true);
		struct scale_opt_t {
			sm_scale_mode_t mode;
			const char *key;
		};
		static constexpr scale_opt_t kScales[] = {
			{sm_scale_mode_t::SM_SCALE_FIT, "ScaleModeFit"},
			{sm_scale_mode_t::SM_SCALE_COVER, "ScaleModeCover"},
			{sm_scale_mode_t::SM_SCALE_STRETCH, "ScaleModeStretch"},
		};
		for (const auto &opt : kScales) {
			auto *b = new QPushButton(QString::fromUtf8(obs_module_text(opt.key)), playback_group);
			b->setCheckable(true);
			b->setFixedHeight(26);
			b->setStyleSheet(seg_style);
			scale_group_->addButton(b, static_cast<int>(opt.mode));
			if (opt.mode == item_.scale_mode)
				b->setChecked(true);
			scale_row->addWidget(b, 1);
		}
		pform->addRow(QString::fromUtf8(obs_module_text("ItemScaleLabel")), scale_row);

		// Segmented End Behavior buttons
		auto *end_row = new QHBoxLayout();
		end_row->setSpacing(4);
		end_group_ = new QButtonGroup(this);
		end_group_->setExclusive(true);
		struct end_opt_t {
			sm_end_behavior_t behavior;
			const char *key;
		};
		static constexpr end_opt_t kEnds[] = {
			{sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME, "EndBehaviorFreeze"},
			{sm_end_behavior_t::SM_END_CLEAR_SCREEN, "EndBehaviorClear"},
		};
		for (const auto &opt : kEnds) {
			auto *b = new QPushButton(QString::fromUtf8(obs_module_text(opt.key)), playback_group);
			b->setCheckable(true);
			b->setFixedHeight(26);
			b->setStyleSheet(seg_style);
			end_group_->addButton(b, static_cast<int>(opt.behavior));
			if (opt.behavior == item_.end_behavior)
				b->setChecked(true);
			end_row->addWidget(b, 1);
		}
		pform->addRow(QString::fromUtf8(obs_module_text("ItemEndBehaviorLabel")), end_row);

		loop_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("ItemLoopCheck")), playback_group);
		loop_check_->setChecked(item_.loop);
		pform->addRow(QString(), loop_check_);
		video_layout->addWidget(playback_group);

		auto *trans_group = new QGroupBox(QString::fromUtf8(obs_module_text("ItemGroupTransition")), tab_video);
		auto *vform = new QFormLayout(trans_group);
		vform->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		vform->setSpacing(8);

		auto *fade_col = new QVBoxLayout();
		fade_col->setSpacing(4);
		auto *trans_top = new QHBoxLayout();
		trans_top->setSpacing(6);
		transition_combo_ = new QComboBox(trans_group);
		populate_transition_type_combo(transition_combo_);
		if (const int tidx = transition_combo_->findData(static_cast<int>(item_.transition_type)); tidx >= 0)
			transition_combo_->setCurrentIndex(tidx);
		trans_top->addWidget(transition_combo_, 1);

		crossfade_spin_ = new QSpinBox(trans_group);
		crossfade_spin_->setRange(0, 2000);
		crossfade_spin_->setSingleStep(50);
		crossfade_spin_->setSuffix(" ms");
		crossfade_spin_->setValue(sm_clamp_crossfade_ms(item_.crossfade_ms));
		trans_top->addWidget(crossfade_spin_);
		fade_col->addLayout(trans_top);

		auto *fade_presets = new QHBoxLayout();
		fade_presets->setSpacing(4);
		auto *preset_lbl = new QLabel(QString::fromUtf8(obs_module_text("ItemCrossfadePresetsLabel")), trans_group);
		preset_lbl->setStyleSheet("color: #8c96a8; font-size: 11px;");
		fade_presets->addWidget(preset_lbl);
		for (int ms : {0, 300, 500, 1000}) {
			auto *pb = new QPushButton(ms == 0 ? "0 ms" : QString("%1 ms").arg(ms), trans_group);
			pb->setFixedHeight(22);
			pb->setStyleSheet("QPushButton { padding: 0px 8px; min-width: 0px; font-size: 11px; }");
			QObject::connect(pb, &QPushButton::clicked, [this, ms]() { crossfade_spin_->setValue(ms); });
			fade_presets->addWidget(pb);
		}
		fade_presets->addStretch(1);
		fade_col->addLayout(fade_presets);
		vform->addRow(QString::fromUtf8(obs_module_text("ItemTransitionLabel")), fade_col);

		// Playback speed (videos only)
		speed_row_widget_ = new QWidget(trans_group);
		auto *speed_col = new QVBoxLayout(speed_row_widget_);
		speed_col->setContentsMargins(0, 0, 0, 0);
		speed_col->setSpacing(4);
		speed_spin_ = new QSpinBox(speed_row_widget_);
		speed_spin_->setRange(50, 200);
		speed_spin_->setSingleStep(5);
		speed_spin_->setSuffix("%");
		speed_spin_->setValue(sm_clamp_speed_percent(item_.speed_percent));
		speed_col->addWidget(speed_spin_);
		auto *speed_presets = new QHBoxLayout();
		speed_presets->setSpacing(4);
		for (const auto &sp : std::array<std::pair<const char *, int>, 5>{
			     {{"0.5×", 50}, {"1.0×", 100}, {"1.25×", 125}, {"1.5×", 150}, {"2.0×", 200}}}) {
			auto *sb = new QPushButton(QString::fromUtf8(sp.first), speed_row_widget_);
			sb->setFixedHeight(22);
			sb->setStyleSheet("QPushButton { padding: 0px 8px; min-width: 0px; font-size: 11px; }");
			QObject::connect(sb, &QPushButton::clicked, [this, v = sp.second]() { speed_spin_->setValue(v); });
			speed_presets->addWidget(sb);
		}
		speed_presets->addStretch(1);
		speed_col->addLayout(speed_presets);
		speed_row_label_ = new QLabel(QString::fromUtf8(obs_module_text("ItemSpeedLabel")), trans_group);
		vform->addRow(speed_row_label_, speed_row_widget_);

		// Still duration (images only: 0 = manual / infinite)
		still_row_widget_ = new QWidget(trans_group);
		auto *still_col = new QVBoxLayout(still_row_widget_);
		still_col->setContentsMargins(0, 0, 0, 0);
		still_col->setSpacing(4);
		still_dur_spin_ = new QDoubleSpinBox(still_row_widget_);
		still_dur_spin_->setRange(0.0, 3600.0);
		still_dur_spin_->setDecimals(1);
		still_dur_spin_->setSingleStep(1.0);
		still_dur_spin_->setSuffix(" s");
		still_dur_spin_->setValue(static_cast<double>(std::max<int64_t>(0, item_.still_duration_ms)) / 1000.0);
		still_col->addWidget(still_dur_spin_);
		auto *still_presets = new QHBoxLayout();
		still_presets->setSpacing(4);
		auto *man_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemStillManualBtn")),
						still_row_widget_);
		man_btn->setFixedHeight(22);
		man_btn->setStyleSheet("QPushButton { padding: 0px 8px; min-width: 0px; font-size: 11px; }");
		QObject::connect(man_btn, &QPushButton::clicked, [this]() { still_dur_spin_->setValue(0.0); });
		still_presets->addWidget(man_btn);
		for (int sec : {5, 10, 15, 30}) {
			auto *pb = new QPushButton(QString("%1 s").arg(sec), still_row_widget_);
			pb->setFixedHeight(22);
			pb->setStyleSheet("QPushButton { padding: 0px 8px; min-width: 0px; font-size: 11px; }");
			QObject::connect(pb, &QPushButton::clicked,
					 [this, sec]() { still_dur_spin_->setValue(static_cast<double>(sec)); });
			still_presets->addWidget(pb);
		}
		still_presets->addStretch(1);
		still_col->addLayout(still_presets);
		still_row_label_ = new QLabel(QString::fromUtf8(obs_module_text("ItemStillDurationLabel")), trans_group);
		vform->addRow(still_row_label_, still_row_widget_);

		video_layout->addWidget(trans_group);
		video_layout->addStretch(1);
		tabs_->addTab(tab_video, QString::fromUtf8(obs_module_text("ItemTabVideo")));

		// ======== Tab 2: Trim & Cue Point ========
		auto *tab_trim = new QWidget(tabs_);
		auto *trim_layout = new QVBoxLayout(tab_trim);
		trim_layout->setSpacing(8);

#if defined(SM_ENABLE_CUE_PREVIEW)
		trim_preview_ = std::make_unique<sm_trim_preview_panel_t>(tab_trim);
		trim_preview_->set_on_mark_in([this](int64_t pos_ms) {
			trim_in_spin_->setValue(static_cast<double>(std::max<int64_t>(0, pos_ms)) / 1000.0);
		});
		trim_preview_->set_on_mark_out([this](int64_t pos_ms) {
			trim_out_spin_->setValue(static_cast<double>(std::max<int64_t>(0, pos_ms)) / 1000.0);
		});
		trim_preview_->set_on_duration_known([this](int64_t dur_ms) {
			known_duration_ms_ = dur_ms;
			update_effective_duration_label();
		});
		if (QWidget *pw = trim_preview_->widget())
			trim_layout->addWidget(pw);
#endif

		auto *trim_inputs = new QHBoxLayout();
		trim_inputs->setSpacing(8);

		auto *in_lbl = new QLabel(QString::fromUtf8(obs_module_text("ItemTrimInLabel")), tab_trim);
		trim_in_spin_ = new QDoubleSpinBox(tab_trim);
		trim_in_spin_->setRange(0.0, 86400.0);
		trim_in_spin_->setDecimals(2);
		trim_in_spin_->setSingleStep(0.5);
		trim_in_spin_->setSuffix(" s");
		trim_in_spin_->setValue(static_cast<double>(std::max<int64_t>(0, item_.trim_in_ms)) / 1000.0);

		auto *out_lbl = new QLabel(QString::fromUtf8(obs_module_text("ItemTrimOutLabel")), tab_trim);
		trim_out_spin_ = new QDoubleSpinBox(tab_trim);
		trim_out_spin_->setRange(0.0, 86400.0);
		trim_out_spin_->setDecimals(2);
		trim_out_spin_->setSingleStep(0.5);
		trim_out_spin_->setSuffix(" s");
		trim_out_spin_->setValue(static_cast<double>(std::max<int64_t>(0, item_.trim_out_ms)) / 1000.0);

		auto *clear_trim_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemTrimClearBtn")), tab_trim);
		clear_trim_btn->setFixedHeight(24);
		clear_trim_btn->setStyleSheet("QPushButton { padding: 0px 8px; min-width: 0px; font-size: 11px; }");
		QObject::connect(clear_trim_btn, &QPushButton::clicked, [this]() {
			trim_in_spin_->setValue(0.0);
			trim_out_spin_->setValue(0.0);
		});

		trim_inputs->addWidget(in_lbl);
		trim_inputs->addWidget(trim_in_spin_, 1);
		trim_inputs->addWidget(out_lbl);
		trim_inputs->addWidget(trim_out_spin_, 1);
		trim_inputs->addWidget(clear_trim_btn);
		trim_layout->addLayout(trim_inputs);

		effective_dur_label_ = new QLabel(tab_trim);
		effective_dur_label_->setStyleSheet(
			"color: #9aa3b2; font-size: 11px; "
			"font-family: \"Cascadia Mono\", \"Consolas\", monospace;");
		trim_layout->addWidget(effective_dur_label_);

		auto *cue_group = new QGroupBox(QString::fromUtf8(obs_module_text("ItemCueGroupTitle")), tab_trim);
		auto *cue_form = new QFormLayout(cue_group);
		cue_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		cue_remaining_spin_ = new QDoubleSpinBox(cue_group);
		cue_remaining_spin_->setRange(0.0, 3600.0);
		cue_remaining_spin_->setDecimals(2);
		cue_remaining_spin_->setSingleStep(0.5);
		cue_remaining_spin_->setSuffix(" s");
		cue_remaining_spin_->setValue(static_cast<double>(std::max<int64_t>(0, item_.cue_remaining_ms)) / 1000.0);
		cue_form->addRow(QString::fromUtf8(obs_module_text("ItemCueRemainingLabel")), cue_remaining_spin_);

		cue_overlay_check_ =
			new QCheckBox(QString::fromUtf8(obs_module_text("ItemCueShowOverlayCheck")), cue_group);
		cue_overlay_check_->setChecked(item_.cue_show_overlay);
		cue_form->addRow(QString(), cue_overlay_check_);
		trim_layout->addWidget(cue_group);
		trim_layout->addStretch(1);
		tabs_->addTab(tab_trim, QString::fromUtf8(obs_module_text("ItemTabTrimCue")));

		// ======== Tab 3: Automation & Browser Layer ========
		auto *tab_auto = new QWidget(tabs_);
		auto *auto_layout = new QVBoxLayout(tab_auto);
		auto_layout->setSpacing(10);

		auto *end_group = new QGroupBox(QString::fromUtf8(obs_module_text("ItemAutomationGroupTitle")), tab_auto);
		auto *end_form = new QFormLayout(end_group);
		end_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

		scene_combo_ = new QComboBox(end_group);
		scene_combo_->addItem(QString::fromUtf8(obs_module_text("ItemTargetSceneNone")), QString(""));
		scene_combo_->addItem(QString::fromUtf8(obs_module_text("ItemTargetScenePrevious")),
				      QString::fromLatin1(SM_TARGET_SCENE_PREVIOUS));
		for (const std::string &scene_name : sm_automation_list_obs_scenes()) {
			const QString q_scene = QString::fromUtf8(scene_name.c_str());
			scene_combo_->addItem(q_scene, q_scene);
		}
		if (!item_.target_scene_on_end.empty()) {
			const QString saved_scene = QString::fromUtf8(item_.target_scene_on_end.c_str());
			int sidx = scene_combo_->findData(saved_scene);
			if (sidx < 0) {
				scene_combo_->addItem(saved_scene, saved_scene);
				sidx = scene_combo_->findData(saved_scene);
			}
			if (sidx >= 0)
				scene_combo_->setCurrentIndex(sidx);
		}
		end_form->addRow(QString::fromUtf8(obs_module_text("ItemTargetSceneLabel")), scene_combo_);

		stop_stream_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("ItemStopStreamCheck")), end_group);
		stop_stream_check_->setChecked(item_.stop_stream_on_end);
		end_form->addRow(QString(), stop_stream_check_);

		auto *prio_hint = new QLabel(QString::fromUtf8(obs_module_text("ItemEndPriorityHint")), end_group);
		prio_hint->setWordWrap(true);
		prio_hint->setStyleSheet("color: #8c96a8; font-size: 11px;");
		end_form->addRow(prio_hint);
		auto_layout->addWidget(end_group);

		overlay_group_ = new QGroupBox(QString::fromUtf8(obs_module_text("ItemCustomOverlayGroup")), tab_auto);
		overlay_group_->setCheckable(true);
		overlay_group_->setChecked(item_.use_custom_overlay);

		auto *ov_form = new QFormLayout(overlay_group_);
		ov_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		ov_visible_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("ItemOverlayVisibleCheck")),
						  overlay_group_);
		ov_visible_check_->setChecked(item_.overlay_visible);
		ov_form->addRow(ov_visible_check_);

		ov_local_check_ =
			new QCheckBox(QString::fromUtf8(obs_module_text("ItemOverlayLocalCheck")), overlay_group_);
		ov_local_check_->setChecked(item_.overlay_is_local_file);
		ov_form->addRow(ov_local_check_);

		ov_url_edit_ = new QLineEdit(QString::fromUtf8(item_.overlay_url.c_str()), overlay_group_);
		ov_form->addRow(QString::fromUtf8(obs_module_text("ItemOverlayUrlLabel")), ov_url_edit_);

		auto *ov_file_row = new QHBoxLayout();
		ov_file_edit_ = new QLineEdit(QString::fromUtf8(item_.overlay_local_file.c_str()), overlay_group_);
		auto *ov_browse = new QPushButton(QString::fromUtf8(obs_module_text("ItemBrowseBtn")), overlay_group_);
		QObject::connect(ov_browse, &QPushButton::clicked, [this]() {
			const QString chosen = QFileDialog::getOpenFileName(
				this, QString::fromUtf8(obs_module_text("BrowserLocalFile")), ov_file_edit_->text(),
				QString::fromUtf8(obs_module_text("BrowserLocalFileFilter")));
			if (!chosen.isEmpty())
				ov_file_edit_->setText(chosen);
		});
		ov_file_row->addWidget(ov_file_edit_, 1);
		ov_file_row->addWidget(ov_browse);
		ov_form->addRow(QString::fromUtf8(obs_module_text("ItemOverlayFileLabel")), ov_file_row);

		auto *ov_tpl_row = new QHBoxLayout();
		ov_tpl_row->setSpacing(6);
		auto *tpl_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("BrowserTemplateUseBtn")), overlay_group_);
		tpl_btn->setFocusPolicy(Qt::NoFocus);
		QObject::connect(tpl_btn, &QPushButton::clicked, [this, tpl_btn]() {
			QMenu menu(this);
			struct tpl_entry_t {
				const char *label_key;
				const char *file;
			};
			static constexpr tpl_entry_t kTemplates[] = {
				{"BrowserTemplateLowerThird", "templates/lower-third.html"},
				{"BrowserTemplateProgressBar", "templates/progress-bar.html"},
				{"BrowserTemplateCueCountdown", "templates/cue-countdown.html"},
			};
			for (const auto &t : kTemplates) {
				QAction *a = menu.addAction(QString::fromUtf8(obs_module_text(t.label_key)));
				QObject::connect(a, &QAction::triggered, [this, rel = t.file]() {
					char *resolved = obs_module_file(rel);
					if (!resolved)
						return;
					overlay_group_->setChecked(true);
					ov_visible_check_->setChecked(true);
					ov_local_check_->setChecked(true);
					ov_file_edit_->setText(QString::fromUtf8(resolved));
					bfree(resolved);
				});
			}
			menu.exec(tpl_btn->mapToGlobal(QPoint(0, tpl_btn->height())));
		});
		ov_tpl_row->addWidget(tpl_btn);

		ov_open_html_btn_ =
			new QPushButton(QString::fromUtf8(obs_module_text("BrowserOpenHtmlBtn")), overlay_group_);
		ov_open_html_btn_->setFocusPolicy(Qt::NoFocus);
		QObject::connect(ov_open_html_btn_, &QPushButton::clicked, [this]() {
			open_browser_target_in_system(ov_local_check_->isChecked(), ov_url_edit_->text(),
						      ov_file_edit_->text());
		});
		ov_tpl_row->addWidget(ov_open_html_btn_);
		ov_tpl_row->addStretch(1);
		ov_form->addRow("", ov_tpl_row);

		update_overlay_fields();
		QObject::connect(ov_local_check_, &QCheckBox::toggled, [this](bool) { update_overlay_fields(); });
		QObject::connect(ov_url_edit_, &QLineEdit::textChanged, [this](const QString &) {
			update_overlay_fields();
		});
		QObject::connect(ov_file_edit_, &QLineEdit::textChanged, [this](const QString &) {
			update_overlay_fields();
		});

		auto_layout->addWidget(overlay_group_);
		auto_layout->addStretch(1);
		tabs_->addTab(tab_auto, QString::fromUtf8(obs_module_text("ItemTabAutomationOverlay")));

		root->addWidget(tabs_, 1);

		// ---- Footer: Restore Defaults + Prev/Next + Cancel / Save (safe, no Save & Play) ----
		auto *btn_row = new QHBoxLayout();
		auto *restore_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemRestoreDefaultsBtn")), this);
		QObject::connect(restore_btn, &QPushButton::clicked, [this]() { restore_item_defaults(); });
		btn_row->addWidget(restore_btn);

		prev_item_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("ItemNavPrevBtn")), this);
		prev_item_btn_->setVisible(static_cast<bool>(on_navigate_));
		prev_item_btn_->setEnabled(has_prev);
		QObject::connect(prev_item_btn_, &QPushButton::clicked, [this]() { navigate_relative(-1); });
		btn_row->addWidget(prev_item_btn_);

		next_item_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("ItemNavNextBtn")), this);
		next_item_btn_->setVisible(static_cast<bool>(on_navigate_));
		next_item_btn_->setEnabled(has_next);
		QObject::connect(next_item_btn_, &QPushButton::clicked, [this]() { navigate_relative(1); });
		btn_row->addWidget(next_item_btn_);

		btn_row->addStretch(1);

		auto *cancel_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemCancelBtn")), this);
		save_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("ItemSaveBtn")), this);
		save_btn_->setDefault(true);
		save_btn_->setStyleSheet(
			"QPushButton { background-color: rgba(43, 108, 176, 0.42); "
			"border: 1px solid rgba(96, 165, 250, 0.65); border-radius: 4px; "
			"color: #ffffff; font-weight: 700; padding: 4px 16px; }"
			"QPushButton:hover { background-color: rgba(43, 108, 176, 0.62); }"
			"QPushButton:disabled { background-color: rgba(255, 255, 255, 0.06); "
			"border-color: rgba(255, 255, 255, 0.12); color: #6e7787; }");

		QObject::connect(cancel_btn, &QPushButton::clicked, this, &QDialog::reject);
		QObject::connect(save_btn_, &QPushButton::clicked, [this]() {
			if (validate_and_collect())
				accept();
		});

		btn_row->addWidget(cancel_btn);
		btn_row->addWidget(save_btn_);
		root->addLayout(btn_row);

		// Live reactivity
		QObject::connect(file_edit_, &QLineEdit::textChanged, [this]() {
			known_duration_ms_ = 0;
			update_media_type_ui();
			update_file_status();
			update_effective_duration_label();
			update_live_validation();
#if defined(SM_ENABLE_CUE_PREVIEW)
			if (trim_preview_ && tabs_ && tabs_->currentIndex() == 1)
				load_trim_preview_if_ready();
#endif
		});
		QObject::connect(speed_spin_, qOverload<int>(&QSpinBox::valueChanged),
				 [this]() { update_effective_duration_label(); });
		QObject::connect(still_dur_spin_, qOverload<double>(&QDoubleSpinBox::valueChanged),
				 [this]() { update_effective_duration_label(); });
		auto on_trim_changed = [this]() {
			update_effective_duration_label();
			update_live_validation();
			update_tab_indicators();
#if defined(SM_ENABLE_CUE_PREVIEW)
			if (trim_preview_) {
				trim_preview_->update_trim_bounds(current_trim_in_ms(), current_trim_out_ms(),
								  current_cue_remaining_ms());
			}
#endif
		};
		QObject::connect(trim_in_spin_, qOverload<double>(&QDoubleSpinBox::valueChanged), on_trim_changed);
		QObject::connect(trim_out_spin_, qOverload<double>(&QDoubleSpinBox::valueChanged), on_trim_changed);
		QObject::connect(cue_remaining_spin_, qOverload<double>(&QDoubleSpinBox::valueChanged), [this]() {
			update_tab_indicators();
#if defined(SM_ENABLE_CUE_PREVIEW)
			if (trim_preview_) {
				trim_preview_->update_trim_bounds(current_trim_in_ms(), current_trim_out_ms(),
								  current_cue_remaining_ms());
			}
#endif
		});
		QObject::connect(scene_combo_, &QComboBox::currentIndexChanged, [this]() { update_tab_indicators(); });
		QObject::connect(overlay_group_, &QGroupBox::toggled, [this]() { update_tab_indicators(); });
		QObject::connect(loop_check_, &QCheckBox::toggled, [this]() { update_live_validation(); });
		QObject::connect(stop_stream_check_, &QCheckBox::toggled, [this]() {
			update_live_validation();
			update_tab_indicators();
		});

#if defined(SM_ENABLE_CUE_PREVIEW)
		QObject::connect(tabs_, &QTabWidget::currentChanged, [this](int idx) {
			if (!trim_preview_)
				return;
			if (idx == 1)
				load_trim_preview_if_ready();
			else
				trim_preview_->stop_and_release();
		});
#endif

		update_media_type_ui();
		update_file_status();
		update_effective_duration_label();
		update_live_validation();
		update_tab_indicators();

		last_probe_rev_ = sm_media_probe_cache_t::instance().revision();
		probe_poll_timer_ = new QTimer(this);
		probe_poll_timer_->setInterval(250);
		QObject::connect(probe_poll_timer_, &QTimer::timeout, [this]() {
			const uint64_t rev = sm_media_probe_cache_t::instance().revision();
			if (rev != last_probe_rev_) {
				last_probe_rev_ = rev;
				update_file_status();
				update_effective_duration_label();
			}
		});
		probe_poll_timer_->start();
	}

	~sm_playlist_item_dialog_t() override
	{
		if (probe_poll_timer_)
			probe_poll_timer_->stop();
#if defined(SM_ENABLE_CUE_PREVIEW)
		if (trim_preview_)
			trim_preview_->stop_and_release();
#endif
	}

	void done(int r) override
	{
		if (probe_poll_timer_)
			probe_poll_timer_->stop();
#if defined(SM_ENABLE_CUE_PREVIEW)
		if (trim_preview_)
			trim_preview_->stop_and_release();
#endif
		QDialog::done(r);
	}

	sm_playlist_item_t result_item() const { return item_; }

private:
	int64_t current_trim_in_ms() const
	{
		return std::max<int64_t>(0, static_cast<int64_t>(std::llround(trim_in_spin_->value() * 1000.0)));
	}

	int64_t current_trim_out_ms() const
	{
		return std::max<int64_t>(0, static_cast<int64_t>(std::llround(trim_out_spin_->value() * 1000.0)));
	}

	int64_t current_cue_remaining_ms() const
	{
		return std::max<int64_t>(0, static_cast<int64_t>(std::llround(cue_remaining_spin_->value() * 1000.0)));
	}

#if defined(SM_ENABLE_CUE_PREVIEW)
	void load_trim_preview_if_ready()
	{
		if (!trim_preview_)
			return;
		const std::string path = file_edit_->text().trimmed().toUtf8().constData();
		if (sm_drop_is_compatible_video_file(path) && QFileInfo::exists(QString::fromUtf8(path.c_str()))) {
			trim_preview_->load_file(path, current_trim_in_ms(), current_trim_out_ms(),
						 current_cue_remaining_ms());
		} else {
			trim_preview_->stop_and_release();
		}
	}
#endif

	void update_tab_indicators()
	{
		if (!tabs_)
			return;
		const bool trim_active = (current_trim_in_ms() > 0 || current_trim_out_ms() > 0 ||
					  cue_remaining_spin_->value() > 0.001);
		const bool auto_active = (!scene_combo_->currentData().toString().isEmpty() ||
					  stop_stream_check_->isChecked() || overlay_group_->isChecked());

		QString t2 = QString::fromUtf8(obs_module_text("ItemTabTrimCue"));
		if (trim_active)
			t2 += " •";
		tabs_->setTabText(1, t2);

		QString t3 = QString::fromUtf8(obs_module_text("ItemTabAutomationOverlay"));
		if (auto_active)
			t3 += " •";
		tabs_->setTabText(2, t3);
	}

	void update_file_status()
	{
		const QString path = file_edit_->text().trimmed();
		const std::string utf8 = path.toUtf8().constData();
		const QFileInfo fi(path);
		const sm_media_probe_result_t probe =
			sm_media_probe_cache_t::instance().request_or_get(utf8, current_trim_in_ms(), true);
		if (probe.duration_ms > 0 && known_duration_ms_ <= 0)
			known_duration_ms_ = probe.duration_ms;

		if (header_thumb_label_) {
			if (!probe.thumbnail.isNull()) {
				const QPixmap pm = QPixmap::fromImage(probe.thumbnail)
							   .scaled(128, 72, Qt::KeepAspectRatioByExpanding,
								   Qt::SmoothTransformation);
				header_thumb_label_->setPixmap(pm);
			} else {
				header_thumb_label_->clear();
			}
		}

		if (!path.isEmpty() && fi.exists() && fi.isFile()) {
			const double mb = static_cast<double>(fi.size()) / (1024.0 * 1024.0);
			file_status_label_->setText(
				QString::fromUtf8(obs_module_text("ItemFileFoundBadge")).arg(QString::number(mb, 'f', 1)));
			file_status_label_->setStyleSheet(
				"border: none; background: transparent; font-size: 11px; font-weight: 700; color: #7dd3a0;");
			if (file_meta_label_) {
				const QString dur_str = (known_duration_ms_ > 0) ? format_ms(known_duration_ms_) : "--:--";
				file_meta_label_->setText(QString::fromUtf8(obs_module_text("ItemHeaderMetaFormat"))
								  .arg(dur_str, QString::number(mb, 'f', 1)));
			}
			open_folder_btn_->setEnabled(true);
		} else {
			file_status_label_->setText(QString::fromUtf8(obs_module_text("ItemFileMissingStatus")));
			file_status_label_->setStyleSheet(
				"border: none; background: transparent; font-size: 11px; font-weight: 700; color: #ff8a8a;");
			if (file_meta_label_)
				file_meta_label_->setText(QFileInfo(path).fileName());
			open_folder_btn_->setEnabled(!path.isEmpty() && QFileInfo::exists(fi.absolutePath()));
		}
	}

	bool is_current_file_image() const
	{
		const std::string path = file_edit_ ? file_edit_->text().trimmed().toUtf8().constData() : std::string();
		return sm_drop_is_compatible_image_file(path);
	}

	int64_t current_still_duration_ms() const
	{
		return still_dur_spin_
			       ? std::max<int64_t>(0, static_cast<int64_t>(std::llround(still_dur_spin_->value() * 1000.0)))
			       : 0;
	}

	void update_media_type_ui()
	{
		const bool is_img = is_current_file_image();
		if (speed_row_label_)
			speed_row_label_->setVisible(!is_img);
		if (speed_row_widget_)
			speed_row_widget_->setVisible(!is_img);
		if (still_row_label_)
			still_row_label_->setVisible(is_img);
		if (still_row_widget_)
			still_row_widget_->setVisible(is_img);
		if (trim_in_spin_)
			trim_in_spin_->setEnabled(!is_img);
		if (trim_out_spin_)
			trim_out_spin_->setEnabled(!is_img);
	}

	void update_effective_duration_label()
	{
		if (is_current_file_image()) {
			const int64_t s_ms = current_still_duration_ms();
			if (s_ms > 0) {
				effective_dur_label_->setText(
					QString::fromUtf8(obs_module_text("ItemTrimEffectiveDuration")).arg(format_ms(s_ms)));
			} else {
				effective_dur_label_->setText(QString("%1: %2")
								      .arg(QString::fromUtf8(obs_module_text("ItemImageChip")),
									   QString::fromUtf8(obs_module_text("ItemStillManualBtn"))));
			}
			return;
		}
		const int spd = speed_spin_ ? sm_clamp_speed_percent(speed_spin_->value()) : 100;
		const int64_t eff_ms = sm_compute_item_effective_duration_ms(
			known_duration_ms_, current_trim_in_ms(), current_trim_out_ms(), spd,
			sm_item_type_t::SM_ITEM_VIDEO, 0);

		if (eff_ms > 0) {
			effective_dur_label_->setText(
				QString::fromUtf8(obs_module_text("ItemTrimEffectiveDuration")).arg(format_ms(eff_ms)));
		} else {
			effective_dur_label_->setText(QString::fromUtf8(obs_module_text("ItemTrimEffectiveUnknown")));
		}
	}

	sm_item_edit_validation_t update_live_validation()
	{
		const std::string path = file_edit_->text().trimmed().toUtf8().constData();
		const bool is_img = sm_drop_is_compatible_image_file(path);
		const bool ext_ok = !path.empty() && sm_drop_is_compatible_media_file(path);
		const sm_item_edit_validation_t v = sm_validate_playlist_item_edit(
			path, ext_ok, is_img ? 0 : current_trim_in_ms(), is_img ? 0 : current_trim_out_ms(),
			loop_check_->isChecked(), stop_stream_check_->isChecked());

		if (!v.valid) {
			const QString msg = v.error_invalid_file
						    ? QString::fromUtf8(obs_module_text("ItemErrorInvalidMedia"))
						    : QString::fromUtf8(obs_module_text("ItemErrorInvalidTrim"));
			validation_banner_->setText(msg);
			validation_banner_->setStyleSheet(
				"padding: 6px 8px; border-radius: 4px; font-size: 11px; font-weight: 600; "
				"background-color: rgba(217, 67, 54, 0.18); border: 1px solid rgba(217, 67, 54, 0.55); "
				"color: #ffb3ad;");
			validation_banner_->setVisible(true);
		} else if (v.warn_loop_overrides_stop_stream) {
			validation_banner_->setText(QString::fromUtf8(obs_module_text("ItemWarnLoopOverridesStop")));
			validation_banner_->setStyleSheet(
				"padding: 6px 8px; border-radius: 4px; font-size: 11px; font-weight: 600; "
				"background-color: rgba(229, 169, 60, 0.16); border: 1px solid rgba(229, 169, 60, 0.55); "
				"color: #f6d38b;");
			validation_banner_->setVisible(true);
		} else {
			validation_banner_->setVisible(false);
		}

		if (save_btn_)
			save_btn_->setEnabled(v.valid);
		return v;
	}

	void restore_item_defaults()
	{
		if (QAbstractButton *b = scale_group_->button(static_cast<int>(sm_scale_mode_t::SM_SCALE_FIT)))
			b->setChecked(true);
		if (QAbstractButton *b = end_group_->button(static_cast<int>(sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME)))
			b->setChecked(true);
		if (transition_combo_)
			transition_combo_->setCurrentIndex(0);
		crossfade_spin_->setValue(0);
		if (speed_spin_)
			speed_spin_->setValue(100);
		if (still_dur_spin_)
			still_dur_spin_->setValue(0.0);
		if (QAbstractButton *b = color_group_->button(static_cast<int>(sm_item_color_t::SM_COLOR_NONE)))
			b->setChecked(true);
		if (note_edit_)
			note_edit_->clear();
		loop_check_->setChecked(false);
		trim_in_spin_->setValue(0.0);
		trim_out_spin_->setValue(0.0);
		cue_remaining_spin_->setValue(0.0);
		cue_overlay_check_->setChecked(false);
		scene_combo_->setCurrentIndex(0);
		stop_stream_check_->setChecked(false);
		overlay_group_->setChecked(false);
		ov_visible_check_->setChecked(true);
		ov_local_check_->setChecked(false);
		ov_url_edit_->clear();
		ov_file_edit_->clear();
		update_effective_duration_label();
		update_live_validation();
		update_tab_indicators();
	}

	bool validate_and_collect()
	{
		const sm_item_edit_validation_t v = update_live_validation();
		if (!v.valid) {
			if (v.error_invalid_file && tabs_)
				tabs_->setCurrentIndex(0);
			else if (v.error_invalid_trim_range && tabs_)
				tabs_->setCurrentIndex(1);
			return false;
		}
		const QString path = file_edit_->text().trimmed();
		item_.file_path = path.toUtf8().constData();
		const bool is_img = sm_drop_is_compatible_image_file(item_.file_path);
		item_.item_type = is_img ? sm_item_type_t::SM_ITEM_IMAGE : sm_item_type_t::SM_ITEM_VIDEO;
		const QString title = title_edit_->text().trimmed();
		item_.title = title.isEmpty() ? QFileInfo(path).completeBaseName().toUtf8().constData()
					      : title.toUtf8().constData();
		item_.volume_percent = 100.0;
		item_.scale_mode = sm_scale_mode_from_int(scale_group_->checkedId());
		item_.end_behavior = sm_end_behavior_from_int(end_group_->checkedId());
		item_.loop = loop_check_->isChecked();
		item_.stop_stream_on_end = stop_stream_check_->isChecked();
		item_.trim_in_ms = is_img ? 0 : current_trim_in_ms();
		item_.trim_out_ms = is_img ? 0 : current_trim_out_ms();
		item_.crossfade_ms = sm_clamp_crossfade_ms(crossfade_spin_->value());
		if (transition_combo_)
			item_.transition_type = sm_transition_type_from_int(transition_combo_->currentData().toInt());
		item_.speed_percent = speed_spin_ ? sm_clamp_speed_percent(speed_spin_->value()) : 100;
		item_.still_duration_ms = is_img ? current_still_duration_ms() : 0;
		if (color_group_)
			item_.color_tag = sm_item_color_from_int(color_group_->checkedId());
		if (note_edit_)
			item_.note = note_edit_->text().trimmed().toUtf8().constData();
		item_.target_scene_on_end = scene_combo_->currentData().toString().trimmed().toUtf8().constData();
		item_.cue_remaining_ms =
			std::max<int64_t>(0, static_cast<int64_t>(std::llround(cue_remaining_spin_->value() * 1000.0)));
		item_.cue_show_overlay = cue_overlay_check_->isChecked();

		item_.use_custom_overlay = overlay_group_->isChecked();
		item_.overlay_visible = ov_visible_check_->isChecked();
		item_.overlay_is_local_file = ov_local_check_->isChecked();
		item_.overlay_url = ov_url_edit_->text().trimmed().toUtf8().constData();
		item_.overlay_local_file = ov_file_edit_->text().trimmed().toUtf8().constData();
		return true;
	}

	void update_overlay_fields()
	{
		if (!ov_local_check_ || !ov_url_edit_ || !ov_file_edit_)
			return;
		const bool is_local = ov_local_check_->isChecked();
		ov_url_edit_->setEnabled(!is_local);
		ov_file_edit_->setEnabled(is_local);
		if (ov_open_html_btn_) {
			ov_open_html_btn_->setEnabled(
				can_open_browser_target(is_local, ov_url_edit_->text(), ov_file_edit_->text()));
		}
	}

	void navigate_relative(int delta)
	{
		if (!on_navigate_ || !validate_and_collect())
			return;
		sm_playlist_item_t next_item;
		bool next_has_prev = false;
		bool next_has_next = false;
		if (!on_navigate_(delta, item_, &next_item, &next_has_prev, &next_has_next))
			return;
		load_item_into_ui(next_item, next_has_prev, next_has_next);
	}

	void load_item_into_ui(const sm_playlist_item_t &next_item, bool has_prev, bool has_next)
	{
		item_ = next_item;
		known_duration_ms_ = 0;

		const QSignalBlocker b_file(file_edit_);
		const QSignalBlocker b_speed(speed_spin_);
		const QSignalBlocker b_still(still_dur_spin_);
		const QSignalBlocker b_in(trim_in_spin_);
		const QSignalBlocker b_out(trim_out_spin_);
		const QSignalBlocker b_cue(cue_remaining_spin_);
		const QSignalBlocker b_scene(scene_combo_);
		const QSignalBlocker b_ov_grp(overlay_group_);
		const QSignalBlocker b_ov_loc(ov_local_check_);
		const QSignalBlocker b_ov_url(ov_url_edit_);
		const QSignalBlocker b_ov_file(ov_file_edit_);
		const QSignalBlocker b_loop(loop_check_);
		const QSignalBlocker b_stop(stop_stream_check_);

		title_edit_->setText(QString::fromUtf8(item_.title.c_str()));
		file_edit_->setText(QString::fromUtf8(item_.file_path.c_str()));
		if (note_edit_)
			note_edit_->setText(QString::fromUtf8(item_.note.c_str()));
		if (color_group_) {
			if (QAbstractButton *cb = color_group_->button(static_cast<int>(item_.color_tag)))
				cb->setChecked(true);
		}
		if (QAbstractButton *sb = scale_group_->button(static_cast<int>(item_.scale_mode)))
			sb->setChecked(true);
		if (QAbstractButton *eb = end_group_->button(static_cast<int>(item_.end_behavior)))
			eb->setChecked(true);
		loop_check_->setChecked(item_.loop);
		if (transition_combo_) {
			if (const int tidx = transition_combo_->findData(static_cast<int>(item_.transition_type));
			    tidx >= 0) {
				transition_combo_->setCurrentIndex(tidx);
			}
		}
		crossfade_spin_->setValue(sm_clamp_crossfade_ms(item_.crossfade_ms));
		if (speed_spin_)
			speed_spin_->setValue(sm_clamp_speed_percent(item_.speed_percent));
		if (still_dur_spin_)
			still_dur_spin_->setValue(
				static_cast<double>(std::max<int64_t>(0, item_.still_duration_ms)) / 1000.0);

		trim_in_spin_->setValue(static_cast<double>(std::max<int64_t>(0, item_.trim_in_ms)) / 1000.0);
		trim_out_spin_->setValue(static_cast<double>(std::max<int64_t>(0, item_.trim_out_ms)) / 1000.0);
		cue_remaining_spin_->setValue(static_cast<double>(std::max<int64_t>(0, item_.cue_remaining_ms)) / 1000.0);
		cue_overlay_check_->setChecked(item_.cue_show_overlay);

		if (item_.target_scene_on_end.empty()) {
			scene_combo_->setCurrentIndex(0);
		} else {
			const QString saved_scene = QString::fromUtf8(item_.target_scene_on_end.c_str());
			int sidx = scene_combo_->findData(saved_scene);
			if (sidx < 0) {
				scene_combo_->addItem(saved_scene, saved_scene);
				sidx = scene_combo_->findData(saved_scene);
			}
			if (sidx >= 0)
				scene_combo_->setCurrentIndex(sidx);
		}
		stop_stream_check_->setChecked(item_.stop_stream_on_end);

		overlay_group_->setChecked(item_.use_custom_overlay);
		ov_visible_check_->setChecked(item_.overlay_visible);
		ov_local_check_->setChecked(item_.overlay_is_local_file);
		ov_url_edit_->setText(QString::fromUtf8(item_.overlay_url.c_str()));
		ov_file_edit_->setText(QString::fromUtf8(item_.overlay_local_file.c_str()));

		update_overlay_fields();
		update_media_type_ui();
		update_file_status();
		update_effective_duration_label();
		update_live_validation();
		update_tab_indicators();
#if defined(SM_ENABLE_CUE_PREVIEW)
		if (trim_preview_ && tabs_ && tabs_->currentIndex() == 1)
			load_trim_preview_if_ready();
		else if (trim_preview_)
			trim_preview_->update_trim_bounds(current_trim_in_ms(), current_trim_out_ms(),
							  current_cue_remaining_ms());
#endif
		if (prev_item_btn_)
			prev_item_btn_->setEnabled(has_prev);
		if (next_item_btn_)
			next_item_btn_->setEnabled(has_next);
	}

	sm_playlist_item_t item_;
	sm_item_nav_cb_t on_navigate_;
	int64_t known_duration_ms_ = 0;
	uint64_t last_probe_rev_ = 0;
	QTimer *probe_poll_timer_ = nullptr;

	QTabWidget *tabs_ = nullptr;
	QLabel *header_thumb_label_ = nullptr;
	QLabel *file_status_label_ = nullptr;
	QLabel *file_meta_label_ = nullptr;
	QPushButton *open_folder_btn_ = nullptr;
	QLabel *validation_banner_ = nullptr;
	QPushButton *prev_item_btn_ = nullptr;
	QPushButton *next_item_btn_ = nullptr;
	QPushButton *save_btn_ = nullptr;

	QLineEdit *title_edit_ = nullptr;
	QLineEdit *file_edit_ = nullptr;
	QButtonGroup *scale_group_ = nullptr;
	QButtonGroup *end_group_ = nullptr;
	QComboBox *transition_combo_ = nullptr;
	QSpinBox *crossfade_spin_ = nullptr;
	QLabel *speed_row_label_ = nullptr;
	QWidget *speed_row_widget_ = nullptr;
	QSpinBox *speed_spin_ = nullptr;
	QLabel *still_row_label_ = nullptr;
	QWidget *still_row_widget_ = nullptr;
	QDoubleSpinBox *still_dur_spin_ = nullptr;
	QButtonGroup *color_group_ = nullptr;
	QLineEdit *note_edit_ = nullptr;
	QCheckBox *loop_check_ = nullptr;

#if defined(SM_ENABLE_CUE_PREVIEW)
	std::unique_ptr<sm_trim_preview_panel_t> trim_preview_;
#endif
	QDoubleSpinBox *trim_in_spin_ = nullptr;
	QDoubleSpinBox *trim_out_spin_ = nullptr;
	QLabel *effective_dur_label_ = nullptr;
	QDoubleSpinBox *cue_remaining_spin_ = nullptr;
	QCheckBox *cue_overlay_check_ = nullptr;

	QComboBox *scene_combo_ = nullptr;
	QCheckBox *stop_stream_check_ = nullptr;
	QGroupBox *overlay_group_ = nullptr;
	QCheckBox *ov_visible_check_ = nullptr;
	QCheckBox *ov_local_check_ = nullptr;
	QLineEdit *ov_url_edit_ = nullptr;
	QLineEdit *ov_file_edit_ = nullptr;
	QPushButton *ov_open_html_btn_ = nullptr;
};

class sm_batch_edit_dialog_t : public QDialog {
public:
	explicit sm_batch_edit_dialog_t(int selected_count, QWidget *parent = nullptr) : QDialog(parent)
	{
		setWindowTitle(QString::fromUtf8(obs_module_text("BatchEditTitle")).arg(selected_count));
		setMinimumWidth(480);

		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(12, 12, 12, 12);
		root->setSpacing(10);

		auto *top_row = new QHBoxLayout();
		auto *hint = new QLabel(QString::fromUtf8(obs_module_text("BatchEditHint")), this);
		hint->setWordWrap(true);
		hint->setStyleSheet("color: #9aa3b2; font-size: 11px;");
		top_row->addWidget(hint, 1);

		auto *all_btn = new QPushButton(QString::fromUtf8(obs_module_text("BatchEditSelectAllBtn")), this);
		all_btn->setFixedHeight(22);
		all_btn->setStyleSheet("QPushButton { padding: 0px 8px; min-width: 0px; font-size: 11px; }");
		auto *none_btn = new QPushButton(QString::fromUtf8(obs_module_text("BatchEditSelectNoneBtn")), this);
		none_btn->setFixedHeight(22);
		none_btn->setStyleSheet("QPushButton { padding: 0px 8px; min-width: 0px; font-size: 11px; }");
		top_row->addWidget(all_btn);
		top_row->addWidget(none_btn);
		root->addLayout(top_row);

		// Group 1: Playback & Transition
		auto *grp_pb = new QGroupBox(QString::fromUtf8(obs_module_text("BatchEditGroupPlayback")), this);
		auto *form1 = new QFormLayout(grp_pb);
		form1->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		form1->setSpacing(7);

		chk_scale_ = new QCheckBox(QString::fromUtf8(obs_module_text("BatchEditApplyScale")), grp_pb);
		scale_combo_ = new QComboBox(grp_pb);
		scale_combo_->addItem(QString::fromUtf8(obs_module_text("ScaleModeFit")),
				      static_cast<int>(sm_scale_mode_t::SM_SCALE_FIT));
		scale_combo_->addItem(QString::fromUtf8(obs_module_text("ScaleModeCover")),
				      static_cast<int>(sm_scale_mode_t::SM_SCALE_COVER));
		scale_combo_->addItem(QString::fromUtf8(obs_module_text("ScaleModeStretch")),
				      static_cast<int>(sm_scale_mode_t::SM_SCALE_STRETCH));
		scale_combo_->setEnabled(false);
		QObject::connect(chk_scale_, &QCheckBox::toggled, scale_combo_, &QWidget::setEnabled);
		form1->addRow(chk_scale_, scale_combo_);

		chk_end_ = new QCheckBox(QString::fromUtf8(obs_module_text("BatchEditApplyEnd")), grp_pb);
		end_combo_ = new QComboBox(grp_pb);
		end_combo_->addItem(QString::fromUtf8(obs_module_text("EndBehaviorFreeze")),
				    static_cast<int>(sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME));
		end_combo_->addItem(QString::fromUtf8(obs_module_text("EndBehaviorClear")),
				    static_cast<int>(sm_end_behavior_t::SM_END_CLEAR_SCREEN));
		end_combo_->setEnabled(false);
		QObject::connect(chk_end_, &QCheckBox::toggled, end_combo_, &QWidget::setEnabled);
		form1->addRow(chk_end_, end_combo_);

		chk_transition_ = new QCheckBox(QString::fromUtf8(obs_module_text("BatchEditApplyTransition")), grp_pb);
		transition_combo_ = new QComboBox(grp_pb);
		populate_transition_type_combo(transition_combo_);
		transition_combo_->setEnabled(false);
		QObject::connect(chk_transition_, &QCheckBox::toggled, transition_combo_, &QWidget::setEnabled);
		form1->addRow(chk_transition_, transition_combo_);

		chk_crossfade_ = new QCheckBox(QString::fromUtf8(obs_module_text("BatchEditApplyCrossfade")), grp_pb);
		crossfade_spin_ = new QSpinBox(grp_pb);
		crossfade_spin_->setRange(0, 2000);
		crossfade_spin_->setSingleStep(50);
		crossfade_spin_->setSuffix(" ms");
		crossfade_spin_->setEnabled(false);
		QObject::connect(chk_crossfade_, &QCheckBox::toggled, crossfade_spin_, &QWidget::setEnabled);
		form1->addRow(chk_crossfade_, crossfade_spin_);

		chk_speed_ = new QCheckBox(QString::fromUtf8(obs_module_text("BatchEditApplySpeed")), grp_pb);
		speed_spin_ = new QSpinBox(grp_pb);
		speed_spin_->setRange(50, 200);
		speed_spin_->setSingleStep(5);
		speed_spin_->setSuffix("%");
		speed_spin_->setValue(100);
		speed_spin_->setEnabled(false);
		QObject::connect(chk_speed_, &QCheckBox::toggled, speed_spin_, &QWidget::setEnabled);
		form1->addRow(chk_speed_, speed_spin_);
		root->addWidget(grp_pb);

		// Group 2: Organization & Automation
		auto *grp_org = new QGroupBox(QString::fromUtf8(obs_module_text("BatchEditGroupOrg")), this);
		auto *form2 = new QFormLayout(grp_org);
		form2->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		form2->setSpacing(7);

		chk_color_ = new QCheckBox(QString::fromUtf8(obs_module_text("BatchEditApplyColor")), grp_org);
		color_pills_widget_ = new QWidget(grp_org);
		color_group_ = new QButtonGroup(this);
		color_group_->setExclusive(true);
		auto *c_row = create_color_pills_row(color_pills_widget_, color_group_, sm_item_color_t::SM_COLOR_NONE, 20);
		c_row->addStretch(1);
		color_pills_widget_->setLayout(c_row);
		color_pills_widget_->setEnabled(false);
		QObject::connect(chk_color_, &QCheckBox::toggled, color_pills_widget_, &QWidget::setEnabled);
		form2->addRow(chk_color_, color_pills_widget_);

		chk_note_ = new QCheckBox(QString::fromUtf8(obs_module_text("BatchEditApplyNote")), grp_org);
		note_edit_ = new QLineEdit(grp_org);
		note_edit_->setMaxLength(48);
		note_edit_->setPlaceholderText(QString::fromUtf8(obs_module_text("ItemNotePlaceholder")));
		note_edit_->setEnabled(false);
		QObject::connect(chk_note_, &QCheckBox::toggled, note_edit_, &QWidget::setEnabled);
		form2->addRow(chk_note_, note_edit_);

		chk_played_ = new QCheckBox(QString::fromUtf8(obs_module_text("BatchEditApplyPlayed")), grp_org);
		played_combo_ = new QComboBox(grp_org);
		played_combo_->addItem(QString::fromUtf8(obs_module_text("BatchEditPlayedYes")), 1);
		played_combo_->addItem(QString::fromUtf8(obs_module_text("BatchEditPlayedNo")), 0);
		played_combo_->setEnabled(false);
		QObject::connect(chk_played_, &QCheckBox::toggled, played_combo_, &QWidget::setEnabled);
		form2->addRow(chk_played_, played_combo_);

		chk_target_scene_ = new QCheckBox(QString::fromUtf8(obs_module_text("BatchEditApplyTargetScene")), grp_org);
		target_scene_combo_ = new QComboBox(grp_org);
		target_scene_combo_->addItem(QString::fromUtf8(obs_module_text("ItemTargetSceneNone")), QString(""));
		target_scene_combo_->addItem(QString::fromUtf8(obs_module_text("ItemTargetScenePrevious")),
					     QString::fromLatin1(SM_TARGET_SCENE_PREVIOUS));
		for (const std::string &scene_name : sm_automation_list_obs_scenes()) {
			const QString q_scene = QString::fromUtf8(scene_name.c_str());
			target_scene_combo_->addItem(q_scene, q_scene);
		}
		target_scene_combo_->setEnabled(false);
		QObject::connect(chk_target_scene_, &QCheckBox::toggled, target_scene_combo_, &QWidget::setEnabled);
		form2->addRow(chk_target_scene_, target_scene_combo_);
		root->addWidget(grp_org);

		auto set_all_checks = [this](bool v) {
			for (QCheckBox *c : {chk_scale_, chk_end_, chk_transition_, chk_crossfade_, chk_speed_,
					     chk_color_, chk_note_, chk_played_, chk_target_scene_}) {
				if (c)
					c->setChecked(v);
			}
		};
		QObject::connect(all_btn, &QPushButton::clicked, [set_all_checks]() { set_all_checks(true); });
		QObject::connect(none_btn, &QPushButton::clicked, [set_all_checks]() { set_all_checks(false); });

		auto *btn_row = new QHBoxLayout();
		btn_row->addStretch(1);
		auto *cancel_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemCancelBtn")), this);
		auto *apply_btn = new QPushButton(QString::fromUtf8(obs_module_text("BatchEditApplyBtn")), this);
		apply_btn->setDefault(true);
		apply_btn->setStyleSheet(make_dialog_primary_btn_style());
		QObject::connect(cancel_btn, &QPushButton::clicked, this, &QDialog::reject);
		QObject::connect(apply_btn, &QPushButton::clicked, this, &QDialog::accept);
		btn_row->addWidget(cancel_btn);
		btn_row->addWidget(apply_btn);
		root->addLayout(btn_row);
	}

	sm_batch_item_patch_t patch() const
	{
		sm_batch_item_patch_t p;
		p.set_scale_mode = chk_scale_->isChecked();
		p.scale_mode = sm_scale_mode_from_int(scale_combo_->currentData().toInt());
		p.set_end_behavior = chk_end_->isChecked();
		p.end_behavior = sm_end_behavior_from_int(end_combo_->currentData().toInt());
		p.set_crossfade = chk_crossfade_->isChecked();
		p.crossfade_ms = sm_clamp_crossfade_ms(crossfade_spin_->value());
		p.set_transition_type = chk_transition_->isChecked();
		p.transition_type = sm_transition_type_from_int(transition_combo_->currentData().toInt());
		p.set_speed_percent = chk_speed_->isChecked();
		p.speed_percent = sm_clamp_speed_percent(speed_spin_->value());
		p.set_target_scene = chk_target_scene_->isChecked();
		p.target_scene_on_end = target_scene_combo_->currentData().toString().trimmed().toUtf8().constData();
		p.set_color_tag = chk_color_->isChecked();
		p.color_tag = color_group_ ? sm_item_color_from_int(color_group_->checkedId())
					   : sm_item_color_t::SM_COLOR_NONE;
		p.set_note = chk_note_->isChecked();
		p.note = note_edit_->text().trimmed().toUtf8().constData();
		p.set_played = chk_played_->isChecked();
		p.played = (played_combo_->currentData().toInt() == 1);
		return p;
	}

private:
	QCheckBox *chk_scale_ = nullptr;
	QComboBox *scale_combo_ = nullptr;
	QCheckBox *chk_end_ = nullptr;
	QComboBox *end_combo_ = nullptr;
	QCheckBox *chk_crossfade_ = nullptr;
	QSpinBox *crossfade_spin_ = nullptr;
	QCheckBox *chk_transition_ = nullptr;
	QComboBox *transition_combo_ = nullptr;
	QCheckBox *chk_speed_ = nullptr;
	QSpinBox *speed_spin_ = nullptr;
	QCheckBox *chk_target_scene_ = nullptr;
	QComboBox *target_scene_combo_ = nullptr;
	QCheckBox *chk_color_ = nullptr;
	QWidget *color_pills_widget_ = nullptr;
	QButtonGroup *color_group_ = nullptr;
	QCheckBox *chk_note_ = nullptr;
	QLineEdit *note_edit_ = nullptr;
	QCheckBox *chk_played_ = nullptr;
	QComboBox *played_combo_ = nullptr;
};

QIcon make_tally_dot_icon(const QColor &color, int size = 10)
{
	const int scale = 2;
	QPixmap pm(size * scale, size * scale);
	pm.fill(Qt::transparent);
	pm.setDevicePixelRatio(static_cast<qreal>(scale));
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setPen(Qt::NoPen);
	p.setBrush(color);
	const qreal r = (static_cast<qreal>(size) - 2.0) * 0.5;
	p.drawEllipse(QPointF(static_cast<qreal>(size) * 0.5, static_cast<qreal>(size) * 0.5), r, r);
	return QIcon(pm);
}

void populate_block_end_action_combo(QComboBox *combo)
{
	if (!combo)
		return;
	combo->addItem(QString::fromUtf8(obs_module_text("BlockEndStop")),
		       static_cast<int>(sm_block_end_action_t::SM_BLOCK_END_STOP));
	combo->addItem(QString::fromUtf8(obs_module_text("BlockEndLoop")),
		       static_cast<int>(sm_block_end_action_t::SM_BLOCK_END_LOOP_BLOCK));
	combo->addItem(QString::fromUtf8(obs_module_text("BlockEndCueFirst")),
		       static_cast<int>(sm_block_end_action_t::SM_BLOCK_END_CUE_FIRST_ITEM));
	combo->addItem(QString::fromUtf8(obs_module_text("BlockEndPlayFirstOnce")),
		       static_cast<int>(sm_block_end_action_t::SM_BLOCK_END_PLAY_FIRST_ONCE));
	combo->addItem(QString::fromUtf8(obs_module_text("BlockEndSwitchScene")),
		       static_cast<int>(sm_block_end_action_t::SM_BLOCK_END_SWITCH_SCENE));
	combo->addItem(QString::fromUtf8(obs_module_text("BlockEndPlayTarget")),
		       static_cast<int>(sm_block_end_action_t::SM_BLOCK_END_PLAY_TARGET));
	combo->addItem(QString::fromUtf8(obs_module_text("BlockEndStopStream")),
		       static_cast<int>(sm_block_end_action_t::SM_BLOCK_END_STOP_STREAM));
}

QString format_block_end_badge(const sm_playlist_item_t &hdr)
{
	switch (hdr.block_end_action) {
	case sm_block_end_action_t::SM_BLOCK_END_LOOP_BLOCK:
		return "LOOP";
	case sm_block_end_action_t::SM_BLOCK_END_CUE_FIRST_ITEM:
		return "CUE 1º";
	case sm_block_end_action_t::SM_BLOCK_END_PLAY_FIRST_ONCE:
		return "1º+STOP";
	case sm_block_end_action_t::SM_BLOCK_END_SWITCH_SCENE:
		return hdr.block_end_target_scene.empty()
			       ? QString("→ CENA")
			       : QString("→ %1").arg(format_target_scene_display(hdr.block_end_target_scene));
	case sm_block_end_action_t::SM_BLOCK_END_PLAY_TARGET:
		return "→ BLOCO";
	case sm_block_end_action_t::SM_BLOCK_END_STOP_STREAM:
		return "END LIVE";
	case sm_block_end_action_t::SM_BLOCK_END_STOP:
	default:
		return QString();
	}
}

bool confirm_duplicate_media_add(QWidget *parent, const std::vector<std::string> &paths,
				 const std::vector<sm_playlist_item_t> &playlist, const std::string &target_block_id,
				 sm_duplicate_policy_t policy, std::vector<std::string> &out_filtered_paths,
				 bool &out_allow_duplicates)
{
	out_filtered_paths.clear();
	out_allow_duplicates = false;
	if (paths.empty())
		return false;

	if (policy == sm_duplicate_policy_t::SM_DUP_ALLOW) {
		out_filtered_paths = paths;
		out_allow_duplicates = true;
		return true;
	}

	// Determine check range: target block if scoped, otherwise full playlist
	int check_start = 0;
	int check_end = static_cast<int>(playlist.size());
	if (!target_block_id.empty()) {
		const int bidx = sm_playlist_find_block_index_by_id(playlist, target_block_id);
		if (bidx >= 0) {
			const sm_block_range_t br = sm_playlist_find_block_range(playlist, bidx);
			if (br.header_index >= 0) {
				check_start = br.start_index;
				check_end = br.end_index;
			}
		}
	}

	std::vector<std::string> duplicates;
	std::vector<std::string> non_duplicates;
	for (const auto &p : paths) {
		if (sm_playlist_contains_file_in_range(playlist, p, check_start, check_end))
			duplicates.push_back(p);
		else
			non_duplicates.push_back(p);
	}

	if (duplicates.empty()) {
		out_filtered_paths = paths;
		out_allow_duplicates = false;
		return true;
	}

	if (policy == sm_duplicate_policy_t::SM_DUP_BLOCK) {
		out_filtered_paths = non_duplicates;
		out_allow_duplicates = false;
		return !out_filtered_paths.empty();
	}

	// SM_DUP_ASK — show silent confirmation dialog
	QDialog dlg(parent);
	dlg.setWindowTitle(QString::fromUtf8(obs_module_text("DupConfirmTitle")));
	dlg.setMinimumWidth(380);
	auto *root = new QVBoxLayout(&dlg);
	root->setSpacing(12);

	int chosen_action = 0; // 0 = cancel, 1 = add all/again, 2 = skip dups

	if (paths.size() == 1) {
		const QString fname = QFileInfo(QString::fromUtf8(duplicates.front().c_str())).fileName();
		auto *lbl = new QLabel(QString::fromUtf8(obs_module_text("DupConfirmSingleMsg")).arg(fname), &dlg);
		lbl->setWordWrap(true);
		root->addWidget(lbl);

		auto *btn_row = new QHBoxLayout();
		btn_row->addStretch(1);
		auto *cancel_btn = new QPushButton(QString::fromUtf8(obs_module_text("DupConfirmCancelBtn")), &dlg);
		auto *add_btn = new QPushButton(QString::fromUtf8(obs_module_text("DupConfirmAddAgainBtn")), &dlg);
		add_btn->setDefault(true);
		QObject::connect(cancel_btn, &QPushButton::clicked, &dlg, &QDialog::reject);
		QObject::connect(add_btn, &QPushButton::clicked, [&]() {
			chosen_action = 1;
			dlg.accept();
		});
		btn_row->addWidget(cancel_btn);
		btn_row->addWidget(add_btn);
		root->addLayout(btn_row);
	} else {
		QStringList dup_names;
		const size_t lim = std::min<size_t>(duplicates.size(), 6);
		for (size_t i = 0; i < lim; ++i)
			dup_names << "• " + QFileInfo(QString::fromUtf8(duplicates[i].c_str())).fileName();
		if (duplicates.size() > lim)
			dup_names << QString("… +%1").arg(static_cast<qulonglong>(duplicates.size() - lim));

		auto *lbl = new QLabel(QString::fromUtf8(obs_module_text("DupConfirmMultiMsg"))
					       .arg(static_cast<qulonglong>(duplicates.size()))
					       .arg(dup_names.join("\n")),
				       &dlg);
		lbl->setWordWrap(true);
		root->addWidget(lbl);

		auto *btn_row = new QHBoxLayout();
		btn_row->addStretch(1);
		auto *cancel_btn = new QPushButton(QString::fromUtf8(obs_module_text("DupConfirmCancelBtn")), &dlg);
		auto *skip_btn = new QPushButton(QString::fromUtf8(obs_module_text("DupConfirmSkipDupsBtn")), &dlg);
		auto *add_all_btn = new QPushButton(QString::fromUtf8(obs_module_text("DupConfirmAddAllBtn")), &dlg);
		add_all_btn->setDefault(true);
		QObject::connect(cancel_btn, &QPushButton::clicked, &dlg, &QDialog::reject);
		QObject::connect(skip_btn, &QPushButton::clicked, [&]() {
			chosen_action = 2;
			dlg.accept();
		});
		QObject::connect(add_all_btn, &QPushButton::clicked, [&]() {
			chosen_action = 1;
			dlg.accept();
		});
		btn_row->addWidget(cancel_btn);
		if (!non_duplicates.empty())
			btn_row->addWidget(skip_btn);
		btn_row->addWidget(add_all_btn);
		root->addLayout(btn_row);
	}

	if (dlg.exec() != QDialog::Accepted || chosen_action == 0)
		return false;

	if (chosen_action == 1) {
		out_filtered_paths = paths;
		out_allow_duplicates = true;
		return true;
	}
	out_filtered_paths = non_duplicates;
	out_allow_duplicates = false;
	return !out_filtered_paths.empty();
}

class sm_block_header_dialog_t : public QDialog {
public:
	sm_block_header_dialog_t(const sm_playlist_item_t &initial_item,
				 const std::vector<sm_playlist_item_t> &playlist,
				 std::function<void()> on_save_template = nullptr, QWidget *parent = nullptr)
		: QDialog(parent), item_(initial_item)
	{
		setWindowTitle(QString::fromUtf8(obs_module_text("DockBlockDialogTitle")));
		setMinimumWidth(460);

		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(12, 12, 12, 12);
		root->setSpacing(10);

		// Block Summary Banner (if editing an existing block with items)
		const int blk_idx =
			initial_item.id.empty() ? -1 : sm_playlist_find_block_index_by_id(playlist, initial_item.id);
		if (blk_idx >= 0) {
			const sm_block_range_t br = sm_playlist_find_block_range(playlist, blk_idx);
			int item_count = 0;
			int64_t total_ms = 0;
			for (int i = br.start_index; i < br.end_index; ++i) {
				const auto &it = playlist[static_cast<size_t>(i)];
				if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
					continue;
				++item_count;
				const auto probe = sm_media_probe_cache_t::instance().request_or_get(it.file_path,
												     it.trim_in_ms, false);
				total_ms += sm_compute_item_effective_duration_ms(
					probe.duration_ms, it.trim_in_ms, it.trim_out_ms, it.speed_percent,
					it.item_type, it.still_duration_ms);
			}
			auto *summary_lbl = new QLabel(
				QString::fromUtf8(obs_module_text("DockBlockSummaryFormat"))
					.arg(item_count)
					.arg(format_ms(total_ms)),
				this);
			summary_lbl->setStyleSheet(
				"padding: 6px 10px; border-radius: 5px; border: 1px solid #2e3340; "
				"background-color: rgba(255, 255, 255, 0.03); color: #cfd6e2; font-size: 11px; "
				"font-family: \"Cascadia Mono\", \"Consolas\", monospace;");
			root->addWidget(summary_lbl);
		}

		// Group 1: Identity
		auto *grp_id = new QGroupBox(QString::fromUtf8(obs_module_text("DockBlockGroupIdentity")), this);
		auto *form1 = new QFormLayout(grp_id);
		form1->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		form1->setSpacing(8);

		title_edit_ = new QLineEdit(QString::fromUtf8(initial_item.title.c_str()), grp_id);
		title_edit_->setMaxLength(64);
		title_edit_->setPlaceholderText(QString::fromUtf8(obs_module_text("DockBlockTitlePlaceholder")));
		form1->addRow(QString::fromUtf8(obs_module_text("DockBlockTitleLabel")), title_edit_);

		color_group_ = new QButtonGroup(this);
		color_group_->setExclusive(true);
		auto *color_row = create_color_pills_row(grp_id, color_group_, initial_item.color_tag, 22);
		color_row->addStretch(1);
		form1->addRow(QString::fromUtf8(obs_module_text("DockBlockColorLabel")), color_row);
		root->addWidget(grp_id);

		// Group 2: Playback & End Action
		auto *grp_pb = new QGroupBox(QString::fromUtf8(obs_module_text("DockBlockGroupPlayback")), this);
		auto *form = new QFormLayout(grp_pb);
		form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		form->setSpacing(8);

		seq_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("DockBlockSequentialCheck")), grp_pb);
		seq_check_->setChecked(initial_item.block_sequential);
		form->addRow(QString(), seq_check_);

		end_action_combo_ = new QComboBox(grp_pb);
		populate_block_end_action_combo(end_action_combo_);
		if (const int eidx = end_action_combo_->findData(static_cast<int>(initial_item.block_end_action));
		    eidx >= 0)
			end_action_combo_->setCurrentIndex(eidx);
		form->addRow(QString::fromUtf8(obs_module_text("DockBlockEndActionLabel")), end_action_combo_);

		end_screen_lbl_ = new QLabel(QString::fromUtf8(obs_module_text("DockBlockEndScreenLabel")), grp_pb);
		end_screen_combo_ = new QComboBox(grp_pb);
		end_screen_combo_->addItem(QString::fromUtf8(obs_module_text("EndBehaviorFreeze")),
					   static_cast<int>(sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME));
		end_screen_combo_->addItem(QString::fromUtf8(obs_module_text("EndBehaviorClear")),
					   static_cast<int>(sm_end_behavior_t::SM_END_CLEAR_SCREEN));
		if (const int sidx = end_screen_combo_->findData(static_cast<int>(initial_item.block_end_screen));
		    sidx >= 0)
			end_screen_combo_->setCurrentIndex(sidx);
		form->addRow(end_screen_lbl_, end_screen_combo_);

		end_scene_lbl_ = new QLabel(QString::fromUtf8(obs_module_text("DockBlockEndSceneLabel")), grp_pb);
		end_scene_combo_ = new QComboBox(grp_pb);
		end_scene_combo_->addItem(QString::fromUtf8(obs_module_text("ItemTargetSceneNone")), QString(""));
		end_scene_combo_->addItem(QString::fromUtf8(obs_module_text("ItemTargetScenePrevious")),
					  QString::fromLatin1(SM_TARGET_SCENE_PREVIOUS));
		for (const std::string &sc : sm_automation_list_obs_scenes()) {
			const QString qs = QString::fromUtf8(sc.c_str());
			end_scene_combo_->addItem(qs, qs);
		}
		const QString init_sc = QString::fromUtf8(initial_item.block_end_target_scene.c_str());
		if (const int sc_idx = end_scene_combo_->findData(init_sc); sc_idx >= 0) {
			end_scene_combo_->setCurrentIndex(sc_idx);
		} else if (!init_sc.isEmpty()) {
			end_scene_combo_->addItem(init_sc, init_sc);
			end_scene_combo_->setCurrentIndex(end_scene_combo_->count() - 1);
		}
		form->addRow(end_scene_lbl_, end_scene_combo_);

		end_target_lbl_ = new QLabel(QString::fromUtf8(obs_module_text("DockBlockEndTargetLabel")), grp_pb);
		end_target_combo_ = new QComboBox(grp_pb);
		end_target_combo_->addItem("-", QString(""));
		for (const auto &it : playlist) {
			if (it.id == initial_item.id)
				continue;
			const QString prefix =
				(it.item_type == sm_item_type_t::SM_ITEM_HEADER) ? QString("[Bloco] ") : QString("  ");
			end_target_combo_->addItem(prefix + QString::fromUtf8(it.title.c_str()),
						   QString::fromUtf8(it.id.c_str()));
		}
		if (const int tidx = end_target_combo_->findData(QString::fromUtf8(initial_item.block_end_target_id.c_str()));
		    tidx >= 0) {
			end_target_combo_->setCurrentIndex(tidx);
		}
		form->addRow(end_target_lbl_, end_target_combo_);
		root->addWidget(grp_pb);

		auto update_conditional_rows = [this]() {
			const sm_block_end_action_t act =
				sm_block_end_action_from_int(end_action_combo_->currentData().toInt());
			const bool show_screen = (act == sm_block_end_action_t::SM_BLOCK_END_STOP ||
						  act == sm_block_end_action_t::SM_BLOCK_END_PLAY_FIRST_ONCE);
			const bool show_scene = (act == sm_block_end_action_t::SM_BLOCK_END_SWITCH_SCENE);
			const bool show_target = (act == sm_block_end_action_t::SM_BLOCK_END_PLAY_TARGET);
			end_screen_lbl_->setVisible(show_screen);
			end_screen_combo_->setVisible(show_screen);
			end_scene_lbl_->setVisible(show_scene);
			end_scene_combo_->setVisible(show_scene);
			end_target_lbl_->setVisible(show_target);
			end_target_combo_->setVisible(show_target);
		};
		QObject::connect(end_action_combo_, &QComboBox::currentIndexChanged, [update_conditional_rows](int) {
			update_conditional_rows();
		});
		update_conditional_rows();

		auto *btn_row = new QHBoxLayout();
		if (on_save_template) {
			auto *tpl_btn =
				new QPushButton(QString::fromUtf8(obs_module_text("DockBlockSaveTemplateBtn")), this);
			QObject::connect(tpl_btn, &QPushButton::clicked, std::move(on_save_template));
			btn_row->addWidget(tpl_btn);
		}
		btn_row->addStretch(1);
		auto *cancel_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemCancelBtn")), this);
		auto *ok_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemSaveBtn")), this);
		ok_btn->setDefault(true);
		ok_btn->setStyleSheet(make_dialog_primary_btn_style());
		QObject::connect(cancel_btn, &QPushButton::clicked, this, &QDialog::reject);
		QObject::connect(ok_btn, &QPushButton::clicked, this, &QDialog::accept);
		btn_row->addWidget(cancel_btn);
		btn_row->addWidget(ok_btn);
		root->addLayout(btn_row);

		title_edit_->selectAll();
		title_edit_->setFocus();
	}

	sm_playlist_item_t result_item() const
	{
		sm_playlist_item_t out = item_;
		out.item_type = sm_item_type_t::SM_ITEM_HEADER;
		const QString t = title_edit_ ? title_edit_->text().trimmed() : QString();
		out.title = t.isEmpty() ? std::string(obs_module_text("DockBlockDefaultTitle"))
					: std::string(t.toUtf8().constData());
		out.color_tag = color_group_ ? sm_item_color_from_int(color_group_->checkedId())
					     : sm_item_color_t::SM_COLOR_NONE;
		out.block_sequential = seq_check_ ? seq_check_->isChecked() : true;
		out.block_end_action = end_action_combo_
					       ? sm_block_end_action_from_int(end_action_combo_->currentData().toInt())
					       : sm_block_end_action_t::SM_BLOCK_END_STOP;
		out.block_end_screen = end_screen_combo_
					       ? sm_end_behavior_from_int(end_screen_combo_->currentData().toInt())
					       : sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME;
		out.block_end_target_scene =
			end_scene_combo_ ? end_scene_combo_->currentData().toString().trimmed().toUtf8().constData()
					 : std::string();
		out.block_end_target_id =
			end_target_combo_ ? end_target_combo_->currentData().toString().trimmed().toUtf8().constData()
					  : std::string();
		return out;
	}

private:
	sm_playlist_item_t item_;
	QLineEdit *title_edit_ = nullptr;
	QButtonGroup *color_group_ = nullptr;
	QCheckBox *seq_check_ = nullptr;
	QComboBox *end_action_combo_ = nullptr;
	QLabel *end_screen_lbl_ = nullptr;
	QComboBox *end_screen_combo_ = nullptr;
	QLabel *end_scene_lbl_ = nullptr;
	QComboBox *end_scene_combo_ = nullptr;
	QLabel *end_target_lbl_ = nullptr;
	QComboBox *end_target_combo_ = nullptr;
};

class sm_source_profile_dialog_t : public QDialog {
public:
	sm_source_profile_dialog_t(const sm_source_profile_t &initial, std::function<void()> on_reload_browser,
				   int initial_tab = 0, QWidget *parent = nullptr)
		: QDialog(parent), profile_(initial)
	{
		setWindowTitle(QString::fromUtf8(obs_module_text("SourceProfileDialogTitle")));
		setMinimumWidth(520);

		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(12, 12, 12, 12);
		root->setSpacing(10);

		auto *tabs = new QTabWidget(this);
		const QString seg_style = make_dialog_seg_btn_style();

		// ======== Tab 1: Profile & Behavior ========
		auto *tab1 = new QWidget(tabs);
		auto *t1_layout = new QVBoxLayout(tab1);
		t1_layout->setSpacing(10);

		auto *form1 = new QFormLayout();
		form1->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		form1->setSpacing(8);

		name_edit_ = new QLineEdit(QString::fromUtf8(initial.source_name.c_str()), tab1);
		name_edit_->setMaxLength(80);
		form1->addRow(QString::fromUtf8(obs_module_text("SourceProfileNameLabel")), name_edit_);

		auto *role_col = new QVBoxLayout();
		role_col->setSpacing(4);
		auto *role_row = new QHBoxLayout();
		role_row->setSpacing(4);
		role_group_ = new QButtonGroup(this);
		role_group_->setExclusive(true);
		auto add_role_btn = [&](const char *key, sm_source_role_t role) {
			auto *b = new QPushButton(QString::fromUtf8(obs_module_text(key)), tab1);
			b->setCheckable(true);
			b->setFixedHeight(26);
			b->setStyleSheet(seg_style);
			role_group_->addButton(b, static_cast<int>(role));
			role_row->addWidget(b, 1);
			return b;
		};
		auto *btn_seg = add_role_btn("SourceProfileRoleSegments", sm_source_role_t::SM_ROLE_INDIVIDUAL);
		auto *btn_int = add_role_btn("SourceProfileRoleIntervals", sm_source_role_t::SM_ROLE_SEQUENCES);
		auto *btn_cus = add_role_btn("SourceProfileRoleCustom", sm_source_role_t::SM_ROLE_CUSTOM);
		if (initial.source_role == sm_source_role_t::SM_ROLE_INDIVIDUAL)
			btn_seg->setChecked(true);
		else if (initial.source_role == sm_source_role_t::SM_ROLE_SEQUENCES)
			btn_int->setChecked(true);
		else
			btn_cus->setChecked(true);
		role_col->addLayout(role_row);

		role_desc_lbl_ = new QLabel(role_description_text(initial.source_role), tab1);
		role_desc_lbl_->setWordWrap(true);
		role_desc_lbl_->setStyleSheet("color: #9aa3b2; font-size: 11px;");
		role_col->addWidget(role_desc_lbl_);
		form1->addRow(QString::fromUtf8(obs_module_text("SourceProfileRoleLabel")), role_col);

		seq_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("DockSequentialPlayback")), tab1);
		seq_check_->setChecked(initial.sequential_playback);
		form1->addRow(QString(), seq_check_);

		loop_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("DockPlaylistLoop")), tab1);
		loop_check_->setChecked(initial.playlist_loop);
		form1->addRow(QString(), loop_check_);

		isolate_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("SourceProfileIsolateBlocksCheck")), tab1);
		isolate_check_->setChecked(initial.isolate_blocks);
		form1->addRow(QString(), isolate_check_);

		leave_combo_ = new QComboBox(tab1);
		leave_combo_->addItem(QString::fromUtf8(obs_module_text("SceneLeaveInherit")),
				      static_cast<int>(sm_scene_leave_action_t::SM_SCENE_LEAVE_INHERIT_GLOBAL));
		leave_combo_->addItem(QString::fromUtf8(obs_module_text("SceneLeaveStop")),
				      static_cast<int>(sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP));
		leave_combo_->addItem(QString::fromUtf8(obs_module_text("SceneLeavePause")),
				      static_cast<int>(sm_scene_leave_action_t::SM_SCENE_LEAVE_PAUSE));
		leave_combo_->addItem(QString::fromUtf8(obs_module_text("SceneLeaveContinue")),
				      static_cast<int>(sm_scene_leave_action_t::SM_SCENE_LEAVE_CONTINUE));
		if (const int lidx = leave_combo_->findData(static_cast<int>(initial.scene_leave_action)); lidx >= 0)
			leave_combo_->setCurrentIndex(lidx);
		form1->addRow(QString::fromUtf8(obs_module_text("SourceProfileSceneLeaveLabel")), leave_combo_);

		dup_combo_ = new QComboBox(tab1);
		dup_combo_->addItem(QString::fromUtf8(obs_module_text("DupPolicyAsk")),
				    static_cast<int>(sm_duplicate_policy_t::SM_DUP_ASK));
		dup_combo_->addItem(QString::fromUtf8(obs_module_text("DupPolicyBlock")),
				    static_cast<int>(sm_duplicate_policy_t::SM_DUP_BLOCK));
		dup_combo_->addItem(QString::fromUtf8(obs_module_text("DupPolicyAllow")),
				    static_cast<int>(sm_duplicate_policy_t::SM_DUP_ALLOW));
		if (const int didx = dup_combo_->findData(static_cast<int>(initial.duplicate_policy)); didx >= 0)
			dup_combo_->setCurrentIndex(didx);
		form1->addRow(QString::fromUtf8(obs_module_text("SourceProfileDupPolicyLabel")), dup_combo_);

		t1_layout->addLayout(form1);
		t1_layout->addStretch(1);
		tabs->addTab(tab1, QString::fromUtf8(obs_module_text("SourceProfileTabBehavior")));

		// ======== Tab 2: Defaults for newly added items ========
		auto *tab2 = new QWidget(tabs);
		auto *t2_layout = new QVBoxLayout(tab2);
		auto *form2 = new QFormLayout();
		form2->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		form2->setSpacing(8);

		auto *scale_row = new QHBoxLayout();
		scale_row->setSpacing(4);
		scale_group_ = new QButtonGroup(this);
		scale_group_->setExclusive(true);
		for (const auto &opt : std::array<std::pair<sm_scale_mode_t, const char *>, 3>{
			     {{sm_scale_mode_t::SM_SCALE_FIT, "ScaleModeFit"},
			      {sm_scale_mode_t::SM_SCALE_COVER, "ScaleModeCover"},
			      {sm_scale_mode_t::SM_SCALE_STRETCH, "ScaleModeStretch"}}}) {
			auto *b = new QPushButton(QString::fromUtf8(obs_module_text(opt.second)), tab2);
			b->setCheckable(true);
			b->setFixedHeight(26);
			b->setStyleSheet(seg_style);
			scale_group_->addButton(b, static_cast<int>(opt.first));
			if (opt.first == initial.default_item_scale)
				b->setChecked(true);
			scale_row->addWidget(b, 1);
		}
		form2->addRow(QString::fromUtf8(obs_module_text("SourceProfileDefaultScaleLabel")), scale_row);

		auto *end_row = new QHBoxLayout();
		end_row->setSpacing(4);
		end_group_ = new QButtonGroup(this);
		end_group_->setExclusive(true);
		for (const auto &opt : std::array<std::pair<sm_end_behavior_t, const char *>, 2>{
			     {{sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME, "EndBehaviorFreeze"},
			      {sm_end_behavior_t::SM_END_CLEAR_SCREEN, "EndBehaviorClear"}}}) {
			auto *b = new QPushButton(QString::fromUtf8(obs_module_text(opt.second)), tab2);
			b->setCheckable(true);
			b->setFixedHeight(26);
			b->setStyleSheet(seg_style);
			end_group_->addButton(b, static_cast<int>(opt.first));
			if (opt.first == initial.default_item_end_behavior)
				b->setChecked(true);
			end_row->addWidget(b, 1);
		}
		form2->addRow(QString::fromUtf8(obs_module_text("SourceProfileDefaultEndLabel")), end_row);

		auto *trans_col = new QVBoxLayout();
		trans_col->setSpacing(4);
		auto *trans_top = new QHBoxLayout();
		trans_top->setSpacing(6);
		trans_combo_ = new QComboBox(tab2);
		populate_transition_type_combo(trans_combo_);
		if (const int idx = trans_combo_->findData(static_cast<int>(initial.default_item_transition));
		    idx >= 0)
			trans_combo_->setCurrentIndex(idx);
		trans_top->addWidget(trans_combo_, 1);

		xfade_spin_ = new QSpinBox(tab2);
		xfade_spin_->setRange(0, 2000);
		xfade_spin_->setSingleStep(50);
		xfade_spin_->setSuffix(" ms");
		xfade_spin_->setValue(sm_clamp_crossfade_ms(initial.default_item_crossfade_ms));
		trans_top->addWidget(xfade_spin_);
		trans_col->addLayout(trans_top);

		auto *fade_presets = new QHBoxLayout();
		fade_presets->setSpacing(4);
		for (int ms : {0, 300, 500, 1000}) {
			auto *pb = new QPushButton(QString("%1 ms").arg(ms), tab2);
			pb->setFixedHeight(22);
			pb->setStyleSheet("QPushButton { padding: 0px 8px; min-width: 0px; font-size: 11px; }");
			QObject::connect(pb, &QPushButton::clicked, [this, ms]() { xfade_spin_->setValue(ms); });
			fade_presets->addWidget(pb);
		}
		fade_presets->addStretch(1);
		trans_col->addLayout(fade_presets);
		form2->addRow(QString::fromUtf8(obs_module_text("SourceProfileDefaultTransitionLabel")), trans_col);

		scene_combo_ = new QComboBox(tab2);
		scene_combo_->addItem(QString::fromUtf8(obs_module_text("ItemTargetSceneNone")), QString(""));
		scene_combo_->addItem(QString::fromUtf8(obs_module_text("ItemTargetScenePrevious")),
				      QString::fromLatin1(SM_TARGET_SCENE_PREVIOUS));
		for (const std::string &sc : sm_automation_list_obs_scenes()) {
			const QString qs = QString::fromUtf8(sc.c_str());
			scene_combo_->addItem(qs, qs);
		}
		if (const int idx = scene_combo_->findData(QString::fromUtf8(initial.default_item_target_scene.c_str()));
		    idx >= 0)
			scene_combo_->setCurrentIndex(idx);
		form2->addRow(QString::fromUtf8(obs_module_text("SourceProfileDefaultTargetSceneLabel")), scene_combo_);

		apply_existing_check_ = new QCheckBox(
			QString::fromUtf8(obs_module_text("SourceProfileApplyDefaultsExistingCheck")), tab2);
		apply_existing_check_->setChecked(false);
		form2->addRow(QString(), apply_existing_check_);

		t2_layout->addLayout(form2);
		t2_layout->addStretch(1);
		tabs->addTab(tab2, QString::fromUtf8(obs_module_text("SourceProfileTabDefaults")));

		// ======== Tab 3: Watch Folder ========
		auto *tab3 = new QWidget(tabs);
		auto *t3_layout = new QVBoxLayout(tab3);
		t3_layout->setSpacing(10);

		wf_enable_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("WatchFolderEnableCheck")), tab3);
		wf_enable_check_->setChecked(initial.watch_folder_enabled);
		t3_layout->addWidget(wf_enable_check_);

		auto *wf_form = new QFormLayout();
		wf_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		wf_form->setSpacing(8);

		auto *wf_path_row = new QHBoxLayout();
		wf_path_row->setSpacing(4);
		wf_path_edit_ = new QLineEdit(QString::fromUtf8(initial.watch_folder_path.c_str()), tab3);
		auto *wf_browse_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemBrowseBtn")), tab3);
		wf_browse_btn->setFixedHeight(24);
		wf_browse_btn->setStyleSheet("QPushButton { padding: 0px 10px; min-width: 0px; font-size: 11px; }");
		QObject::connect(wf_browse_btn, &QPushButton::clicked, [this]() {
			const QString start = wf_path_edit_->text().trimmed();
			const QString dir = QFileDialog::getExistingDirectory(
				this, QString::fromUtf8(obs_module_text("WatchFolderDialogTitle")), start);
			if (!dir.isEmpty())
				wf_path_edit_->setText(dir);
		});
		auto *wf_open_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("SourceProfileWatchOpenFolderBtn")), tab3);
		wf_open_btn->setFixedHeight(24);
		wf_open_btn->setStyleSheet("QPushButton { padding: 0px 8px; min-width: 0px; font-size: 11px; }");
		QObject::connect(wf_open_btn, &QPushButton::clicked, [this]() {
			const QString dir = wf_path_edit_->text().trimmed();
			if (!dir.isEmpty() && QFileInfo::exists(dir))
				QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
		});
		wf_path_row->addWidget(wf_path_edit_, 1);
		wf_path_row->addWidget(wf_browse_btn);
		wf_path_row->addWidget(wf_open_btn);
		wf_form->addRow(QString::fromUtf8(obs_module_text("WatchFolderPathLabel")), wf_path_row);
		t3_layout->addLayout(wf_form);

		wf_images_check_ =
			new QCheckBox(QString::fromUtf8(obs_module_text("WatchFolderIncludeImagesCheck")), tab3);
		wf_images_check_->setChecked(initial.watch_folder_include_images);
		t3_layout->addWidget(wf_images_check_);

		wf_autoremove_check_ =
			new QCheckBox(QString::fromUtf8(obs_module_text("WatchFolderAutoRemoveCheck")), tab3);
		wf_autoremove_check_->setChecked(initial.watch_folder_auto_remove_missing);
		t3_layout->addWidget(wf_autoremove_check_);

		auto *wf_hint = new QLabel(QString::fromUtf8(obs_module_text("WatchFolderSafetyHint")), tab3);
		wf_hint->setWordWrap(true);
		wf_hint->setStyleSheet("color: #9aa3b2; font-size: 11px;");
		t3_layout->addWidget(wf_hint);

		auto update_wf_enabled = [this, wf_browse_btn, wf_open_btn](bool on) {
			wf_path_edit_->setEnabled(on);
			wf_browse_btn->setEnabled(on);
			wf_open_btn->setEnabled(on);
			wf_images_check_->setEnabled(on);
			wf_autoremove_check_->setEnabled(on);
		};
		QObject::connect(wf_enable_check_, &QCheckBox::toggled, update_wf_enabled);
		update_wf_enabled(wf_enable_check_->isChecked());

		t3_layout->addStretch(1);
		tabs->addTab(tab3, QString::fromUtf8(obs_module_text("SourceProfileTabWatchFolder")));

		// ======== Tab 4: Base Browser Layer ========
		auto *tab4 = new QWidget(tabs);
		auto *t4_layout = new QVBoxLayout(tab4);
		t4_layout->setSpacing(10);

		br_group_ = new QGroupBox(QString::fromUtf8(obs_module_text("SourceProfileBrowserGroup")), tab4);
		br_group_->setCheckable(true);
		br_group_->setChecked(initial.browser.enabled);

		auto *br_form = new QFormLayout(br_group_);
		br_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		br_form->setSpacing(8);

		auto *br_flags_row = new QHBoxLayout();
		br_flags_row->setSpacing(12);
		br_visible_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("BrowserVisible")), br_group_);
		br_visible_check_->setChecked(initial.browser.visible);
		br_local_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("BrowserIsLocalFile")), br_group_);
		br_local_check_->setChecked(initial.browser.is_local_file);
		br_flags_row->addWidget(br_visible_check_);
		br_flags_row->addWidget(br_local_check_);
		br_flags_row->addStretch(1);
		br_form->addRow(QString(), br_flags_row);

		br_url_edit_ = new QLineEdit(QString::fromUtf8(initial.browser.url.c_str()), br_group_);
		br_url_edit_->setPlaceholderText("https://...");
		br_form->addRow(QString::fromUtf8(obs_module_text("BrowserUrl")), br_url_edit_);

		auto *br_file_row = new QHBoxLayout();
		br_file_row->setSpacing(4);
		br_file_edit_ = new QLineEdit(QString::fromUtf8(initial.browser.local_file.c_str()), br_group_);
		auto *br_browse = new QPushButton(QString::fromUtf8(obs_module_text("ItemBrowseBtn")), br_group_);
		br_browse->setFixedHeight(24);
		br_browse->setStyleSheet("QPushButton { padding: 0px 10px; min-width: 0px; font-size: 11px; }");
		QObject::connect(br_browse, &QPushButton::clicked, [this]() {
			const QString chosen = QFileDialog::getOpenFileName(
				this, QString::fromUtf8(obs_module_text("BrowserLocalFile")), br_file_edit_->text(),
				QString::fromUtf8(obs_module_text("BrowserLocalFileFilter")));
			if (!chosen.isEmpty())
				br_file_edit_->setText(chosen);
		});
		br_file_row->addWidget(br_file_edit_, 1);
		br_file_row->addWidget(br_browse);
		br_form->addRow(QString::fromUtf8(obs_module_text("BrowserLocalFile")), br_file_row);

		auto *br_tpl_row = new QHBoxLayout();
		br_tpl_row->setSpacing(6);
		auto *br_tpl_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("BrowserTemplateUseBtn")), br_group_);
		br_tpl_btn->setFixedHeight(24);
		br_tpl_btn->setStyleSheet("QPushButton { padding: 0px 10px; min-width: 0px; font-size: 11px; }");
		QObject::connect(br_tpl_btn, &QPushButton::clicked, [this, br_tpl_btn]() {
			QMenu menu(this);
			static constexpr std::array<std::pair<const char *, const char *>, 3> kTpls = {{
				{"BrowserTemplateLowerThird", "templates/lower-third.html"},
				{"BrowserTemplateProgressBar", "templates/progress-bar.html"},
				{"BrowserTemplateCueCountdown", "templates/cue-countdown.html"},
			}};
			for (const auto &t : kTpls) {
				QAction *a = menu.addAction(QString::fromUtf8(obs_module_text(t.first)));
				QObject::connect(a, &QAction::triggered, [this, rel = t.second]() {
					char *resolved = obs_module_file(rel);
					if (!resolved)
						return;
					br_group_->setChecked(true);
					br_visible_check_->setChecked(true);
					br_local_check_->setChecked(true);
					br_file_edit_->setText(QString::fromUtf8(resolved));
					bfree(resolved);
				});
			}
			menu.exec(br_tpl_btn->mapToGlobal(QPoint(0, br_tpl_btn->height())));
		});
		br_tpl_row->addWidget(br_tpl_btn);
		auto *br_open_html_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("BrowserOpenHtmlBtn")), br_group_);
		br_open_html_btn->setFixedHeight(24);
		br_open_html_btn->setStyleSheet("QPushButton { padding: 0px 10px; min-width: 0px; font-size: 11px; }");
		QObject::connect(br_open_html_btn, &QPushButton::clicked, [this]() {
			open_browser_target_in_system(br_local_check_->isChecked(), br_url_edit_->text(),
						      br_file_edit_->text());
		});
		auto update_br_open_html_btn = [this, br_open_html_btn]() {
			br_open_html_btn->setEnabled(can_open_browser_target(
				br_local_check_->isChecked(), br_url_edit_->text(), br_file_edit_->text()));
		};
		update_br_open_html_btn();
		QObject::connect(br_local_check_, &QCheckBox::toggled, [update_br_open_html_btn](bool) {
			update_br_open_html_btn();
		});
		QObject::connect(br_url_edit_, &QLineEdit::textChanged, [update_br_open_html_btn](const QString &) {
			update_br_open_html_btn();
		});
		QObject::connect(br_file_edit_, &QLineEdit::textChanged, [update_br_open_html_btn](const QString &) {
			update_br_open_html_btn();
		});
		br_tpl_row->addWidget(br_open_html_btn);
		if (on_reload_browser) {
			auto *br_reload_btn =
				new QPushButton(QString::fromUtf8(obs_module_text("BrowserReload")), br_group_);
			br_reload_btn->setFixedHeight(24);
			br_reload_btn->setStyleSheet(
				"QPushButton { padding: 0px 10px; min-width: 0px; font-size: 11px; }");
			QObject::connect(br_reload_btn, &QPushButton::clicked, std::move(on_reload_browser));
			br_tpl_row->addWidget(br_reload_btn);
		}
		br_tpl_row->addStretch(1);
		br_form->addRow(QString(), br_tpl_row);

		br_auto_res_check_ =
			new QCheckBox(QString::fromUtf8(obs_module_text("BrowserAutoResolution")), br_group_);
		br_auto_res_check_->setChecked(initial.browser.auto_resolution);
		br_form->addRow(QString(), br_auto_res_check_);

		auto *res_row = new QHBoxLayout();
		res_row->setSpacing(6);
		br_width_spin_ = new QSpinBox(br_group_);
		br_width_spin_->setRange(16, 8192);
		br_width_spin_->setValue(static_cast<int>(std::clamp<uint32_t>(initial.browser.width, 16, 8192)));
		br_width_spin_->setSuffix(" px");
		br_height_spin_ = new QSpinBox(br_group_);
		br_height_spin_->setRange(16, 8192);
		br_height_spin_->setValue(static_cast<int>(std::clamp<uint32_t>(initial.browser.height, 16, 8192)));
		br_height_spin_->setSuffix(" px");
		br_fps_spin_ = new QSpinBox(br_group_);
		br_fps_spin_->setRange(1, 120);
		br_fps_spin_->setValue(sm_clamp_fps(initial.browser.fps));
		br_fps_spin_->setSuffix(" fps");
		res_row->addWidget(br_width_spin_, 1);
		res_row->addWidget(new QLabel("×", br_group_));
		res_row->addWidget(br_height_spin_, 1);
		res_row->addWidget(br_fps_spin_);
		br_form->addRow(QString::fromUtf8(obs_module_text("SourceProfileBrowserResLabel")), res_row);

		auto *br_opts_row = new QHBoxLayout();
		br_opts_row->setSpacing(12);
		br_transparent_check_ =
			new QCheckBox(QString::fromUtf8(obs_module_text("BrowserTransparent")), br_group_);
		br_transparent_check_->setChecked(initial.browser.transparent);
		br_audio_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("BrowserAudioEnabled")), br_group_);
		br_audio_check_->setChecked(initial.browser.audio_enabled);
		br_opts_row->addWidget(br_transparent_check_);
		br_opts_row->addWidget(br_audio_check_);
		br_opts_row->addStretch(1);
		br_form->addRow(QString(), br_opts_row);

		auto sync_br_fields = [this, br_browse]() {
			const bool loc = br_local_check_->isChecked();
			br_url_edit_->setEnabled(!loc);
			br_file_edit_->setEnabled(loc);
			br_browse->setEnabled(loc);
			const bool manual_res = !br_auto_res_check_->isChecked();
			br_width_spin_->setEnabled(manual_res);
			br_height_spin_->setEnabled(manual_res);
		};
		QObject::connect(br_local_check_, &QCheckBox::toggled, sync_br_fields);
		QObject::connect(br_auto_res_check_, &QCheckBox::toggled, sync_br_fields);
		sync_br_fields();

		t4_layout->addWidget(br_group_);
		t4_layout->addStretch(1);
		tabs->addTab(tab4, QString::fromUtf8(obs_module_text("SourceProfileTabBrowserLayer")));

		// Role preset button interactivity
		QObject::connect(role_group_, &QButtonGroup::idClicked, [this](int id) {
			const sm_source_role_t role = sm_source_role_from_int(id);
			if (role_desc_lbl_)
				role_desc_lbl_->setText(role_description_text(role));
			if (role == sm_source_role_t::SM_ROLE_CUSTOM)
				return;
			sm_source_settings_t tmp;
			sm_source_apply_role_preset(&tmp, role);
			seq_check_->setChecked(tmp.sequential_playback);
			loop_check_->setChecked(tmp.playlist_loop);
			isolate_check_->setChecked(tmp.isolate_blocks);
			if (const int didx = dup_combo_->findData(static_cast<int>(tmp.duplicate_policy)); didx >= 0)
				dup_combo_->setCurrentIndex(didx);
			if (QAbstractButton *eb = end_group_->button(static_cast<int>(tmp.default_item_end_behavior)))
				eb->setChecked(true);
		});

		if (initial_tab >= 0 && initial_tab < tabs->count())
			tabs->setCurrentIndex(initial_tab);

		root->addWidget(tabs, 1);

		auto *btn_row = new QHBoxLayout();
		btn_row->addStretch(1);
		auto *cancel_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemCancelBtn")), this);
		auto *save_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemSaveBtn")), this);
		save_btn->setDefault(true);
		save_btn->setStyleSheet(make_dialog_primary_btn_style());
		QObject::connect(cancel_btn, &QPushButton::clicked, this, &QDialog::reject);
		QObject::connect(save_btn, &QPushButton::clicked, this, &QDialog::accept);
		btn_row->addWidget(cancel_btn);
		btn_row->addWidget(save_btn);
		root->addLayout(btn_row);
	}

	sm_source_profile_t result_profile() const
	{
		sm_source_profile_t p = profile_;
		if (name_edit_) {
			const QString n = name_edit_->text().trimmed();
			if (!n.isEmpty())
				p.source_name = n.toUtf8().constData();
		}
		p.source_role = sm_source_role_from_int(role_group_->checkedId());
		p.sequential_playback = seq_check_->isChecked();
		p.playlist_loop = loop_check_->isChecked();
		p.isolate_blocks = isolate_check_->isChecked();
		p.scene_leave_action = sm_scene_leave_action_from_int(leave_combo_->currentData().toInt());
		p.duplicate_policy = sm_duplicate_policy_from_int(dup_combo_->currentData().toInt());
		p.default_item_scale = sm_scale_mode_from_int(scale_group_->checkedId());
		p.default_item_end_behavior = sm_end_behavior_from_int(end_group_->checkedId());
		p.default_item_transition = sm_transition_type_from_int(trans_combo_->currentData().toInt());
		p.default_item_crossfade_ms = sm_clamp_crossfade_ms(xfade_spin_->value());
		p.default_item_target_scene = scene_combo_->currentData().toString().trimmed().toUtf8().constData();
		p.apply_defaults_to_existing = apply_existing_check_ && apply_existing_check_->isChecked();

		p.update_watch_folder = true;
		p.watch_folder_path = wf_path_edit_ ? wf_path_edit_->text().trimmed().toUtf8().constData() : std::string();
		p.watch_folder_enabled = (wf_enable_check_ && wf_enable_check_->isChecked() && !p.watch_folder_path.empty());
		p.watch_folder_include_images = wf_images_check_ ? wf_images_check_->isChecked() : true;
		p.watch_folder_auto_remove_missing = wf_autoremove_check_ ? wf_autoremove_check_->isChecked() : false;

		p.update_browser = true;
		p.browser.enabled = br_group_ ? br_group_->isChecked() : false;
		p.browser.visible = br_visible_check_ ? br_visible_check_->isChecked() : true;
		p.browser.is_local_file = br_local_check_ ? br_local_check_->isChecked() : false;
		p.browser.url = br_url_edit_ ? br_url_edit_->text().trimmed().toUtf8().constData() : std::string();
		p.browser.local_file = br_file_edit_ ? br_file_edit_->text().trimmed().toUtf8().constData() : std::string();
		p.browser.auto_resolution = br_auto_res_check_ ? br_auto_res_check_->isChecked() : true;
		p.browser.width = br_width_spin_ ? static_cast<uint32_t>(br_width_spin_->value()) : SM_DEFAULT_CANVAS_WIDTH;
		p.browser.height =
			br_height_spin_ ? static_cast<uint32_t>(br_height_spin_->value()) : SM_DEFAULT_CANVAS_HEIGHT;
		p.browser.fps = br_fps_spin_ ? sm_clamp_fps(br_fps_spin_->value()) : 30;
		p.browser.transparent = br_transparent_check_ ? br_transparent_check_->isChecked() : true;
		p.browser.audio_enabled = br_audio_check_ ? br_audio_check_->isChecked() : false;
		return p;
	}

private:
	sm_source_profile_t profile_;
	QLineEdit *name_edit_ = nullptr;
	QButtonGroup *role_group_ = nullptr;
	QLabel *role_desc_lbl_ = nullptr;
	QCheckBox *seq_check_ = nullptr;
	QCheckBox *loop_check_ = nullptr;
	QCheckBox *isolate_check_ = nullptr;
	QComboBox *leave_combo_ = nullptr;
	QComboBox *dup_combo_ = nullptr;
	QButtonGroup *scale_group_ = nullptr;
	QButtonGroup *end_group_ = nullptr;
	QComboBox *trans_combo_ = nullptr;
	QSpinBox *xfade_spin_ = nullptr;
	QComboBox *scene_combo_ = nullptr;
	QCheckBox *apply_existing_check_ = nullptr;

	QCheckBox *wf_enable_check_ = nullptr;
	QLineEdit *wf_path_edit_ = nullptr;
	QCheckBox *wf_images_check_ = nullptr;
	QCheckBox *wf_autoremove_check_ = nullptr;

	QGroupBox *br_group_ = nullptr;
	QCheckBox *br_visible_check_ = nullptr;
	QCheckBox *br_local_check_ = nullptr;
	QLineEdit *br_url_edit_ = nullptr;
	QLineEdit *br_file_edit_ = nullptr;
	QCheckBox *br_auto_res_check_ = nullptr;
	QSpinBox *br_width_spin_ = nullptr;
	QSpinBox *br_height_spin_ = nullptr;
	QSpinBox *br_fps_spin_ = nullptr;
	QCheckBox *br_transparent_check_ = nullptr;
	QCheckBox *br_audio_check_ = nullptr;
};

class sm_block_templates_dialog_t : public QDialog {
public:
	explicit sm_block_templates_dialog_t(std::function<void(const sm_block_template_t &)> on_insert,
					     QWidget *parent = nullptr)
		: QDialog(parent), on_insert_(std::move(on_insert))
	{
		setWindowTitle(QString::fromUtf8(obs_module_text("BlockTemplatesDialogTitle")));
		setMinimumSize(540, 410);

		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(12, 12, 12, 12);
		root->setSpacing(10);

		list_ = new QListWidget(this);
		root->addWidget(list_, 2);

		empty_lbl_ = new QLabel(QString::fromUtf8(obs_module_text("BlockTemplatesEmptyHint")), this);
		empty_lbl_->setAlignment(Qt::AlignCenter);
		empty_lbl_->setWordWrap(true);
		empty_lbl_->setStyleSheet("color: #9aa3b2; padding: 16px;");
		root->addWidget(empty_lbl_);

		preview_group_ = new QGroupBox(QString::fromUtf8(obs_module_text("BlockTemplatesPreviewTitle")), this);
		auto *prev_layout = new QHBoxLayout(preview_group_);
		prev_layout->setSpacing(6);
		preview_list_ = new QListWidget(preview_group_);
		preview_list_->setMaximumHeight(130);
		preview_list_->setSelectionMode(QAbstractItemView::SingleSelection);
		prev_layout->addWidget(preview_list_, 1);

		auto *prev_btns = new QVBoxLayout();
		prev_btns->setSpacing(4);
		item_up_btn_ = new QPushButton(QString::fromUtf8("↑"), preview_group_);
		item_up_btn_->setFixedSize(24, 24);
		item_up_btn_->setToolTip(QString::fromUtf8(obs_module_text("BlockTemplatesItemUpTooltip")));
		item_down_btn_ = new QPushButton(QString::fromUtf8("↓"), preview_group_);
		item_down_btn_->setFixedSize(24, 24);
		item_down_btn_->setToolTip(QString::fromUtf8(obs_module_text("BlockTemplatesItemDownTooltip")));
		item_del_btn_ = new QPushButton(QString::fromUtf8("✕"), preview_group_);
		item_del_btn_->setFixedSize(24, 24);
		item_del_btn_->setToolTip(QString::fromUtf8(obs_module_text("BlockTemplatesItemRemoveTooltip")));
		for (QPushButton *b : {item_up_btn_, item_down_btn_, item_del_btn_}) {
			b->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; font-size: 11px; }");
			prev_btns->addWidget(b);
		}
		prev_btns->addStretch(1);
		prev_layout->addLayout(prev_btns);
		root->addWidget(preview_group_, 1);

		auto *btn_row = new QHBoxLayout();
		insert_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("BlockTemplatesInsertBtn")), this);
		insert_btn_->setDefault(true);
		insert_btn_->setStyleSheet(make_dialog_primary_btn_style());
		duplicate_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("BlockTemplatesDuplicateBtn")), this);
		rename_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("BlockTemplatesRenameBtn")), this);
		delete_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("BlockTemplatesDeleteBtn")), this);
		auto *close_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemCancelBtn")), this);

		QObject::connect(list_, &QListWidget::currentRowChanged, [this](int row) { update_preview(row); });
		QObject::connect(item_up_btn_, &QPushButton::clicked, [this]() { move_template_item(-1); });
		QObject::connect(item_down_btn_, &QPushButton::clicked, [this]() { move_template_item(1); });
		QObject::connect(item_del_btn_, &QPushButton::clicked, [this]() { remove_template_item(); });
		QObject::connect(insert_btn_, &QPushButton::clicked, [this]() {
			const int row = list_->currentRow();
			const sm_global_config_t cfg = sm_global_config_get();
			if (row >= 0 && static_cast<size_t>(row) < cfg.block_templates.size()) {
				if (on_insert_)
					on_insert_(cfg.block_templates[static_cast<size_t>(row)]);
				accept();
			}
		});
		QObject::connect(duplicate_btn_, &QPushButton::clicked, [this]() {
			const int row = list_->currentRow();
			sm_global_config_t cfg = sm_global_config_get();
			if (row < 0 || static_cast<size_t>(row) >= cfg.block_templates.size())
				return;
			sm_block_template_t copy = cfg.block_templates[static_cast<size_t>(row)];
			copy.id = sm_generate_uuid();
			copy.name += " (2)";
			cfg.block_templates.push_back(std::move(copy));
			sm_global_config_set(cfg);
			sm_global_config_save_default();
			reload_list(static_cast<int>(cfg.block_templates.size()) - 1);
		});
		QObject::connect(rename_btn_, &QPushButton::clicked, [this]() {
			const int row = list_->currentRow();
			sm_global_config_t cfg = sm_global_config_get();
			if (row < 0 || static_cast<size_t>(row) >= cfg.block_templates.size())
				return;
			bool ok = false;
			const QString cur = QString::fromUtf8(cfg.block_templates[static_cast<size_t>(row)].name.c_str());
			const QString next = QInputDialog::getText(
				this, QString::fromUtf8(obs_module_text("BlockTemplatesRenameTitle")),
				QString::fromUtf8(obs_module_text("BlockTemplatesRenamePrompt")), QLineEdit::Normal,
				cur, &ok);
			if (ok && !next.trimmed().isEmpty()) {
				cfg.block_templates[static_cast<size_t>(row)].name = next.trimmed().toUtf8().constData();
				sm_global_config_set(cfg);
				sm_global_config_save_default();
				reload_list(row);
			}
		});
		QObject::connect(delete_btn_, &QPushButton::clicked, [this]() {
			const int row = list_->currentRow();
			sm_global_config_t cfg = sm_global_config_get();
			if (row < 0 || static_cast<size_t>(row) >= cfg.block_templates.size())
				return;
			cfg.block_templates.erase(cfg.block_templates.begin() + row);
			sm_global_config_set(cfg);
			sm_global_config_save_default();
			reload_list(std::max(0, row - 1));
		});
		QObject::connect(close_btn, &QPushButton::clicked, this, &QDialog::reject);
		QObject::connect(list_, &QListWidget::itemDoubleClicked, [this](QListWidgetItem *) {
			insert_btn_->click();
		});

		btn_row->addWidget(duplicate_btn_);
		btn_row->addWidget(rename_btn_);
		btn_row->addWidget(delete_btn_);
		btn_row->addStretch(1);
		btn_row->addWidget(close_btn);
		btn_row->addWidget(insert_btn_);
		root->addLayout(btn_row);

		reload_list(0);
	}

private:
	void move_template_item(int dir)
	{
		const int tpl_row = list_->currentRow();
		const int item_row = preview_list_->currentRow();
		sm_global_config_t cfg = sm_global_config_get();
		if (tpl_row < 0 || static_cast<size_t>(tpl_row) >= cfg.block_templates.size())
			return;
		auto &items = cfg.block_templates[static_cast<size_t>(tpl_row)].items;
		const int target = item_row + (dir < 0 ? -1 : 1);
		if (item_row < 0 || static_cast<size_t>(item_row) >= items.size() || target < 0 ||
		    static_cast<size_t>(target) >= items.size()) {
			return;
		}
		std::swap(items[static_cast<size_t>(item_row)], items[static_cast<size_t>(target)]);
		sm_global_config_set(cfg);
		sm_global_config_save_default();
		update_preview(tpl_row, target);
	}

	void remove_template_item()
	{
		const int tpl_row = list_->currentRow();
		const int item_row = preview_list_->currentRow();
		sm_global_config_t cfg = sm_global_config_get();
		if (tpl_row < 0 || static_cast<size_t>(tpl_row) >= cfg.block_templates.size())
			return;
		auto &items = cfg.block_templates[static_cast<size_t>(tpl_row)].items;
		if (item_row < 0 || static_cast<size_t>(item_row) >= items.size())
			return;
		items.erase(items.begin() + item_row);
		sm_global_config_set(cfg);
		sm_global_config_save_default();
		const int next_item = std::min(item_row, static_cast<int>(items.size()) - 1);
		reload_list(tpl_row);
		if (next_item >= 0 && next_item < preview_list_->count())
			preview_list_->setCurrentRow(next_item);
	}

	void update_preview(int row, int select_item = 0)
	{
		if (!preview_list_)
			return;
		preview_list_->clear();
		const sm_global_config_t cfg = sm_global_config_get();
		if (row < 0 || static_cast<size_t>(row) >= cfg.block_templates.size()) {
			preview_list_->addItem(QString::fromUtf8(obs_module_text("BlockTemplatesPreviewEmpty")));
			item_up_btn_->setEnabled(false);
			item_down_btn_->setEnabled(false);
			item_del_btn_->setEnabled(false);
			return;
		}
		const auto &tpl = cfg.block_templates[static_cast<size_t>(row)];
		for (size_t i = 0; i < tpl.items.size(); ++i) {
			const auto &it = tpl.items[i];
			const QString fname = QFileInfo(QString::fromUtf8(it.file_path.c_str())).fileName();
			preview_list_->addItem(QString("%1. %2  (%3)")
						       .arg(static_cast<int>(i + 1))
						       .arg(QString::fromUtf8(it.title.c_str()), fname));
		}
		const bool has_items = !tpl.items.empty();
		item_up_btn_->setEnabled(has_items && tpl.items.size() > 1);
		item_down_btn_->setEnabled(has_items && tpl.items.size() > 1);
		item_del_btn_->setEnabled(has_items);
		if (has_items) {
			preview_list_->setCurrentRow(
				std::clamp(select_item, 0, static_cast<int>(tpl.items.size()) - 1));
		}
	}

	void reload_list(int select_row = 0)
	{
		list_->clear();
		const sm_global_config_t cfg = sm_global_config_get();
		for (const auto &tpl : cfg.block_templates) {
			const QString label = QString("%1  (%2)")
						      .arg(QString::fromUtf8(tpl.name.c_str()),
							   QString::fromUtf8(obs_module_text("BlockTemplatesItemCount"))
								   .arg(static_cast<qulonglong>(tpl.items.size())));
			auto *item = new QListWidgetItem(make_color_swatch_icon(tpl.color_tag), label);
			list_->addItem(item);
		}
		const bool has_any = !cfg.block_templates.empty();
		list_->setVisible(has_any);
		preview_group_->setVisible(has_any);
		empty_lbl_->setVisible(!has_any);
		insert_btn_->setEnabled(has_any);
		duplicate_btn_->setEnabled(has_any);
		rename_btn_->setEnabled(has_any);
		delete_btn_->setEnabled(has_any);
		if (has_any) {
			const int clamped = std::clamp(select_row, 0, static_cast<int>(cfg.block_templates.size()) - 1);
			list_->setCurrentRow(clamped);
			update_preview(clamped);
		}
	}

	std::function<void(const sm_block_template_t &)> on_insert_;
	QListWidget *list_ = nullptr;
	QGroupBox *preview_group_ = nullptr;
	QListWidget *preview_list_ = nullptr;
	QPushButton *item_up_btn_ = nullptr;
	QPushButton *item_down_btn_ = nullptr;
	QPushButton *item_del_btn_ = nullptr;
	QLabel *empty_lbl_ = nullptr;
	QPushButton *insert_btn_ = nullptr;
	QPushButton *duplicate_btn_ = nullptr;
	QPushButton *rename_btn_ = nullptr;
	QPushButton *delete_btn_ = nullptr;
};

void show_silent_notice(QWidget *parent, const QString &title, const QString &message);

class sm_create_source_dialog_t : public QDialog {
public:
	explicit sm_create_source_dialog_t(const QString &default_scene, bool show_pin_check, QWidget *parent = nullptr)
		: QDialog(parent)
	{
		setWindowTitle(QString::fromUtf8(obs_module_text("CreateSourceDialogTitle")));
		setMinimumWidth(440);

		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(12, 12, 12, 12);
		root->setSpacing(10);

		auto *form = new QFormLayout();
		form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		form->setSpacing(8);

		name_edit_ = new QLineEdit(this);
		name_edit_->setMaxLength(80);
		name_edit_->setPlaceholderText(QString::fromUtf8(obs_module_text("CreateSourceNamePlaceholder")));
		form->addRow(QString::fromUtf8(obs_module_text("CreateSourceNameLabel")), name_edit_);

		scene_combo_ = new QComboBox(this);
		for (const std::string &sc : sm_automation_list_obs_scenes()) {
			const QString qs = QString::fromUtf8(sc.c_str());
			scene_combo_->addItem(qs, qs);
		}
		if (const int idx = scene_combo_->findData(default_scene); idx >= 0)
			scene_combo_->setCurrentIndex(idx);
		form->addRow(QString::fromUtf8(obs_module_text("CreateSourceSceneLabel")), scene_combo_);

		auto *role_col = new QVBoxLayout();
		role_col->setSpacing(4);
		auto *role_row = new QHBoxLayout();
		role_row->setSpacing(4);
		role_group_ = new QButtonGroup(this);
		role_group_->setExclusive(true);
		const QString seg_style = make_dialog_seg_btn_style();
		auto add_role_btn = [&](const char *key, sm_source_role_t role, bool checked) {
			auto *b = new QPushButton(QString::fromUtf8(obs_module_text(key)), this);
			b->setCheckable(true);
			b->setChecked(checked);
			b->setFixedHeight(28);
			b->setStyleSheet(seg_style);
			role_group_->addButton(b, static_cast<int>(role));
			role_row->addWidget(b, 1);
		};
		add_role_btn("SourceProfileRoleSegments", sm_source_role_t::SM_ROLE_INDIVIDUAL, true);
		add_role_btn("SourceProfileRoleIntervals", sm_source_role_t::SM_ROLE_SEQUENCES, false);
		add_role_btn("SourceProfileRoleCustom", sm_source_role_t::SM_ROLE_CUSTOM, false);
		role_col->addLayout(role_row);

		role_desc_lbl_ = new QLabel(role_description_text(sm_source_role_t::SM_ROLE_INDIVIDUAL), this);
		role_desc_lbl_->setWordWrap(true);
		role_desc_lbl_->setStyleSheet("color: #9aa3b2; font-size: 11px;");
		role_col->addWidget(role_desc_lbl_);
		QObject::connect(role_group_, &QButtonGroup::idClicked, [this](int id) {
			role_desc_lbl_->setText(role_description_text(sm_source_role_from_int(id)));
		});
		form->addRow(QString::fromUtf8(obs_module_text("CreateSourceRoleLabel")), role_col);

		pin_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("CreateSourcePinTabCheck")), this);
		pin_check_->setChecked(true);
		pin_check_->setVisible(show_pin_check);
		if (show_pin_check)
			form->addRow(QString(), pin_check_);

		root->addLayout(form);

		auto *btn_row = new QHBoxLayout();
		btn_row->addStretch(1);
		auto *cancel_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemCancelBtn")), this);
		auto *ok_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemSaveBtn")), this);
		ok_btn->setDefault(true);
		ok_btn->setStyleSheet(make_dialog_primary_btn_style());
		QObject::connect(cancel_btn, &QPushButton::clicked, this, &QDialog::reject);
		QObject::connect(ok_btn, &QPushButton::clicked, [this]() {
			if (name_edit_->text().trimmed().isEmpty() || scene_combo_->currentData().toString().isEmpty()) {
				show_silent_notice(this, windowTitle(),
						   QString::fromUtf8(obs_module_text("CreateSourceErrorEmpty")));
				return;
			}
			accept();
		});
		btn_row->addWidget(cancel_btn);
		btn_row->addWidget(ok_btn);
		root->addLayout(btn_row);

		name_edit_->setFocus();
	}

	std::string source_name() const { return name_edit_->text().trimmed().toUtf8().constData(); }
	std::string scene_name() const { return scene_combo_->currentData().toString().toUtf8().constData(); }
	sm_source_role_t role() const { return sm_source_role_from_int(role_group_->checkedId()); }
	bool pin_as_tab() const { return pin_check_ && pin_check_->isChecked(); }

private:
	QLineEdit *name_edit_ = nullptr;
	QComboBox *scene_combo_ = nullptr;
	QButtonGroup *role_group_ = nullptr;
	QLabel *role_desc_lbl_ = nullptr;
	QCheckBox *pin_check_ = nullptr;
};

constexpr const char *SM_MIME_ITEM_ID = "application/x-streammedia-item-id";

class sm_global_settings_dialog_t : public QDialog {
public:
	explicit sm_global_settings_dialog_t(bool preview_hook_active, QWidget *parent = nullptr) : QDialog(parent)
	{
		setWindowTitle(QString::fromUtf8(obs_module_text("GlobalSettingsTitle")));
		setMinimumWidth(560);

		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(12, 12, 12, 12);
		root->setSpacing(10);

		auto *tabs = new QTabWidget(this);

		// ---- Tab 1: General & Operation ----
		auto *tab_general = new QWidget(tabs);
		auto *gen_layout = new QVBoxLayout(tab_general);
		gen_layout->setSpacing(10);

		auto *interaction_group =
			new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsGroupInteraction")), tab_general);
		auto *iform = new QFormLayout(interaction_group);
		iform->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		iform->setSpacing(7);

		dock_mode_combo_ = new QComboBox(interaction_group);
		dock_mode_combo_->addItem(QString::fromUtf8(obs_module_text("DockModeAuto")),
					  static_cast<int>(sm_dock_mode_t::SM_DOCK_MODE_AUTO));
		dock_mode_combo_->addItem(QString::fromUtf8(obs_module_text("DockModeFixed")),
					  static_cast<int>(sm_dock_mode_t::SM_DOCK_MODE_FIXED));
		dock_mode_combo_->addItem(QString::fromUtf8(obs_module_text("DockModeTabs")),
					  static_cast<int>(sm_dock_mode_t::SM_DOCK_MODE_TABS));
		iform->addRow(QString::fromUtf8(obs_module_text("DockModeLabel")), dock_mode_combo_);

		dock_tabs_auto_check_ = new QCheckBox(
			QString::fromUtf8(obs_module_text("DockTabsIncludeAutoCheck")), interaction_group);
		iform->addRow(QString(), dock_tabs_auto_check_);

		dblclick_combo_ = new QComboBox(interaction_group);
		dblclick_combo_->addItem(QString::fromUtf8(obs_module_text("GlobalSettingsDoubleClickProgram")),
					 static_cast<int>(sm_double_click_action_t::SM_DBLCLICK_PLAY_PROGRAM));
		dblclick_combo_->addItem(QString::fromUtf8(obs_module_text("GlobalSettingsDoubleClickPreview")),
					 static_cast<int>(sm_double_click_action_t::SM_DBLCLICK_PLAY_PREVIEW));
		iform->addRow(QString::fromUtf8(obs_module_text("GlobalSettingsDoubleClickLabel")), dblclick_combo_);

		hotkey_action_combo_ = new QComboBox(interaction_group);
		hotkey_action_combo_->addItem(QString::fromUtf8(obs_module_text("GlobalSettingsHotkeyPreview")), 0);
		hotkey_action_combo_->addItem(QString::fromUtf8(obs_module_text("GlobalSettingsHotkeyProgram")), 1);
		iform->addRow(QString::fromUtf8(obs_module_text("GlobalSettingsHotkeyActionLabel")),
			      hotkey_action_combo_);

		auto *flags_row = new QHBoxLayout();
		flags_row->setSpacing(12);
		dock_shortcuts_check_ = new QCheckBox(
			QString::fromUtf8(obs_module_text("GlobalSettingsDockKeyboardShortcuts")), interaction_group);
		confirm_destructive_check_ = new QCheckBox(
			QString::fromUtf8(obs_module_text("GlobalSettingsConfirmDestructive")), interaction_group);
		flags_row->addWidget(dock_shortcuts_check_);
		flags_row->addWidget(confirm_destructive_check_);
		flags_row->addStretch(1);
		iform->addRow(QString(), flags_row);
		gen_layout->addWidget(interaction_group);

		// Pinned Dock Tabs Manager
		tabs_mgr_group_ = new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsGroupTabs")),
						tab_general);
		auto *tm_layout = new QVBoxLayout(tabs_mgr_group_);
		tm_layout->setSpacing(6);
		auto *tm_hint = new QLabel(QString::fromUtf8(obs_module_text("GlobalSettingsTabsHint")),
					   tabs_mgr_group_);
		tm_hint->setWordWrap(true);
		tm_hint->setStyleSheet("color: #9aa3b2; font-size: 11px;");
		tm_layout->addWidget(tm_hint);

		auto *tm_row = new QHBoxLayout();
		tm_row->setSpacing(8);
		tabs_list_ = new QListWidget(tabs_mgr_group_);
		tabs_list_->setMaximumHeight(92);
		tm_row->addWidget(tabs_list_, 1);

		auto *tm_btns = new QVBoxLayout();
		tm_btns->setSpacing(4);
		tab_ren_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("GlobalSettingsTabsRenameBtn")),
					       tabs_mgr_group_);
		tab_up_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("GlobalSettingsTabsUpBtn")),
					      tabs_mgr_group_);
		tab_down_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("GlobalSettingsTabsDownBtn")),
						tabs_mgr_group_);
		tab_del_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("GlobalSettingsTabsRemoveBtn")),
					       tabs_mgr_group_);
		for (QPushButton *b : {tab_ren_btn_, tab_up_btn_, tab_down_btn_, tab_del_btn_}) {
			b->setFixedHeight(22);
			b->setStyleSheet("QPushButton { padding: 0px 10px; min-width: 0px; font-size: 11px; }");
			tm_btns->addWidget(b);
		}
		tm_btns->addStretch(1);
		tm_row->addLayout(tm_btns);
		tm_layout->addLayout(tm_row);
		gen_layout->addWidget(tabs_mgr_group_);

		QObject::connect(tab_ren_btn_, &QPushButton::clicked, [this]() {
			const int row = tabs_list_->currentRow();
			if (row < 0 || static_cast<size_t>(row) >= working_tabs_.size())
				return;
			bool ok = false;
			const QString cur = QString::fromUtf8(working_tabs_[static_cast<size_t>(row)].title.c_str());
			const QString next = QInputDialog::getText(
				this, QString::fromUtf8(obs_module_text("DockTabRenameTitle")),
				QString::fromUtf8(obs_module_text("DockTabRenamePrompt")), QLineEdit::Normal, cur, &ok);
			if (ok && !next.trimmed().isEmpty()) {
				working_tabs_[static_cast<size_t>(row)].title = next.trimmed().toUtf8().constData();
				refresh_tabs_list_widget(row);
			}
		});
		QObject::connect(tab_up_btn_, &QPushButton::clicked, [this]() {
			const int row = tabs_list_->currentRow();
			if (row > 0 && static_cast<size_t>(row) < working_tabs_.size()) {
				std::swap(working_tabs_[static_cast<size_t>(row)],
					  working_tabs_[static_cast<size_t>(row - 1)]);
				refresh_tabs_list_widget(row - 1);
			}
		});
		QObject::connect(tab_down_btn_, &QPushButton::clicked, [this]() {
			const int row = tabs_list_->currentRow();
			if (row >= 0 && static_cast<size_t>(row + 1) < working_tabs_.size()) {
				std::swap(working_tabs_[static_cast<size_t>(row)],
					  working_tabs_[static_cast<size_t>(row + 1)]);
				refresh_tabs_list_widget(row + 1);
			}
		});
		QObject::connect(tab_del_btn_, &QPushButton::clicked, [this]() {
			const int row = tabs_list_->currentRow();
			if (row >= 0 && static_cast<size_t>(row) < working_tabs_.size()) {
				working_tabs_.erase(working_tabs_.begin() + row);
				refresh_tabs_list_widget(std::min(row, static_cast<int>(working_tabs_.size()) - 1));
			}
		});

		QObject::connect(dock_mode_combo_, &QComboBox::currentIndexChanged, [this](int) {
			const bool is_tabs = (sm_dock_mode_from_int(dock_mode_combo_->currentData().toInt()) ==
					      sm_dock_mode_t::SM_DOCK_MODE_TABS);
			dock_tabs_auto_check_->setVisible(is_tabs);
		});

		// Bottom row: Countdown + Safety side by side
		auto *bottom_groups = new QHBoxLayout();
		bottom_groups->setSpacing(10);

		auto *countdown_group =
			new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsCountdownGroup")), tab_general);
		auto *cd_form = new QFormLayout(countdown_group);
		countdown_warn_spin_ = new QSpinBox(countdown_group);
		countdown_warn_spin_->setRange(0, 300);
		countdown_warn_spin_->setSuffix(" s");
		cd_form->addRow(QString::fromUtf8(obs_module_text("GlobalSettingsCountdownWarnLabel")),
				countdown_warn_spin_);
		countdown_crit_spin_ = new QSpinBox(countdown_group);
		countdown_crit_spin_->setRange(0, 300);
		countdown_crit_spin_->setSuffix(" s");
		cd_form->addRow(QString::fromUtf8(obs_module_text("GlobalSettingsCountdownCriticalLabel")),
				countdown_crit_spin_);
		bottom_groups->addWidget(countdown_group, 1);

		auto *safety_group =
			new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsGroupSafety")), tab_general);
		auto *safety_layout = new QVBoxLayout(safety_group);
		safety_layout->setSpacing(6);
		stop_on_leave_check_ = new QCheckBox(
			QString::fromUtf8(obs_module_text("GlobalSettingsStopOnSceneLeave")), safety_group);
		safety_layout->addWidget(stop_on_leave_check_);
		safety_strict_check_ =
			new QCheckBox(QString::fromUtf8(obs_module_text("SafetyStrictMode")), safety_group);
		safety_layout->addWidget(safety_strict_check_);
		safety_layout->addStretch(1);
		bottom_groups->addWidget(safety_group, 1);

		gen_layout->addLayout(bottom_groups);
		gen_layout->addStretch(1);
		tabs->addTab(tab_general, QString::fromUtf8(obs_module_text("GlobalSettingsTabGeneral")));

		// ---- Tab 2: Dock Appearance (Categorized in 3 Thematic Cards) ----
		auto *tab_appear = new QWidget(tabs);
		auto *appear_layout = new QVBoxLayout(tab_appear);
		appear_layout->setSpacing(8);

		auto *top_bar = new QHBoxLayout();
		top_bar->setSpacing(6);
		top_bar->addWidget(
			new QLabel(QString::fromUtf8(obs_module_text("GlobalSettingsDensityLabel")), tab_appear));
		density_combo_ = new QComboBox(tab_appear);
		density_combo_->addItem(QString::fromUtf8(obs_module_text("GlobalSettingsDensityComfortable")),
					static_cast<int>(sm_dock_density_t::SM_DOCK_DENSITY_COMFORTABLE));
		density_combo_->addItem(QString::fromUtf8(obs_module_text("GlobalSettingsDensityCompact")),
					static_cast<int>(sm_dock_density_t::SM_DOCK_DENSITY_COMPACT));
		top_bar->addWidget(density_combo_, 1);

		top_bar->addWidget(
			new QLabel(QString::fromUtf8(obs_module_text("GlobalSettingsAppearancePresets")), tab_appear));
		auto *preset_full_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("GlobalSettingsPresetFull")), tab_appear);
		preset_full_btn->setFixedHeight(24);
		preset_full_btn->setStyleSheet("QPushButton { padding: 0px 10px; min-width: 0px; font-size: 11px; }");
		auto *preset_compact_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("GlobalSettingsPresetCompactLive")), tab_appear);
		preset_compact_btn->setFixedHeight(24);
		preset_compact_btn->setStyleSheet("QPushButton { padding: 0px 10px; min-width: 0px; font-size: 11px; }");
		QObject::connect(preset_full_btn, &QPushButton::clicked,
				 [this]() { apply_appearance_to_checks(sm_dock_appearance_preset_full()); });
		QObject::connect(preset_compact_btn, &QPushButton::clicked,
				 [this]() { apply_appearance_to_checks(sm_dock_appearance_preset_compact_live()); });
		top_bar->addWidget(preset_full_btn);
		top_bar->addWidget(preset_compact_btn);
		appear_layout->addLayout(top_bar);

		// Card 1: Player Card & Monitoring
		auto *grp_player = new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsAppearPlayerGroup")),
						 tab_appear);
		auto *g_player = new QGridLayout(grp_player);
		g_player->setSpacing(5);
		chk_show_player_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowPlayerCard")),
						 grp_player);
		chk_show_send_pgm_ = new QCheckBox(
			QString::fromUtf8(obs_module_text("GlobalSettingsShowSendProgramBtn")), grp_player);
		chk_show_overlay_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowOverlayRow")),
						  grp_player);
		chk_show_vu_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowVuMeter")),
					     grp_player);
		chk_show_countdown_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowCountdown")),
						    grp_player);
		chk_show_next_indicator_ = new QCheckBox(
			QString::fromUtf8(obs_module_text("GlobalSettingsShowNextIndicator")), grp_player);
		std::vector<QCheckBox *> player_checks = {
			chk_show_player_,   chk_show_send_pgm_,       chk_show_overlay_,
			chk_show_vu_,       chk_show_countdown_,      chk_show_next_indicator_,
		};
#if defined(SM_ENABLE_CUE_PREVIEW)
		chk_show_cue_preview_ = new QCheckBox(
			QString::fromUtf8(obs_module_text("GlobalSettingsShowCuePreview")), grp_player);
		player_checks.push_back(chk_show_cue_preview_);
#endif
		for (size_t i = 0; i < player_checks.size(); ++i)
			g_player->addWidget(player_checks[i], static_cast<int>(i / 2), static_cast<int>(i % 2));
		appear_layout->addWidget(grp_player);

		// Card 2: Toolbar & Footer
		auto *grp_toolbar = new QGroupBox(
			QString::fromUtf8(obs_module_text("GlobalSettingsAppearToolbarGroup")), tab_appear);
		auto *g_toolbar = new QGridLayout(grp_toolbar);
		g_toolbar->setSpacing(5);
		chk_show_list_modes_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowListModes")),
						     grp_toolbar);
		chk_show_search_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowSearchBar")),
						 grp_toolbar);
		chk_show_io_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowImportExport")),
					     grp_toolbar);
		chk_show_rundown_footer_ = new QCheckBox(
			QString::fromUtf8(obs_module_text("GlobalSettingsShowRundownFooter")), grp_toolbar);
		g_toolbar->addWidget(chk_show_list_modes_, 0, 0);
		g_toolbar->addWidget(chk_show_search_, 0, 1);
		g_toolbar->addWidget(chk_show_io_, 1, 0);
		g_toolbar->addWidget(chk_show_rundown_footer_, 1, 1);
		appear_layout->addWidget(grp_toolbar);

		// Card 3: Playlist Item Cards
		auto *grp_list = new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsAppearListGroup")),
					       tab_appear);
		auto *g_list = new QGridLayout(grp_list);
		g_list->setSpacing(5);
		chk_show_row_thumbs_ = new QCheckBox(
			QString::fromUtf8(obs_module_text("GlobalSettingsShowRowThumbnails")), grp_list);
		chk_show_row_index_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowRowIndex")),
						    grp_list);
		chk_show_color_tags_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowColorTags")),
						     grp_list);
		chk_show_row_meta_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowRowMetadata")),
						   grp_list);
		chk_show_row_duration_ = new QCheckBox(
			QString::fromUtf8(obs_module_text("GlobalSettingsShowRowDuration")), grp_list);
		chk_show_played_state_ = new QCheckBox(
			QString::fromUtf8(obs_module_text("GlobalSettingsShowPlayedState")), grp_list);
		chk_show_row_pgm_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowRowPgmBtn")),
						  grp_list);
		chk_show_actions_hover_ = new QCheckBox(
			QString::fromUtf8(obs_module_text("GlobalSettingsShowRowActionsOnHover")), grp_list);
		std::vector<QCheckBox *> list_checks = {
			chk_show_row_thumbs_,   chk_show_row_index_,    chk_show_color_tags_,
			chk_show_row_meta_,     chk_show_row_duration_, chk_show_played_state_,
			chk_show_row_pgm_,      chk_show_actions_hover_,
		};
		for (size_t i = 0; i < list_checks.size(); ++i)
			g_list->addWidget(list_checks[i], static_cast<int>(i / 2), static_cast<int>(i % 2));
		appear_layout->addWidget(grp_list);
		appear_layout->addStretch(1);
		tabs->addTab(tab_appear, QString::fromUtf8(obs_module_text("GlobalSettingsTabAppearance")));

		// ---- Tab 3: Drag & Drop ----
		auto *tab_dnd = new QWidget(tabs);
		auto *dnd_tab_layout = new QVBoxLayout(tab_dnd);

		auto *dnd_group = new QGroupBox(QString::fromUtf8(obs_module_text("DropMode")), tab_dnd);
		auto *dnd_form = new QFormLayout(dnd_group);
		dnd_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		dnd_form->setSpacing(8);

		auto *status_lbl = new QLabel(
			QString::fromUtf8(obs_module_text(preview_hook_active ? "DockPreviewHookActive"
									      : "DockPreviewHookFallback")),
			dnd_group);
		status_lbl->setStyleSheet(
			"padding: 6px 8px; border-radius: 4px; background-color: rgba(255, 255, 255, 0.03); "
			"font-size: 11px; color: #9aa3b2;");
		status_lbl->setWordWrap(true);
		dnd_form->addRow(status_lbl);

		mode_combo_ = new QComboBox(dnd_group);
		mode_combo_->addItem(QString::fromUtf8(obs_module_text("DropModeStreamMediaDefault")),
				     static_cast<int>(sm_drop_mode_t::SM_DROP_MODE_STREAM_MEDIA_DEFAULT));
		mode_combo_->addItem(QString::fromUtf8(obs_module_text("DropModePreserveObs")),
				     static_cast<int>(sm_drop_mode_t::SM_DROP_MODE_PRESERVE_OBS));
		mode_combo_->addItem(QString::fromUtf8(obs_module_text("DropModeAsk")),
				     static_cast<int>(sm_drop_mode_t::SM_DROP_MODE_ASK));
		dnd_form->addRow(QString::fromUtf8(obs_module_text("DockModeLabel")), mode_combo_);

		preview_action_combo_ = new QComboBox(dnd_group);
		preview_action_combo_->addItem(
			QString::fromUtf8(obs_module_text("DockPreviewActionAddAndPlay")),
			static_cast<int>(sm_preview_drop_action_t::SM_PREVIEW_DROP_ADD_AND_PLAY));
		preview_action_combo_->addItem(
			QString::fromUtf8(obs_module_text("DockPreviewActionAddOnly")),
			static_cast<int>(sm_preview_drop_action_t::SM_PREVIEW_DROP_ADD_ONLY));
		dnd_form->addRow(QString::fromUtf8(obs_module_text("DockPreviewActionLabel")), preview_action_combo_);

		prefer_sm_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("PreferStreamMedia")), dnd_group);
		dnd_form->addRow(QString(), prefer_sm_check_);

		dnd_tab_layout->addWidget(dnd_group);
		dnd_tab_layout->addStretch(1);
		tabs->addTab(tab_dnd, QString::fromUtf8(obs_module_text("GlobalSettingsTabDragDrop")));

		// ---- Tab 4: Audio ----
		auto *tab_audio = new QWidget(tabs);
		auto *audio_tab_layout = new QVBoxLayout(tab_audio);

		auto *audio_group =
			new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsAudioGroup")), tab_audio);
		auto *audio_form = new QFormLayout(audio_group);
		audio_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		audio_form->setSpacing(8);

		anti_pop_check_ =
			new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsAudioAntiPopCheck")), audio_group);
		audio_form->addRow(anti_pop_check_);

		anti_pop_spin_ = new QSpinBox(audio_group);
		anti_pop_spin_->setRange(0, 300);
		anti_pop_spin_->setSingleStep(10);
		anti_pop_spin_->setSuffix(" ms");
		audio_form->addRow(QString::fromUtf8(obs_module_text("GlobalSettingsAudioAntiPopMsLabel")),
				   anti_pop_spin_);

		QObject::connect(anti_pop_check_, &QCheckBox::toggled, anti_pop_spin_, &QSpinBox::setEnabled);

		forward_browser_audio_check_ = new QCheckBox(
			QString::fromUtf8(obs_module_text("GlobalSettingsAudioForwardBrowserCheck")), audio_group);
		audio_form->addRow(forward_browser_audio_check_);

		audio_tab_layout->addWidget(audio_group);
		audio_tab_layout->addStretch(1);
		tabs->addTab(tab_audio, QString::fromUtf8(obs_module_text("GlobalSettingsTabAudio")));

		root->addWidget(tabs, 1);

		// Footer buttons
		auto *btn_row = new QHBoxLayout();
		auto *restore_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("GlobalSettingsRestoreDefaults")), this);
		QObject::connect(restore_btn, &QPushButton::clicked, [this]() {
			sm_global_config_t defaults;
			const sm_global_config_t cur = sm_global_config_get();
			defaults.dock_scene_name = cur.dock_scene_name;
			defaults.dock_source_uuid = cur.dock_source_uuid;
			defaults.dock_tabs = working_tabs_;
			defaults.block_templates = cur.block_templates;
			load_config_into_ui(defaults);
		});
		btn_row->addWidget(restore_btn);
		btn_row->addStretch(1);

		auto *cancel_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemCancelBtn")), this);
		auto *save_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemSaveBtn")), this);
		save_btn->setDefault(true);
		save_btn->setStyleSheet(make_dialog_primary_btn_style());

		QObject::connect(cancel_btn, &QPushButton::clicked, this, &QDialog::reject);
		QObject::connect(save_btn, &QPushButton::clicked, [this]() {
			sm_global_config_t updated = sm_global_config_get();
			updated.dock_mode = sm_dock_mode_from_int(dock_mode_combo_->currentData().toInt());
			updated.dock_tabs_include_auto = dock_tabs_auto_check_->isChecked();
			updated.dock_tabs = working_tabs_;
			if (updated.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_AUTO) {
				updated.dock_scene_name.clear();
				updated.dock_source_uuid.clear();
			}
			updated.drop_mode = sm_drop_mode_from_int(mode_combo_->currentData().toInt());
			updated.preview_drop_action =
				sm_preview_drop_action_from_int(preview_action_combo_->currentData().toInt());
			updated.prefer_stream_media = prefer_sm_check_->isChecked();
			updated.double_click_action =
				sm_double_click_action_from_int(dblclick_combo_->currentData().toInt());
			updated.hotkey_play_to_program = (hotkey_action_combo_->currentData().toInt() == 1);
			updated.dock_keyboard_shortcuts = dock_shortcuts_check_->isChecked();
			updated.confirm_destructive_actions = confirm_destructive_check_->isChecked();
			updated.stop_on_scene_leave = stop_on_leave_check_->isChecked();
			updated.safety_strict_mode = safety_strict_check_->isChecked();
			updated.countdown_warn_sec = sm_clamp_countdown_sec(countdown_warn_spin_->value());
			updated.countdown_critical_sec = sm_clamp_countdown_sec(countdown_crit_spin_->value());
			updated.audio_anti_pop_enabled = anti_pop_check_->isChecked();
			updated.audio_anti_pop_ms = sm_clamp_anti_pop_ms(anti_pop_spin_->value());
			updated.audio_forward_browser = forward_browser_audio_check_->isChecked();

			updated.dock_appearance.density =
				sm_dock_density_from_int(density_combo_->currentData().toInt());
			updated.dock_appearance.show_player_card = chk_show_player_->isChecked();
			updated.dock_appearance.show_send_program_btn = chk_show_send_pgm_->isChecked();
			updated.dock_appearance.show_volume_row = false;
			updated.dock_appearance.show_overlay_row = chk_show_overlay_->isChecked();
			updated.dock_appearance.show_vu_meter = chk_show_vu_->isChecked();
			updated.dock_appearance.show_countdown = chk_show_countdown_->isChecked();
			updated.dock_appearance.show_list_modes = chk_show_list_modes_->isChecked();
			updated.dock_appearance.show_search_bar = chk_show_search_->isChecked();
			updated.dock_appearance.show_import_export = chk_show_io_->isChecked();
			updated.dock_appearance.show_row_index = chk_show_row_index_->isChecked();
			updated.dock_appearance.show_row_pgm_btn = chk_show_row_pgm_->isChecked();
			updated.dock_appearance.show_row_metadata = chk_show_row_meta_->isChecked();
			updated.dock_appearance.show_row_duration = chk_show_row_duration_->isChecked();
			updated.dock_appearance.show_rundown_footer = chk_show_rundown_footer_->isChecked();
			updated.dock_appearance.show_row_thumbnails = chk_show_row_thumbs_->isChecked();
			updated.dock_appearance.show_played_state = chk_show_played_state_->isChecked();
			updated.dock_appearance.show_color_tags = chk_show_color_tags_->isChecked();
			updated.dock_appearance.show_row_actions_on_hover = chk_show_actions_hover_->isChecked();
			updated.dock_appearance.show_next_indicator = chk_show_next_indicator_->isChecked();
#if defined(SM_ENABLE_CUE_PREVIEW)
			if (chk_show_cue_preview_)
				updated.dock_appearance.show_cue_preview = chk_show_cue_preview_->isChecked();
#endif

			sm_global_config_set(updated);
			sm_global_config_save_default();
			accept();
		});

		btn_row->addWidget(cancel_btn);
		btn_row->addWidget(save_btn);
		root->addLayout(btn_row);

		load_config_into_ui(sm_global_config_get());
	}

private:
	void refresh_tabs_list_widget(int select_row = 0)
	{
		if (!tabs_list_)
			return;
		tabs_list_->clear();
		for (const auto &t : working_tabs_) {
			QString lbl = QString("%1  —  %2")
					      .arg(QString::fromUtf8(t.title.c_str()),
						   QString::fromUtf8(t.scene_name.c_str()));
			if (!t.block_id.empty())
				lbl += "  [Bloco]";
			tabs_list_->addItem(lbl);
		}
		const bool has_tabs = !working_tabs_.empty();
		if (!has_tabs) {
			auto *empty_it = new QListWidgetItem(
				QString::fromUtf8(obs_module_text("GlobalSettingsTabsEmpty")));
			empty_it->setFlags(Qt::NoItemFlags);
			tabs_list_->addItem(empty_it);
		} else {
			const int clamped = std::clamp(select_row, 0, static_cast<int>(working_tabs_.size()) - 1);
			tabs_list_->setCurrentRow(clamped);
		}
		tab_ren_btn_->setEnabled(has_tabs);
		tab_up_btn_->setEnabled(has_tabs && working_tabs_.size() > 1);
		tab_down_btn_->setEnabled(has_tabs && working_tabs_.size() > 1);
		tab_del_btn_->setEnabled(has_tabs);
	}

	void apply_appearance_to_checks(const sm_dock_appearance_t &a)
	{
		if (const int idx = density_combo_->findData(static_cast<int>(a.density)); idx >= 0)
			density_combo_->setCurrentIndex(idx);
		chk_show_player_->setChecked(a.show_player_card);
		chk_show_send_pgm_->setChecked(a.show_send_program_btn);
		chk_show_overlay_->setChecked(a.show_overlay_row);
		chk_show_vu_->setChecked(a.show_vu_meter);
		chk_show_countdown_->setChecked(a.show_countdown);
		chk_show_list_modes_->setChecked(a.show_list_modes);
		chk_show_search_->setChecked(a.show_search_bar);
		chk_show_io_->setChecked(a.show_import_export);
		chk_show_row_index_->setChecked(a.show_row_index);
		chk_show_row_pgm_->setChecked(a.show_row_pgm_btn);
		chk_show_row_meta_->setChecked(a.show_row_metadata);
		chk_show_row_duration_->setChecked(a.show_row_duration);
		chk_show_rundown_footer_->setChecked(a.show_rundown_footer);
		chk_show_row_thumbs_->setChecked(a.show_row_thumbnails);
		chk_show_played_state_->setChecked(a.show_played_state);
		chk_show_color_tags_->setChecked(a.show_color_tags);
		chk_show_actions_hover_->setChecked(a.show_row_actions_on_hover);
		chk_show_next_indicator_->setChecked(a.show_next_indicator);
#if defined(SM_ENABLE_CUE_PREVIEW)
		if (chk_show_cue_preview_)
			chk_show_cue_preview_->setChecked(a.show_cue_preview);
#endif
	}

	void load_config_into_ui(const sm_global_config_t &cfg)
	{
		working_tabs_ = cfg.dock_tabs;
		refresh_tabs_list_widget(0);

		if (const int idx = dock_mode_combo_->findData(static_cast<int>(cfg.dock_mode)); idx >= 0)
			dock_mode_combo_->setCurrentIndex(idx);
		dock_tabs_auto_check_->setChecked(cfg.dock_tabs_include_auto);
		dock_tabs_auto_check_->setVisible(cfg.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_TABS);

		if (const int idx = mode_combo_->findData(static_cast<int>(cfg.drop_mode)); idx >= 0)
			mode_combo_->setCurrentIndex(idx);
		if (const int idx = preview_action_combo_->findData(static_cast<int>(cfg.preview_drop_action));
		    idx >= 0)
			preview_action_combo_->setCurrentIndex(idx);
		prefer_sm_check_->setChecked(cfg.prefer_stream_media);

		if (const int idx = dblclick_combo_->findData(static_cast<int>(cfg.double_click_action)); idx >= 0)
			dblclick_combo_->setCurrentIndex(idx);
		hotkey_action_combo_->setCurrentIndex(cfg.hotkey_play_to_program ? 1 : 0);
		dock_shortcuts_check_->setChecked(cfg.dock_keyboard_shortcuts);
		confirm_destructive_check_->setChecked(cfg.confirm_destructive_actions);
		stop_on_leave_check_->setChecked(cfg.stop_on_scene_leave);
		safety_strict_check_->setChecked(cfg.safety_strict_mode);

		countdown_warn_spin_->setValue(sm_clamp_countdown_sec(cfg.countdown_warn_sec));
		countdown_crit_spin_->setValue(sm_clamp_countdown_sec(cfg.countdown_critical_sec));

		anti_pop_check_->setChecked(cfg.audio_anti_pop_enabled);
		anti_pop_spin_->setValue(sm_clamp_anti_pop_ms(cfg.audio_anti_pop_ms));
		anti_pop_spin_->setEnabled(cfg.audio_anti_pop_enabled);
		forward_browser_audio_check_->setChecked(cfg.audio_forward_browser);

		apply_appearance_to_checks(cfg.dock_appearance);
	}

	std::vector<sm_dock_tab_t> working_tabs_;
	QGroupBox *tabs_mgr_group_ = nullptr;
	QListWidget *tabs_list_ = nullptr;
	QPushButton *tab_ren_btn_ = nullptr;
	QPushButton *tab_up_btn_ = nullptr;
	QPushButton *tab_down_btn_ = nullptr;
	QPushButton *tab_del_btn_ = nullptr;

	QComboBox *dock_mode_combo_ = nullptr;
	QCheckBox *dock_tabs_auto_check_ = nullptr;
	QComboBox *mode_combo_ = nullptr;
	QComboBox *preview_action_combo_ = nullptr;
	QCheckBox *prefer_sm_check_ = nullptr;
	QComboBox *dblclick_combo_ = nullptr;
	QComboBox *hotkey_action_combo_ = nullptr;
	QCheckBox *dock_shortcuts_check_ = nullptr;
	QCheckBox *confirm_destructive_check_ = nullptr;
	QCheckBox *stop_on_leave_check_ = nullptr;
	QCheckBox *safety_strict_check_ = nullptr;
	QSpinBox *countdown_warn_spin_ = nullptr;
	QSpinBox *countdown_crit_spin_ = nullptr;
	QCheckBox *anti_pop_check_ = nullptr;
	QSpinBox *anti_pop_spin_ = nullptr;
	QCheckBox *forward_browser_audio_check_ = nullptr;

	QComboBox *density_combo_ = nullptr;
	QCheckBox *chk_show_player_ = nullptr;
	QCheckBox *chk_show_send_pgm_ = nullptr;
	QCheckBox *chk_show_overlay_ = nullptr;
	QCheckBox *chk_show_vu_ = nullptr;
	QCheckBox *chk_show_countdown_ = nullptr;
	QCheckBox *chk_show_list_modes_ = nullptr;
	QCheckBox *chk_show_search_ = nullptr;
	QCheckBox *chk_show_io_ = nullptr;
	QCheckBox *chk_show_row_index_ = nullptr;
	QCheckBox *chk_show_row_pgm_ = nullptr;
	QCheckBox *chk_show_row_meta_ = nullptr;
	QCheckBox *chk_show_row_duration_ = nullptr;
	QCheckBox *chk_show_rundown_footer_ = nullptr;
	QCheckBox *chk_show_row_thumbs_ = nullptr;
	QCheckBox *chk_show_played_state_ = nullptr;
	QCheckBox *chk_show_color_tags_ = nullptr;
	QCheckBox *chk_show_actions_hover_ = nullptr;
	QCheckBox *chk_show_next_indicator_ = nullptr;
#if defined(SM_ENABLE_CUE_PREVIEW)
	QCheckBox *chk_show_cue_preview_ = nullptr;
#endif
};

QString make_slim_slider_style(const QString &accent_color)
{
	return QString(
		       "QSlider::groove:horizontal { border: none; height: 4px; border-radius: 2px; "
		       "background-color: rgba(255, 255, 255, 0.12); }"
		       "QSlider::sub-page:horizontal { border: none; height: 4px; border-radius: 2px; "
		       "background-color: %1; }"
		       "QSlider::handle:horizontal { background-color: #f0f4fa; border: none; width: 10px; "
		       "height: 10px; margin: -3px 0; border-radius: 5px; }"
		       "QSlider::handle:horizontal:hover { background-color: #ffffff; width: 12px; height: 12px; "
		       "margin: -4px 0; border-radius: 6px; }")
		.arg(accent_color);
}

QLabel *make_tag_chip(const QString &text, const QString &bg_rgba, const QString &fg_hex, QWidget *parent)
{
	auto *chip = new QLabel(text, parent);
	chip->setStyleSheet(QString("border: none; border-radius: 3px; padding: 1px 4px; "
				    "font-size: 9px; font-weight: 700; background-color: %1; color: %2;")
				    .arg(bg_rgba, fg_hex));
	chip->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
	return chip;
}

class sm_rundown_entry_widget_t : public QFrame {
public:
	using QFrame::QFrame;
	virtual const std::string &item_id() const = 0;
	virtual bool is_header() const = 0;
	virtual void set_selected(bool selected) = 0;
	virtual void set_drop_highlight(bool highlight) = 0;
};

class sm_playlist_row_widget_t : public sm_rundown_entry_widget_t {
public:
	sm_playlist_row_widget_t(const sm_playlist_item_t &item, int row_number, sm_occurrence_info_t occ_info,
				 bool inside_block, sm_item_color_t block_color, bool want_thumbs,
				 sm_row_tally_state_t tally_state, bool is_playing, bool is_next, bool is_queued_next,
				 bool is_selected, const sm_dock_appearance_t &appear,
				 const sm_media_probe_result_t &probe,
				 std::function<void(Qt::KeyboardModifiers)> on_select,
				 std::function<void()> on_double_click, std::function<void()> on_play,
				 std::function<void()> on_play_program, std::function<void()> on_cue_preview,
				 std::function<void()> on_rename, std::function<void()> on_edit,
				 std::function<void()> on_relocate, std::function<void()> on_remove,
				 std::function<void(const QPoint &)> on_context_menu, QWidget *parent = nullptr)
		: sm_rundown_entry_widget_t(parent),
		  item_id_(item.id),
		  base_title_(QString::fromUtf8(item.title.c_str())),
		  item_played_(item.played),
		  show_played_state_(appear.show_played_state),
		  show_actions_on_hover_(appear.show_row_actions_on_hover),
		  show_next_indicator_(appear.show_next_indicator),
		  show_row_duration_(appear.show_row_duration),
		  inside_block_(inside_block),
		  want_thumbs_(want_thumbs),
		  tally_state_(tally_state),
		  is_playing_(tally_state != sm_row_tally_state_t::SM_ROW_TALLY_IDLE && is_playing),
		  is_next_(is_next),
		  is_queued_next_(is_queued_next),
		  is_selected_(is_selected),
		  file_missing_(probe.state == sm_probe_state_t::Missing),
		  color_tag_(appear.show_color_tags ? item.color_tag : sm_item_color_t::SM_COLOR_NONE),
		  block_color_(appear.show_color_tags ? block_color : sm_item_color_t::SM_COLOR_NONE),
		  on_select_(std::move(on_select)),
		  on_double_click_(std::move(on_double_click)),
		  on_context_menu_(std::move(on_context_menu))
	{
		const bool compact_density = (appear.density == sm_dock_density_t::SM_DOCK_DENSITY_COMPACT);
		setObjectName("smPlaylistRow");
		setFrameShape(QFrame::StyledPanel);
		setToolTip(build_rich_row_tooltip(item, probe, is_queued_next_));
		apply_frame_style();

		auto *outer_col = new QVBoxLayout(this);
		outer_col->setContentsMargins(0, 0, 0, 0);
		outer_col->setSpacing(0);

		auto *main_row = new QHBoxLayout();
		const int left_pad = inside_block_ ? 10 : 6;
		main_row->setContentsMargins(left_pad, compact_density ? 3 : 5, 6, compact_density ? 3 : 5);
		main_row->setSpacing(compact_density ? 4 : 6);

		const int btn_sz = compact_density ? 24 : 26;

		if (appear.show_row_index) {
			idx_lbl_ = new QLabel(QString("%1").arg(row_number, 2, 10, QChar('0')), this);
			idx_lbl_->setFixedWidth(18);
			idx_lbl_->setAlignment(Qt::AlignCenter);
			main_row->addWidget(idx_lbl_);
		}

		// Optional 48x27 thumbnail: only visible when an actual thumbnail image is loaded (never an empty black box)
		if (want_thumbs_) {
			thumb_lbl_ = new QLabel(this);
			thumb_lbl_->setFixedSize(48, 27);
			thumb_lbl_->setAlignment(Qt::AlignCenter);
			thumb_lbl_->setStyleSheet(
				"border: 1px solid rgba(255, 255, 255, 0.10); border-radius: 3px; "
				"background-color: #14171d;");
			if (!probe.thumbnail.isNull()) {
				thumb_lbl_->setPixmap(QPixmap::fromImage(probe.thumbnail));
				thumb_loaded_ = true;
				thumb_lbl_->setVisible(true);
			} else {
				thumb_lbl_->setVisible(false);
			}
			main_row->addWidget(thumb_lbl_);
		}

		play_btn_ = new QPushButton(this);
		play_btn_->setFixedSize(btn_sz, btn_sz);
		play_btn_->setIconSize(QSize(13, 13));
		play_btn_->setFocusPolicy(Qt::NoFocus);
		play_btn_->setCursor(file_missing_ ? Qt::ArrowCursor : Qt::PointingHandCursor);
		play_btn_->setEnabled(!file_missing_);
		QObject::connect(play_btn_, &QPushButton::clicked, std::move(on_play));
		main_row->addWidget(play_btn_);

		if (appear.show_row_pgm_btn) {
			auto *pgm_btn =
				new QPushButton(QString::fromUtf8(obs_module_text("DockBtnPlayProgram")), this);
			pgm_btn->setFixedHeight(btn_sz);
			pgm_btn->setFocusPolicy(Qt::NoFocus);
			pgm_btn->setCursor(file_missing_ ? Qt::ArrowCursor : Qt::PointingHandCursor);
			pgm_btn->setEnabled(!file_missing_);
			pgm_btn->setToolTip(QString::fromUtf8(
				obs_module_text(file_missing_ ? "DockMissingFileBadge" : "DockBtnPlayProgramTooltip")));
			pgm_btn->setStyleSheet(
				"QPushButton { background-color: #c93b2b; color: #ffffff; font-weight: 700; "
				"font-size: 10px; padding: 0px 6px; min-width: 0px; border: none; border-radius: 4px; }"
				"QPushButton:hover { background-color: #e04837; }"
				"QPushButton:disabled { background-color: rgba(255, 255, 255, 0.05); color: #6e7787; }");
			QObject::connect(pgm_btn, &QPushButton::clicked, std::move(on_play_program));
			main_row->addWidget(pgm_btn);
		}

		auto *info_widget = new QWidget(this);
		info_widget->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
		info_widget->setMinimumWidth(0);
		info_widget->setStyleSheet("background: transparent;");
		auto *info_col = new QVBoxLayout(info_widget);
		info_col->setContentsMargins(0, 0, 0, 0);
		info_col->setSpacing(compact_density ? 1 : 2);

		auto *title_row = new QHBoxLayout();
		title_row->setContentsMargins(0, 0, 0, 0);
		title_row->setSpacing(4);

		if (show_played_state_) {
			played_chk_lbl_ = new QLabel(QString::fromUtf8("✓"), info_widget);
			played_chk_lbl_->setStyleSheet(
				"border: none; background: transparent; color: #48bb78; "
				"font-size: 11px; font-weight: 700;");
			played_chk_lbl_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
			title_row->addWidget(played_chk_lbl_);
		}

		title_label_ = new sm_elided_label_t(base_title_, info_widget);
		title_row->addWidget(title_label_, 1);

		occ_chip_ = make_tag_chip(QString("#%1").arg(occ_info.occurrence_index),
					  "rgba(159, 122, 234, 0.24)", "#d6bcfa", info_widget);
		occ_chip_->setVisible(occ_info.total_occurrences > 1);
		title_row->addWidget(occ_chip_);

		if (show_next_indicator_) {
			next_chip_ = make_tag_chip(QString::fromUtf8(obs_module_text("DockNextBadge")),
						   "rgba(56, 178, 172, 0.28)", "#81e6d9", info_widget);
			next_chip_->setVisible(false);
			title_row->addWidget(next_chip_);
		}

		if (show_row_duration_) {
			dur_lbl_ = new QLabel(info_widget);
			dur_lbl_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
			dur_lbl_->setStyleSheet(
				"border: none; background: transparent; color: #9aa3b2; font-size: 10px; "
				"font-family: \"Cascadia Mono\", \"Consolas\", monospace;");
			const int64_t eff_ms = sm_compute_item_effective_duration_ms(
				probe.duration_ms, item.trim_in_ms, item.trim_out_ms, item.speed_percent,
				item.item_type, item.still_duration_ms);
			if (item.item_type == sm_item_type_t::SM_ITEM_IMAGE && item.still_duration_ms <= 0) {
				dur_lbl_->setText(QString::fromUtf8("∞"));
				dur_lbl_->setVisible(true);
			} else if (eff_ms > 0) {
				dur_lbl_->setText(format_ms(eff_ms));
				dur_lbl_->setVisible(true);
			} else {
				dur_lbl_->setVisible(false);
			}
			title_row->addWidget(dur_lbl_);
		}

		info_col->addLayout(title_row);

		if (file_missing_) {
			auto *missing_label =
				new QLabel(QString::fromUtf8(obs_module_text("DockMissingFileBadge")), info_widget);
			missing_label->setStyleSheet(
				"border: none; background: transparent; color: #ff7b7b; "
				"font-size: 10px; font-weight: 700;");
			info_col->addWidget(missing_label);
		}

		const bool has_note_tag = (appear.show_color_tags && !item.note.empty());
		if (appear.show_row_metadata || has_note_tag) {
			auto *meta_row = new QHBoxLayout();
			meta_row->setContentsMargins(0, 0, 0, 0);
			meta_row->setSpacing(4);

			if (has_note_tag) {
				meta_row->addWidget(make_tag_chip(QString::fromUtf8(item.note.c_str()),
								  "rgba(255, 255, 255, 0.10)", "#d7dfec", info_widget));
			}

			if (appear.show_row_metadata) {
				QStringList base_tags;
				base_tags << QString::fromUtf8(sm_scale_mode_to_string(item.scale_mode));
				if (item.end_behavior == sm_end_behavior_t::SM_END_CLEAR_SCREEN)
					base_tags << "Clear";
				if (!item.target_scene_on_end.empty())
					base_tags << QString("→ %1").arg(
						format_target_scene_display(item.target_scene_on_end));

				auto *base_lbl = new sm_elided_label_t(base_tags.join(" · "), info_widget);
				base_lbl->setStyleSheet(
					"border: none; background: transparent; color: #8c96a8; font-size: 10px;");
				meta_row->addWidget(base_lbl, 1);

				if (item.item_type == sm_item_type_t::SM_ITEM_IMAGE) {
					meta_row->addWidget(
						make_tag_chip(QString::fromUtf8(obs_module_text("ItemImageChip")),
							      "rgba(72, 187, 120, 0.24)", "#9ae6b4", info_widget));
				} else {
					const int spd = sm_clamp_speed_percent(item.speed_percent);
					if (spd != 100) {
						meta_row->addWidget(make_tag_chip(
							QString("%1×").arg(QString::number(spd / 100.0, 'g', 3)),
							"rgba(237, 137, 54, 0.24)", "#fbd38d", info_widget));
					}
					if (item.trim_in_ms > 0 || item.trim_out_ms > 0)
						meta_row->addWidget(
							make_tag_chip("TRIM", "rgba(56, 178, 172, 0.22)", "#81e6d9",
								      info_widget));
				}
				if (item.crossfade_ms > 0) {
					const char *tr_tag = "FADE";
					switch (item.transition_type) {
					case sm_transition_type_t::SM_TRANSITION_DIP_TO_BLACK:
						tr_tag = "DIP";
						break;
					case sm_transition_type_t::SM_TRANSITION_SLIDE_LEFT:
						tr_tag = "SLIDE";
						break;
					case sm_transition_type_t::SM_TRANSITION_WIPE_LEFT:
						tr_tag = "WIPE";
						break;
					case sm_transition_type_t::SM_TRANSITION_CROSSFADE:
					default:
						tr_tag = "FADE";
						break;
					}
					meta_row->addWidget(make_tag_chip(QString::fromLatin1(tr_tag),
									  "rgba(229, 169, 60, 0.22)", "#f6cf71",
									  info_widget));
				}
				if (item.loop)
					meta_row->addWidget(
						make_tag_chip("LOOP", "rgba(66, 153, 225, 0.22)", "#90cdf4",
							      info_widget));
				if (item.use_custom_overlay)
					meta_row->addWidget(
						make_tag_chip("OVL", "rgba(159, 122, 234, 0.24)", "#d6bcfa",
							      info_widget));
				if (item.stop_stream_on_end)
					meta_row->addWidget(
						make_tag_chip("END LIVE", "rgba(229, 62, 62, 0.26)", "#feb2b2",
							      info_widget));
			} else {
				meta_row->addStretch(1);
			}

			info_col->addLayout(meta_row);
		}

		main_row->addWidget(info_widget, 1);

		if (file_missing_) {
			auto *reloc_btn = new QPushButton(QString::fromUtf8(obs_module_text("DockBtnRelocate")), this);
			reloc_btn->setFixedHeight(btn_sz - 2);
			reloc_btn->setFocusPolicy(Qt::NoFocus);
			reloc_btn->setCursor(Qt::PointingHandCursor);
			reloc_btn->setStyleSheet(
				"QPushButton { background-color: #9e2f2f; color: #fff; padding: 2px 6px; "
				"min-width: 0px; border: none; border-radius: 4px; font-size: 10px; font-weight: 600; }"
				"QPushButton:hover { background-color: #b83a3a; }");
			QObject::connect(reloc_btn, &QPushButton::clicked, std::move(on_relocate));
			main_row->addWidget(reloc_btn);
		}

		// Secondary row action buttons wrapped so hover-only mode frees title width on narrow docks
		actions_wrap_ = new QWidget(this);
		actions_wrap_->setStyleSheet("background: transparent;");
		auto *actions_row = new QHBoxLayout(actions_wrap_);
		actions_row->setContentsMargins(0, 0, 0, 0);
		actions_row->setSpacing(compact_density ? 2 : 3);

		const int icon_btn_sz = compact_density ? 22 : 24;
		if (on_cue_preview && !file_missing_) {
			auto *cue_btn = new QPushButton(actions_wrap_);
			cue_btn->setFixedSize(icon_btn_sz, icon_btn_sz);
			cue_btn->setFocusPolicy(Qt::NoFocus);
			cue_btn->setCursor(Qt::PointingHandCursor);
			cue_btn->setIcon(make_dock_icon(sm_dock_icon_t::Eye, QColor("#7dd3a0"), 16));
			cue_btn->setIconSize(QSize(13, 13));
			cue_btn->setStyleSheet(
				"QPushButton { background: transparent; border: 1px solid transparent; border-radius: 4px; "
				"padding: 0px; min-width: 0px; }"
				"QPushButton:hover { background-color: rgba(47, 158, 90, 0.28); "
				"border-color: rgba(72, 187, 120, 0.45); }");
			cue_btn->setToolTip(QString::fromUtf8(obs_module_text("DockCueBtnTooltip")));
			QObject::connect(cue_btn, &QPushButton::clicked, std::move(on_cue_preview));
			actions_row->addWidget(cue_btn);
		}

		if (on_rename) {
			auto *rename_btn = new QPushButton(actions_wrap_);
			rename_btn->setFixedSize(icon_btn_sz, icon_btn_sz);
			rename_btn->setFocusPolicy(Qt::NoFocus);
			rename_btn->setCursor(Qt::PointingHandCursor);
			rename_btn->setIcon(make_dock_icon(sm_dock_icon_t::Pencil, QColor("#9aa3b2"), 16));
			rename_btn->setIconSize(QSize(13, 13));
			rename_btn->setStyleSheet(
				"QPushButton { background: transparent; border: 1px solid transparent; border-radius: 4px; "
				"padding: 0px; min-width: 0px; }"
				"QPushButton:hover { background-color: rgba(255, 255, 255, 0.14); "
				"border-color: rgba(255, 255, 255, 0.20); }");
			rename_btn->setToolTip(QString::fromUtf8(obs_module_text("DockRowRenameTooltip")));
			QObject::connect(rename_btn, &QPushButton::clicked, std::move(on_rename));
			actions_row->addWidget(rename_btn);
		}

		auto *cfg_btn = new QPushButton(actions_wrap_);
		cfg_btn->setFixedSize(icon_btn_sz, icon_btn_sz);
		cfg_btn->setFocusPolicy(Qt::NoFocus);
		cfg_btn->setCursor(Qt::PointingHandCursor);
		cfg_btn->setIcon(make_dock_icon(sm_dock_icon_t::Gear, QColor("#9aa3b2"), 16));
		cfg_btn->setIconSize(QSize(13, 13));
		cfg_btn->setStyleSheet(
			"QPushButton { background: transparent; border: 1px solid transparent; border-radius: 4px; "
			"padding: 0px; min-width: 0px; }"
			"QPushButton:hover { background-color: rgba(255, 255, 255, 0.14); "
			"border-color: rgba(255, 255, 255, 0.20); }");
		cfg_btn->setToolTip(QString::fromUtf8(obs_module_text("DockBtnConfigure")));
		QObject::connect(cfg_btn, &QPushButton::clicked, std::move(on_edit));
		actions_row->addWidget(cfg_btn);

		auto *del_btn = new QPushButton(actions_wrap_);
		del_btn->setFixedSize(icon_btn_sz, icon_btn_sz);
		del_btn->setFocusPolicy(Qt::NoFocus);
		del_btn->setCursor(Qt::PointingHandCursor);
		del_btn->setIcon(make_dock_icon(sm_dock_icon_t::Close, QColor("#9aa3b2"), 16));
		del_btn->setIconSize(QSize(13, 13));
		del_btn->setStyleSheet(
			"QPushButton { background: transparent; border: 1px solid transparent; border-radius: 4px; "
			"padding: 0px; min-width: 0px; }"
			"QPushButton:hover { background-color: rgba(217, 67, 54, 0.30); "
			"border-color: rgba(239, 68, 68, 0.50); }");
		del_btn->setToolTip(QString::fromUtf8(obs_module_text("DockBtnRemove")));
		QObject::connect(del_btn, &QPushButton::clicked, std::move(on_remove));
		actions_row->addWidget(del_btn);

		main_row->addWidget(actions_wrap_);
		outer_col->addLayout(main_row);

		row_progress_bar_ = new QProgressBar(this);
		row_progress_bar_->setRange(0, 1000);
		row_progress_bar_->setValue(0);
		row_progress_bar_->setTextVisible(false);
		row_progress_bar_->setFixedHeight(2);
		row_progress_bar_->setStyleSheet(
			"QProgressBar { border: none; background-color: rgba(255, 255, 255, 0.08); }"
			"QProgressBar::chunk { background-color: #e5a93c; }");
		outer_col->addWidget(row_progress_bar_);

		update_actions_visibility();
		update_tally_visuals();
	}

	const std::string &item_id() const override { return item_id_; }
	bool is_header() const override { return false; }

	void apply_incremental_update(const sm_playlist_item_t &item, int row_number, sm_occurrence_info_t occ_info,
				      sm_row_tally_state_t tally_state, bool is_playing, bool is_next,
				      bool is_queued_next, bool is_selected, const sm_media_probe_result_t &probe)
	{
		if (idx_lbl_)
			idx_lbl_->setText(QString("%1").arg(row_number, 2, 10, QChar('0')));
		if (occ_chip_) {
			if (occ_info.total_occurrences > 1) {
				occ_chip_->setText(QString("#%1").arg(occ_info.occurrence_index));
				occ_chip_->setVisible(true);
			} else {
				occ_chip_->setVisible(false);
			}
		}

		if (thumb_lbl_ && !thumb_loaded_ && !probe.thumbnail.isNull()) {
			thumb_lbl_->setPixmap(QPixmap::fromImage(probe.thumbnail));
			thumb_loaded_ = true;
			thumb_lbl_->setVisible(true);
		}

		if (dur_lbl_) {
			const int64_t eff_ms = sm_compute_item_effective_duration_ms(
				probe.duration_ms, item.trim_in_ms, item.trim_out_ms, item.speed_percent,
				item.item_type, item.still_duration_ms);
			if (item.item_type == sm_item_type_t::SM_ITEM_IMAGE && item.still_duration_ms <= 0) {
				dur_lbl_->setText(QString::fromUtf8("∞"));
				dur_lbl_->setVisible(true);
			} else if (eff_ms > 0) {
				dur_lbl_->setText(format_ms(eff_ms));
				dur_lbl_->setVisible(true);
			} else {
				dur_lbl_->setVisible(false);
			}
		}

		const QString next_title = QString::fromUtf8(item.title.c_str());
		const bool next_playing = (tally_state != sm_row_tally_state_t::SM_ROW_TALLY_IDLE && is_playing);
		const bool visuals_changed =
			(base_title_ != next_title || item_played_ != item.played || tally_state_ != tally_state ||
			 is_playing_ != next_playing || is_next_ != is_next || is_queued_next_ != is_queued_next ||
			 is_selected_ != is_selected);

		base_title_ = next_title;
		item_played_ = item.played;
		tally_state_ = tally_state;
		is_playing_ = next_playing;
		is_next_ = is_next;
		is_queued_next_ = is_queued_next;
		is_selected_ = is_selected;

		setToolTip(build_rich_row_tooltip(item, probe, is_queued_next_));
		if (visuals_changed)
			update_tally_visuals();
	}

	void set_live_state(sm_row_tally_state_t tally_state, bool is_playing, bool is_next, int permille,
			    const QString &accent_color)
	{
		const bool next_playing = (tally_state != sm_row_tally_state_t::SM_ROW_TALLY_IDLE && is_playing);
		if (tally_state_ != tally_state || is_playing_ != next_playing || is_next_ != is_next) {
			tally_state_ = tally_state;
			is_playing_ = next_playing;
			is_next_ = is_next;
			update_tally_visuals();
		}
		if (tally_state_ != sm_row_tally_state_t::SM_ROW_TALLY_IDLE)
			set_progress_permille(permille, accent_color);
	}

	void set_selected(bool selected) override
	{
		if (is_selected_ == selected)
			return;
		is_selected_ = selected;
		apply_frame_style();
	}

	void set_drop_highlight(bool highlight) override
	{
		if (drop_highlight_ == highlight)
			return;
		drop_highlight_ = highlight;
		apply_frame_style();
	}

	void set_progress_permille(int permille, const QString &accent_color)
	{
		if (!row_progress_bar_)
			return;
		row_progress_bar_->setValue(std::clamp(permille, 0, 1000));
		if (last_progress_color_ != accent_color) {
			last_progress_color_ = accent_color;
			row_progress_bar_->setStyleSheet(
				QString("QProgressBar { border: none; background-color: rgba(255, 255, 255, 0.08); }"
					"QProgressBar::chunk { background-color: %1; }")
					.arg(accent_color));
		}
	}

protected:
	void enterEvent(QEnterEvent *event) override
	{
		hovered_ = true;
		update_actions_visibility();
		QFrame::enterEvent(event);
	}

	void leaveEvent(QEvent *event) override
	{
		hovered_ = false;
		update_actions_visibility();
		QFrame::leaveEvent(event);
	}

	void mousePressEvent(QMouseEvent *event) override
	{
		if (event && event->button() == Qt::LeftButton) {
			drag_start_pos_ = event->pos();
			drag_armed_ = true;
			if (on_select_)
				on_select_(event->modifiers());
		}
		QFrame::mousePressEvent(event);
	}

	void mouseMoveEvent(QMouseEvent *event) override
	{
		if (drag_armed_ && event && (event->buttons() & Qt::LeftButton) && !item_id_.empty()) {
			if ((event->pos() - drag_start_pos_).manhattanLength() >= QApplication::startDragDistance()) {
				drag_armed_ = false;
				auto *drag = new QDrag(this);
				auto *mime = new QMimeData();
				mime->setData(SM_MIME_ITEM_ID, QByteArray::fromStdString(item_id_));
				drag->setMimeData(mime);
				drag->exec(Qt::MoveAction);
				return;
			}
		}
		QFrame::mouseMoveEvent(event);
	}

	void mouseReleaseEvent(QMouseEvent *event) override
	{
		drag_armed_ = false;
		QFrame::mouseReleaseEvent(event);
	}

	void mouseDoubleClickEvent(QMouseEvent *event) override
	{
		drag_armed_ = false;
		if (event && event->button() == Qt::LeftButton && on_double_click_) {
			on_double_click_();
			event->accept();
			return;
		}
		QFrame::mouseDoubleClickEvent(event);
	}

	void contextMenuEvent(QContextMenuEvent *event) override
	{
		drag_armed_ = false;
		if (event && on_context_menu_) {
			on_context_menu_(event->globalPos());
			event->accept();
			return;
		}
		QFrame::contextMenuEvent(event);
	}

private:
	void update_actions_visibility()
	{
		if (actions_wrap_)
			actions_wrap_->setVisible(!show_actions_on_hover_ || hovered_ || file_missing_);
	}

	void update_tally_visuals()
	{
		const bool is_live = (tally_state_ != sm_row_tally_state_t::SM_ROW_TALLY_IDLE);
		const bool is_pgm = (tally_state_ == sm_row_tally_state_t::SM_ROW_TALLY_PROGRAM);
		const bool show_played = (show_played_state_ && item_played_ && !is_live);

		if (idx_lbl_) {
			QString color = "#6e7787";
			int weight = 600;
			if (is_pgm) {
				color = "#ff7b7b";
				weight = 700;
			} else if (is_live) {
				color = is_playing_ ? "#e5a93c" : "#48bb78";
				weight = 700;
			} else if (is_next_ && show_next_indicator_) {
				color = "#81e6d9";
				weight = 700;
			}
			idx_lbl_->setStyleSheet(
				QString("border: none; background: transparent; "
					"font-family: \"Cascadia Mono\", \"Consolas\", monospace; "
					"font-size: 10px; font-weight: %1; color: %2;")
					.arg(weight)
					.arg(color));
		}

		if (played_chk_lbl_)
			played_chk_lbl_->setVisible(show_played);

		if (next_chip_)
			next_chip_->setVisible(show_next_indicator_ && is_next_ && !is_live);

		if (title_label_) {
			if (is_pgm) {
				const QString prefix = QString::fromUtf8(obs_module_text("DockOnAirPrefix"));
				title_label_->setText(QString("%1 · %2").arg(prefix, base_title_));
				title_label_->setStyleSheet(
					"border: none; background: transparent; font-weight: 700; color: #f7fafc;");
			} else if (is_live) {
				const QString prefix = QString::fromUtf8(obs_module_text("DockTallyPreview"));
				title_label_->setText(QString("%1 · %2").arg(prefix, base_title_));
				title_label_->setStyleSheet(
					"border: none; background: transparent; font-weight: 700; color: #f7fafc;");
			} else if (show_played) {
				title_label_->setText(base_title_);
				title_label_->setStyleSheet(
					"border: none; background: transparent; font-weight: 500; color: #8c96a8;");
			} else {
				title_label_->setText(base_title_);
				title_label_->setStyleSheet(
					"border: none; background: transparent; font-weight: 600;");
			}
		}

		if (row_progress_bar_)
			row_progress_bar_->setVisible(is_live);

		update_play_button_visual();
		apply_frame_style();
	}

	void update_play_button_visual()
	{
		if (!play_btn_)
			return;
		if (file_missing_) {
			play_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Play, QColor("#6e7787"), 16));
			play_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockMissingFileBadge")));
			play_btn_->setStyleSheet(
				"QPushButton { background-color: rgba(255, 255, 255, 0.04); "
				"border: 1px solid rgba(255, 255, 255, 0.06); border-radius: 4px; "
				"padding: 0px; min-width: 0px; }");
		} else if (tally_state_ == sm_row_tally_state_t::SM_ROW_TALLY_PROGRAM) {
			play_btn_->setIcon(make_dock_icon(
				is_playing_ ? sm_dock_icon_t::Pause : sm_dock_icon_t::Play, QColor("#ffffff"), 16));
			play_btn_->setToolTip(QString::fromUtf8(
				obs_module_text(is_playing_ ? "DockBtnPause" : "DockBtnPlay")));
			play_btn_->setStyleSheet(
				"QPushButton { background-color: #c93b2b; border: none; border-radius: 4px; "
				"padding: 0px; min-width: 0px; }"
				"QPushButton:hover { background-color: #e04837; }");
		} else if (tally_state_ == sm_row_tally_state_t::SM_ROW_TALLY_PREVIEW) {
			if (is_playing_) {
				play_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Pause, QColor("#111111"), 16));
				play_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnPause")));
				play_btn_->setStyleSheet(
					"QPushButton { background-color: #e5a93c; border: none; border-radius: 4px; "
					"padding: 0px; min-width: 0px; }"
					"QPushButton:hover { background-color: #f0b84f; }");
			} else {
				play_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Play, QColor("#ffffff"), 16));
				play_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnPlay")));
				play_btn_->setStyleSheet(
					"QPushButton { background-color: #2f9e5a; border: none; border-radius: 4px; "
					"padding: 0px; min-width: 0px; }"
					"QPushButton:hover { background-color: #38b569; }");
			}
		} else {
			play_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Play, QColor("#d9dfe9"), 16));
			play_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnPlay")));
			play_btn_->setStyleSheet(
				"QPushButton { background-color: rgba(255, 255, 255, 0.05); "
				"border: 1px solid rgba(255, 255, 255, 0.08); border-radius: 4px; "
				"padding: 0px; min-width: 0px; }"
				"QPushButton:hover { background-color: rgba(255, 255, 255, 0.14); }");
		}
	}

	void apply_frame_style()
	{
		const char *tag_hex = sm_item_color_hex(color_tag_);
		const bool has_color = (tag_hex && tag_hex[0] != '\0');
		const char *blk_hex = sm_item_color_hex(block_color_);
		const bool has_blk_color = (inside_block_ && blk_hex && blk_hex[0] != '\0');
		const QString blk_margin = inside_block_ ? QString("margin-left: 6px; ") : QString();

		if (drop_highlight_) {
			setStyleSheet(
				QString("QFrame#smPlaylistRow { %1border: 1px solid #4299e1; border-top: 2px solid #63b3ed; "
					"border-radius: 5px; background-color: rgba(66, 153, 225, 0.16); }")
					.arg(blk_margin));
		} else if (tally_state_ == sm_row_tally_state_t::SM_ROW_TALLY_PROGRAM) {
			const QString border_col = is_selected_ ? "#ff8a8a" : "rgba(217, 67, 54, 0.78)";
			setStyleSheet(
				QString("QFrame#smPlaylistRow { %2border: 1px solid %1; border-left: 3px solid #d94336; "
					"border-radius: 5px; background-color: rgba(217, 67, 54, 0.14); }"
					"QFrame#smPlaylistRow:hover { background-color: rgba(217, 67, 54, 0.20); }")
					.arg(border_col, blk_margin));
		} else if (tally_state_ == sm_row_tally_state_t::SM_ROW_TALLY_PREVIEW) {
			if (is_playing_) {
				const QString border_col = is_selected_ ? "#f6d38b" : "rgba(229, 169, 60, 0.70)";
				setStyleSheet(
					QString("QFrame#smPlaylistRow { %2border: 1px solid %1; border-left: 3px solid #e5a93c; "
						"border-radius: 5px; background-color: rgba(229, 169, 60, 0.11); }"
						"QFrame#smPlaylistRow:hover { background-color: rgba(229, 169, 60, 0.16); }")
						.arg(border_col, blk_margin));
			} else {
				const QString border_col = is_selected_ ? "#7dd3a0" : "rgba(47, 158, 90, 0.70)";
				setStyleSheet(
					QString("QFrame#smPlaylistRow { %2border: 1px solid %1; border-left: 3px solid #2f9e5a; "
						"border-radius: 5px; background-color: rgba(47, 158, 90, 0.11); }"
						"QFrame#smPlaylistRow:hover { background-color: rgba(47, 158, 90, 0.16); }")
						.arg(border_col, blk_margin));
			}
		} else if (file_missing_) {
			setStyleSheet(
				QString("QFrame#smPlaylistRow { %1border: 1px solid #b54545; border-left: 3px solid #d9534f; "
					"border-radius: 5px; background-color: rgba(217, 83, 79, 0.10); }")
					.arg(blk_margin));
		} else if (is_selected_) {
			const QString left = has_color ? QString("border-left: 3px solid %1; ").arg(tag_hex)
						       : QString("border-left: 3px solid #5b8def; ");
			setStyleSheet(QString("QFrame#smPlaylistRow { %2border: 1px solid #5b8def; %1"
					      "border-radius: 5px; background-color: rgba(91, 141, 239, 0.14); }")
					      .arg(left, blk_margin));
		} else if (has_color) {
			setStyleSheet(
				QString("QFrame#smPlaylistRow { %2border: 1px solid rgba(255, 255, 255, 0.08); "
					"border-left: 3px solid %1; border-radius: 5px; "
					"background-color: rgba(255, 255, 255, 0.025); }"
					"QFrame#smPlaylistRow:hover { border: 1px solid rgba(255, 255, 255, 0.18); "
					"border-left: 3px solid %1; background-color: rgba(255, 255, 255, 0.055); }")
					.arg(tag_hex, blk_margin));
		} else if (has_blk_color) {
			setStyleSheet(
				QString("QFrame#smPlaylistRow { %2border: 1px solid rgba(255, 255, 255, 0.07); "
					"border-left: 2px solid %1; border-radius: 5px; "
					"background-color: rgba(255, 255, 255, 0.022); }"
					"QFrame#smPlaylistRow:hover { border: 1px solid rgba(255, 255, 255, 0.16); "
					"border-left: 2px solid %1; background-color: rgba(255, 255, 255, 0.055); }")
					.arg(blk_hex, blk_margin));
		} else {
			setStyleSheet(
				QString("QFrame#smPlaylistRow { %1border: 1px solid rgba(255, 255, 255, 0.07); "
					"border-radius: 5px; background-color: rgba(255, 255, 255, 0.025); }"
					"QFrame#smPlaylistRow:hover { border: 1px solid rgba(255, 255, 255, 0.16); "
					"background-color: rgba(255, 255, 255, 0.055); }")
					.arg(blk_margin));
		}
	}

	std::string item_id_;
	QString base_title_;
	bool item_played_ = false;
	bool show_played_state_ = false;
	bool show_actions_on_hover_ = true;
	bool show_next_indicator_ = true;
	bool show_row_duration_ = true;
	bool inside_block_ = false;
	bool want_thumbs_ = false;
	sm_row_tally_state_t tally_state_ = sm_row_tally_state_t::SM_ROW_TALLY_IDLE;
	bool is_playing_ = false;
	bool is_next_ = false;
	bool is_queued_next_ = false;
	bool is_selected_ = false;
	bool drop_highlight_ = false;
	bool file_missing_ = false;
	bool hovered_ = false;
	bool thumb_loaded_ = false;
	bool drag_armed_ = false;
	sm_item_color_t color_tag_ = sm_item_color_t::SM_COLOR_NONE;
	sm_item_color_t block_color_ = sm_item_color_t::SM_COLOR_NONE;
	QLabel *idx_lbl_ = nullptr;
	QLabel *thumb_lbl_ = nullptr;
	QLabel *played_chk_lbl_ = nullptr;
	sm_elided_label_t *title_label_ = nullptr;
	QLabel *occ_chip_ = nullptr;
	QLabel *next_chip_ = nullptr;
	QLabel *dur_lbl_ = nullptr;
	QPushButton *play_btn_ = nullptr;
	QWidget *actions_wrap_ = nullptr;
	QProgressBar *row_progress_bar_ = nullptr;
	QString last_progress_color_;
	QPoint drag_start_pos_;
	std::function<void(Qt::KeyboardModifiers)> on_select_;
	std::function<void()> on_double_click_;
	std::function<void(const QPoint &)> on_context_menu_;
};

class sm_header_row_widget_t : public sm_rundown_entry_widget_t {
public:
	sm_header_row_widget_t(const sm_playlist_item_t &item, int64_t block_duration_ms, int block_item_count,
			       int block_active_pos, bool is_selected, bool is_active_block, bool has_playable_items,
			       const sm_dock_appearance_t &appear, std::function<void()> on_toggle_collapse,
			       std::function<void()> on_play_block, std::function<void()> on_play_block_program,
			       std::function<void()> on_add_to_block, std::function<void()> on_edit,
			       std::function<void()> on_remove, std::function<void(const QPoint &)> on_context_menu,
			       QWidget *parent = nullptr)
		: sm_rundown_entry_widget_t(parent),
		  item_id_(item.id),
		  collapsed_(item.header_collapsed),
		  is_selected_(is_selected),
		  is_active_block_(is_active_block),
		  color_tag_(appear.show_color_tags ? item.color_tag : sm_item_color_t::SM_COLOR_NONE),
		  on_toggle_collapse_(std::move(on_toggle_collapse)),
		  on_context_menu_(std::move(on_context_menu))
	{
		const bool compact = (appear.density == sm_dock_density_t::SM_DOCK_DENSITY_COMPACT);
		setObjectName("smHeaderRow");
		setFrameShape(QFrame::StyledPanel);
		setCursor(Qt::PointingHandCursor);
		setToolTip(QString::fromUtf8(item.title.c_str()));
		apply_frame_style();

		auto *row = new QHBoxLayout(this);
		row->setContentsMargins(6, compact ? 3 : 4, 5, compact ? 3 : 4);
		row->setSpacing(4);

		chevron_lbl_ = new QLabel(collapsed_ ? QString::fromUtf8("▸") : QString::fromUtf8("▾"), this);
		chevron_lbl_->setFixedWidth(12);
		chevron_lbl_->setAlignment(Qt::AlignCenter);
		chevron_lbl_->setStyleSheet(
			"border: none; background: transparent; color: #9aa3b2; font-size: 11px; font-weight: 700;");
		row->addWidget(chevron_lbl_);

		play_btn_ = new QPushButton(this);
		play_btn_->setFixedSize(20, 20);
		play_btn_->setFocusPolicy(Qt::NoFocus);
		play_btn_->setCursor(has_playable_items ? Qt::PointingHandCursor : Qt::ArrowCursor);
		play_btn_->setEnabled(has_playable_items);
		play_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Play, QColor("#e8ecf3"), 14));
		play_btn_->setIconSize(QSize(11, 11));
		play_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBlockPlayTooltip")));
		play_btn_->setStyleSheet(
			"QPushButton { background-color: rgba(255, 255, 255, 0.08); border: none; border-radius: 3px; "
			"padding: 0px; min-width: 0px; }"
			"QPushButton:hover { background-color: rgba(47, 158, 90, 0.55); }"
			"QPushButton:disabled { background-color: rgba(255, 255, 255, 0.03); }");
		QObject::connect(play_btn_, &QPushButton::clicked, std::move(on_play_block));
		row->addWidget(play_btn_);

		if (appear.show_row_pgm_btn) {
			pgm_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("DockBtnPlayProgram")), this);
			pgm_btn_->setFixedHeight(20);
			pgm_btn_->setFocusPolicy(Qt::NoFocus);
			pgm_btn_->setCursor(has_playable_items ? Qt::PointingHandCursor : Qt::ArrowCursor);
			pgm_btn_->setEnabled(has_playable_items);
			pgm_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBlockPgmTooltip")));
			pgm_btn_->setStyleSheet(
				"QPushButton { background-color: #c93b2b; color: #ffffff; font-weight: 700; "
				"font-size: 9px; padding: 0px 5px; min-width: 0px; border: none; border-radius: 3px; }"
				"QPushButton:hover { background-color: #e04837; }"
				"QPushButton:disabled { background-color: rgba(255, 255, 255, 0.05); color: #6e7787; }");
			QObject::connect(pgm_btn_, &QPushButton::clicked, std::move(on_play_block_program));
			row->addWidget(pgm_btn_);
		}

		title_lbl_ = new sm_elided_label_t(QString::fromUtf8(item.title.c_str()).toUpper(), this);
		title_lbl_->setStyleSheet(
			"border: none; background: transparent; color: #cbd5e1; "
			"font-size: 10px; font-weight: 700; letter-spacing: 0.4px;");
		row->addWidget(title_lbl_, 1);

		end_badge_lbl_ = make_tag_chip(QString(), "rgba(229, 169, 60, 0.22)", "#f6cf71", this);
		update_end_badge(item);
		row->addWidget(end_badge_lbl_);

		dur_lbl_ = new QLabel(this);
		dur_lbl_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
		update_duration_label(block_duration_ms, block_item_count, block_active_pos, is_active_block);
		row->addWidget(dur_lbl_);

		actions_wrap_ = new QWidget(this);
		actions_wrap_->setStyleSheet("background: transparent;");
		auto *act_row = new QHBoxLayout(actions_wrap_);
		act_row->setContentsMargins(0, 0, 0, 0);
		act_row->setSpacing(2);

		if (on_add_to_block) {
			auto *add_btn = new QPushButton(actions_wrap_);
			add_btn->setFixedSize(20, 20);
			add_btn->setFocusPolicy(Qt::NoFocus);
			add_btn->setCursor(Qt::PointingHandCursor);
			add_btn->setIcon(make_dock_icon(sm_dock_icon_t::Plus, QColor("#93c5fd"), 14));
			add_btn->setIconSize(QSize(11, 11));
			add_btn->setStyleSheet(
				"QPushButton { background: transparent; border: none; border-radius: 3px; "
				"padding: 0px; min-width: 0px; }"
				"QPushButton:hover { background-color: rgba(59, 130, 246, 0.32); }");
			add_btn->setToolTip(QString::fromUtf8(obs_module_text("DockBlockAddTooltip")));
			QObject::connect(add_btn, &QPushButton::clicked, std::move(on_add_to_block));
			act_row->addWidget(add_btn);
		}

		auto *edit_btn = new QPushButton(actions_wrap_);
		edit_btn->setFixedSize(20, 20);
		edit_btn->setFocusPolicy(Qt::NoFocus);
		edit_btn->setIcon(make_dock_icon(sm_dock_icon_t::Gear, QColor("#9aa3b2"), 14));
		edit_btn->setIconSize(QSize(11, 11));
		edit_btn->setStyleSheet(
			"QPushButton { background: transparent; border: none; border-radius: 3px; "
			"padding: 0px; min-width: 0px; }"
			"QPushButton:hover { background-color: rgba(255, 255, 255, 0.14); }");
		edit_btn->setToolTip(QString::fromUtf8(obs_module_text("DockBlockConfigTooltip")));
		QObject::connect(edit_btn, &QPushButton::clicked, std::move(on_edit));
		act_row->addWidget(edit_btn);

		auto *del_btn = new QPushButton(actions_wrap_);
		del_btn->setFixedSize(20, 20);
		del_btn->setFocusPolicy(Qt::NoFocus);
		del_btn->setIcon(make_dock_icon(sm_dock_icon_t::Close, QColor("#9aa3b2"), 14));
		del_btn->setIconSize(QSize(11, 11));
		del_btn->setStyleSheet(
			"QPushButton { background: transparent; border: none; border-radius: 3px; "
			"padding: 0px; min-width: 0px; }"
			"QPushButton:hover { background-color: rgba(217, 67, 54, 0.30); }");
		del_btn->setToolTip(QString::fromUtf8(obs_module_text("DockBlockRemoveAction")));
		QObject::connect(del_btn, &QPushButton::clicked, std::move(on_remove));
		act_row->addWidget(del_btn);

		actions_wrap_->setVisible(false);
		row->addWidget(actions_wrap_);
	}

	const std::string &item_id() const override { return item_id_; }
	bool is_header() const override { return true; }

	void apply_incremental_update(const sm_playlist_item_t &item, int64_t block_duration_ms, int block_item_count,
				      int block_active_pos, bool is_selected, bool is_active_block,
				      bool has_playable_items)
	{
		collapsed_ = item.header_collapsed;
		if (chevron_lbl_)
			chevron_lbl_->setText(collapsed_ ? QString::fromUtf8("▸") : QString::fromUtf8("▾"));
		if (title_lbl_)
			title_lbl_->setText(QString::fromUtf8(item.title.c_str()).toUpper());
		if (play_btn_) {
			play_btn_->setEnabled(has_playable_items);
			play_btn_->setCursor(has_playable_items ? Qt::PointingHandCursor : Qt::ArrowCursor);
		}
		if (pgm_btn_) {
			pgm_btn_->setEnabled(has_playable_items);
			pgm_btn_->setCursor(has_playable_items ? Qt::PointingHandCursor : Qt::ArrowCursor);
		}
		update_end_badge(item);
		setToolTip(QString::fromUtf8(item.title.c_str()));
		update_duration_label(block_duration_ms, block_item_count, block_active_pos, is_active_block);
		const bool style_dirty = (is_selected_ != is_selected || is_active_block_ != is_active_block);
		is_selected_ = is_selected;
		is_active_block_ = is_active_block;
		if (style_dirty)
			apply_frame_style();
	}

	void set_selected(bool selected) override
	{
		if (is_selected_ == selected)
			return;
		is_selected_ = selected;
		apply_frame_style();
	}

	void set_drop_highlight(bool highlight) override
	{
		if (drop_highlight_ == highlight)
			return;
		drop_highlight_ = highlight;
		apply_frame_style();
	}

protected:
	void enterEvent(QEnterEvent *event) override
	{
		if (actions_wrap_)
			actions_wrap_->setVisible(true);
		QFrame::enterEvent(event);
	}

	void leaveEvent(QEvent *event) override
	{
		if (actions_wrap_)
			actions_wrap_->setVisible(false);
		QFrame::leaveEvent(event);
	}

	void mousePressEvent(QMouseEvent *event) override
	{
		if (event && event->button() == Qt::LeftButton) {
			drag_start_pos_ = event->pos();
			drag_armed_ = true;
			did_drag_ = false;
		}
		QFrame::mousePressEvent(event);
	}

	void mouseMoveEvent(QMouseEvent *event) override
	{
		if (drag_armed_ && event && (event->buttons() & Qt::LeftButton) && !item_id_.empty()) {
			if ((event->pos() - drag_start_pos_).manhattanLength() >= QApplication::startDragDistance()) {
				drag_armed_ = false;
				did_drag_ = true;
				auto *drag = new QDrag(this);
				auto *mime = new QMimeData();
				mime->setData(SM_MIME_ITEM_ID, QByteArray::fromStdString(item_id_));
				drag->setMimeData(mime);
				drag->exec(Qt::MoveAction);
				return;
			}
		}
		QFrame::mouseMoveEvent(event);
	}

	void mouseReleaseEvent(QMouseEvent *event) override
	{
		const bool click = (drag_armed_ && !did_drag_ && event && event->button() == Qt::LeftButton);
		drag_armed_ = false;
		did_drag_ = false;
		if (click && on_toggle_collapse_) {
			on_toggle_collapse_();
			event->accept();
			return;
		}
		QFrame::mouseReleaseEvent(event);
	}

	void contextMenuEvent(QContextMenuEvent *event) override
	{
		drag_armed_ = false;
		if (event && on_context_menu_) {
			on_context_menu_(event->globalPos());
			event->accept();
			return;
		}
		QFrame::contextMenuEvent(event);
	}

private:
	void update_end_badge(const sm_playlist_item_t &item)
	{
		if (!end_badge_lbl_)
			return;
		const QString badge = format_block_end_badge(item);
		end_badge_lbl_->setText(badge);
		end_badge_lbl_->setVisible(!badge.isEmpty());
	}

	void update_duration_label(int64_t block_duration_ms, int block_item_count, int block_active_pos,
				   bool is_active_block)
	{
		if (!dur_lbl_)
			return;
		QString count_str;
		if (block_item_count > 0 && is_active_block && block_active_pos > 0)
			count_str = QString("%1/%2").arg(block_active_pos).arg(block_item_count);
		else if (block_item_count > 0)
			count_str = QString::number(block_item_count);

		QString label_text;
		if (!count_str.isEmpty() && block_duration_ms > 0)
			label_text = QString::fromUtf8("%1 · %2").arg(count_str, format_ms(block_duration_ms));
		else if (block_duration_ms > 0)
			label_text = format_ms(block_duration_ms);
		else
			label_text = count_str;

		if (!label_text.isEmpty()) {
			const QString col = (is_active_block && block_active_pos > 0) ? "#f6cf71" : "#8c96a8";
			dur_lbl_->setStyleSheet(
				QString("border: none; background: transparent; color: %1; font-size: 10px; "
					"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
					.arg(col));
			dur_lbl_->setText(label_text);
			dur_lbl_->setVisible(true);
		} else {
			dur_lbl_->setVisible(false);
		}
	}

	void apply_frame_style()
	{
		const char *tag_hex = sm_item_color_hex(color_tag_);
		const bool has_color = (tag_hex && tag_hex[0] != '\0');
		if (drop_highlight_) {
			setStyleSheet(
				"QFrame#smHeaderRow { border: 1px solid #4299e1; border-top: 2px solid #63b3ed; "
				"border-radius: 4px; background-color: rgba(66, 153, 225, 0.20); }");
		} else if (is_active_block_) {
			const QString left_col = has_color ? QString::fromLatin1(tag_hex) : QString("#e5a93c");
			setStyleSheet(
				QString("QFrame#smHeaderRow { border: 1px solid rgba(229, 169, 60, 0.75); "
					"border-left: 3px solid %1; border-radius: 4px; "
					"background-color: rgba(229, 169, 60, 0.14); }"
					"QFrame#smHeaderRow:hover { background-color: rgba(229, 169, 60, 0.20); }")
					.arg(left_col));
		} else if (has_color) {
			setStyleSheet(QString("QFrame#smHeaderRow { border: 1px solid rgba(255, 255, 255, 0.10); "
					      "border-left: 3px solid %1; border-radius: 4px; "
					      "background-color: rgba(255, 255, 255, 0.06); }"
					      "QFrame#smHeaderRow:hover { background-color: rgba(255, 255, 255, 0.10); }")
					      .arg(tag_hex));
		} else {
			setStyleSheet(
				"QFrame#smHeaderRow { border: 1px solid rgba(255, 255, 255, 0.10); "
				"border-radius: 4px; background-color: rgba(255, 255, 255, 0.06); }"
				"QFrame#smHeaderRow:hover { background-color: rgba(255, 255, 255, 0.10); }");
		}
	}

	std::string item_id_;
	bool collapsed_ = false;
	bool is_selected_ = false;
	bool is_active_block_ = false;
	bool drop_highlight_ = false;
	bool drag_armed_ = false;
	bool did_drag_ = false;
	sm_item_color_t color_tag_ = sm_item_color_t::SM_COLOR_NONE;
	QLabel *chevron_lbl_ = nullptr;
	QPushButton *play_btn_ = nullptr;
	QPushButton *pgm_btn_ = nullptr;
	sm_elided_label_t *title_lbl_ = nullptr;
	QLabel *end_badge_lbl_ = nullptr;
	QLabel *dur_lbl_ = nullptr;
	QWidget *actions_wrap_ = nullptr;
	QPoint drag_start_pos_;
	std::function<void()> on_toggle_collapse_;
	std::function<void(const QPoint &)> on_context_menu_;
};

void show_silent_notice(QWidget *parent, const QString &title, const QString &message)
{
	QDialog dlg(parent);
	dlg.setWindowTitle(title);
	dlg.setMinimumWidth(340);

	auto *root = new QVBoxLayout(&dlg);
	root->setSpacing(12);

	auto *lbl = new QLabel(message, &dlg);
	lbl->setWordWrap(true);
	root->addWidget(lbl);

	auto *btn_row = new QHBoxLayout();
	btn_row->addStretch(1);
	auto *ok_btn = new QPushButton(QString::fromUtf8(obs_module_text("DockNoticeOkBtn")), &dlg);
	ok_btn->setDefault(true);
	ok_btn->setAutoDefault(true);
	QObject::connect(ok_btn, &QPushButton::clicked, &dlg, &QDialog::accept);
	btn_row->addWidget(ok_btn);
	root->addLayout(btn_row);

	ok_btn->setFocus();
	dlg.exec();
}

void show_duplicate_videos_notice(QWidget *parent, const sm_add_videos_result_t &res)
{
	if (res.duplicate_count <= 0)
		return;
	const QString title = QString::fromUtf8(obs_module_text("DockDuplicateTitle"));
	QString msg;
	if (res.added_count == 0) {
		msg = QString::fromUtf8(obs_module_text("DockDuplicateAllSkipped"));
	} else {
		msg = QString::fromUtf8(obs_module_text("DockDuplicateSomeSkipped"))
			      .arg(res.added_count)
			      .arg(res.duplicate_count);
	}
	show_silent_notice(parent, title, msg);
}

class sm_preview_event_filter_t : public QObject {
public:
	explicit sm_preview_event_filter_t(QObject *parent = nullptr) : QObject(parent) {}

	void install_on_preview_tree(QMainWindow *main_win)
	{
		if (!main_win)
			return;
		watched_widgets_.clear();
		main_win->installEventFilter(this);

		const QList<QWidget *> widgets = main_win->findChildren<QWidget *>();
		for (QWidget *w : widgets) {
			if (!w)
				continue;
			const char *cls = w->metaObject() ? w->metaObject()->className() : "";
			const QString obj = w->objectName();
			if (sm_drop_is_preview_widget_descriptor(cls ? cls : "", obj.toUtf8().constData())) {
				w->installEventFilter(this);
				watched_widgets_.push_back(w);
			}
		}
	}

	bool has_preview_targets() const { return !watched_widgets_.empty(); }

protected:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		if (!event)
			return false;

		if (event->type() == QEvent::ChildAdded) {
			auto *child_evt = static_cast<QChildEvent *>(event);
			if (auto *w = qobject_cast<QWidget *>(child_evt->child())) {
				const char *cls = w->metaObject() ? w->metaObject()->className() : "";
				const QString obj = w->objectName();
				if (sm_drop_is_preview_widget_descriptor(cls ? cls : "", obj.toUtf8().constData())) {
					w->installEventFilter(this);
					watched_widgets_.push_back(w);
				}
			}
			return false;
		}

		auto *watched_widget = qobject_cast<QWidget *>(watched);
		if (!watched_widget)
			return false;

		const char *cls = watched_widget->metaObject() ? watched_widget->metaObject()->className() : "";
		const std::string cls_str = cls ? cls : "";
		const std::string obj_str = watched_widget->objectName().toUtf8().constData();
		if (!sm_drop_is_preview_widget_descriptor(cls_str, obj_str))
			return false;

		if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove) {
			auto *drag_evt = static_cast<QDragMoveEvent *>(event);
			const auto videos = sm_drop_filter_compatible_videos(extract_local_paths(drag_evt->mimeData()));
			const sm_global_config_t cfg = sm_global_config_get();
			const sm_drop_action_t action =
				sm_drop_decide_action(cfg.drop_mode, cfg.prefer_stream_media, !videos.empty());
			if (action != sm_drop_action_t::SM_DROP_ACTION_PASS_THROUGH) {
				drag_evt->acceptProposedAction();
				return true;
			}
			return false;
		}

		if (event->type() == QEvent::Drop) {
			auto *drop_evt = static_cast<QDropEvent *>(event);
			const auto videos = sm_drop_filter_compatible_videos(extract_local_paths(drop_evt->mimeData()));
			const sm_global_config_t cfg = sm_global_config_get();
			const sm_drop_action_t action =
				sm_drop_decide_action(cfg.drop_mode, cfg.prefer_stream_media, !videos.empty());

			if (action == sm_drop_action_t::SM_DROP_ACTION_PASS_THROUGH)
				return false;

			drop_evt->acceptProposedAction();

			const bool play_now =
				(cfg.preview_drop_action == sm_preview_drop_action_t::SM_PREVIEW_DROP_ADD_AND_PLAY);

			if (action == sm_drop_action_t::SM_DROP_ACTION_CREATE_STREAM_MEDIA) {
				const sm_add_videos_result_t res = sm_active_scene_add_videos_ex(videos, play_now);
				if (res.duplicate_count > 0) {
					QTimer::singleShot(0, [res]() {
						QWidget *parent = static_cast<QWidget *>(obs_frontend_get_main_window());
						show_duplicate_videos_notice(parent, res);
					});
				}
				return true;
			}

			if (action == sm_drop_action_t::SM_DROP_ACTION_ASK_USER) {
				QTimer::singleShot(0, [videos, play_now]() {
					QWidget *parent = static_cast<QWidget *>(obs_frontend_get_main_window());
					QMessageBox box(parent);
					box.setWindowTitle(
						QString::fromUtf8(obs_module_text("DockAskDialogTitle")));
					box.setText(QString::fromUtf8(obs_module_text("DockAskDialogMessage")));
					box.setIcon(QMessageBox::NoIcon);
					QPushButton *sm_btn = box.addButton("StreamMedia", QMessageBox::AcceptRole);
					QPushButton *obs_btn = box.addButton(
						QString::fromUtf8(obs_module_text("DockAskDialogObsDefaultBtn")),
						QMessageBox::DestructiveRole);
					box.addButton(QMessageBox::Cancel);
					box.setDefaultButton(sm_btn);
					box.exec();

					if (box.clickedButton() == sm_btn) {
						const sm_add_videos_result_t res =
							sm_active_scene_add_videos_ex(videos, play_now);
						if (res.duplicate_count > 0)
							show_duplicate_videos_notice(parent, res);
					} else if (box.clickedButton() == obs_btn) {
						for (const auto &video_path : videos)
							sm_drop_create_source_in_current_scene(video_path, true);
					}
				});
				return true;
			}
		}

		return false;
	}

private:
	std::vector<QPointer<QWidget>> watched_widgets_;
};

class sm_tab_scroll_area_t : public QScrollArea {
public:
	explicit sm_tab_scroll_area_t(QWidget *parent = nullptr) : QScrollArea(parent) {}

protected:
	void wheelEvent(QWheelEvent *e) override
	{
		QScrollBar *hbar = horizontalScrollBar();
		if (hbar && hbar->maximum() > 0) {
			const int dy = e->angleDelta().y();
			const int dx = e->angleDelta().x();
			const int delta = (dx != 0) ? dx : dy;
			if (delta != 0) {
				hbar->setValue(hbar->value() - delta);
				e->accept();
				return;
			}
		}
		QScrollArea::wheelEvent(e);
	}
};

class sm_clickable_label_t : public QLabel {
public:
	explicit sm_clickable_label_t(const QString &text, QWidget *parent = nullptr) : QLabel(text, parent)
	{
		setCursor(Qt::PointingHandCursor);
	}

	void set_on_click(std::function<void()> cb) { on_click_ = std::move(cb); }

protected:
	void mouseReleaseEvent(QMouseEvent *e) override
	{
		if (e && e->button() == Qt::LeftButton && rect().contains(e->pos()) && on_click_) {
			on_click_();
			e->accept();
			return;
		}
		QLabel::mouseReleaseEvent(e);
	}

private:
	std::function<void()> on_click_;
};

class sm_drop_dock_widget_t : public QWidget {
public:
	explicit sm_drop_dock_widget_t(bool preview_hook_active, QWidget *parent = nullptr)
		: QWidget(parent), preview_hook_active_(preview_hook_active)
	{
		setAcceptDrops(true);
		setFocusPolicy(Qt::StrongFocus);

		const sm_global_config_t init_cfg = sm_global_config_get();
		selected_scene_name_ = init_cfg.dock_scene_name;
		selected_source_uuid_ = init_cfg.dock_source_uuid;
		active_tab_id_ = init_cfg.dock_active_tab_id;

		root_layout_ = new QVBoxLayout(this);
		root_layout_->setContentsMargins(8, 8, 8, 8);
		root_layout_->setSpacing(8);

		// 0. Tab Bar (visible in SM_DOCK_MODE_TABS)
		tab_bar_widget_ = new QWidget(this);
		auto *tab_bar_row = new QHBoxLayout(tab_bar_widget_);
		tab_bar_row->setContentsMargins(0, 0, 0, 0);
		tab_bar_row->setSpacing(4);

		tab_scroll_ = new sm_tab_scroll_area_t(tab_bar_widget_);
		tab_scroll_->setWidgetResizable(true);
		tab_scroll_->setFrameShape(QFrame::NoFrame);
		tab_scroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		tab_scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		tab_scroll_->setFixedHeight(28);
		tab_scroll_->setStyleSheet("QScrollArea { background: transparent; border: none; }");

		tab_strip_container_ = new QWidget(tab_scroll_);
		tab_strip_container_->setStyleSheet("background: transparent;");
		tab_strip_layout_ = new QHBoxLayout(tab_strip_container_);
		tab_strip_layout_->setContentsMargins(0, 0, 0, 0);
		tab_strip_layout_->setSpacing(3);
		tab_scroll_->setWidget(tab_strip_container_);
		tab_bar_row->addWidget(tab_scroll_, 1);

		auto *add_tab_btn = new QPushButton("+", tab_bar_widget_);
		add_tab_btn->setFixedSize(24, 24);
		add_tab_btn->setFocusPolicy(Qt::NoFocus);
		add_tab_btn->setToolTip(QString::fromUtf8(obs_module_text("DockTabAddTooltip")));
		add_tab_btn->setStyleSheet(
			"QPushButton { padding: 0px; min-width: 0px; font-weight: 700; border-radius: 4px; "
			"border: 1px solid rgba(255,255,255,0.14); background-color: rgba(255,255,255,0.05); }"
			"QPushButton:hover { background-color: rgba(66,153,225,0.32); border-color: #63b3ed; }");
		QObject::connect(add_tab_btn, &QPushButton::clicked,
				 [this, add_tab_btn]() { open_add_tab_menu(add_tab_btn); });
		tab_bar_row->addWidget(add_tab_btn);

		tab_source_cfg_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("DockSourceConfigBtn")),
						      tab_bar_widget_);
		tab_source_cfg_btn_->setFixedHeight(24);
		tab_source_cfg_btn_->setFocusPolicy(Qt::NoFocus);
		tab_source_cfg_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Gear, QColor("#cfd6e2"), 14));
		tab_source_cfg_btn_->setIconSize(QSize(11, 11));
		tab_source_cfg_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockSourceConfigTooltip")));
		tab_source_cfg_btn_->setStyleSheet(
			"QPushButton { padding: 0px 6px; min-width: 0px; font-size: 10px; border-radius: 4px; "
			"border: 1px solid rgba(255,255,255,0.12); background-color: rgba(255,255,255,0.04); }"
			"QPushButton:hover { background-color: rgba(255,255,255,0.12); }");
		QObject::connect(tab_source_cfg_btn_, &QPushButton::clicked, [this]() { open_source_profile_dialog(); });
		tab_bar_row->addWidget(tab_source_cfg_btn_);

		tab_mode_btn_ = new QPushButton(tab_bar_widget_);
		tab_mode_btn_->setFixedSize(24, 24);
		tab_mode_btn_->setFocusPolicy(Qt::NoFocus);
		tab_mode_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Pin, QColor("#93c5fd"), 15));
		tab_mode_btn_->setIconSize(QSize(13, 13));
		tab_mode_btn_->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
		tab_mode_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockModeQuickTooltip")));
		QObject::connect(tab_mode_btn_, &QPushButton::clicked,
				 [this]() { open_quick_dock_mode_menu(tab_mode_btn_); });
		tab_bar_row->addWidget(tab_mode_btn_);

		auto *tab_settings_btn = new QPushButton(tab_bar_widget_);
		tab_settings_btn->setFixedSize(24, 24);
		tab_settings_btn->setFocusPolicy(Qt::NoFocus);
		tab_settings_btn->setIcon(make_dock_icon(sm_dock_icon_t::Gear, QColor("#e8ecf3"), 16));
		tab_settings_btn->setIconSize(QSize(13, 13));
		tab_settings_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
		tab_settings_btn->setToolTip(QString::fromUtf8(obs_module_text("DockBtnGlobalSettings")));
		QObject::connect(tab_settings_btn, &QPushButton::clicked, [this]() { open_global_settings(); });
		tab_bar_row->addWidget(tab_settings_btn);
		tab_bar_widget_->setVisible(false);
		root_layout_->addWidget(tab_bar_widget_);

		// 1. Unified single-row Target Scene & Source header + Source Settings + Global Settings
		scene_row_widget_ = new QWidget(this);
		auto *scene_row = new QHBoxLayout(scene_row_widget_);
		scene_row->setContentsMargins(0, 0, 0, 0);
		scene_row->setSpacing(4);
		auto *scene_lbl = new QLabel(QString::fromUtf8(obs_module_text("DockSceneLabel")), scene_row_widget_);
		scene_lbl->setStyleSheet("font-weight: 600; font-size: 11px;");
		scene_row->addWidget(scene_lbl);

		scene_combo_ = new QComboBox(scene_row_widget_);
		scene_combo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
		scene_combo_->setMinimumContentsLength(5);
		scene_combo_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
		QObject::connect(scene_combo_, &QComboBox::currentIndexChanged, [this](int idx) {
			if (idx < 0 || syncing_ui_)
				return;
			selected_scene_name_ = scene_combo_->itemData(idx).toString().toUtf8().constData();
			selected_source_uuid_.clear();
			selected_item_id_.clear();
#if defined(SM_ENABLE_CUE_PREVIEW)
			if (cue_preview_)
				cue_preview_->clear_and_hide();
#endif
			persist_target_selection();
			refresh_scene_playlist();
		});
		scene_row->addWidget(scene_combo_, 1);

		source_combo_ = new QComboBox(scene_row_widget_);
		source_combo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
		source_combo_->setMinimumContentsLength(5);
		source_combo_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
		source_combo_->setToolTip(QString::fromUtf8(obs_module_text("DockSourceLabel")));
		QObject::connect(source_combo_, &QComboBox::currentIndexChanged, [this](int idx) {
			if (idx < 0 || syncing_ui_)
				return;
			selected_source_uuid_ = source_combo_->itemData(idx).toString().toUtf8().constData();
			selected_item_id_.clear();
#if defined(SM_ENABLE_CUE_PREVIEW)
			if (cue_preview_)
				cue_preview_->clear_and_hide();
#endif
			persist_target_selection();
			refresh_scene_playlist();
		});
		source_combo_->setVisible(false);
		scene_row->addWidget(source_combo_, 1);

		src_cfg_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("DockSourceConfigBtn")),
					       scene_row_widget_);
		src_cfg_btn_->setFixedHeight(26);
		src_cfg_btn_->setFocusPolicy(Qt::NoFocus);
		src_cfg_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Gear, QColor("#cfd6e2"), 14));
		src_cfg_btn_->setIconSize(QSize(11, 11));
		src_cfg_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockSourceConfigTooltip")));
		src_cfg_btn_->setStyleSheet(
			"QPushButton { padding: 0px 6px; min-width: 0px; font-size: 10px; border-radius: 4px; "
			"border: 1px solid rgba(255,255,255,0.12); background-color: rgba(255,255,255,0.04); }"
			"QPushButton:hover { background-color: rgba(255,255,255,0.12); }");
		QObject::connect(src_cfg_btn_, &QPushButton::clicked, [this]() { open_source_profile_dialog(); });
		scene_row->addWidget(src_cfg_btn_);

		scene_mode_btn_ = new QPushButton(scene_row_widget_);
		scene_mode_btn_->setFixedSize(26, 26);
		scene_mode_btn_->setFocusPolicy(Qt::NoFocus);
		scene_mode_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Pin, QColor("#e8ecf3"), 15));
		scene_mode_btn_->setIconSize(QSize(13, 13));
		scene_mode_btn_->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
		scene_mode_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockModeQuickTooltip")));
		QObject::connect(scene_mode_btn_, &QPushButton::clicked,
				 [this]() { open_quick_dock_mode_menu(scene_mode_btn_); });
		scene_row->addWidget(scene_mode_btn_);

		scene_settings_btn_ = new QPushButton(scene_row_widget_);
		scene_settings_btn_->setFixedSize(26, 26);
		scene_settings_btn_->setFocusPolicy(Qt::NoFocus);
		scene_settings_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Gear, QColor("#e8ecf3"), 16));
		scene_settings_btn_->setIconSize(QSize(14, 14));
		scene_settings_btn_->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
		scene_settings_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnGlobalSettings")));
		QObject::connect(scene_settings_btn_, &QPushButton::clicked, [this]() { open_global_settings(); });
		scene_row->addWidget(scene_settings_btn_);
		root_layout_->addWidget(scene_row_widget_);

		// Container for Player + List Controls (hidden when target scene has no StreamMedia source)
		deck_controls_widget_ = new QWidget(this);
		controls_root_ = new QVBoxLayout(deck_controls_widget_);
		controls_root_->setContentsMargins(0, 0, 0, 0);
		controls_root_->setSpacing(8);

		// 2. Player "No Ar"
		player_card_ = new QFrame(deck_controls_widget_);
		player_card_->setFrameShape(QFrame::StyledPanel);
		player_card_->setStyleSheet(
			"QFrame { border: 1px solid #2e3340; border-top: 3px solid #2e3340; border-radius: 6px; "
			"background-color: rgba(255, 255, 255, 0.03); }");
		player_layout_ = new QVBoxLayout(player_card_);
		player_layout_->setContentsMargins(8, 8, 8, 8);
		player_layout_->setSpacing(6);

		auto *now_row = new QHBoxLayout();
		now_playing_label_ =
			new sm_elided_label_t(QString::fromUtf8(obs_module_text("DockNoVideoActive")), player_card_);
		now_playing_label_->setStyleSheet("border: none; background: transparent; font-weight: 600;");
		now_row->addWidget(now_playing_label_, 1);

		state_badge_ = new QLabel("NONE", player_card_);
		state_badge_->setStyleSheet(
			"border: none; padding: 2px 6px; border-radius: 3px; font-size: 10px; font-weight: 600; "
			"background-color: #2c313d; color: #cfd6e2;");
		now_row->addWidget(state_badge_);

		send_program_btn_ =
			new QPushButton(QString::fromUtf8(obs_module_text("DockBtnSendProgram")), player_card_);
		send_program_btn_->setFixedHeight(22);
		send_program_btn_->setFocusPolicy(Qt::NoFocus);
		send_program_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnSendProgramTooltip")));
		send_program_btn_->setStyleSheet(
			"QPushButton { background-color: #c93b2b; color: #ffffff; font-weight: 700; "
			"font-size: 11px; padding: 2px 8px; min-width: 0px; border-radius: 4px; }"
			"QPushButton:hover { background-color: #dc4635; }");
		QObject::connect(send_program_btn_, &QPushButton::clicked,
				 [this]() { sm_target_send_to_program(current_target()); });
		now_row->addWidget(send_program_btn_);
		player_layout_->addLayout(now_row);

		auto *seek_row = new QHBoxLayout();
		progress_slider_ = new sm_click_slider_t(Qt::Horizontal, player_card_);
		progress_slider_->setRange(0, 1000);
		progress_slider_->setStyleSheet(make_slim_slider_style("#5b8def"));
		QObject::connect(progress_slider_, &QSlider::sliderPressed, [this]() { seeking_ = true; });
		QObject::connect(progress_slider_, &QSlider::sliderReleased, [this]() {
			seeking_ = false;
			if (cached_duration_ms_ > 0) {
				const int64_t target_ms =
					(static_cast<int64_t>(progress_slider_->value()) * cached_duration_ms_) / 1000;
				sm_target_seek(current_target(), target_ms);
			}
		});
		seek_row->addWidget(progress_slider_, 1);

		time_label_ = new sm_clickable_label_t("00:00 / 00:00", player_card_);
		time_label_->setStyleSheet(
			"border: none; background: transparent; font-size: 11px; "
			"font-family: \"Cascadia Mono\", \"Consolas\", monospace;");
		time_label_->set_on_click([this]() { toggle_compact_timer_mode(); });
		seek_row->addWidget(time_label_);

		countdown_label_ = new sm_clickable_label_t("-00:00", player_card_);
		countdown_label_->setStyleSheet(
			"border: none; background: transparent; font-size: 11px; font-weight: 700; color: #cfd6e2; "
			"font-family: \"Cascadia Mono\", \"Consolas\", monospace;");
		countdown_label_->set_on_click([this]() { toggle_compact_timer_mode(); });
		seek_row->addWidget(countdown_label_);
		player_layout_->addLayout(seek_row);

		auto *transport_row = new QHBoxLayout();
		const QColor icon_fg("#e8ecf3");
		auto *prev_btn = new QPushButton(player_card_);
		prev_btn->setIcon(make_dock_icon(sm_dock_icon_t::Prev, icon_fg, 16));
		play_pause_btn_ = new QPushButton(player_card_);
		play_pause_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Play, icon_fg, 16));
		auto *stop_btn = new QPushButton(player_card_);
		stop_btn->setIcon(make_dock_icon(sm_dock_icon_t::Stop, icon_fg, 16));
		auto *restart_btn = new QPushButton(player_card_);
		restart_btn->setIcon(make_dock_icon(sm_dock_icon_t::Restart, icon_fg, 16));
		auto *next_btn = new QPushButton(player_card_);
		next_btn->setIcon(make_dock_icon(sm_dock_icon_t::Next, icon_fg, 16));
		for (auto *b : {prev_btn, play_pause_btn_, stop_btn, restart_btn, next_btn}) {
			b->setFixedHeight(26);
			b->setFocusPolicy(Qt::NoFocus);
			b->setIconSize(QSize(15, 15));
			b->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
		}

		QObject::connect(prev_btn, &QPushButton::clicked, [this]() { sm_target_previous_item(current_target()); });
		QObject::connect(play_pause_btn_, &QPushButton::clicked,
				 [this]() { sm_target_play_pause_toggle(current_target()); });
		QObject::connect(stop_btn, &QPushButton::clicked, [this]() { sm_target_stop(current_target()); });
		QObject::connect(restart_btn, &QPushButton::clicked, [this]() { sm_target_restart(current_target()); });
		QObject::connect(next_btn, &QPushButton::clicked, [this]() { sm_target_next_item(current_target()); });

		transport_row->addWidget(prev_btn);
		transport_row->addWidget(play_pause_btn_, 1);
		transport_row->addWidget(stop_btn);
		transport_row->addWidget(restart_btn);
		transport_row->addWidget(next_btn);

		// Compact inline Overlay toggle + Reload inside transport row (visible only when overlay is configured)
		overlay_row_widget_ = new QWidget(player_card_);
		overlay_row_widget_->setStyleSheet("background: transparent;");
		auto *overlay_row = new QHBoxLayout(overlay_row_widget_);
		overlay_row->setContentsMargins(2, 0, 0, 0);
		overlay_row->setSpacing(3);
		overlay_vis_btn_ =
			new QPushButton(QString::fromUtf8(obs_module_text("DockBtnOverlayShort")), overlay_row_widget_);
		overlay_vis_btn_->setCheckable(true);
		overlay_vis_btn_->setChecked(true);
		overlay_vis_btn_->setFixedHeight(26);
		overlay_vis_btn_->setFocusPolicy(Qt::NoFocus);
		overlay_vis_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockOverlayToggle")));
		overlay_vis_btn_->setStyleSheet(
			"QPushButton { font-size: 10px; font-weight: 700; padding: 0px 6px; min-width: 0px; "
			"border-radius: 4px; border: 1px solid rgba(255,255,255,0.14); "
			"background-color: rgba(255,255,255,0.05); color: #cbd5e1; }"
			"QPushButton:checked { background-color: rgba(66, 153, 225, 0.32); "
			"border-color: #63b3ed; color: #ffffff; }");
		QObject::connect(overlay_vis_btn_, &QPushButton::clicked,
				 [this](bool checked) { sm_target_set_overlay_visible(current_target(), checked); });
		overlay_row->addWidget(overlay_vis_btn_);

		auto *overlay_reload_btn = new QPushButton(overlay_row_widget_);
		overlay_reload_btn->setFixedSize(26, 26);
		overlay_reload_btn->setFocusPolicy(Qt::NoFocus);
		overlay_reload_btn->setIcon(make_dock_icon(sm_dock_icon_t::Restart, QColor("#93c5fd"), 15));
		overlay_reload_btn->setIconSize(QSize(13, 13));
		overlay_reload_btn->setToolTip(QString::fromUtf8(obs_module_text("DockOverlayReload")));
		overlay_reload_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
		QObject::connect(overlay_reload_btn, &QPushButton::clicked,
				 [this]() { sm_target_reload_overlay(current_target()); });
		overlay_row->addWidget(overlay_reload_btn);
		overlay_row_widget_->setVisible(false);
		transport_row->addWidget(overlay_row_widget_);

		player_layout_->addLayout(transport_row);

		// Compact "Up Next" + Active Block Remaining row
		next_up_row_widget_ = new QWidget(player_card_);
		auto *next_up_row = new QHBoxLayout(next_up_row_widget_);
		next_up_row->setContentsMargins(0, 0, 0, 0);
		next_up_row->setSpacing(4);
		next_prefix_lbl_ =
			new QLabel(QString::fromUtf8(obs_module_text("DockNextUpPrefix")), next_up_row_widget_);
		next_prefix_lbl_->setStyleSheet(
			"border: none; background: transparent; font-size: 10px; font-weight: 700; color: #81e6d9;");
		next_up_row->addWidget(next_prefix_lbl_);

		next_up_label_ = new sm_elided_label_t("", next_up_row_widget_);
		next_up_label_->setStyleSheet(
			"border: none; background: transparent; font-size: 10px; color: #cfd6e2;");
		next_up_row->addWidget(next_up_label_, 1);

		block_rem_label_ = new QLabel(next_up_row_widget_);
		block_rem_label_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
		block_rem_label_->setStyleSheet(
			"border: none; background: transparent; font-size: 10px; font-weight: 700; color: #f6cf71; "
			"font-family: \"Cascadia Mono\", \"Consolas\", monospace;");
		block_rem_label_->setVisible(false);
		next_up_row->addWidget(block_rem_label_);

		next_clear_btn_ = new QPushButton(next_up_row_widget_);
		next_clear_btn_->setFixedSize(16, 16);
		next_clear_btn_->setFocusPolicy(Qt::NoFocus);
		next_clear_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Close, QColor("#81e6d9"), 12));
		next_clear_btn_->setIconSize(QSize(10, 10));
		next_clear_btn_->setStyleSheet(
			"QPushButton { background: transparent; border: none; border-radius: 3px; "
			"padding: 0px; min-width: 0px; }"
			"QPushButton:hover { background-color: rgba(255, 255, 255, 0.14); }");
		next_clear_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockNextClearTooltip")));
		next_clear_btn_->setVisible(false);
		QObject::connect(next_clear_btn_, &QPushButton::clicked,
				 [this]() { sm_target_set_queued_next_item(current_target(), ""); });
		next_up_row->addWidget(next_clear_btn_);
		next_up_row_widget_->setVisible(false);
		player_layout_->addWidget(next_up_row_widget_);

		// Sleek 3px integrated VU meter bar at the base of the Player Card (zero label height overhead)
		vu_meter_ = new QProgressBar(player_card_);
		vu_meter_->setRange(0, 100);
		vu_meter_->setValue(0);
		vu_meter_->setTextVisible(false);
		vu_meter_->setFixedHeight(3);
		vu_meter_->setStyleSheet(
			"QProgressBar { border: none; border-radius: 1px; background-color: rgba(255, 255, 255, 0.06); }"
			"QProgressBar::chunk { border-radius: 1px; "
			"background: qlineargradient(x1:0, y1:0, x2:1, y2:0, "
			"stop:0 #2f9e5a, stop:0.75 #e5a93c, stop:1 #d9534f); }");
		player_layout_->addWidget(vu_meter_);

		controls_root_->addWidget(player_card_);

#if defined(SM_ENABLE_CUE_PREVIEW)
		cue_preview_ = std::make_unique<sm_cue_preview_panel_t>(deck_controls_widget_);
		cue_preview_->set_on_take_callback([this](const std::string &item_id) {
			selected_item_id_ = item_id;
			if (obs_frontend_preview_program_mode_active())
				sm_target_play_item_to_program(current_target(), item_id);
			else
				sm_target_play_item(current_target(), item_id);
		});
		if (QWidget *cue_w = cue_preview_->widget())
			controls_root_->addWidget(cue_w);
#endif

		// 3. Consolidated 1-row List Actions + Compact Seq/Loop Pill Toggles
		auto *list_actions = new QHBoxLayout();
		list_actions->setSpacing(4);
		auto *add_btn = new QPushButton(QString::fromUtf8(obs_module_text("DockBtnAdd")), deck_controls_widget_);
		add_btn->setFixedHeight(26);
		add_btn->setFocusPolicy(Qt::NoFocus);
		add_btn->setStyleSheet(
			"QPushButton { background-color: rgba(43, 108, 176, 0.25); "
			"border: 1px solid rgba(66, 153, 225, 0.45); border-radius: 4px; "
			"color: #e8ecf3; font-weight: 600; padding: 0px 8px; min-width: 0px; }"
			"QPushButton:hover { background-color: rgba(43, 108, 176, 0.42); }");
		QObject::connect(add_btn, &QPushButton::clicked, [this]() { prompt_and_add_videos(); });
		list_actions->addWidget(add_btn, 1);

		auto *add_menu_btn = new QPushButton(QString::fromUtf8("▾"), deck_controls_widget_);
		add_menu_btn->setFixedSize(20, 26);
		add_menu_btn->setFocusPolicy(Qt::NoFocus);
		add_menu_btn->setStyleSheet(
			"QPushButton { background-color: rgba(43, 108, 176, 0.25); "
			"border: 1px solid rgba(66, 153, 225, 0.45); border-radius: 4px; "
			"color: #e8ecf3; font-weight: 700; padding: 0px; min-width: 0px; }"
			"QPushButton:hover { background-color: rgba(43, 108, 176, 0.42); }");
		QObject::connect(add_menu_btn, &QPushButton::clicked,
				 [this, add_menu_btn]() { open_add_dropdown_menu(add_menu_btn); });
		list_actions->addWidget(add_menu_btn);

		const QString mode_pill_style =
			"QPushButton { font-size: 10px; font-weight: 600; padding: 0px 6px; min-width: 0px; "
			"border-radius: 4px; border: 1px solid rgba(255, 255, 255, 0.12); "
			"background-color: rgba(255, 255, 255, 0.04); color: #cfd6e2; }"
			"QPushButton:hover { background-color: rgba(255, 255, 255, 0.10); }"
			"QPushButton:checked { background-color: rgba(66, 153, 225, 0.30); "
			"border-color: #63b3ed; color: #ffffff; }";

		sequential_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("DockBtnSeqShort")),
						  deck_controls_widget_);
		sequential_btn_->setCheckable(true);
		sequential_btn_->setFixedHeight(26);
		sequential_btn_->setFocusPolicy(Qt::NoFocus);
		sequential_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockSequentialPlayback")));
		sequential_btn_->setStyleSheet(mode_pill_style);
		QObject::connect(sequential_btn_, &QPushButton::toggled, [this](bool checked) {
			if (!syncing_ui_)
				sm_target_set_playlist_modes(current_target(), true, checked, false, false);
		});
		list_actions->addWidget(sequential_btn_);

		playlist_loop_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("DockBtnLoopShort")),
						     deck_controls_widget_);
		playlist_loop_btn_->setCheckable(true);
		playlist_loop_btn_->setFixedHeight(26);
		playlist_loop_btn_->setFocusPolicy(Qt::NoFocus);
		playlist_loop_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockPlaylistLoop")));
		playlist_loop_btn_->setStyleSheet(mode_pill_style);
		QObject::connect(playlist_loop_btn_, &QPushButton::toggled, [this](bool checked) {
			if (!syncing_ui_)
				sm_target_set_playlist_modes(current_target(), false, false, true, checked);
		});
		list_actions->addWidget(playlist_loop_btn_);

		auto *up_btn = new QPushButton(deck_controls_widget_);
		up_btn->setFixedSize(26, 26);
		up_btn->setFocusPolicy(Qt::NoFocus);
		up_btn->setIcon(make_dock_icon(sm_dock_icon_t::Up, QColor("#e8ecf3"), 16));
		up_btn->setIconSize(QSize(14, 14));
		up_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
		QObject::connect(up_btn, &QPushButton::clicked, [this]() {
			if (!selected_item_id_.empty())
				sm_target_move_item(current_target(), selected_item_id_, -1);
		});
		list_actions->addWidget(up_btn);

		auto *down_btn = new QPushButton(deck_controls_widget_);
		down_btn->setFixedSize(26, 26);
		down_btn->setFocusPolicy(Qt::NoFocus);
		down_btn->setIcon(make_dock_icon(sm_dock_icon_t::Down, QColor("#e8ecf3"), 16));
		down_btn->setIconSize(QSize(14, 14));
		down_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
		QObject::connect(down_btn, &QPushButton::clicked, [this]() {
			if (!selected_item_id_.empty())
				sm_target_move_item(current_target(), selected_item_id_, 1);
		});
		list_actions->addWidget(down_btn);

		auto *more_btn = new QPushButton(deck_controls_widget_);
		more_btn->setFixedSize(26, 26);
		more_btn->setFocusPolicy(Qt::NoFocus);
		more_btn->setIcon(make_dock_icon(sm_dock_icon_t::More, QColor("#e8ecf3"), 16));
		more_btn->setIconSize(QSize(14, 14));
		more_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
		more_btn->setToolTip(QString::fromUtf8(obs_module_text("DockMenuMoreTooltip")));
		QObject::connect(more_btn, &QPushButton::clicked,
				 [this, more_btn]() { open_list_overflow_menu(more_btn); });
		list_actions->addWidget(more_btn);
		controls_root_->addLayout(list_actions);

		// Search + inline quick filters (zero extra vertical height)
		search_row_widget_ = new QWidget(deck_controls_widget_);
		auto *search_row = new QHBoxLayout(search_row_widget_);
		search_row->setContentsMargins(0, 0, 0, 0);
		search_row->setSpacing(4);

		search_edit_ = new QLineEdit(search_row_widget_);
		search_edit_->setPlaceholderText(QString::fromUtf8(obs_module_text("DockSearchPlaceholder")));
		search_edit_->setClearButtonEnabled(true);
		QObject::connect(search_edit_, &QLineEdit::textChanged, [this]() { refresh_scene_playlist(); });
		search_row->addWidget(search_edit_, 1);

		unplayed_filter_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("DockFilterUnplayedBtn")),
						       search_row_widget_);
		unplayed_filter_btn_->setCheckable(true);
		unplayed_filter_btn_->setFixedHeight(24);
		unplayed_filter_btn_->setFocusPolicy(Qt::NoFocus);
		unplayed_filter_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockFilterUnplayedTooltip")));
		unplayed_filter_btn_->setStyleSheet(
			"QPushButton { font-size: 10px; font-weight: 600; padding: 0px 6px; min-width: 0px; "
			"border-radius: 4px; border: 1px solid rgba(255, 255, 255, 0.12); "
			"background-color: rgba(255, 255, 255, 0.04); color: #cfd6e2; }"
			"QPushButton:hover { background-color: rgba(255, 255, 255, 0.10); }"
			"QPushButton:checked { background-color: rgba(56, 178, 172, 0.30); "
			"border-color: #4fd1c5; color: #e6fffa; }");
		QObject::connect(unplayed_filter_btn_, &QPushButton::toggled, [this](bool checked) {
			filter_unplayed_only_ = checked;
			refresh_scene_playlist();
		});
		search_row->addWidget(unplayed_filter_btn_);

		color_filter_btn_ = new QPushButton(search_row_widget_);
		color_filter_btn_->setFixedSize(26, 24);
		color_filter_btn_->setFocusPolicy(Qt::NoFocus);
		color_filter_btn_->setIcon(make_color_swatch_icon(sm_item_color_t::SM_COLOR_NONE));
		color_filter_btn_->setIconSize(QSize(12, 12));
		color_filter_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockFilterColorTooltip")));
		color_filter_btn_->setStyleSheet(
			"QPushButton { padding: 0px; min-width: 0px; border-radius: 4px; "
			"border: 1px solid rgba(255, 255, 255, 0.12); "
			"background-color: rgba(255, 255, 255, 0.04); }"
			"QPushButton:hover { background-color: rgba(255, 255, 255, 0.10); }");
		QObject::connect(color_filter_btn_, &QPushButton::clicked,
				 [this]() { open_color_filter_menu(); });
		search_row->addWidget(color_filter_btn_);

		controls_root_->addWidget(search_row_widget_);

		// Contextual Batch Action Bar (visible only when 2+ items are selected via Ctrl/Shift)
		batch_bar_widget_ = new QFrame(deck_controls_widget_);
		batch_bar_widget_->setFrameShape(QFrame::StyledPanel);
		batch_bar_widget_->setStyleSheet(
			"QFrame { border: 1px solid rgba(91, 141, 239, 0.55); border-radius: 5px; "
			"background-color: rgba(91, 141, 239, 0.14); }");
		auto *batch_row = new QHBoxLayout(batch_bar_widget_);
		batch_row->setContentsMargins(6, 4, 6, 4);
		batch_row->setSpacing(4);

		batch_count_label_ = new QLabel("", batch_bar_widget_);
		batch_count_label_->setStyleSheet(
			"border: none; background: transparent; font-size: 11px; font-weight: 700; color: #dbeafe;");
		batch_row->addWidget(batch_count_label_, 1);

		auto *batch_edit_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("DockBatchEditBtn")), batch_bar_widget_);
		batch_edit_btn->setFixedHeight(22);
		batch_edit_btn->setFocusPolicy(Qt::NoFocus);
		batch_edit_btn->setStyleSheet(
			"QPushButton { background-color: rgba(59, 130, 246, 0.35); border: 1px solid rgba(96, 165, 250, 0.6); "
			"border-radius: 4px; color: #ffffff; font-size: 10px; font-weight: 600; padding: 0px 8px; min-width: 0px; }"
			"QPushButton:hover { background-color: rgba(59, 130, 246, 0.55); }");
		QObject::connect(batch_edit_btn, &QPushButton::clicked, [this]() { open_batch_editor(); });
		batch_row->addWidget(batch_edit_btn);

		auto *batch_del_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("DockBatchRemoveBtn")), batch_bar_widget_);
		batch_del_btn->setFixedHeight(22);
		batch_del_btn->setFocusPolicy(Qt::NoFocus);
		batch_del_btn->setStyleSheet(
			"QPushButton { background-color: rgba(217, 67, 54, 0.35); border: 1px solid rgba(239, 68, 68, 0.6); "
			"border-radius: 4px; color: #ffd4cf; font-size: 10px; font-weight: 600; padding: 0px 8px; min-width: 0px; }"
			"QPushButton:hover { background-color: rgba(217, 67, 54, 0.55); }");
		QObject::connect(batch_del_btn, &QPushButton::clicked, [this]() { confirm_and_remove_selected_items(); });
		batch_row->addWidget(batch_del_btn);

		auto *batch_clr_btn = new QPushButton(batch_bar_widget_);
		batch_clr_btn->setFixedSize(22, 22);
		batch_clr_btn->setFocusPolicy(Qt::NoFocus);
		batch_clr_btn->setIcon(make_dock_icon(sm_dock_icon_t::Close, QColor("#dbeafe"), 14));
		batch_clr_btn->setIconSize(QSize(11, 11));
		batch_clr_btn->setStyleSheet("QPushButton { padding: 0px; min-width: 0px; }");
		batch_clr_btn->setToolTip(QString::fromUtf8(obs_module_text("DockBatchClearSelTooltip")));
		QObject::connect(batch_clr_btn, &QPushButton::clicked, [this]() {
			selected_item_ids_.clear();
			selected_item_id_.clear();
			update_row_selection_visuals();
		});
		batch_row->addWidget(batch_clr_btn);
		batch_bar_widget_->setVisible(false);
		controls_root_->addWidget(batch_bar_widget_);

		root_layout_->addWidget(deck_controls_widget_);

		// 4. Scrollable Playlist Area
		list_scroll_ = new QScrollArea(this);
		list_scroll_->setWidgetResizable(true);
		list_scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		list_scroll_->setFrameShape(QFrame::StyledPanel);
		list_container_ = new QWidget(list_scroll_);
		list_container_->setContextMenuPolicy(Qt::CustomContextMenu);
		QObject::connect(list_container_, &QWidget::customContextMenuRequested, [this](const QPoint &pos) {
			if (list_container_)
				open_list_empty_context_menu(list_container_->mapToGlobal(pos));
		});
		list_layout_ = new QVBoxLayout(list_container_);
		list_layout_->setContentsMargins(6, 6, 6, 6);
		list_layout_->setSpacing(6);
		list_scroll_->setWidget(list_container_);
		root_layout_->addWidget(list_scroll_, 1);

		// 5. Rundown Footer (Total · Remaining) + clickable Watch Folder status badge
		auto *footer_row = new QHBoxLayout();
		footer_row->setContentsMargins(0, 0, 0, 0);
		footer_row->setSpacing(4);

		rundown_footer_label_ = new QLabel(this);
		rundown_footer_label_->setAlignment(Qt::AlignCenter);
		rundown_footer_label_->setStyleSheet(
			"padding: 4px 6px; border: 1px solid #2e3340; border-radius: 4px; "
			"background-color: rgba(255, 255, 255, 0.025); color: #9aa3b2; font-size: 11px; "
			"font-family: \"Cascadia Mono\", \"Consolas\", monospace;");
		rundown_footer_label_->setVisible(false);
		footer_row->addWidget(rundown_footer_label_, 1);

		watch_badge_btn_ = new QPushButton(this);
		watch_badge_btn_->setFixedHeight(24);
		watch_badge_btn_->setFocusPolicy(Qt::NoFocus);
		watch_badge_btn_->setCursor(Qt::PointingHandCursor);
		watch_badge_btn_->setStyleSheet(
			"QPushButton { background-color: rgba(56, 178, 172, 0.22); "
			"border: 1px solid rgba(79, 209, 197, 0.55); border-radius: 4px; "
			"color: #81e6d9; font-size: 10px; font-weight: 700; padding: 0px 7px; min-width: 0px; }"
			"QPushButton:hover { background-color: rgba(56, 178, 172, 0.36); }");
		watch_badge_btn_->setVisible(false);
		QObject::connect(watch_badge_btn_, &QPushButton::clicked, [this]() { open_watch_folder_dialog(); });
		footer_row->addWidget(watch_badge_btn_);
		root_layout_->addLayout(footer_row);

		setFocusPolicy(Qt::ClickFocus);
		apply_appearance_from_config();
		refresh_scene_playlist();

		poll_timer_ = new QTimer(this);
		poll_timer_->setInterval(100);
		QObject::connect(poll_timer_, &QTimer::timeout, [this]() { poll_playback_ui(); });
		poll_timer_->start();
	}

	~sm_drop_dock_widget_t() override { shutdown_preview(); }

	void shutdown_preview()
	{
		for (auto &kv : watch_monitors_) {
			if (kv.second)
				kv.second->stop();
		}
		watch_monitors_.clear();
		watch_config_keys_.clear();
#if defined(SM_ENABLE_CUE_PREVIEW)
		if (cue_preview_)
			cue_preview_->shutdown();
#endif
	}

	void sync_mode_from_config() { apply_appearance_from_config(); }

	void apply_appearance_from_config()
	{
		const sm_dock_appearance_t a = sm_global_config_get().dock_appearance;
		const bool compact = (a.density == sm_dock_density_t::SM_DOCK_DENSITY_COMPACT);

		if (root_layout_) {
			const int m = compact ? 5 : 7;
			root_layout_->setContentsMargins(m, m, m, m);
			root_layout_->setSpacing(compact ? 4 : 6);
		}
		if (controls_root_)
			controls_root_->setSpacing(compact ? 4 : 6);
		if (player_layout_) {
			const int pm = compact ? 5 : 7;
			player_layout_->setContentsMargins(pm, pm, pm, pm);
			player_layout_->setSpacing(compact ? 4 : 5);
		}
		if (list_layout_) {
			const int lm = compact ? 4 : 6;
			list_layout_->setContentsMargins(lm, lm, lm, lm);
			list_layout_->setSpacing(compact ? 4 : 6);
		}

		if (player_card_)
			player_card_->setVisible(a.show_player_card);
		if (send_program_btn_)
			send_program_btn_->setVisible(a.show_send_program_btn);
		if (overlay_row_widget_)
			overlay_row_widget_->setVisible(a.show_overlay_row && last_has_configured_overlay_);
		if (vu_meter_)
			vu_meter_->setVisible(a.show_vu_meter);
		if (countdown_label_)
			countdown_label_->setVisible(a.show_countdown);
		if (sequential_btn_)
			sequential_btn_->setVisible(a.show_list_modes);
		if (playlist_loop_btn_)
			playlist_loop_btn_->setVisible(a.show_list_modes);
		if (search_row_widget_) {
			search_row_widget_->setVisible(a.show_search_bar);
			if (!a.show_search_bar) {
				if (search_edit_ && !search_edit_->text().isEmpty())
					search_edit_->clear();
				if (unplayed_filter_btn_ && unplayed_filter_btn_->isChecked())
					unplayed_filter_btn_->setChecked(false);
				filter_unplayed_only_ = false;
				filter_color_active_ = false;
				update_color_filter_btn_visual();
			}
		}
		last_structure_key_.clear();
#if defined(SM_ENABLE_CUE_PREVIEW)
		if (cue_preview_ && !a.show_cue_preview)
			cue_preview_->clear_and_hide();
#endif
	}

	void update_hook_status(bool active) { preview_hook_active_ = active; }

	void request_refresh()
	{
		if (modal_depth_ > 0 || QApplication::mouseButtons() != Qt::NoButton) {
			deferred_refresh_pending_ = true;
			return;
		}
		if (refresh_queued_)
			return;
		refresh_queued_ = true;
		QPointer<sm_drop_dock_widget_t> self(this);
		QTimer::singleShot(0, this, [self]() {
			if (!self)
				return;
			self->refresh_queued_ = false;
			if (self->modal_depth_ > 0 || QApplication::mouseButtons() != Qt::NoButton) {
				self->deferred_refresh_pending_ = true;
				return;
			}
			self->deferred_refresh_pending_ = false;
			self->refresh_scene_playlist();
		});
	}

	void refresh_scene_playlist()
	{
		deferred_refresh_pending_ = false;
		const std::string prev_scene = last_scene_name_;
		const std::string prev_source = last_source_uuid_;
		const int prev_scroll = (list_scroll_ && list_scroll_->verticalScrollBar())
						? list_scroll_->verticalScrollBar()->value()
						: 0;

		sync_tab_bar_and_mode_visibility();
		sync_target_selectors();

		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
		last_active_item_id_ = snap.active_item_id;
		last_queued_next_item_id_ = snap.queued_next_item_id;
		last_resolved_next_item_id_ = snap.resolved_next_item_id;
		last_has_configured_overlay_ = snap.has_configured_overlay;
		last_scene_name_ = snap.scene_name;
		last_source_uuid_ = snap.source_uuid;
		cached_playlist_size_ = snap.playlist.size();

		const bool on_pinned_tab = is_on_pinned_tab();
		if (src_cfg_btn_) {
			src_cfg_btn_->setVisible(!on_pinned_tab && snap.has_source);
			if (snap.has_source)
				src_cfg_btn_->setToolTip(format_source_profile_tooltip(snap));
		}
		if (tab_source_cfg_btn_) {
			tab_source_cfg_btn_->setVisible(snap.has_source);
			if (snap.has_source)
				tab_source_cfg_btn_->setToolTip(format_source_profile_tooltip(snap));
		}
		if (deck_controls_widget_)
			deck_controls_widget_->setVisible(snap.has_source);

		syncing_ui_ = true;
		if (sequential_btn_)
			sequential_btn_->setChecked(snap.sequential_playback);
		if (playlist_loop_btn_)
			playlist_loop_btn_->setChecked(snap.playlist_loop);
		syncing_ui_ = false;

		sync_watch_folder_monitor(snap);
		update_player_from_snapshot(snap);

		if (snap.has_source && !snap.playlist.empty()) {
			const sm_dock_appearance_t appear = sm_global_config_get().dock_appearance;
			const bool compact_density = (appear.density == sm_dock_density_t::SM_DOCK_DENSITY_COMPACT);
			const bool narrow_dock = (width() > 0 && width() < 300);
			last_narrow_dock_ = narrow_dock;
			const bool want_thumbs = (appear.show_row_thumbnails && !compact_density && !narrow_dock);
			const QString filter_text =
				(search_edit_ && appear.show_search_bar) ? search_edit_->text().trimmed() : QString();
			const bool unplayed_only = (appear.show_search_bar && filter_unplayed_only_);
			const bool color_filter_on = (appear.show_search_bar && filter_color_active_);
			const bool any_filter_active = (!filter_text.isEmpty() || unplayed_only || color_filter_on);

			auto &probe_cache = sm_media_probe_cache_t::instance();
			last_probe_revision_ = probe_cache.revision();

			// Prune selected IDs that no longer exist in the playlist
			std::unordered_set<std::string> valid_ids;
			valid_ids.reserve(snap.playlist.size());
			for (const auto &it : snap.playlist)
				valid_ids.insert(it.id);
			for (auto it = selected_item_ids_.begin(); it != selected_item_ids_.end();) {
				if (valid_ids.find(*it) == valid_ids.end())
					it = selected_item_ids_.erase(it);
				else
					++it;
			}
			if (!selected_item_id_.empty() && valid_ids.find(selected_item_id_) == valid_ids.end())
				selected_item_id_.clear();

			auto item_matches_filter = [&](const sm_playlist_item_t &it) -> bool {
				if (unplayed_only && it.played)
					return false;
				if (color_filter_on && it.color_tag != filter_color_)
					return false;
				if (!filter_text.isEmpty()) {
					const QString q_title = QString::fromUtf8(it.title.c_str());
					const QString q_note = QString::fromUtf8(it.note.c_str());
					if (!q_title.contains(filter_text, Qt::CaseInsensitive) &&
					    !q_note.contains(filter_text, Qt::CaseInsensitive))
						return false;
				}
				return true;
			};

			struct visible_entry_t {
				size_t playlist_index = 0;
				int playable_number = 0;
				sm_occurrence_info_t occ_info;
				sm_media_probe_result_t probe;
				int64_t block_duration_ms = 0;
				int block_item_count = 0;
				int block_active_pos = 0;
				bool block_has_playable = false;
				bool inside_block = false;
				sm_item_color_t block_color = sm_item_color_t::SM_COLOR_NONE;
			};

			std::vector<visible_entry_t> visible;
			visible.reserve(snap.playlist.size());

			// Optional block-focused tab range
			size_t iter_start = 0;
			size_t iter_end = snap.playlist.size();
			bool block_tab_focused = false;
			if (!active_tab_block_id_.empty()) {
				const int bidx = sm_playlist_find_block_index_by_id(snap.playlist, active_tab_block_id_);
				if (bidx >= 0) {
					const sm_block_range_t br = sm_playlist_find_block_range(snap.playlist, bidx);
					if (br.header_index >= 0) {
						iter_start = static_cast<size_t>(br.header_index);
						iter_end = static_cast<size_t>(br.end_index);
						block_tab_focused = true;
					}
				}
			}

			int playable_num = 0;
			bool inside_collapsed_block = false;
			bool cur_inside_block = false;
			sm_item_color_t cur_block_color = sm_item_color_t::SM_COLOR_NONE;
			for (size_t i = iter_start; i < iter_end; ++i) {
				const auto &item = snap.playlist[i];
				if (item.item_type == sm_item_type_t::SM_ITEM_HEADER) {
					cur_inside_block = true;
					cur_block_color = item.color_tag;
					inside_collapsed_block = (!any_filter_active && !block_tab_focused && item.header_collapsed);
					if (any_filter_active) {
						bool has_match = false;
						for (size_t j = i + 1; j < iter_end; ++j) {
							if (snap.playlist[j].item_type == sm_item_type_t::SM_ITEM_HEADER)
								break;
							if (item_matches_filter(snap.playlist[j])) {
								has_match = true;
								break;
							}
						}
						if (!has_match)
							continue;
					}
					visible_entry_t ve;
					ve.playlist_index = i;
					ve.block_duration_ms = sm_playlist_compute_block_duration_ms(
						snap.playlist, i,
						[&](const std::string &p) { return probe_cache.cached_duration_ms(p); });
					for (size_t j = i + 1; j < snap.playlist.size(); ++j) {
						if (snap.playlist[j].item_type == sm_item_type_t::SM_ITEM_HEADER)
							break;
						++ve.block_item_count;
						if (!snap.active_item_id.empty() &&
						    snap.playlist[j].id == snap.active_item_id) {
							ve.block_active_pos = ve.block_item_count;
						}
					}
					ve.block_has_playable = (sm_playlist_find_first_playable_in_block(
									 snap.playlist, static_cast<int>(i), nullptr) >= 0);
					visible.push_back(std::move(ve));
					continue;
				}

				++playable_num;
				const sm_media_probe_result_t probe =
					probe_cache.request_or_get(item.file_path, item.trim_in_ms, want_thumbs);
				if (inside_collapsed_block)
					continue;
				if (any_filter_active && !item_matches_filter(item))
					continue;

				visible_entry_t ve;
				ve.playlist_index = i;
				ve.playable_number = playable_num;
				ve.occ_info = sm_playlist_get_occurrence_info(snap.playlist, i);
				ve.probe = probe;
				ve.inside_block = cur_inside_block;
				ve.block_color = cur_block_color;
				visible.push_back(std::move(ve));
			}

			// Build structural fingerprint so probe updates, played flips, NEXT changes, and tally
			// reconcile in-place with ZERO widget destruction or scroll jumping!
			std::string structure_key;
			structure_key.reserve(256 + visible.size() * 64);
			structure_key += snap.scene_name + "|" + snap.source_uuid + "|" + active_tab_block_id_ + "|";
			structure_key += std::to_string(static_cast<int>(appear.density));
			structure_key += appear.show_row_index ? '1' : '0';
			structure_key += want_thumbs ? '1' : '0';
			structure_key += appear.show_row_pgm_btn ? '1' : '0';
			structure_key += appear.show_row_metadata ? '1' : '0';
			structure_key += appear.show_row_duration ? '1' : '0';
			structure_key += appear.show_played_state ? '1' : '0';
			structure_key += appear.show_color_tags ? '1' : '0';
			structure_key += appear.show_cue_preview ? '1' : '0';
			structure_key += appear.show_row_actions_on_hover ? '1' : '0';
			structure_key += appear.show_next_indicator ? '1' : '0';
			for (const auto &ve : visible) {
				const auto &it = snap.playlist[ve.playlist_index];
				structure_key += ";";
				structure_key += it.id;
				structure_key += ":";
				structure_key += std::to_string(static_cast<int>(it.item_type));
				structure_key += ":";
				structure_key += (it.header_collapsed ? '1' : '0');
				structure_key += (ve.probe.state == sm_probe_state_t::Missing ? 'M' : 'R');
				structure_key += std::to_string(static_cast<int>(it.color_tag));
				structure_key += ':';
				structure_key += (ve.inside_block ? 'B' : 'b');
				structure_key += std::to_string(static_cast<int>(ve.block_color));
				structure_key += std::to_string(static_cast<int>(it.scale_mode));
				structure_key += std::to_string(static_cast<int>(it.end_behavior));
				structure_key += (it.trim_in_ms > 0 || it.trim_out_ms > 0) ? 'T' : 't';
				structure_key += std::to_string(it.crossfade_ms);
				structure_key += ':';
				structure_key += std::to_string(static_cast<int>(it.transition_type));
				structure_key += ':';
				structure_key += std::to_string(it.speed_percent);
				structure_key += ':';
				structure_key += std::to_string(it.still_duration_ms);
				structure_key += it.loop ? 'L' : 'l';
				structure_key += it.use_custom_overlay ? 'O' : 'o';
				structure_key += it.stop_stream_on_end ? 'S' : 's';
				structure_key += ':';
				structure_key += std::to_string(static_cast<int>(it.block_end_action));
				structure_key += ':';
				structure_key += std::to_string(ve.occ_info.total_occurrences);
				structure_key += "|" + it.target_scene_on_end + "|" + it.block_end_target_scene + "|" + it.note;
			}

			const bool active_is_playing =
				(snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
				 snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_OPENING);
			const bool active_is_paused = (snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
			int active_permille = 0;
			if (snap.media.duration_ms > 0) {
				active_permille = static_cast<int>(
					std::clamp<int64_t>((snap.media.position_ms * 1000) / snap.media.duration_ms, 0,
							    1000));
			}
			const QString active_accent = resolve_tally_accent(snap);

			if (!last_structure_key_.empty() && structure_key == last_structure_key_ &&
			    visible.size() == row_widgets_.size()) {
				bool all_valid = true;
				for (size_t k = 0; k < visible.size(); ++k) {
					if (!row_widgets_[k] ||
					    row_widgets_[k]->item_id() != snap.playlist[visible[k].playlist_index].id) {
						all_valid = false;
						break;
					}
				}
				if (all_valid) {
					for (size_t k = 0; k < visible.size(); ++k) {
						const auto &ve = visible[k];
						const auto &item = snap.playlist[ve.playlist_index];
						const bool is_sel = is_item_selected(item.id);
						if (row_widgets_[k]->is_header()) {
							auto *hdr = static_cast<sm_header_row_widget_t *>(
								row_widgets_[k].data());
							const bool is_act_blk =
								(!snap.active_block_id.empty() &&
								 item.id == snap.active_block_id &&
								 (active_is_playing || active_is_paused));
							hdr->apply_incremental_update(item, ve.block_duration_ms,
										      ve.block_item_count,
										      ve.block_active_pos, is_sel,
										      is_act_blk,
										      ve.block_has_playable);
						} else {
							auto *row = static_cast<sm_playlist_row_widget_t *>(
								row_widgets_[k].data());
							const bool is_active =
								(!snap.active_item_id.empty() &&
								 item.id == snap.active_item_id);
							const sm_row_tally_state_t row_tally =
								sm_compute_row_tally_state(is_active, active_is_playing,
											   active_is_paused,
											   snap.in_program);
							const bool is_next =
								(!snap.resolved_next_item_id.empty() &&
								 item.id == snap.resolved_next_item_id);
							const bool is_queued =
								(!snap.queued_next_item_id.empty() &&
								 item.id == snap.queued_next_item_id);
							row->apply_incremental_update(
								item, ve.playable_number, ve.occ_info, row_tally,
								is_active && active_is_playing, is_next, is_queued,
								is_sel, ve.probe);
							if (row_tally != sm_row_tally_state_t::SM_ROW_TALLY_IDLE)
								row->set_progress_permille(active_permille,
											   active_accent);
						}
					}
					update_batch_bar();
					update_rundown_footer(snap);
					if (prev_scene != snap.scene_name || prev_source != snap.source_uuid)
						last_scrolled_active_id_.clear();
					maybe_auto_scroll_to_active_item(snap.active_item_id);
					return;
				}
			}

			// Structural rebuild
			last_structure_key_ = std::move(structure_key);
			row_widgets_.clear();
			while (QLayoutItem *child = list_layout_->takeAt(0)) {
				if (QWidget *w = child->widget()) {
					w->hide();
					w->setParent(nullptr);
					w->deleteLater();
				}
				delete child;
			}

			for (const auto &ve : visible) {
				const auto &item = snap.playlist[ve.playlist_index];
				const bool is_selected = is_item_selected(item.id);

				if (item.item_type == sm_item_type_t::SM_ITEM_HEADER) {
					const bool is_act_blk = (!snap.active_block_id.empty() &&
								 item.id == snap.active_block_id &&
								 (active_is_playing || active_is_paused));
					auto *hdr = new sm_header_row_widget_t(
						item, ve.block_duration_ms, ve.block_item_count, ve.block_active_pos,
						is_selected, is_act_blk, ve.block_has_playable, appear,
						[this, id = item.id]() {
							sm_target_toggle_header_collapsed(current_target(), id);
						},
						[this, id = item.id]() {
							sm_target_play_block(current_target(), id);
						},
						[this, id = item.id]() {
							sm_target_play_block_to_program(current_target(), id);
						},
						[this, id = item.id]() { prompt_and_add_videos(id); },
						[this, id = item.id]() { edit_header_by_id(id); },
						[this, id = item.id]() { confirm_and_remove_block_by_id(id); },
						[this, id = item.id](const QPoint &global_pos) {
							open_header_context_menu(id, global_pos);
						},
						list_container_);
					row_widgets_.push_back(hdr);
					list_layout_->addWidget(hdr);
					continue;
				}

				const bool is_active = (!snap.active_item_id.empty() && item.id == snap.active_item_id);
				const sm_row_tally_state_t row_tally = sm_compute_row_tally_state(
					is_active, active_is_playing, active_is_paused, snap.in_program);
				const bool is_next = (!snap.resolved_next_item_id.empty() &&
						      item.id == snap.resolved_next_item_id);
				const bool is_queued = (!snap.queued_next_item_id.empty() &&
							item.id == snap.queued_next_item_id);
				std::function<void()> on_cue_cb;
#if defined(SM_ENABLE_CUE_PREVIEW)
				if (appear.show_cue_preview && cue_preview_ &&
				    item.item_type == sm_item_type_t::SM_ITEM_VIDEO) {
					on_cue_cb = [this, id = item.id]() {
						select_single_item(id);
						cue_preview_item_by_id(id);
					};
				}
#endif
				auto *row = new sm_playlist_row_widget_t(
					item, ve.playable_number, ve.occ_info, ve.inside_block, ve.block_color,
					want_thumbs, row_tally, is_active && active_is_playing, is_next, is_queued,
					is_selected, appear, ve.probe,
					[this, id = item.id](Qt::KeyboardModifiers mods) {
						handle_row_click(id, mods);
					},
					[this, id = item.id]() {
						select_single_item(id);
						play_item_with_configured_action(id);
					},
					[this, id = item.id]() {
						select_single_item(id);
						play_or_toggle_item(id);
					},
					[this, id = item.id]() {
						select_single_item(id);
						sm_target_play_item_to_program(current_target(), id);
					},
					std::move(on_cue_cb),
					[this, id = item.id]() {
						select_single_item(id);
						rename_occurrence_by_id(id);
					},
					[this, id = item.id]() {
						select_single_item(id);
						open_item_editor_by_id(id);
					},
					[this, id = item.id]() {
						select_single_item(id);
						relocate_item_by_id(id);
					},
					[this, id = item.id]() { confirm_and_remove_item_by_id(id); },
					[this, id = item.id](const QPoint &global_pos) {
						open_row_context_menu_by_id(id, global_pos);
					},
					list_container_);
				if (row_tally != sm_row_tally_state_t::SM_ROW_TALLY_IDLE)
					row->set_progress_permille(active_permille, active_accent);
				row_widgets_.push_back(row);
				list_layout_->addWidget(row);
			}

			list_layout_->addStretch(1);
			update_batch_bar();
			update_rundown_footer(snap);

			if (prev_scene != snap.scene_name || prev_source != snap.source_uuid)
				last_scrolled_active_id_.clear();
			const bool should_scroll_active =
				!snap.active_item_id.empty() && snap.active_item_id != last_scrolled_active_id_;
			if (should_scroll_active) {
				maybe_auto_scroll_to_active_item(snap.active_item_id);
			} else if (prev_scroll > 0 && prev_scene == snap.scene_name &&
				   prev_source == snap.source_uuid && list_scroll_) {
				QPointer<QScrollArea> scroll_ptr(list_scroll_);
				QTimer::singleShot(0, this, [scroll_ptr, prev_scroll]() {
					if (scroll_ptr && scroll_ptr->verticalScrollBar())
						scroll_ptr->verticalScrollBar()->setValue(prev_scroll);
				});
			}
			return;
		}

		// Empty / no-source state rebuild
		last_structure_key_.clear();
		row_widgets_.clear();
		while (QLayoutItem *child = list_layout_->takeAt(0)) {
			if (QWidget *w = child->widget()) {
				w->hide();
				w->setParent(nullptr);
				w->deleteLater();
			}
			delete child;
		}

		if (!snap.has_source && on_pinned_tab) {
			auto *disc_card = new QFrame(list_container_);
			disc_card->setFrameShape(QFrame::StyledPanel);
			disc_card->setStyleSheet(
				"QFrame { border: 1px dashed #b54545; border-radius: 6px; "
				"background-color: rgba(217, 67, 54, 0.08); }");
			auto *disc_layout = new QVBoxLayout(disc_card);
			disc_layout->setContentsMargins(10, 12, 10, 12);
			disc_layout->setSpacing(8);

			auto *disc_title =
				new QLabel(QString::fromUtf8(obs_module_text("DockTabDisconnectedTitle")), disc_card);
			disc_title->setAlignment(Qt::AlignCenter);
			disc_title->setWordWrap(true);
			disc_title->setStyleSheet(
				"border: none; background: transparent; font-weight: 700; font-size: 12px; color: #feb2b2;");
			disc_layout->addWidget(disc_title);

			QString tab_label_disp = QString::fromUtf8(selected_scene_name_.c_str());
			const sm_global_config_t gcfg = sm_global_config_get();
			for (const auto &t : gcfg.dock_tabs) {
				if (t.id == active_tab_id_) {
					tab_label_disp = QString::fromUtf8(t.title.c_str());
					break;
				}
			}
			auto *disc_desc = new QLabel(
				QString::fromUtf8(obs_module_text("DockTabDisconnectedDesc")).arg(tab_label_disp),
				disc_card);
			disc_desc->setAlignment(Qt::AlignCenter);
			disc_desc->setWordWrap(true);
			disc_desc->setStyleSheet(
				"border: none; background: transparent; color: #cbd5e1; font-size: 11px;");
			disc_layout->addWidget(disc_desc);

			auto *reconn_btn =
				new QPushButton(QString::fromUtf8(obs_module_text("DockTabReconnectBtn")), disc_card);
			reconn_btn->setFixedHeight(28);
			reconn_btn->setFocusPolicy(Qt::NoFocus);
			reconn_btn->setStyleSheet(
				"QPushButton { background-color: #2b6cb0; color: #ffffff; font-weight: 600; "
				"padding: 4px 12px; min-width: 0px; border-radius: 4px; }"
				"QPushButton:hover { background-color: #3182ce; }");
			QObject::connect(reconn_btn, &QPushButton::clicked,
					 [this]() { reconnect_pinned_tab(active_tab_id_); });
			disc_layout->addWidget(reconn_btn);

			auto *close_tab_btn =
				new QPushButton(QString::fromUtf8(obs_module_text("DockTabCloseBtn")), disc_card);
			close_tab_btn->setFixedHeight(26);
			close_tab_btn->setFocusPolicy(Qt::NoFocus);
			close_tab_btn->setStyleSheet(
				"QPushButton { padding: 4px 12px; min-width: 0px; border-radius: 4px; }");
			QObject::connect(close_tab_btn, &QPushButton::clicked,
					 [this]() { close_pinned_tab(active_tab_id_); });
			disc_layout->addWidget(close_tab_btn);

			list_layout_->addWidget(disc_card);
		} else if (!snap.has_source) {
			auto *cta_card = new QFrame(list_container_);
			cta_card->setFrameShape(QFrame::StyledPanel);
			cta_card->setStyleSheet(
				"QFrame { border: 1px dashed #4a5568; border-radius: 6px; "
				"background-color: rgba(255, 255, 255, 0.03); }");
			auto *cta_layout = new QVBoxLayout(cta_card);
			cta_layout->setContentsMargins(10, 12, 10, 12);
			cta_layout->setSpacing(8);

			auto *cta_title = new QLabel(QString::fromUtf8(obs_module_text("DockNoSourceTitle")), cta_card);
			cta_title->setAlignment(Qt::AlignCenter);
			cta_title->setWordWrap(true);
			cta_title->setStyleSheet(
				"border: none; background: transparent; font-weight: 700; font-size: 12px;");
			cta_layout->addWidget(cta_title);

			const QString scene_display = snap.scene_name.empty()
							      ? QString("-")
							      : QString::fromUtf8(snap.scene_name.c_str());
			auto *cta_desc = new QLabel(
				QString::fromUtf8(obs_module_text("DockNoSourceDescription")).arg(scene_display),
				cta_card);
			cta_desc->setAlignment(Qt::AlignCenter);
			cta_desc->setWordWrap(true);
			cta_desc->setStyleSheet(
				"border: none; background: transparent; color: #9aa3b2; font-size: 11px;");
			cta_layout->addWidget(cta_desc);

			auto *create_btn =
				new QPushButton(QString::fromUtf8(obs_module_text("DockBtnCreateSource")), cta_card);
			create_btn->setFixedHeight(30);
			create_btn->setFocusPolicy(Qt::NoFocus);
			create_btn->setStyleSheet(
				"QPushButton { background-color: #2b6cb0; color: #ffffff; font-weight: 600; "
				"padding: 4px 12px; min-width: 0px; border-radius: 4px; }"
				"QPushButton:hover { background-color: #3182ce; }");
			QObject::connect(create_btn, &QPushButton::clicked, [this]() {
				if (sm_target_ensure_source(current_target()))
					request_refresh();
			});
			cta_layout->addWidget(create_btn);

			auto *create_add_btn = new QPushButton(
				QString::fromUtf8(obs_module_text("DockBtnCreateAndAddVideos")), cta_card);
			create_add_btn->setFixedHeight(28);
			create_add_btn->setFocusPolicy(Qt::NoFocus);
			create_add_btn->setStyleSheet(
				"QPushButton { padding: 4px 12px; min-width: 0px; border-radius: 4px; }");
			QObject::connect(create_add_btn, &QPushButton::clicked, [this]() { prompt_and_add_videos(); });
			cta_layout->addWidget(create_add_btn);

			list_layout_->addWidget(cta_card);
		} else {
			auto *empty_lbl = new QLabel(QString::fromUtf8(obs_module_text("DockDropHint")),
						     list_container_);
			empty_lbl->setWordWrap(true);
			empty_lbl->setAlignment(Qt::AlignCenter);
			empty_lbl->setStyleSheet("color: #8f98a8; padding: 18px;");
			list_layout_->addWidget(empty_lbl);
		}
		list_layout_->addStretch(1);
		update_batch_bar();
		update_rundown_footer(snap);
	}

protected:
	void resizeEvent(QResizeEvent *event) override
	{
		QWidget::resizeEvent(event);
		update_time_label_visibility();
		const bool narrow = (width() > 0 && width() < 300);
		if (narrow != last_narrow_dock_) {
			last_narrow_dock_ = narrow;
			request_refresh();
		}
	}

	void dragEnterEvent(QDragEnterEvent *event) override
	{
		if (event->mimeData() && event->mimeData()->hasFormat(SM_MIME_ITEM_ID)) {
			event->acceptProposedAction();
			return;
		}
		const auto media = sm_drop_filter_compatible_media(extract_local_paths(event->mimeData()));
		if (!media.empty())
			event->acceptProposedAction();
		else
			event->ignore();
	}

	void dragMoveEvent(QDragMoveEvent *event) override
	{
		if (event->mimeData() && event->mimeData()->hasFormat(SM_MIME_ITEM_ID)) {
			update_drop_highlight(event->position().toPoint());
			event->acceptProposedAction();
			return;
		}
		const auto media = sm_drop_filter_compatible_media(extract_local_paths(event->mimeData()));
		if (!media.empty()) {
			std::string hl_header_id;
			resolve_drop_target_block_id(event->position().toPoint(), &hl_header_id);
			highlight_block_header(hl_header_id);
			event->acceptProposedAction();
		} else {
			clear_drop_highlights();
			event->ignore();
		}
	}

	void dragLeaveEvent(QDragLeaveEvent *event) override
	{
		clear_drop_highlights();
		QWidget::dragLeaveEvent(event);
	}

	void dropEvent(QDropEvent *event) override
	{
		clear_drop_highlights();
		if (event->mimeData() && event->mimeData()->hasFormat(SM_MIME_ITEM_ID)) {
			const std::string dragged_id = event->mimeData()->data(SM_MIME_ITEM_ID).toStdString();
			if (!dragged_id.empty() && list_container_ && !row_widgets_.empty()) {
				const QPoint container_pos =
					list_container_->mapFrom(this, event->position().toPoint());
				int first_valid = -1;
				int hovered_row = -1;
				for (size_t i = 0; i < row_widgets_.size(); ++i) {
					if (!row_widgets_[i])
						continue;
					if (first_valid < 0)
						first_valid = static_cast<int>(i);
					if (container_pos.y() > row_widgets_[i]->geometry().center().y())
						hovered_row = static_cast<int>(i);
				}
				const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
				int dragged_full_idx = -1;
				for (size_t k = 0; k < snap.playlist.size(); ++k) {
					if (snap.playlist[k].id == dragged_id) {
						dragged_full_idx = static_cast<int>(k);
						break;
					}
				}
				if (dragged_full_idx >= 0 && first_valid >= 0) {
					const bool dragged_is_header =
						(snap.playlist[static_cast<size_t>(dragged_full_idx)].item_type ==
						 sm_item_type_t::SM_ITEM_HEADER);
					int full_target_idx = 0;
					if (hovered_row < 0) {
						// Dropped above the first visible row's center
						const std::string first_id =
							row_widgets_[static_cast<size_t>(first_valid)]->item_id();
						for (size_t k = 0; k < snap.playlist.size(); ++k) {
							if (snap.playlist[k].id == first_id) {
								full_target_idx = static_cast<int>(k);
								break;
							}
						}
					} else {
						const std::string anchor_id =
							row_widgets_[static_cast<size_t>(hovered_row)]->item_id();
						int anchor_full_idx = -1;
						for (size_t k = 0; k < snap.playlist.size(); ++k) {
							if (snap.playlist[k].id == anchor_id) {
								anchor_full_idx = static_cast<int>(k);
								break;
							}
						}
						if (anchor_full_idx >= 0) {
							if (dragged_is_header) {
								full_target_idx = anchor_full_idx;
							} else {
								// If moving upward, place immediately after anchor; if downward,
								// erasing dragged item shifts anchor down by 1 so anchor_full_idx
								// becomes the slot right after anchor.
								full_target_idx = (dragged_full_idx > anchor_full_idx)
											  ? (anchor_full_idx + 1)
											  : anchor_full_idx;
							}
						}
					}
					sm_target_reorder_item(current_target(), dragged_id, full_target_idx);
				}
				event->acceptProposedAction();
				return;
			}
		}

		const auto media = sm_drop_filter_compatible_media(extract_local_paths(event->mimeData()));
		if (media.empty()) {
			event->ignore();
			return;
		}
		event->acceptProposedAction();
		// Dropping onto the Dock targets hovered block (if any), active block tab, and duplicate policy
		const std::string drop_block_id = resolve_drop_target_block_id(event->position().toPoint());
		add_media_files_with_policy(media, drop_block_id);
	}

	void keyPressEvent(QKeyEvent *event) override
	{
		if (!event || !sm_global_config_get().dock_keyboard_shortcuts) {
			QWidget::keyPressEvent(event);
			return;
		}
		if (search_edit_ && search_edit_->hasFocus()) {
			QWidget::keyPressEvent(event);
			return;
		}

		if (event->key() == Qt::Key_F2 && !selected_item_id_.empty()) {
			rename_occurrence_by_id(selected_item_id_);
			event->accept();
			return;
		} else if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_A) {
			select_all_visible_playable();
			event->accept();
			return;
		} else if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_E &&
			   !selected_item_id_.empty()) {
			open_item_editor_by_id(selected_item_id_);
			event->accept();
			return;
		} else if (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down) {
			const int dir = (event->key() == Qt::Key_Up) ? -1 : 1;
			if (event->modifiers() & Qt::AltModifier) {
				if (!selected_item_id_.empty())
					sm_target_move_item(current_target(), selected_item_id_, dir);
			} else {
				navigate_selection_vertical(dir, (event->modifiers() & Qt::ShiftModifier) != 0);
			}
			event->accept();
			return;
		} else if (event->key() == Qt::Key_Delete && (!selected_item_ids_.empty() || !selected_item_id_.empty())) {
			if (selected_item_ids_.size() >= 2) {
				confirm_and_remove_selected_items();
				event->accept();
				return;
			}
			const std::string target_id =
				!selected_item_id_.empty() ? selected_item_id_ : *selected_item_ids_.begin();
			const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
			for (const auto &it : snap.playlist) {
				if (it.id == target_id) {
					if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
						confirm_and_remove_block_by_id(it.id);
					else
						confirm_and_remove_item(it.id, it.title);
					event->accept();
					return;
				}
			}
		} else if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) &&
			   !selected_item_id_.empty()) {
			play_item_with_configured_action(selected_item_id_);
			event->accept();
			return;
		} else if (event->key() == Qt::Key_Space) {
			sm_target_play_pause_toggle(current_target());
			event->accept();
			return;
		}

		QWidget::keyPressEvent(event);
	}

private:
	struct sm_modal_guard_t {
		sm_drop_dock_widget_t *dock = nullptr;
		explicit sm_modal_guard_t(sm_drop_dock_widget_t *d) : dock(d)
		{
			if (dock)
				++dock->modal_depth_;
		}
		~sm_modal_guard_t()
		{
			if (dock) {
				dock->modal_depth_ = std::max(0, dock->modal_depth_ - 1);
				if (dock->modal_depth_ == 0 && dock->deferred_refresh_pending_)
					dock->request_refresh();
			}
		}
		sm_modal_guard_t(const sm_modal_guard_t &) = delete;
		sm_modal_guard_t &operator=(const sm_modal_guard_t &) = delete;
	};

	sm_dock_target_t current_target() const { return sm_dock_target_t{selected_scene_name_, selected_source_uuid_}; }

	void play_or_toggle_item(std::string id)
	{
		if (id.empty())
			return;
		const sm_scene_dock_snapshot_t cur = sm_target_get_snapshot(current_target());
		const bool is_active = (!cur.active_item_id.empty() && cur.active_item_id == id);
		const bool is_playing_or_opening =
			(cur.media.state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
			 cur.media.state == sm_playback_state_t::SM_MEDIA_STATE_OPENING);
		const bool is_paused = (cur.media.state == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
		if (sm_decide_row_play_action(is_active, is_playing_or_opening, is_paused) ==
		    sm_row_play_action_t::SM_ROW_ACTION_TOGGLE_PLAY_PAUSE) {
			sm_target_play_pause_toggle(current_target());
			return;
		}
		sm_target_play_item(current_target(), id);
	}

	bool find_playlist_item(const std::string &id, sm_playlist_item_t &out) const
	{
		if (id.empty())
			return false;
		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
		for (const auto &it : snap.playlist) {
			if (it.id == id) {
				out = it;
				return true;
			}
		}
		return false;
	}

	void open_item_editor_by_id(std::string id)
	{
		sm_playlist_item_t item;
		if (find_playlist_item(id, item) && item.item_type != sm_item_type_t::SM_ITEM_HEADER)
			open_item_editor(item);
	}

#if defined(SM_ENABLE_CUE_PREVIEW)
	void cue_preview_item_by_id(std::string id)
	{
		sm_playlist_item_t item;
		if (cue_preview_ && find_playlist_item(id, item) && item.item_type != sm_item_type_t::SM_ITEM_HEADER)
			cue_preview_->load_item(item);
	}
#endif

	void relocate_item_by_id(std::string id)
	{
		sm_playlist_item_t item;
		if (find_playlist_item(id, item))
			relocate_item(item.id, item.file_path);
	}

	void confirm_and_remove_item_by_id(std::string id)
	{
		sm_playlist_item_t item;
		if (find_playlist_item(id, item))
			confirm_and_remove_item(item.id, item.title);
	}

	void open_row_context_menu_by_id(std::string id, const QPoint &global_pos)
	{
		sm_playlist_item_t item;
		if (find_playlist_item(id, item))
			open_row_context_menu(item, global_pos);
	}

	void switch_active_block_tab_if_scoped(const std::string &new_block_id, const std::string &new_block_title)
	{
		if (active_tab_block_id_.empty() || new_block_id.empty())
			return;
		active_tab_block_id_ = new_block_id;
		sm_global_config_t cfg = sm_global_config_get();
		for (auto &t : cfg.dock_tabs) {
			if (t.id == active_tab_id_) {
				t.block_id = new_block_id;
				if (!new_block_title.empty())
					t.title = new_block_title;
				break;
			}
		}
		sm_global_config_set(cfg);
		sm_global_config_save_default();
		last_tab_bar_key_.clear();
	}

	QString format_source_profile_tooltip(const sm_scene_dock_snapshot_t &snap) const
	{
		const char *role_key = "SourceProfileRoleCustom";
		if (snap.source_role == sm_source_role_t::SM_ROLE_INDIVIDUAL)
			role_key = "SourceProfileRoleSegments";
		else if (snap.source_role == sm_source_role_t::SM_ROLE_SEQUENCES)
			role_key = "SourceProfileRoleIntervals";

		const char *leave_key = "SceneLeaveInherit";
		switch (snap.scene_leave_action) {
		case sm_scene_leave_action_t::SM_SCENE_LEAVE_STOP:
			leave_key = "SceneLeaveStop";
			break;
		case sm_scene_leave_action_t::SM_SCENE_LEAVE_PAUSE:
			leave_key = "SceneLeavePause";
			break;
		case sm_scene_leave_action_t::SM_SCENE_LEAVE_CONTINUE:
			leave_key = "SceneLeaveContinue";
			break;
		case sm_scene_leave_action_t::SM_SCENE_LEAVE_INHERIT_GLOBAL:
		default:
			leave_key = "SceneLeaveInherit";
			break;
		}
		const QString yes_str("On");
		const QString no_str("Off");
		return QString::fromUtf8(obs_module_text("DockSourceConfigRichTooltip"))
			.arg(QString::fromUtf8(snap.source_name.c_str()),
			     QString::fromUtf8(obs_module_text(role_key)),
			     snap.sequential_playback ? yes_str : no_str,
			     snap.playlist_loop ? yes_str : no_str,
			     snap.isolate_blocks ? yes_str : no_str,
			     QString::fromUtf8(obs_module_text(leave_key)));
	}

	void prompt_and_insert_header(int insert_index = -1, const std::vector<std::string> &move_ids_after = {})
	{
		sm_modal_guard_t guard(this);
		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
		sm_playlist_item_t init;
		init.item_type = sm_item_type_t::SM_ITEM_HEADER;
		init.title = obs_module_text("DockBlockDefaultTitle");
		init.color_tag = sm_item_color_t::SM_COLOR_BLUE;
		init.block_sequential = true;
		sm_block_header_dialog_t dlg(init, snap.playlist, nullptr, this);
		if (dlg.exec() == QDialog::Accepted) {
			sm_playlist_item_t res = dlg.result_item();
			if (sm_target_insert_header_item(current_target(), res.title, res.color_tag, insert_index)) {
				const sm_scene_dock_snapshot_t after = sm_target_get_snapshot(current_target());
				// Apply extended block properties to the newly inserted header
				for (auto it = after.playlist.rbegin(); it != after.playlist.rend(); ++it) {
					if (it->item_type == sm_item_type_t::SM_ITEM_HEADER && it->title == res.title) {
						res.id = it->id;
						sm_target_upsert_item(current_target(), res, false);
						if (!move_ids_after.empty())
							sm_target_move_items_to_block(current_target(), move_ids_after,
										      res.id);
						switch_active_block_tab_if_scoped(res.id, res.title);
						break;
					}
				}
			}
			deferred_refresh_pending_ = true;
		}
	}

	void edit_header_by_id(std::string id)
	{
		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
		sm_playlist_item_t item;
		bool found = false;
		for (const auto &it : snap.playlist) {
			if (it.id == id && it.item_type == sm_item_type_t::SM_ITEM_HEADER) {
				item = it;
				found = true;
				break;
			}
		}
		if (!found)
			return;
		sm_modal_guard_t guard(this);
		sm_block_header_dialog_t dlg(
			item, snap.playlist, [this, id]() { save_block_as_template(id); }, this);
		if (dlg.exec() == QDialog::Accepted) {
			sm_target_upsert_item(current_target(), dlg.result_item(), false);
			deferred_refresh_pending_ = true;
		}
	}

	void open_header_context_menu(std::string id, const QPoint &global_pos)
	{
		sm_playlist_item_t item;
		if (!find_playlist_item(id, item))
			return;
		sm_modal_guard_t guard(this);
		QMenu menu(this);
		QAction *play_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Play, QColor("#e8ecf3"), 14),
						   QString::fromUtf8(obs_module_text("DockBlockCtxPlay")));
		QObject::connect(play_act, &QAction::triggered,
				 [this, id]() { sm_target_play_block(current_target(), id); });

		QAction *pgm_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Play, QColor("#ef4444"), 14),
						  QString::fromUtf8(obs_module_text("DockBlockCtxPlayPgm")));
		QObject::connect(pgm_act, &QAction::triggered,
				 [this, id]() { sm_target_play_block_to_program(current_target(), id); });

		menu.addSeparator();

		QAction *add_videos_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Plus, QColor("#93c5fd"), 14),
							 QString::fromUtf8(obs_module_text("DockBlockCtxAddVideos")));
		QObject::connect(add_videos_act, &QAction::triggered,
				 [this, id]() { prompt_and_add_videos(id); });

		const sm_scene_dock_snapshot_t blk_snap = sm_target_get_snapshot(current_target());
		const int blk_idx = sm_playlist_find_block_index_by_id(blk_snap.playlist, id);
		const sm_block_range_t blk_rng = sm_playlist_find_block_range(blk_snap.playlist, blk_idx);
		const bool can_move_up = (blk_idx > 0);
		const bool can_move_down =
			(blk_idx >= 0 && blk_rng.end_index < static_cast<int>(blk_snap.playlist.size()));

		QAction *move_up_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Up, QColor("#cfd6e2"), 14),
						      QString::fromUtf8(obs_module_text("DockBlockCtxMoveUp")));
		move_up_act->setEnabled(can_move_up);
		QObject::connect(move_up_act, &QAction::triggered,
				 [this, id]() { sm_target_move_item(current_target(), id, -1); });

		QAction *move_down_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Down, QColor("#cfd6e2"), 14),
							QString::fromUtf8(obs_module_text("DockBlockCtxMoveDown")));
		move_down_act->setEnabled(can_move_down);
		QObject::connect(move_down_act, &QAction::triggered,
				 [this, id]() { sm_target_move_item(current_target(), id, 1); });

		std::vector<std::string> block_child_ids;
		bool any_block_played = false;
		if (blk_idx >= 0) {
			for (int k = blk_idx + 1; k < blk_rng.end_index; ++k) {
				const auto &child = blk_snap.playlist[static_cast<size_t>(k)];
				if (child.item_type == sm_item_type_t::SM_ITEM_HEADER)
					break;
				block_child_ids.push_back(child.id);
				if (child.played)
					any_block_played = true;
			}
		}

		QAction *sel_blk_act = menu.addAction(QString::fromUtf8(obs_module_text("DockBlockCtxSelectAll")));
		sel_blk_act->setEnabled(!block_child_ids.empty());
		QObject::connect(sel_blk_act, &QAction::triggered, [this, block_child_ids]() {
			if (block_child_ids.empty())
				return;
			selected_item_ids_.clear();
			for (const auto &cid : block_child_ids)
				selected_item_ids_.insert(cid);
			selected_item_id_ = block_child_ids.front();
			last_clicked_item_id_ = selected_item_id_;
			update_row_selection_visuals();
		});

		QAction *reset_blk_act = menu.addAction(QString::fromUtf8(obs_module_text("DockBlockCtxResetPlayed")));
		reset_blk_act->setEnabled(any_block_played);
		QObject::connect(reset_blk_act, &QAction::triggered,
				 [this, id]() { sm_target_reset_block_played_items(current_target(), id); });

		menu.addSeparator();

		QAction *edit_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Gear, QColor("#cfd6e2"), 14),
						   QString::fromUtf8(obs_module_text("DockBlockRenameAction")));
		QObject::connect(edit_act, &QAction::triggered, [this, id]() { edit_header_by_id(id); });

		QAction *dup_act = menu.addAction(QString::fromUtf8(obs_module_text("DockBlockCtxDuplicate")));
		QObject::connect(dup_act, &QAction::triggered, [this, id]() {
			sm_target_duplicate_block(current_target(), id);
			deferred_refresh_pending_ = true;
		});

		QAction *tpl_act = menu.addAction(QString::fromUtf8(obs_module_text("DockBlockCtxSaveTemplate")));
		QObject::connect(tpl_act, &QAction::triggered, [this, id]() { save_block_as_template(id); });

		QAction *pin_act = menu.addAction(QString::fromUtf8(obs_module_text("DockBlockCtxPinTab")));
		QObject::connect(pin_act, &QAction::triggered, [this, id, title = item.title]() {
			const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
			if (snap.has_source)
				pin_tab_for_target(title, snap.scene_name, snap.source_uuid, id, true);
		});

		QAction *add_act = menu.addAction(QString::fromUtf8(obs_module_text("DockMenuAddBlock")));
		QObject::connect(add_act, &QAction::triggered, [this]() { prompt_and_insert_header(-1); });

		menu.addSeparator();

		QAction *del_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Close, QColor("#ff8a8a"), 14),
						  QString::fromUtf8(obs_module_text("DockBlockRemoveAction")));
		QObject::connect(del_act, &QAction::triggered, [this, id]() { confirm_and_remove_block_by_id(id); });
		menu.exec(global_pos);
	}

	void update_color_filter_btn_visual()
	{
		if (!color_filter_btn_)
			return;
		color_filter_btn_->setIcon(make_color_swatch_icon(filter_color_active_ ? filter_color_
										       : sm_item_color_t::SM_COLOR_NONE));
		if (filter_color_active_) {
			const char *hex = sm_item_color_hex(filter_color_);
			const QString bcol = (hex && hex[0] != '\0') ? QString::fromLatin1(hex) : QString("#60a5fa");
			color_filter_btn_->setStyleSheet(
				QString("QPushButton { padding: 0px; min-width: 0px; border-radius: 4px; "
					"border: 1px solid %1; background-color: rgba(255, 255, 255, 0.14); }")
					.arg(bcol));
		} else {
			color_filter_btn_->setStyleSheet(
				"QPushButton { padding: 0px; min-width: 0px; border-radius: 4px; "
				"border: 1px solid rgba(255, 255, 255, 0.12); "
				"background-color: rgba(255, 255, 255, 0.04); }"
				"QPushButton:hover { background-color: rgba(255, 255, 255, 0.10); }");
		}
	}

	void open_color_filter_menu()
	{
		if (!color_filter_btn_)
			return;
		sm_modal_guard_t guard(this);
		QMenu menu(this);
		QAction *all_act = menu.addAction(make_color_swatch_icon(sm_item_color_t::SM_COLOR_NONE),
						  QString::fromUtf8(obs_module_text("DockFilterColorAll")));
		all_act->setCheckable(true);
		all_act->setChecked(!filter_color_active_);
		QObject::connect(all_act, &QAction::triggered, [this]() {
			filter_color_active_ = false;
			update_color_filter_btn_visual();
			deferred_refresh_pending_ = true;
		});
		menu.addSeparator();
		struct color_entry_t {
			sm_item_color_t color;
			const char *key;
		};
		static constexpr color_entry_t kColors[] = {
			{sm_item_color_t::SM_COLOR_BLUE, "ColorTagBlue"},
			{sm_item_color_t::SM_COLOR_PURPLE, "ColorTagPurple"},
			{sm_item_color_t::SM_COLOR_RED, "ColorTagRed"},
			{sm_item_color_t::SM_COLOR_GREEN, "ColorTagGreen"},
			{sm_item_color_t::SM_COLOR_AMBER, "ColorTagAmber"},
		};
		for (const auto &c : kColors) {
			QAction *a = menu.addAction(make_color_swatch_icon(c.color),
						    QString::fromUtf8(obs_module_text(c.key)));
			a->setCheckable(true);
			a->setChecked(filter_color_active_ && filter_color_ == c.color);
			QObject::connect(a, &QAction::triggered, [this, col = c.color]() {
				filter_color_active_ = true;
				filter_color_ = col;
				update_color_filter_btn_visual();
				deferred_refresh_pending_ = true;
			});
		}
		menu.exec(color_filter_btn_->mapToGlobal(QPoint(0, color_filter_btn_->height())));
	}

	void relocate_item(std::string id, std::string cur_path)
	{
		if (id.empty())
			return;
		sm_modal_guard_t guard(this);
		const QString chosen = QFileDialog::getOpenFileName(
			this, QString::fromUtf8(obs_module_text("VideoFile")), QString::fromUtf8(cur_path.c_str()),
			QString::fromUtf8(obs_module_text("MediaFileFilter")));
		if (chosen.isEmpty())
			return;

		const std::string chosen_utf8 = chosen.toUtf8().constData();
		sm_target_relocate_item_file(current_target(), id, chosen_utf8);
		deferred_refresh_pending_ = true;

		// Smart Batch Relocate: scan remaining missing files for matching filenames in the newly chosen folder
		const std::string new_dir = QFileInfo(chosen).absolutePath().toUtf8().constData();
		if (new_dir.empty())
			return;

		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
		const std::vector<sm_relocate_match_t> siblings = sm_playlist_resolve_relocate_siblings(
			snap.playlist, id,
			[&](const std::string &p) {
				if (p.empty())
					return true;
				return !QFileInfo::exists(QString::fromUtf8(p.c_str()));
			},
			new_dir,
			[](const std::string &candidate) {
				const QFileInfo fi(QString::fromUtf8(candidate.c_str()));
				return fi.exists() && fi.isFile();
			});

		if (!siblings.empty()) {
			QStringList preview_names;
			const size_t limit = std::min<size_t>(siblings.size(), 6);
			for (size_t i = 0; i < limit; ++i)
				preview_names << "• " + QFileInfo(QString::fromUtf8(siblings[i].new_file_path.c_str()))
								.fileName();
			if (siblings.size() > limit)
				preview_names << QString("… +%1").arg(static_cast<qulonglong>(siblings.size() - limit));

			QDialog dlg(this);
			dlg.setWindowTitle(QString::fromUtf8(obs_module_text("DockRelocateBatchTitle")));
			dlg.setMinimumWidth(380);
			auto *root = new QVBoxLayout(&dlg);
			root->setSpacing(12);
			auto *lbl = new QLabel(QString::fromUtf8(obs_module_text("DockRelocateBatchMessage"))
						       .arg(static_cast<qulonglong>(siblings.size()))
						       .arg(preview_names.join("\n")),
					       &dlg);
			lbl->setWordWrap(true);
			root->addWidget(lbl);

			auto *btn_row = new QHBoxLayout();
			btn_row->addStretch(1);
			auto *cancel_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemCancelBtn")), &dlg);
			auto *ok_btn =
				new QPushButton(QString::fromUtf8(obs_module_text("DockRelocateBatchConfirmBtn")),
						&dlg);
			ok_btn->setDefault(true);
			QObject::connect(cancel_btn, &QPushButton::clicked, &dlg, &QDialog::reject);
			QObject::connect(ok_btn, &QPushButton::clicked, &dlg, &QDialog::accept);
			btn_row->addWidget(cancel_btn);
			btn_row->addWidget(ok_btn);
			root->addLayout(btn_row);

			if (dlg.exec() == QDialog::Accepted) {
				sm_target_relocate_items_batch(current_target(), siblings);
			}
		}
	}

	void add_media_files_with_policy(const std::vector<std::string> &paths,
					 const std::string &override_block_id = "")
	{
		if (paths.empty())
			return;
		const std::string target_block = !override_block_id.empty() ? override_block_id : active_tab_block_id_;
		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
		std::vector<std::string> filtered;
		bool allow_dups = false;
		if (snap.has_source) {
			sm_modal_guard_t guard(this);
			if (!confirm_duplicate_media_add(this, paths, snap.playlist, target_block,
							 snap.duplicate_policy, filtered, allow_dups)) {
				return;
			}
		} else {
			filtered = paths;
		}
		if (!filtered.empty()) {
			sm_target_add_videos_to_block(current_target(), filtered, false, allow_dups, target_block);
			deferred_refresh_pending_ = true;
		}
	}

	void prompt_and_add_videos(const std::string &target_block_id = "")
	{
		sm_modal_guard_t guard(this);
		const QStringList files = QFileDialog::getOpenFileNames(
			this, QString::fromUtf8(obs_module_text("VideoFile")), QString(),
			QString::fromUtf8(obs_module_text("MediaFileFilter")));
		if (files.isEmpty())
			return;
		std::vector<std::string> paths;
		paths.reserve(static_cast<size_t>(files.size()));
		for (const QString &f : files) {
			const std::string utf8 = f.toUtf8().constData();
			if (sm_drop_is_compatible_media_file(utf8))
				paths.push_back(utf8);
		}
		if (!paths.empty())
			add_media_files_with_policy(paths, target_block_id);
	}

	void persist_target_selection()
	{
		sm_global_config_t cfg = sm_global_config_get();
		cfg.dock_scene_name = selected_scene_name_;
		cfg.dock_source_uuid = selected_source_uuid_;
		if (cfg.dock_mode != sm_dock_mode_t::SM_DOCK_MODE_TABS) {
			cfg.dock_mode = selected_scene_name_.empty() ? sm_dock_mode_t::SM_DOCK_MODE_AUTO
								     : sm_dock_mode_t::SM_DOCK_MODE_FIXED;
		}
		sm_global_config_set(cfg);
		sm_global_config_save_default();
	}

	void sync_target_selectors()
	{
		syncing_ui_ = true;

		if (is_on_pinned_tab()) {
			// Pinned tab directly controls selected_scene_name_ & selected_source_uuid_
			syncing_ui_ = false;
			return;
		}

		const std::vector<std::string> all_scenes = sm_automation_list_obs_scenes();
		const std::vector<std::string> sm_scenes = sm_list_scenes_with_stream_media();
		const sm_global_config_t gcfg = sm_global_config_get();
		if (gcfg.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_AUTO ||
		    (gcfg.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_TABS && active_tab_id_.empty())) {
			selected_scene_name_.clear();
		}
		// Preserve saved target while OBS is still loading the scene collection (all_scenes.empty())
		if (!all_scenes.empty() && !selected_scene_name_.empty()) {
			const bool scene_has_sm =
				std::find(sm_scenes.begin(), sm_scenes.end(), selected_scene_name_) != sm_scenes.end();
			if (!scene_has_sm) {
				selected_scene_name_.clear();
				selected_source_uuid_.clear();
			}
		}

		const std::string active_scene = sm_get_active_scene_name();
		QString auto_label = QString::fromUtf8(obs_module_text("DockSceneAutoFollow"));
		if (!active_scene.empty())
			auto_label += QString(" (%1)").arg(QString::fromUtf8(active_scene.c_str()));

		scene_combo_->clear();
		scene_combo_->addItem(auto_label, QString(""));
		for (const std::string &scene_name : sm_scenes) {
			const QString q_scene = QString::fromUtf8(scene_name.c_str());
			scene_combo_->addItem(q_scene, q_scene);
		}
		const int scene_idx = scene_combo_->findData(QString::fromUtf8(selected_scene_name_.c_str()));
		scene_combo_->setCurrentIndex(scene_idx >= 0 ? scene_idx : 0);

		const std::vector<sm_scene_source_entry_t> sources =
			sm_scene_list_stream_media_sources(selected_scene_name_);
		source_combo_->clear();
		if (sources.empty()) {
			if (!all_scenes.empty())
				selected_source_uuid_.clear();
			source_combo_->addItem(QString::fromUtf8(obs_module_text("DockSourceNoneOption")), QString(""));
			source_combo_->setEnabled(false);
		} else {
			source_combo_->setEnabled(true);
			int chosen_idx = -1;
			for (size_t i = 0; i < sources.size(); ++i) {
				const QString q_name = QString::fromUtf8(sources[i].source_name.c_str());
				const QString q_uuid = QString::fromUtf8(sources[i].source_uuid.c_str());
				source_combo_->addItem(q_name, q_uuid);
				if (!selected_source_uuid_.empty() && sources[i].source_uuid == selected_source_uuid_)
					chosen_idx = static_cast<int>(i);
			}
			if (chosen_idx < 0) {
				chosen_idx = 0;
				selected_source_uuid_ = sources.front().source_uuid;
			}
			source_combo_->setCurrentIndex(chosen_idx);
		}
		// Auto-hide source dropdown when the scene has 0 or 1 StreamMedia source
		source_combo_->setVisible(sources.size() > 1);

		syncing_ui_ = false;
	}

	bool is_item_selected(const std::string &id) const
	{
		if (id.empty())
			return false;
		if (!selected_item_ids_.empty())
			return selected_item_ids_.find(id) != selected_item_ids_.end();
		return id == selected_item_id_;
	}

	void select_single_item(const std::string &id)
	{
		selected_item_id_ = id;
		selected_item_ids_.clear();
		if (!id.empty())
			selected_item_ids_.insert(id);
		last_clicked_item_id_ = id;
		update_row_selection_visuals();
	}

	void handle_row_click(const std::string &id, Qt::KeyboardModifiers mods)
	{
		setFocus();
		if (mods & Qt::ControlModifier) {
			if (selected_item_ids_.empty() && !selected_item_id_.empty())
				selected_item_ids_.insert(selected_item_id_);
			if (selected_item_ids_.find(id) != selected_item_ids_.end()) {
				selected_item_ids_.erase(id);
				if (selected_item_id_ == id)
					selected_item_id_ =
						selected_item_ids_.empty() ? std::string() : *selected_item_ids_.begin();
			} else {
				selected_item_ids_.insert(id);
				selected_item_id_ = id;
			}
			last_clicked_item_id_ = id;
		} else if ((mods & Qt::ShiftModifier) && !last_clicked_item_id_.empty()) {
			int a = -1;
			int b = -1;
			for (size_t i = 0; i < row_widgets_.size(); ++i) {
				if (!row_widgets_[i])
					continue;
				if (row_widgets_[i]->item_id() == last_clicked_item_id_)
					a = static_cast<int>(i);
				if (row_widgets_[i]->item_id() == id)
					b = static_cast<int>(i);
			}
			if (a >= 0 && b >= 0) {
				if (a > b)
					std::swap(a, b);
				selected_item_ids_.clear();
				for (int i = a; i <= b; ++i) {
					if (row_widgets_[static_cast<size_t>(i)] &&
					    !row_widgets_[static_cast<size_t>(i)]->is_header()) {
						selected_item_ids_.insert(
							row_widgets_[static_cast<size_t>(i)]->item_id());
					}
				}
				selected_item_id_ = id;
			} else {
				select_single_item(id);
				return;
			}
		} else {
			select_single_item(id);
			return;
		}
		update_row_selection_visuals();
	}

	void select_all_visible_playable()
	{
		selected_item_ids_.clear();
		for (const QPointer<sm_rundown_entry_widget_t> &row : row_widgets_) {
			if (row && !row->is_header())
				selected_item_ids_.insert(row->item_id());
		}
		if (!selected_item_ids_.empty())
			selected_item_id_ = *selected_item_ids_.begin();
		last_clicked_item_id_ = selected_item_id_;
		update_row_selection_visuals();
	}

	void navigate_selection_vertical(int dir, bool extend_shift)
	{
		std::vector<sm_rundown_entry_widget_t *> playable;
		playable.reserve(row_widgets_.size());
		int cur_pos = -1;
		for (const QPointer<sm_rundown_entry_widget_t> &row : row_widgets_) {
			if (!row || row->is_header() || !row->isVisible())
				continue;
			if (!selected_item_id_.empty() && row->item_id() == selected_item_id_)
				cur_pos = static_cast<int>(playable.size());
			playable.push_back(row.data());
		}
		if (playable.empty())
			return;
		int next_pos = 0;
		if (cur_pos < 0)
			next_pos = (dir < 0) ? (static_cast<int>(playable.size()) - 1) : 0;
		else
			next_pos = std::clamp(cur_pos + (dir < 0 ? -1 : 1), 0, static_cast<int>(playable.size()) - 1);

		sm_rundown_entry_widget_t *next_row = playable[static_cast<size_t>(next_pos)];
		const std::string next_id = next_row->item_id();
		if (extend_shift) {
			if (last_clicked_item_id_.empty())
				last_clicked_item_id_ = !selected_item_id_.empty() ? selected_item_id_ : next_id;
			handle_row_click(next_id, Qt::ShiftModifier);
		} else {
			select_single_item(next_id);
		}
		if (list_scroll_)
			list_scroll_->ensureWidgetVisible(next_row, 0, 24);
	}

	void update_row_selection_visuals()
	{
		for (const QPointer<sm_rundown_entry_widget_t> &row : row_widgets_) {
			if (row)
				row->set_selected(is_item_selected(row->item_id()));
		}
		update_batch_bar();
	}

	void update_batch_bar()
	{
		if (!batch_bar_widget_ || !batch_count_label_)
			return;
		const size_t n = selected_item_ids_.size();
		batch_bar_widget_->setVisible(n >= 2);
		if (n >= 2) {
			batch_count_label_->setText(
				QString::fromUtf8(obs_module_text("DockBatchSelectedCount"))
					.arg(static_cast<qulonglong>(n)));
		}
	}

	void update_rundown_footer(const sm_scene_dock_snapshot_t &snap)
	{
		if (!rundown_footer_label_)
			return;
		const sm_dock_appearance_t appear = sm_global_config_get().dock_appearance;
		if (!appear.show_rundown_footer || !snap.has_source || snap.playlist.empty()) {
			rundown_footer_label_->setVisible(false);
			return;
		}
		auto &probe_cache = sm_media_probe_cache_t::instance();
		const sm_rundown_summary_t sum = sm_compute_rundown_summary(
			snap.playlist, [&](const std::string &path) { return probe_cache.cached_duration_ms(path); });
		QString text = QString::fromUtf8(obs_module_text("DockRundownFooterFormat"))
				       .arg(format_ms(sum.total_effective_ms),
					    format_ms(sum.remaining_effective_ms));

		const std::string block_id = !active_tab_block_id_.empty() ? active_tab_block_id_ : snap.active_block_id;
		if (!block_id.empty()) {
			const int bidx = sm_playlist_find_block_index_by_id(snap.playlist, block_id);
			if (bidx >= 0) {
				const int64_t bdur = sm_playlist_compute_block_duration_ms(
					snap.playlist, static_cast<size_t>(bidx),
					[&](const std::string &path) { return probe_cache.cached_duration_ms(path); });
				if (bdur > 0) {
					text += QString("  ·  %1 %2")
							.arg(QString::fromUtf8(obs_module_text("DockBlockFooterPrefix")),
							     format_ms(bdur));
				}
			}
		}
		rundown_footer_label_->setText(text);
		rundown_footer_label_->setVisible(true);
	}

	void open_batch_editor()
	{
		if (selected_item_ids_.size() < 2)
			return;
		sm_modal_guard_t guard(this);
		std::vector<std::string> ids(selected_item_ids_.begin(), selected_item_ids_.end());
		sm_batch_edit_dialog_t dlg(static_cast<int>(ids.size()), this);
		if (dlg.exec() == QDialog::Accepted) {
			sm_target_batch_update_items(current_target(), ids, dlg.patch());
			deferred_refresh_pending_ = true;
		}
	}

	void confirm_and_remove_selected_items()
	{
		if (selected_item_ids_.empty())
			return;
		std::vector<std::string> ids(selected_item_ids_.begin(), selected_item_ids_.end());
		const QString title = QString::fromUtf8(obs_module_text("DockConfirmRemoveManyTitle"));
		const QString msg = QString::fromUtf8(obs_module_text("DockConfirmRemoveManyMessage"))
					    .arg(static_cast<qulonglong>(ids.size()));
		if (confirm_destructive_action(title, msg)) {
			selected_item_ids_.clear();
			selected_item_id_.clear();
			sm_target_remove_items(current_target(), ids);
		}
	}

	void open_list_empty_context_menu(const QPoint &global_pos)
	{
		sm_modal_guard_t guard(this);
		QMenu menu(this);
		QAction *add_act = menu.addAction(QString::fromUtf8(obs_module_text("DockBtnAdd")));
		QObject::connect(add_act, &QAction::triggered, [this]() { prompt_and_add_videos(); });

		QAction *add_block_act = menu.addAction(QString::fromUtf8(obs_module_text("DockMenuAddBlock")));
		QObject::connect(add_block_act, &QAction::triggered, [this]() { prompt_and_insert_header(-1); });

		QAction *sel_all_act = menu.addAction(QString::fromUtf8(obs_module_text("DockCtxSelectAll")));
		sel_all_act->setEnabled(!row_widgets_.empty());
		QObject::connect(sel_all_act, &QAction::triggered, [this]() { select_all_visible_playable(); });

		menu.addSeparator();

		QAction *reset_played_act = menu.addAction(QString::fromUtf8(obs_module_text("DockMenuResetPlayed")));
		reset_played_act->setEnabled(cached_playlist_size_ > 0);
		QObject::connect(reset_played_act, &QAction::triggered,
				 [this]() { sm_target_reset_played_items(current_target()); });

		QAction *reverify_act = menu.addAction(QString::fromUtf8(obs_module_text("DockMenuReverifyFiles")));
		reverify_act->setEnabled(cached_playlist_size_ > 0);
		QObject::connect(reverify_act, &QAction::triggered, [this]() {
			sm_media_probe_cache_t::instance().invalidate_all();
			deferred_refresh_pending_ = true;
		});

		menu.addSeparator();

		QAction *clear_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Close, QColor("#ff8a8a"), 14),
						    QString::fromUtf8(obs_module_text("DockBtnClear")));
		clear_act->setEnabled(cached_playlist_size_ > 0);
		QObject::connect(clear_act, &QAction::triggered, [this]() {
			if (cached_playlist_size_ == 0)
				return;
			const QString title = QString::fromUtf8(obs_module_text("DockConfirmClearTitle"));
			const QString msg = QString::fromUtf8(obs_module_text("DockConfirmClearMessage"))
						    .arg(static_cast<qulonglong>(cached_playlist_size_));
			if (confirm_destructive_action(title, msg))
				sm_target_clear_playlist(current_target());
		});

		menu.exec(global_pos);
	}

	void open_row_context_menu(sm_playlist_item_t item, const QPoint &global_pos)
	{
		sm_modal_guard_t guard(this);
		if (!is_item_selected(item.id))
			select_single_item(item.id);

		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
		int item_idx = -1;
		for (size_t i = 0; i < snap.playlist.size(); ++i) {
			if (snap.playlist[i].id == item.id) {
				item_idx = static_cast<int>(i);
				break;
			}
		}
		const int total_items = static_cast<int>(snap.playlist.size());

		QMenu menu(this);
		QAction *play_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Play, QColor("#e8ecf3"), 14),
						   QString::fromUtf8(obs_module_text("DockCtxPlayPreview")));
		QObject::connect(play_act, &QAction::triggered,
				 [this, id = item.id]() { play_or_toggle_item(id); });

		QAction *pgm_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Play, QColor("#ef4444"), 14),
						  QString::fromUtf8(obs_module_text("DockCtxPlayProgram")));
		QObject::connect(pgm_act, &QAction::triggered,
				 [this, id = item.id]() { sm_target_play_item_to_program(current_target(), id); });

		const bool is_queued_next = (!snap.queued_next_item_id.empty() && snap.queued_next_item_id == item.id);
		QAction *next_act = menu.addAction(
			make_dock_icon(sm_dock_icon_t::Next, QColor("#81e6d9"), 14),
			QString::fromUtf8(obs_module_text(is_queued_next ? "DockCtxClearPlayNext" : "DockCtxPlayNext")));
		QObject::connect(next_act, &QAction::triggered, [this, id = item.id, is_queued_next]() {
			sm_target_set_queued_next_item(current_target(), is_queued_next ? std::string() : id);
		});

#if defined(SM_ENABLE_CUE_PREVIEW)
		if (sm_global_config_get().dock_appearance.show_cue_preview && cue_preview_ &&
		    item.item_type == sm_item_type_t::SM_ITEM_VIDEO) {
			QAction *cue_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Eye, QColor("#7dd3a0"), 14),
							  QString::fromUtf8(obs_module_text("DockCtxCuePreview")));
			QObject::connect(cue_act, &QAction::triggered, [this, item]() {
				if (cue_preview_)
					cue_preview_->load_item(item);
			});
		}
#endif

		menu.addSeparator();

		QAction *top_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Up, QColor("#cfd6e2"), 14),
						  QString::fromUtf8(obs_module_text("DockCtxMoveTop")));
		top_act->setEnabled(item_idx > 0);
		QObject::connect(top_act, &QAction::triggered,
				 [this, id = item.id]() { sm_target_reorder_item(current_target(), id, 0); });

		QAction *bot_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Down, QColor("#cfd6e2"), 14),
						  QString::fromUtf8(obs_module_text("DockCtxMoveBottom")));
		bot_act->setEnabled(item_idx >= 0 && item_idx + 1 < total_items);
		QObject::connect(bot_act, &QAction::triggered, [this, id = item.id, last = total_items - 1]() {
			if (last >= 0)
				sm_target_reorder_item(current_target(), id, last);
		});

		std::vector<std::string> move_targets;
		if (selected_item_ids_.size() >= 2 && is_item_selected(item.id)) {
			for (const auto &pl_it : snap.playlist) {
				if (pl_it.item_type != sm_item_type_t::SM_ITEM_HEADER &&
				    selected_item_ids_.find(pl_it.id) != selected_item_ids_.end()) {
					move_targets.push_back(pl_it.id);
				}
			}
		} else {
			move_targets.push_back(item.id);
		}
		if (!move_targets.empty()) {
			QMenu *move_blk_menu = menu.addMenu(QString::fromUtf8(obs_module_text("DockCtxMoveToBlock")));
			QAction *out_act = move_blk_menu->addAction(
				QString::fromUtf8(obs_module_text("DockCtxMoveOutsideBlocks")));
			QObject::connect(out_act, &QAction::triggered, [this, move_targets]() {
				sm_target_move_items_to_block(current_target(), move_targets, "");
			});
			bool has_blocks = false;
			for (const auto &pl_it : snap.playlist) {
				if (pl_it.item_type != sm_item_type_t::SM_ITEM_HEADER)
					continue;
				if (!has_blocks) {
					move_blk_menu->addSeparator();
					has_blocks = true;
				}
				QAction *ba = move_blk_menu->addAction(make_color_swatch_icon(pl_it.color_tag),
								       QString::fromUtf8(pl_it.title.c_str()));
				QObject::connect(ba, &QAction::triggered,
						 [this, move_targets, blk_id = pl_it.id]() {
							 sm_target_move_items_to_block(current_target(), move_targets,
										       blk_id);
						 });
			}
			move_blk_menu->addSeparator();
			QAction *new_blk_act =
				move_blk_menu->addAction(QString::fromUtf8(obs_module_text("DockCtxMoveToNewBlock")));
			QObject::connect(new_blk_act, &QAction::triggered, [this, move_targets]() {
				prompt_and_insert_header(-1, move_targets);
			});
		}

		QAction *played_act = menu.addAction(QString::fromUtf8(
			obs_module_text(item.played ? "DockCtxUnmarkPlayed" : "DockCtxMarkPlayed")));
		QObject::connect(played_act, &QAction::triggered, [this, id = item.id, next = !item.played]() {
			sm_target_set_item_played(current_target(), id, next);
		});

		QMenu *color_menu = menu.addMenu(make_color_swatch_icon(item.color_tag),
						 QString::fromUtf8(obs_module_text("DockCtxColorMenu")));
		struct color_entry_t {
			sm_item_color_t color;
			const char *key;
		};
		static constexpr color_entry_t kColors[] = {
			{sm_item_color_t::SM_COLOR_NONE, "ColorTagNone"},
			{sm_item_color_t::SM_COLOR_BLUE, "ColorTagBlue"},
			{sm_item_color_t::SM_COLOR_PURPLE, "ColorTagPurple"},
			{sm_item_color_t::SM_COLOR_RED, "ColorTagRed"},
			{sm_item_color_t::SM_COLOR_GREEN, "ColorTagGreen"},
			{sm_item_color_t::SM_COLOR_AMBER, "ColorTagAmber"},
		};
		for (const auto &c : kColors) {
			QAction *ca = color_menu->addAction(make_color_swatch_icon(c.color),
							    QString::fromUtf8(obs_module_text(c.key)));
			QObject::connect(ca, &QAction::triggered, [this, id = item.id, col = c.color]() {
				sm_batch_item_patch_t patch;
				patch.set_color_tag = true;
				patch.color_tag = col;
				std::vector<std::string> targets;
				if (selected_item_ids_.size() >= 2 && is_item_selected(id))
					targets.assign(selected_item_ids_.begin(), selected_item_ids_.end());
				else
					targets.push_back(id);
				sm_target_batch_update_items(current_target(), targets, patch);
			});
		}

		menu.addSeparator();

		QAction *folder_act = menu.addAction(QString::fromUtf8(obs_module_text("DockCtxOpenFolder")));
		const QFileInfo fi(QString::fromUtf8(item.file_path.c_str()));
		folder_act->setEnabled(!item.file_path.empty() && QFileInfo::exists(fi.absolutePath()));
		QObject::connect(folder_act, &QAction::triggered, [dir = fi.absolutePath()]() {
			if (!dir.isEmpty() && QFileInfo::exists(dir))
				QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
		});

		QAction *reloc_act = menu.addAction(QString::fromUtf8(obs_module_text("DockCtxRelocate")));
		QObject::connect(reloc_act, &QAction::triggered,
				 [this, id = item.id, cur_path = item.file_path]() { relocate_item(id, cur_path); });

		if (selected_item_ids_.size() >= 2) {
			QAction *batch_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Gear, QColor("#60a5fa"), 14),
							    QString::fromUtf8(obs_module_text("DockBatchEditBtn")));
			QObject::connect(batch_act, &QAction::triggered, [this]() { open_batch_editor(); });
		}

		QAction *edit_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Gear, QColor("#cfd6e2"), 14),
						   QString::fromUtf8(obs_module_text("DockBtnConfigure")));
		QObject::connect(edit_act, &QAction::triggered, [this, item]() { open_item_editor(item); });

		QAction *rename_act = menu.addAction(QString::fromUtf8(obs_module_text("DockCtxRenameOccurrence")));
		QObject::connect(rename_act, &QAction::triggered, [this, id = item.id]() { rename_occurrence_by_id(id); });

		QAction *dup_occ_act = menu.addAction(QString::fromUtf8(obs_module_text("DockCtxDuplicateOccurrence")));
		QObject::connect(dup_occ_act, &QAction::triggered, [this, id = item.id]() {
			sm_target_duplicate_item(current_target(), id);
			deferred_refresh_pending_ = true;
		});

		QAction *ins_block_act = menu.addAction(QString::fromUtf8(obs_module_text("DockMenuAddBlock")));
		QObject::connect(ins_block_act, &QAction::triggered,
				 [this, item_idx]() { prompt_and_insert_header(item_idx >= 0 ? item_idx : -1); });

		menu.addSeparator();

		QAction *del_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Close, QColor("#ff8a8a"), 14),
						  QString::fromUtf8(obs_module_text("DockBtnRemove")));
		QObject::connect(del_act, &QAction::triggered, [this, id = item.id, title = item.title]() {
			if (selected_item_ids_.size() >= 2 && is_item_selected(id))
				confirm_and_remove_selected_items();
			else
				confirm_and_remove_item(id, title);
		});

		menu.exec(global_pos);
	}

	void clear_drop_highlights()
	{
		for (const QPointer<sm_rundown_entry_widget_t> &row : row_widgets_) {
			if (row)
				row->set_drop_highlight(false);
		}
	}

	void update_drop_highlight(const QPoint &dock_pos)
	{
		if (!list_container_ || row_widgets_.empty())
			return;
		const QPoint container_pos = list_container_->mapFrom(this, dock_pos);
		int target_idx = 0;
		for (size_t i = 0; i < row_widgets_.size(); ++i) {
			if (!row_widgets_[i])
				continue;
			if (container_pos.y() > row_widgets_[i]->geometry().center().y())
				target_idx = static_cast<int>(i);
		}
		for (size_t i = 0; i < row_widgets_.size(); ++i) {
			if (row_widgets_[i])
				row_widgets_[i]->set_drop_highlight(static_cast<int>(i) == target_idx);
		}
	}

	void highlight_block_header(const std::string &header_id)
	{
		for (const QPointer<sm_rundown_entry_widget_t> &row : row_widgets_) {
			if (row)
				row->set_drop_highlight(!header_id.empty() && row->is_header() &&
							row->item_id() == header_id);
		}
	}

	std::string resolve_drop_target_block_id(const QPoint &dock_pos,
						 std::string *out_highlight_header_id = nullptr) const
	{
		if (out_highlight_header_id)
			out_highlight_header_id->clear();
		if (!active_tab_block_id_.empty()) {
			if (out_highlight_header_id)
				*out_highlight_header_id = active_tab_block_id_;
			return active_tab_block_id_;
		}
		if (!list_container_ || row_widgets_.empty())
			return "";

		const QPoint container_pos = list_container_->mapFrom(this, dock_pos);
		std::string hit_item_id;
		for (const QPointer<sm_rundown_entry_widget_t> &row : row_widgets_) {
			if (!row || !row->isVisible())
				continue;
			const QRect g = row->geometry();
			if (container_pos.y() >= g.top() && container_pos.y() <= g.bottom()) {
				hit_item_id = row->item_id();
				break;
			}
		}
		if (hit_item_id.empty())
			return "";

		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
		int hit_idx = -1;
		for (size_t k = 0; k < snap.playlist.size(); ++k) {
			if (snap.playlist[k].id == hit_item_id) {
				hit_idx = static_cast<int>(k);
				break;
			}
		}
		for (int k = hit_idx; k >= 0; --k) {
			if (snap.playlist[static_cast<size_t>(k)].item_type == sm_item_type_t::SM_ITEM_HEADER) {
				const std::string blk_id = snap.playlist[static_cast<size_t>(k)].id;
				if (out_highlight_header_id)
					*out_highlight_header_id = blk_id;
				return blk_id;
			}
		}
		return "";
	}

	void maybe_auto_scroll_to_active_item(const std::string &active_id)
	{
		if (active_id.empty()) {
			last_scrolled_active_id_.clear();
			return;
		}
		if (active_id == last_scrolled_active_id_)
			return;
		last_scrolled_active_id_ = active_id;
		if (!list_scroll_ || !list_container_)
			return;
		if (list_container_->underMouse() || list_scroll_->underMouse() ||
		    QApplication::mouseButtons() != Qt::NoButton) {
			return;
		}
		for (const QPointer<sm_rundown_entry_widget_t> &entry : row_widgets_) {
			if (entry && !entry->is_header() && entry->item_id() == active_id) {
				QPointer<QScrollArea> scroll_ptr(list_scroll_);
				QPointer<QWidget> target_ptr(entry.data());
				QTimer::singleShot(0, this, [scroll_ptr, target_ptr]() {
					if (scroll_ptr && target_ptr && target_ptr->isVisible())
						scroll_ptr->ensureWidgetVisible(target_ptr, 0, 36);
				});
				break;
			}
		}
	}

	void toggle_compact_timer_mode()
	{
		compact_timer_mode_ = !compact_timer_mode_;
		update_time_label_visibility();
	}

	void update_time_label_visibility()
	{
		const bool auto_compact = (width() > 0 && width() < 290);
		const bool compact = compact_timer_mode_ || auto_compact;
		if (time_label_)
			time_label_->setVisible(!compact);
		if (countdown_label_ && !last_elapsed_total_text_.isEmpty())
			countdown_label_->setToolTip(last_elapsed_total_text_);
	}

	void open_quick_dock_mode_menu(QPushButton *anchor)
	{
		if (!anchor)
			return;
		sm_modal_guard_t guard(this);
		sm_global_config_t cfg = sm_global_config_get();
		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());

		QMenu menu(this);
		auto add_mode_item = [&](const char *label_key, sm_dock_mode_t mode) {
			QAction *a = menu.addAction(QString::fromUtf8(obs_module_text(label_key)));
			a->setCheckable(true);
			a->setChecked(cfg.dock_mode == mode);
			QObject::connect(a, &QAction::triggered, [this, mode, snap]() {
				sm_global_config_t next_cfg = sm_global_config_get();
				next_cfg.dock_mode = mode;
				if (mode == sm_dock_mode_t::SM_DOCK_MODE_AUTO) {
					selected_scene_name_.clear();
					selected_source_uuid_.clear();
					active_tab_id_.clear();
					active_tab_block_id_.clear();
					next_cfg.dock_scene_name.clear();
					next_cfg.dock_source_uuid.clear();
				} else if (mode == sm_dock_mode_t::SM_DOCK_MODE_FIXED) {
					if (selected_scene_name_.empty() && snap.has_source) {
						selected_scene_name_ = snap.scene_name;
						selected_source_uuid_ = snap.source_uuid;
					}
					active_tab_id_.clear();
					active_tab_block_id_.clear();
					next_cfg.dock_scene_name = selected_scene_name_;
					next_cfg.dock_source_uuid = selected_source_uuid_;
				}
				sm_global_config_set(next_cfg);
				sm_global_config_save_default();
				last_tab_bar_key_.clear();
				last_structure_key_.clear();
				refresh_scene_playlist();
			});
		};
		add_mode_item("DockModeAuto", sm_dock_mode_t::SM_DOCK_MODE_AUTO);
		add_mode_item("DockModeFixed", sm_dock_mode_t::SM_DOCK_MODE_FIXED);
		add_mode_item("DockModeTabs", sm_dock_mode_t::SM_DOCK_MODE_TABS);

		if (snap.has_source) {
			menu.addSeparator();
			QAction *pin_act = menu.addAction(
				make_dock_icon(sm_dock_icon_t::Pin, QColor("#93c5fd"), 14),
				QString::fromUtf8(obs_module_text("DockModeQuickPinCurrent"))
					.arg(QString::fromUtf8(snap.source_name.c_str())));
			QObject::connect(pin_act, &QAction::triggered, [this, snap]() {
				pin_tab_for_target(snap.source_name, snap.scene_name, snap.source_uuid, "", true);
			});
		}

		menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
	}

	static QString resolve_tally_accent(const sm_scene_dock_snapshot_t &snap)
	{
		if (snap.in_program)
			return "#d94336";
		if (snap.in_preview) {
			return (snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING) ? "#e5a93c"
												 : "#2f9e5a";
		}
		if (snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING)
			return "#e5a93c";
		return "#5b8def";
	}

	void open_list_overflow_menu(QPushButton *anchor)
	{
		if (!anchor)
			return;
		sm_modal_guard_t guard(this);
		QMenu menu(this);
		const sm_dock_appearance_t appear = sm_global_config_get().dock_appearance;

		QAction *add_block_act = menu.addAction(QString::fromUtf8(obs_module_text("DockMenuAddBlock")));
		QObject::connect(add_block_act, &QAction::triggered, [this]() { prompt_and_insert_header(-1); });

		QAction *watch_act = menu.addAction(QString::fromUtf8(obs_module_text("DockMenuWatchFolder")));
		QObject::connect(watch_act, &QAction::triggered, [this]() { open_watch_folder_dialog(); });

		QAction *remote_act = menu.addAction(QString::fromUtf8(obs_module_text("DockMenuOpenWebRemote")));
		QObject::connect(remote_act, &QAction::triggered, [this]() { open_web_remote_panel(); });
		menu.addSeparator();

		if (appear.show_import_export) {
			QAction *export_act = menu.addAction(QString::fromUtf8(obs_module_text("DockBtnExport")));
			QObject::connect(export_act, &QAction::triggered, [this]() {
				sm_modal_guard_t dlg_guard(this);
				const QString chosen = QFileDialog::getSaveFileName(
					this, QString::fromUtf8(obs_module_text("DockBtnExport")),
					"streammedia-playlist.json", "JSON (*.json);;All files (*.*)");
				if (!chosen.isEmpty())
					sm_target_export_playlist(current_target(), chosen.toUtf8().constData());
			});

			QAction *import_act = menu.addAction(QString::fromUtf8(obs_module_text("DockBtnImport")));
			QObject::connect(import_act, &QAction::triggered, [this]() {
				sm_modal_guard_t dlg_guard(this);
				const QString chosen = QFileDialog::getOpenFileName(
					this, QString::fromUtf8(obs_module_text("DockBtnImport")), QString(),
					"JSON (*.json);;All files (*.*)");
				if (chosen.isEmpty())
					return;
				QMessageBox box(this);
				box.setWindowTitle(QString::fromUtf8(obs_module_text("DockImportModeTitle")));
				box.setText(QString::fromUtf8(obs_module_text("DockImportModeMessage")));
				box.setIcon(QMessageBox::NoIcon);
				auto *replace_btn =
					box.addButton(QString::fromUtf8(obs_module_text("DockImportReplaceBtn")),
						      QMessageBox::DestructiveRole);
				auto *append_btn =
					box.addButton(QString::fromUtf8(obs_module_text("DockImportAppendBtn")),
						      QMessageBox::AcceptRole);
				box.addButton(QMessageBox::Cancel);
				box.exec();
				if (box.clickedButton() == replace_btn) {
					sm_target_import_playlist(current_target(), chosen.toUtf8().constData(), false);
					deferred_refresh_pending_ = true;
				} else if (box.clickedButton() == append_btn) {
					sm_target_import_playlist(current_target(), chosen.toUtf8().constData(), true);
					deferred_refresh_pending_ = true;
				}
			});

			menu.addSeparator();
		}

		QAction *reset_played_act = menu.addAction(QString::fromUtf8(obs_module_text("DockMenuResetPlayed")));
		reset_played_act->setEnabled(cached_playlist_size_ > 0);
		QObject::connect(reset_played_act, &QAction::triggered,
				 [this]() { sm_target_reset_played_items(current_target()); });

		QAction *reverify_act = menu.addAction(QString::fromUtf8(obs_module_text("DockMenuReverifyFiles")));
		reverify_act->setEnabled(cached_playlist_size_ > 0);
		QObject::connect(reverify_act, &QAction::triggered, [this]() {
			sm_media_probe_cache_t::instance().invalidate_all();
			deferred_refresh_pending_ = true;
		});

		menu.addSeparator();

		QAction *clear_act = menu.addAction(QString::fromUtf8(obs_module_text("DockBtnClear")));
		clear_act->setEnabled(cached_playlist_size_ > 0);
		QObject::connect(clear_act, &QAction::triggered, [this]() {
			if (cached_playlist_size_ == 0)
				return;
			const QString title = QString::fromUtf8(obs_module_text("DockConfirmClearTitle"));
			const QString msg = QString::fromUtf8(obs_module_text("DockConfirmClearMessage"))
						    .arg(static_cast<qulonglong>(cached_playlist_size_));
			if (confirm_destructive_action(title, msg))
				sm_target_clear_playlist(current_target());
		});

		menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
	}

	bool confirm_destructive_action(const QString &title, const QString &message)
	{
		if (!sm_global_config_get().confirm_destructive_actions)
			return true;

		sm_modal_guard_t guard(this);
		// Use a plain QDialog instead of QMessageBox with warning icon so Windows does not play an alert beep
		QDialog dlg(this);
		dlg.setWindowTitle(title);
		dlg.setMinimumWidth(340);

		auto *root = new QVBoxLayout(&dlg);
		root->setSpacing(12);

		auto *lbl = new QLabel(message, &dlg);
		lbl->setWordWrap(true);
		root->addWidget(lbl);

		auto *btn_row = new QHBoxLayout();
		btn_row->addStretch(1);
		auto *cancel_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemCancelBtn")), &dlg);
		auto *confirm_btn = new QPushButton(QString::fromUtf8(obs_module_text("DockConfirmYesBtn")), &dlg);
		confirm_btn->setDefault(true);
		confirm_btn->setAutoDefault(true);

		QObject::connect(cancel_btn, &QPushButton::clicked, &dlg, &QDialog::reject);
		QObject::connect(confirm_btn, &QPushButton::clicked, &dlg, &QDialog::accept);

		btn_row->addWidget(cancel_btn);
		btn_row->addWidget(confirm_btn);
		root->addLayout(btn_row);

		confirm_btn->setFocus();
		return dlg.exec() == QDialog::Accepted;
	}

	void play_item_with_configured_action(const std::string &id)
	{
		const sm_global_config_t cfg = sm_global_config_get();
		if (cfg.double_click_action == sm_double_click_action_t::SM_DBLCLICK_PLAY_PREVIEW)
			sm_target_play_item(current_target(), id);
		else
			sm_target_play_item_to_program(current_target(), id);
	}

	void confirm_and_remove_item(std::string id, std::string item_title)
	{
		const QString title = QString::fromUtf8(obs_module_text("DockConfirmRemoveTitle"));
		const QString msg = QString::fromUtf8(obs_module_text("DockConfirmRemoveMessage"))
					    .arg(QString::fromUtf8(item_title.c_str()));
		if (confirm_destructive_action(title, msg))
			sm_target_remove_item(current_target(), id);
	}

	void confirm_and_remove_block_by_id(const std::string &block_id)
	{
		if (block_id.empty())
			return;
		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
		const int blk_idx = sm_playlist_find_block_index_by_id(snap.playlist, block_id);
		if (blk_idx < 0)
			return;
		const sm_block_range_t br = sm_playlist_find_block_range(snap.playlist, blk_idx);
		std::vector<std::string> child_ids;
		for (int i = blk_idx + 1; i < br.end_index; ++i) {
			if (snap.playlist[static_cast<size_t>(i)].item_type == sm_item_type_t::SM_ITEM_HEADER)
				break;
			child_ids.push_back(snap.playlist[static_cast<size_t>(i)].id);
		}
		if (child_ids.empty()) {
			sm_target_remove_item(current_target(), block_id);
			return;
		}

		sm_modal_guard_t guard(this);
		const std::string &blk_title = snap.playlist[static_cast<size_t>(blk_idx)].title;
		QDialog dlg(this);
		dlg.setWindowTitle(QString::fromUtf8(obs_module_text("DockConfirmRemoveBlockTitle")));
		dlg.setMinimumWidth(380);
		auto *root = new QVBoxLayout(&dlg);
		root->setSpacing(12);

		auto *lbl = new QLabel(QString::fromUtf8(obs_module_text("DockConfirmRemoveBlockMessage"))
					       .arg(QString::fromUtf8(blk_title.c_str()))
					       .arg(static_cast<qulonglong>(child_ids.size())),
				       &dlg);
		lbl->setWordWrap(true);
		root->addWidget(lbl);

		auto *btn_row = new QHBoxLayout();
		btn_row->setSpacing(6);
		btn_row->addStretch(1);

		auto *hdr_only_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("DockConfirmRemoveBlockHeaderOnlyBtn")),
					&dlg);
		auto *with_items_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("DockConfirmRemoveBlockWithItemsBtn"))
						.arg(static_cast<qulonglong>(child_ids.size())),
					&dlg);
		with_items_btn->setStyleSheet(
			"QPushButton { background-color: #c93b2b; color: #ffffff; font-weight: 700; "
			"padding: 4px 12px; min-width: 0px; border-radius: 4px; }"
			"QPushButton:hover { background-color: #e04837; }");
		auto *cancel_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemCancelBtn")), &dlg);
		cancel_btn->setDefault(true);

		int choice = 0; // 0=cancel, 1=header-only, 2=block+items
		QObject::connect(hdr_only_btn, &QPushButton::clicked, [&dlg, &choice]() {
			choice = 1;
			dlg.accept();
		});
		QObject::connect(with_items_btn, &QPushButton::clicked, [&dlg, &choice]() {
			choice = 2;
			dlg.accept();
		});
		QObject::connect(cancel_btn, &QPushButton::clicked, &dlg, &QDialog::reject);

		btn_row->addWidget(hdr_only_btn);
		btn_row->addWidget(with_items_btn);
		btn_row->addWidget(cancel_btn);
		root->addLayout(btn_row);

		if (dlg.exec() == QDialog::Accepted) {
			if (choice == 1) {
				sm_target_remove_item(current_target(), block_id);
			} else if (choice == 2) {
				std::vector<std::string> all_ids;
				all_ids.reserve(1 + child_ids.size());
				all_ids.push_back(block_id);
				all_ids.insert(all_ids.end(), child_ids.begin(), child_ids.end());
				sm_target_remove_items(current_target(), all_ids);
			}
		}
	}

	void open_web_remote_panel()
	{
		char *resolved = obs_module_file("remote/index.html");
		if (resolved) {
			const QString path = QString::fromUtf8(resolved);
			bfree(resolved);
			if (QFileInfo::exists(path)) {
				QDesktopServices::openUrl(QUrl::fromLocalFile(path));
				return;
			}
		}
		sm_modal_guard_t guard(this);
		show_silent_notice(this, QString::fromUtf8(obs_module_text("DockMenuOpenWebRemote")),
				   QString::fromUtf8(obs_module_text("WebRemoteNotFoundMsg")));
	}

	void open_watch_folder_dialog()
	{
		open_source_profile_dialog(2);
	}

	void configure_watch_monitor_for_snapshot(const std::string &scene_name, const sm_scene_dock_snapshot_t &snap)
	{
		if (snap.source_uuid.empty())
			return;
		const bool active = (snap.has_source && snap.watch_folder_enabled && !snap.watch_folder_path.empty());
		if (!active) {
			auto it = watch_monitors_.find(snap.source_uuid);
			if (it != watch_monitors_.end() && it->second) {
				it->second->stop();
				watch_monitors_.erase(it);
			}
			watch_config_keys_.erase(snap.source_uuid);
			return;
		}

		auto &monitor = watch_monitors_[snap.source_uuid];
		if (!monitor)
			monitor = std::make_unique<sm_watch_folder_monitor_t>();

		std::vector<std::string> existing_paths;
		existing_paths.reserve(snap.playlist.size());
		for (const auto &it : snap.playlist) {
			if (it.item_type != sm_item_type_t::SM_ITEM_HEADER && !it.file_path.empty())
				existing_paths.push_back(it.file_path);
		}

		const std::string key = snap.source_uuid + "|" + snap.watch_folder_path + "|" +
					(snap.watch_folder_include_images ? "1" : "0") + "|" +
					(snap.watch_folder_auto_remove_missing ? "1" : "0");
		auto key_it = watch_config_keys_.find(snap.source_uuid);
		if (key_it != watch_config_keys_.end() && key_it->second == key && monitor->is_active()) {
			monitor->update_known_paths(existing_paths);
			return;
		}

		watch_config_keys_[snap.source_uuid] = key;
		sm_watch_folder_config_t cfg;
		cfg.enabled = true;
		cfg.folder_path = snap.watch_folder_path;
		cfg.include_images = snap.watch_folder_include_images;
		cfg.auto_remove_missing = snap.watch_folder_auto_remove_missing;

		QPointer<sm_drop_dock_widget_t> self(this);
		const std::string target_scene = !scene_name.empty() ? scene_name : snap.scene_name;
		const std::string target_uuid = snap.source_uuid;

		auto on_ready = [self, target_scene, target_uuid](const std::vector<std::string> &files) {
			if (!self || files.empty())
				return;
			sm_target_add_videos_ex(sm_dock_target_t{target_scene, target_uuid}, files, false);
		};

		std::function<void(const std::vector<std::string> &)> on_missing;
		if (cfg.auto_remove_missing) {
			on_missing = [self, target_scene, target_uuid](const std::vector<std::string> &missing_paths) {
				if (!self || missing_paths.empty())
					return;
				const sm_dock_target_t tgt{target_scene, target_uuid};
				const sm_scene_dock_snapshot_t cur = sm_target_get_snapshot(tgt);
				if (!cur.has_source)
					return;
				std::unordered_set<std::string> missing_keys;
				for (const auto &p : missing_paths)
					missing_keys.insert(sm_playlist_normalize_path_key(p));
				std::vector<std::string> remove_ids;
				for (const auto &it : cur.playlist) {
					if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
						continue;
					// Never auto-remove the currently active item
					if (!cur.active_item_id.empty() && it.id == cur.active_item_id)
						continue;
					if (missing_keys.find(sm_playlist_normalize_path_key(it.file_path)) !=
					    missing_keys.end()) {
						remove_ids.push_back(it.id);
					}
				}
				if (!remove_ids.empty())
					sm_target_remove_items(tgt, remove_ids);
			};
		}

		monitor->configure(cfg, existing_paths, std::move(on_ready), std::move(on_missing));
	}

	void sync_all_background_watch_folders()
	{
		std::unordered_set<std::string> seen_uuids;
		for (const std::string &sc : sm_list_scenes_with_stream_media()) {
			for (const auto &src : sm_scene_list_stream_media_sources(sc)) {
				if (src.source_uuid.empty() || seen_uuids.find(src.source_uuid) != seen_uuids.end())
					continue;
				seen_uuids.insert(src.source_uuid);
				const sm_scene_dock_snapshot_t snap =
					sm_target_get_snapshot(sm_dock_target_t{sc, src.source_uuid});
				configure_watch_monitor_for_snapshot(sc, snap);
			}
		}
		for (auto it = watch_monitors_.begin(); it != watch_monitors_.end();) {
			if (seen_uuids.find(it->first) == seen_uuids.end()) {
				if (it->second)
					it->second->stop();
				watch_config_keys_.erase(it->first);
				it = watch_monitors_.erase(it);
			} else {
				++it;
			}
		}
	}

	void sync_watch_folder_monitor(const sm_scene_dock_snapshot_t &snap)
	{
		const bool active = (snap.has_source && snap.watch_folder_enabled && !snap.watch_folder_path.empty());
		if (watch_badge_btn_) {
			watch_badge_btn_->setVisible(active);
			if (active) {
				const QString full_path = QString::fromUtf8(snap.watch_folder_path.c_str());
				QString base = QFileInfo(full_path).fileName();
				if (base.isEmpty())
					base = full_path;
				watch_badge_btn_->setText(
					QString::fromUtf8(obs_module_text("DockWatchBadgeActive")).arg(base));
				watch_badge_btn_->setToolTip(full_path);
			}
		}

		configure_watch_monitor_for_snapshot(selected_scene_name_, snap);
	}

	void open_global_settings()
	{
		sm_modal_guard_t guard(this);
		sm_global_settings_dialog_t dlg(preview_hook_active_, this);
		if (dlg.exec() == QDialog::Accepted) {
			last_tab_bar_key_.clear();
			apply_appearance_from_config();
			deferred_refresh_pending_ = true;
		}
	}

	static bool find_adjacent_playable_info(const std::vector<sm_playlist_item_t> &playlist,
						const std::string &current_id, int delta,
						sm_playlist_item_t *out_target, bool *out_has_prev, bool *out_has_next)
	{
		if (out_has_prev)
			*out_has_prev = false;
		if (out_has_next)
			*out_has_next = false;
		std::vector<size_t> playable_indices;
		playable_indices.reserve(playlist.size());
		int cur_pos = -1;
		for (size_t i = 0; i < playlist.size(); ++i) {
			if (playlist[i].item_type == sm_item_type_t::SM_ITEM_HEADER)
				continue;
			if (playlist[i].id == current_id)
				cur_pos = static_cast<int>(playable_indices.size());
			playable_indices.push_back(i);
		}
		if (cur_pos < 0)
			return false;
		const int target_pos = cur_pos + delta;
		if (target_pos < 0 || target_pos >= static_cast<int>(playable_indices.size()))
			return false;
		if (out_target)
			*out_target = playlist[playable_indices[static_cast<size_t>(target_pos)]];
		if (out_has_prev)
			*out_has_prev = (target_pos > 0);
		if (out_has_next)
			*out_has_next = (target_pos + 1 < static_cast<int>(playable_indices.size()));
		return true;
	}

	void open_item_editor(sm_playlist_item_t item)
	{
		sm_modal_guard_t guard(this);
#if defined(SM_ENABLE_CUE_PREVIEW)
		if (cue_preview_)
			cue_preview_->clear_and_hide();
#endif
		const sm_scene_dock_snapshot_t init_snap = sm_target_get_snapshot(current_target());
		bool has_prev = false;
		bool has_next = false;
		find_adjacent_playable_info(init_snap.playlist, item.id, 0, nullptr, &has_prev, &has_next);

		sm_playlist_item_dialog_t dlg(
			item, this, has_prev, has_next,
			[this](int delta, const sm_playlist_item_t &saved_item, sm_playlist_item_t *out_next,
			       bool *out_has_prev, bool *out_has_next) -> bool {
				sm_target_upsert_item(current_target(), saved_item, false);
				deferred_refresh_pending_ = true;
				const sm_scene_dock_snapshot_t cur_snap = sm_target_get_snapshot(current_target());
				return find_adjacent_playable_info(cur_snap.playlist, saved_item.id, delta, out_next,
								   out_has_prev, out_has_next);
			});
		if (dlg.exec() == QDialog::Accepted) {
			sm_target_upsert_item(current_target(), dlg.result_item(), false);
			deferred_refresh_pending_ = true;
		}
	}

	void update_player_from_snapshot(const sm_scene_dock_snapshot_t &snap)
	{
		const sm_dock_appearance_t appear = sm_global_config_get().dock_appearance;
		QString active_title = QString::fromUtf8(obs_module_text("DockNoVideoActive"));
		int64_t active_cue_remaining_ms = 0;
		if (!snap.active_item_id.empty()) {
			for (const auto &it : snap.playlist) {
				if (it.id == snap.active_item_id) {
					active_title = QString::fromUtf8(it.title.c_str());
					active_cue_remaining_ms = it.cue_remaining_ms;
					break;
				}
			}
		} else if (!snap.media.file_path.empty()) {
			active_title = QFileInfo(QString::fromUtf8(snap.media.file_path.c_str())).completeBaseName();
		}
		now_playing_label_->setText(active_title);
		now_playing_label_->setToolTip(active_title);

		// Smart auto-hide Overlay / Reload row when no Browser Layer is configured anywhere
		last_has_configured_overlay_ = snap.has_configured_overlay;
		if (overlay_row_widget_)
			overlay_row_widget_->setVisible(appear.show_overlay_row && snap.has_configured_overlay);

		const bool is_playing = (snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
		const bool is_paused = (snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
		const bool is_error = (snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_ERROR);
		const bool is_manual_still =
			(snap.media.item_type == sm_item_type_t::SM_ITEM_IMAGE && snap.media.duration_ms <= 0);

		int64_t active_rem_ms = 0;
		if (!is_manual_still) {
			const sm_trim_eval_t trim = sm_video_evaluate_trim(
				snap.media.position_ms, snap.media.duration_ms, snap.media.trim_in_ms,
				snap.media.trim_out_ms, snap.media.looping);
			active_rem_ms = std::max<int64_t>(0, trim.effective_remaining_ms);
			if (snap.media.item_type == sm_item_type_t::SM_ITEM_VIDEO &&
			    snap.media.speed_percent > 0 && snap.media.speed_percent != 100) {
				active_rem_ms = (active_rem_ms * 100) / sm_clamp_speed_percent(snap.media.speed_percent);
			}
		}

		// Compute remaining time across the active block (current item remaining + trailing items in block)
		bool has_block_rem = false;
		int64_t block_rem_ms = 0;
		if (!snap.active_block_id.empty() && !snap.active_item_id.empty() && !is_manual_still &&
		    (is_playing || is_paused)) {
			const int blk_idx = sm_playlist_find_block_index_by_id(snap.playlist, snap.active_block_id);
			if (blk_idx >= 0) {
				const sm_block_range_t br = sm_playlist_find_block_range(snap.playlist, blk_idx);
				int act_idx = -1;
				for (int i = blk_idx + 1; i < br.end_index; ++i) {
					if (snap.playlist[static_cast<size_t>(i)].id == snap.active_item_id) {
						act_idx = i;
						break;
					}
				}
				if (act_idx > blk_idx) {
					block_rem_ms = active_rem_ms;
					auto &probe_cache = sm_media_probe_cache_t::instance();
					for (int i = act_idx + 1; i < br.end_index; ++i) {
						const auto &it = snap.playlist[static_cast<size_t>(i)];
						if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
							break;
						const int64_t src_dur = (it.item_type == sm_item_type_t::SM_ITEM_VIDEO)
										? probe_cache.cached_duration_ms(it.file_path)
										: 0;
						const int64_t eff = sm_compute_item_effective_duration_ms(
							src_dur, it.trim_in_ms, it.trim_out_ms, it.speed_percent,
							it.item_type, it.still_duration_ms);
						if (eff > 0)
							block_rem_ms += eff;
					}
					has_block_rem = true;
				}
			}
		}

		// Compact "Up Next" + Active Block Remaining line in Player Card
		if (next_up_row_widget_ && next_up_label_) {
			const bool show_next = (appear.show_next_indicator && !snap.resolved_next_item_id.empty());
			next_up_row_widget_->setVisible(show_next || has_block_rem);
			if (next_prefix_lbl_)
				next_prefix_lbl_->setVisible(show_next);
			if (show_next) {
				const QString nxt_title = QString::fromUtf8(snap.resolved_next_title.c_str());
				next_up_label_->setText(nxt_title);
				next_up_label_->setToolTip(nxt_title);
			} else {
				next_up_label_->setText(QString());
				next_up_label_->setToolTip(QString());
			}
			if (block_rem_label_) {
				block_rem_label_->setVisible(has_block_rem);
				if (has_block_rem) {
					block_rem_label_->setText(
						QString::fromUtf8(obs_module_text("DockBlockRemainingFormat"))
							.arg(format_ms(block_rem_ms)));
				}
			}
			if (next_clear_btn_)
				next_clear_btn_->setVisible(show_next && !snap.queued_next_item_id.empty());
		}

		const QString st_str = QString::fromUtf8(sm_playback_state_to_string(snap.media.state));

		QString badge_text = st_str;
		if (snap.in_program) {
			badge_text = QString("%1 · %2").arg(QString::fromUtf8(obs_module_text("DockTallyProgram")),
							    st_str);
		} else if (snap.in_preview) {
			badge_text = QString("%1 · %2").arg(QString::fromUtf8(obs_module_text("DockTallyPreview")),
							    st_str);
		}
		state_badge_->setText(badge_text);

		const QString tally_accent = resolve_tally_accent(snap);
		const int tally_key = (snap.in_program ? 100 : (snap.in_preview ? 50 : 0)) +
				      static_cast<int>(snap.media.state);
		if (tally_key != last_tally_key_) {
			last_tally_key_ = tally_key;

			QString card_top_border = "#2e3340";
			QString card_bg = "rgba(255, 255, 255, 0.03)";
			if (snap.in_program) {
				card_top_border = "#d94336";
				card_bg = "rgba(217, 67, 54, 0.08)";
			} else if (snap.in_preview) {
				card_top_border = is_playing ? "#e5a93c" : "#2f9e5a";
				card_bg = is_playing ? "rgba(229, 169, 60, 0.07)" : "rgba(47, 158, 90, 0.06)";
			}
			player_card_->setStyleSheet(
				QString("QFrame { border: 1px solid #2e3340; border-top: 3px solid %1; "
					"border-radius: 6px; background-color: %2; }")
					.arg(card_top_border, card_bg));

			if (progress_slider_)
				progress_slider_->setStyleSheet(make_slim_slider_style(tally_accent));

			if (is_error) {
				state_badge_->setStyleSheet(
					"border: none; padding: 2px 6px; border-radius: 3px; font-size: 10px; "
					"font-weight: 700; background-color: #9e2f2f; color: #ffffff;");
			} else if (snap.in_program && is_playing) {
				state_badge_->setStyleSheet(
					"border: none; padding: 2px 6px; border-radius: 3px; font-size: 10px; "
					"font-weight: 700; background-color: #c93b2b; color: #ffffff;");
			} else if (is_playing) {
				state_badge_->setStyleSheet(
					"border: none; padding: 2px 6px; border-radius: 3px; font-size: 10px; "
					"font-weight: 700; background-color: #2f6f44; color: #ffffff;");
			} else if (snap.in_program) {
				state_badge_->setStyleSheet(
					"border: none; padding: 2px 6px; border-radius: 3px; font-size: 10px; "
					"font-weight: 700; background-color: rgba(201, 59, 43, 0.45); color: #ffd4cf;");
			} else if (snap.in_preview) {
				state_badge_->setStyleSheet(
					"border: none; padding: 2px 6px; border-radius: 3px; font-size: 10px; "
					"font-weight: 700; background-color: rgba(47, 158, 90, 0.35); color: #c7f0d6;");
			} else {
				state_badge_->setStyleSheet(
					"border: none; padding: 2px 6px; border-radius: 3px; font-size: 10px; "
					"font-weight: 600; background-color: #2c313d; color: #cfd6e2;");
			}

			play_pause_btn_->setIcon(
				make_dock_icon(is_playing ? sm_dock_icon_t::Pause : sm_dock_icon_t::Play,
					       QColor("#e8ecf3"), 16));
		}

		cached_duration_ms_ = snap.media.duration_ms;
		if (is_manual_still) {
			last_elapsed_total_text_ =
				QString("%1 / %2").arg(format_ms(snap.media.position_ms), QString::fromUtf8("∞"));
		} else {
			last_elapsed_total_text_ = QString("%1 / %2")
							   .arg(format_ms(snap.media.position_ms),
								format_ms(snap.media.duration_ms));
		}
		time_label_->setText(last_elapsed_total_text_);
		update_time_label_visibility();

		if (countdown_label_) {
			int tier = 0;
			if (is_manual_still) {
				countdown_label_->setText(QString::fromUtf8("∞"));
			} else {
				const int64_t rem_ms = active_rem_ms;
				countdown_label_->setText(QString("-%1").arg(format_ms(rem_ms)));

				const sm_global_config_t gcfg = sm_global_config_get();
				const int64_t warn_ms =
					static_cast<int64_t>(sm_clamp_countdown_sec(gcfg.countdown_warn_sec)) * 1000;
				const int64_t crit_ms =
					static_cast<int64_t>(sm_clamp_countdown_sec(gcfg.countdown_critical_sec)) *
					1000;

				if (is_playing && snap.media.duration_ms > 0 && crit_ms > 0 && rem_ms <= crit_ms)
					tier = 2;
				else if (is_playing && snap.media.duration_ms > 0 && warn_ms > 0 && rem_ms <= warn_ms)
					tier = 1;
			}

			if (tier != last_countdown_tier_) {
				last_countdown_tier_ = tier;
				if (tier == 2) {
					countdown_label_->setStyleSheet(
						"border: none; background: transparent; font-size: 11px; "
						"font-family: \"Cascadia Mono\", \"Consolas\", monospace; "
						"font-weight: 700; color: #ff5c5c;");
				} else if (tier == 1) {
					countdown_label_->setStyleSheet(
						"border: none; background: transparent; font-size: 11px; "
						"font-family: \"Cascadia Mono\", \"Consolas\", monospace; "
						"font-weight: 700; color: #e5a93c;");
				} else {
					countdown_label_->setStyleSheet(
						"border: none; background: transparent; font-size: 11px; "
						"font-family: \"Cascadia Mono\", \"Consolas\", monospace; "
						"font-weight: 600; color: #9aa3b2;");
				}
			}
		}

		int slider_pos = 0;
		if (snap.media.duration_ms > 0) {
			slider_pos = static_cast<int>(
				std::clamp<int64_t>((snap.media.position_ms * 1000) / snap.media.duration_ms, 0, 1000));
		}
		if (progress_slider_) {
			progress_slider_->setEnabled(!is_manual_still);
			progress_slider_->set_timeline_markers(snap.media.duration_ms, snap.media.trim_in_ms,
							       snap.media.trim_out_ms, active_cue_remaining_ms);
			if (!seeking_)
				progress_slider_->setValue(slider_pos);
		}

		const bool active_is_playing =
			(snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
			 snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_OPENING);
		const bool active_is_paused = (snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
		for (const QPointer<sm_rundown_entry_widget_t> &entry : row_widgets_) {
			if (!entry || entry->is_header())
				continue;
			auto *row = static_cast<sm_playlist_row_widget_t *>(entry.data());
			const bool is_active =
				(!snap.active_item_id.empty() && row->item_id() == snap.active_item_id);
			const bool is_next = (!snap.resolved_next_item_id.empty() &&
					      row->item_id() == snap.resolved_next_item_id);
			const sm_row_tally_state_t row_tally = sm_compute_row_tally_state(
				is_active, active_is_playing, active_is_paused, snap.in_program);
			row->set_live_state(row_tally, is_active && active_is_playing, is_next, slider_pos,
					    tally_accent);
		}

		overlay_vis_btn_->setChecked(snap.overlay.visible);

		if (vu_meter_) {
			const int vu_pct = std::clamp(static_cast<int>(std::lround(snap.audio_peak_level * 100.0f)), 0,
						      100);
			if (vu_pct >= displayed_vu_)
				displayed_vu_ = vu_pct;
			else
				displayed_vu_ = std::max(vu_pct, displayed_vu_ - 12);
			vu_meter_->setValue(displayed_vu_);
		}
	}

	void poll_playback_ui()
	{
		if (++watch_bg_poll_counter_ >= 20) {
			watch_bg_poll_counter_ = 0;
			sync_all_background_watch_folders();
		}
		if (!isVisible())
			return;
		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
		const uint64_t probe_rev = sm_media_probe_cache_t::instance().revision();
		const bool needs_rebuild =
			deferred_refresh_pending_ || snap.active_item_id != last_active_item_id_ ||
			snap.queued_next_item_id != last_queued_next_item_id_ ||
			snap.resolved_next_item_id != last_resolved_next_item_id_ ||
			snap.has_configured_overlay != last_has_configured_overlay_ ||
			snap.source_uuid != last_source_uuid_ || snap.scene_name != last_scene_name_ ||
			snap.playlist.size() != cached_playlist_size_ || probe_rev != last_probe_revision_;
		if (needs_rebuild) {
			if (modal_depth_ > 0 || QApplication::mouseButtons() != Qt::NoButton) {
				deferred_refresh_pending_ = true;
			} else {
				refresh_scene_playlist();
				return;
			}
		}
		update_player_from_snapshot(snap);
		if (++tab_tally_poll_counter_ >= 5) {
			tab_tally_poll_counter_ = 0;
			refresh_tab_tallies();
		}
	}

	bool is_on_pinned_tab() const
	{
		const sm_global_config_t cfg = sm_global_config_get();
		if (cfg.dock_mode != sm_dock_mode_t::SM_DOCK_MODE_TABS || active_tab_id_.empty())
			return false;
		for (const auto &t : cfg.dock_tabs) {
			if (t.id == active_tab_id_)
				return true;
		}
		return false;
	}

	void sync_tab_bar_and_mode_visibility()
	{
		const sm_global_config_t cfg = sm_global_config_get();
		const bool is_tabs = (cfg.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_TABS);

		auto update_mode_btn_style = [&](QPushButton *btn, bool highlighted) {
			if (!btn)
				return;
			btn->setStyleSheet(
				highlighted
					? QString("QPushButton { padding: 0px; min-width: 0px; border-radius: 4px; "
						  "border: 1px solid #63b3ed; background-color: rgba(66,153,225,0.22); }")
					: QString("QPushButton { padding: 0px; min-width: 0px; }"));
		};
		update_mode_btn_style(tab_mode_btn_, is_tabs);
		update_mode_btn_style(scene_mode_btn_, cfg.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_FIXED);

		if (tab_bar_widget_)
			tab_bar_widget_->setVisible(is_tabs);

		if (!is_tabs) {
			active_tab_block_id_.clear();
			if (scene_row_widget_)
				scene_row_widget_->setVisible(true);
			if (scene_settings_btn_)
				scene_settings_btn_->setVisible(true);
			return;
		}

		// Ensure active_tab_id_ is valid
		bool active_valid = false;
		if (active_tab_id_.empty() && cfg.dock_tabs_include_auto) {
			active_valid = true;
		} else {
			for (const auto &t : cfg.dock_tabs) {
				if (t.id == active_tab_id_) {
					active_valid = true;
					selected_scene_name_ = t.scene_name;
					selected_source_uuid_ = t.source_uuid;
					active_tab_block_id_ = t.block_id;
					break;
				}
			}
		}
		if (!active_valid) {
			if (cfg.dock_tabs_include_auto) {
				active_tab_id_.clear();
				active_tab_block_id_.clear();
				selected_scene_name_.clear();
				selected_source_uuid_.clear();
			} else if (!cfg.dock_tabs.empty()) {
				const auto &t = cfg.dock_tabs.front();
				active_tab_id_ = t.id;
				selected_scene_name_ = t.scene_name;
				selected_source_uuid_ = t.source_uuid;
				active_tab_block_id_ = t.block_id;
			} else {
				active_tab_id_.clear();
				active_tab_block_id_.clear();
			}
		}

		const bool on_pinned = !active_tab_id_.empty();
		if (scene_row_widget_)
			scene_row_widget_->setVisible(!on_pinned);
		if (scene_settings_btn_)
			scene_settings_btn_->setVisible(false);

		// Rebuild tab strip only if tab structure or active tab changed
		std::string tab_key = active_tab_id_ + "|" + (cfg.dock_tabs_include_auto ? "A1" : "A0");
		for (const auto &t : cfg.dock_tabs)
			tab_key += ";" + t.id + ":" + t.title + ":" + t.source_uuid + ":" + t.block_id;
		if (tab_key == last_tab_bar_key_)
			return;
		last_tab_bar_key_ = tab_key;

		tab_buttons_.clear();
		auto_tab_btn_ = nullptr;
		while (QLayoutItem *child = tab_strip_layout_->takeAt(0)) {
			if (QWidget *w = child->widget()) {
				w->hide();
				w->setParent(nullptr);
				w->deleteLater();
			}
			delete child;
		}

		auto make_tab_style = [](bool active) {
			if (active) {
				return QString(
					"QPushButton { background-color: rgba(66, 153, 225, 0.28); "
					"border: 1px solid #63b3ed; border-radius: 4px; color: #ffffff; "
					"font-size: 11px; font-weight: 700; padding: 0px 8px; min-width: 0px; }");
			}
			return QString(
				"QPushButton { background-color: rgba(255, 255, 255, 0.04); "
				"border: 1px solid rgba(255, 255, 255, 0.10); border-radius: 4px; color: #cbd5e1; "
				"font-size: 11px; font-weight: 500; padding: 0px 8px; min-width: 0px; }"
				"QPushButton:hover { background-color: rgba(255, 255, 255, 0.11); }");
		};

		if (cfg.dock_tabs_include_auto || cfg.dock_tabs.empty()) {
			auto *auto_btn = new QPushButton(QString::fromUtf8(obs_module_text("DockTabAutoLabel")),
							 tab_strip_container_);
			auto_btn->setFixedHeight(24);
			auto_btn->setFocusPolicy(Qt::NoFocus);
			auto_btn->setCursor(Qt::PointingHandCursor);
			auto_btn->setStyleSheet(make_tab_style(active_tab_id_.empty()));
			QObject::connect(auto_btn, &QPushButton::clicked, [this]() { select_dock_tab(""); });
			tab_strip_layout_->addWidget(auto_btn);
			auto_tab_btn_ = auto_btn;
		}

		QPointer<QPushButton> active_tab_btn = active_tab_id_.empty() ? auto_tab_btn_ : QPointer<QPushButton>();
		for (const auto &t : cfg.dock_tabs) {
			auto *btn = new QPushButton(QString::fromUtf8(t.title.c_str()), tab_strip_container_);
			btn->setFixedHeight(24);
			btn->setFocusPolicy(Qt::NoFocus);
			btn->setCursor(Qt::PointingHandCursor);
			btn->setIcon(make_tally_dot_icon(QColor("#4a5568"), 8));
			btn->setIconSize(QSize(8, 8));
			btn->setStyleSheet(make_tab_style(t.id == active_tab_id_));
			btn->setToolTip(QString("%1 — %2").arg(QString::fromUtf8(t.title.c_str()),
							       QString::fromUtf8(t.scene_name.c_str())));
			btn->setContextMenuPolicy(Qt::CustomContextMenu);
			QObject::connect(btn, &QPushButton::clicked, [this, tid = t.id]() { select_dock_tab(tid); });
			QObject::connect(btn, &QPushButton::customContextMenuRequested,
					 [this, btn, tid = t.id](const QPoint &pos) {
						 open_tab_context_menu(tid, btn->mapToGlobal(pos));
					 });
			tab_strip_layout_->addWidget(btn);
			tab_buttons_.emplace_back(t.id, btn);
			if (t.id == active_tab_id_)
				active_tab_btn = btn;
		}
		tab_strip_layout_->addStretch(1);
		refresh_tab_tallies();
		if (tab_scroll_ && active_tab_btn) {
			QPointer<sm_tab_scroll_area_t> scroll_ptr(tab_scroll_);
			QTimer::singleShot(0, this, [scroll_ptr, active_tab_btn]() {
				if (scroll_ptr && active_tab_btn)
					scroll_ptr->ensureWidgetVisible(active_tab_btn, 16, 0);
			});
		}
	}

	void refresh_tab_tallies()
	{
		if (tab_buttons_.empty())
			return;
		const sm_global_config_t cfg = sm_global_config_get();
		if (cfg.dock_mode != sm_dock_mode_t::SM_DOCK_MODE_TABS)
			return;
		for (const auto &entry : tab_buttons_) {
			if (!entry.second)
				continue;
			std::string src_uuid;
			for (const auto &t : cfg.dock_tabs) {
				if (t.id == entry.first) {
					src_uuid = t.source_uuid;
					break;
				}
			}
			const sm_source_tally_info_t info = sm_query_source_tally(src_uuid);
			QColor dot("#4a5568");
			if (!info.exists) {
				dot = QColor("#718096");
			} else if (info.in_program && info.is_playing) {
				dot = QColor("#ef4444");
			} else if (info.in_program) {
				dot = QColor("#c53030");
			} else if (info.is_playing) {
				dot = QColor("#e5a93c");
			} else if (info.in_preview) {
				dot = QColor("#2f9e5a");
			}
			entry.second->setIcon(make_tally_dot_icon(dot, 8));
		}
	}

	void select_dock_tab(const std::string &tab_id)
	{
		active_tab_id_ = tab_id;
		selected_item_id_.clear();
		selected_item_ids_.clear();
		sm_global_config_t cfg = sm_global_config_get();
		cfg.dock_active_tab_id = tab_id;
		if (tab_id.empty()) {
			active_tab_block_id_.clear();
			selected_scene_name_.clear();
			selected_source_uuid_.clear();
		} else {
			for (const auto &t : cfg.dock_tabs) {
				if (t.id == tab_id) {
					selected_scene_name_ = t.scene_name;
					selected_source_uuid_ = t.source_uuid;
					active_tab_block_id_ = t.block_id;
					break;
				}
			}
		}
		sm_global_config_set(cfg);
		sm_global_config_save_default();
		last_tab_bar_key_.clear();
		last_structure_key_.clear();
#if defined(SM_ENABLE_CUE_PREVIEW)
		if (cue_preview_)
			cue_preview_->clear_and_hide();
#endif
		refresh_scene_playlist();
	}

	void pin_tab_for_target(const std::string &label, const std::string &scene_name, const std::string &source_uuid,
				const std::string &block_id, bool switch_to_tabs_mode)
	{
		sm_global_config_t cfg = sm_global_config_get();
		if (switch_to_tabs_mode)
			cfg.dock_mode = sm_dock_mode_t::SM_DOCK_MODE_TABS;
		// Reuse existing matching tab if already pinned
		for (const auto &t : cfg.dock_tabs) {
			if (t.source_uuid == source_uuid && t.block_id == block_id) {
				cfg.dock_active_tab_id = t.id;
				sm_global_config_set(cfg);
				sm_global_config_save_default();
				select_dock_tab(t.id);
				return;
			}
		}
		sm_dock_tab_t tab;
		tab.id = sm_generate_uuid();
		tab.title = label.empty() ? scene_name : label;
		tab.scene_name = scene_name;
		tab.source_uuid = source_uuid;
		tab.block_id = block_id;
		cfg.dock_tabs.push_back(tab);
		cfg.dock_active_tab_id = tab.id;
		sm_global_config_set(cfg);
		sm_global_config_save_default();
		select_dock_tab(tab.id);
	}

	void open_add_tab_menu(QPushButton *anchor)
	{
		if (!anchor)
			return;
		sm_modal_guard_t guard(this);
		QMenu menu(this);

		const std::vector<std::string> sm_scenes = sm_list_scenes_with_stream_media();
		for (const std::string &sc : sm_scenes) {
			const auto sources = sm_scene_list_stream_media_sources(sc);
			for (const auto &src : sources) {
				const QString src_label = QString("%1 — %2")
								  .arg(QString::fromUtf8(src.source_name.c_str()),
								       QString::fromUtf8(sc.c_str()));
				const sm_scene_dock_snapshot_t snap =
					sm_target_get_snapshot(sm_dock_target_t{sc, src.source_uuid});
				std::vector<sm_playlist_item_t> blocks;
				for (const auto &it : snap.playlist) {
					if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
						blocks.push_back(it);
				}
				if (blocks.empty()) {
					QAction *a = menu.addAction(src_label);
					QObject::connect(a, &QAction::triggered,
							 [this, lbl = src.source_name, sc, uuid = src.source_uuid]() {
								 pin_tab_for_target(lbl, sc, uuid, "", true);
							 });
				} else {
					QMenu *sub = menu.addMenu(src_label);
					QAction *full_act = sub->addAction(
						QString::fromUtf8(obs_module_text("DockTabMenuPinSource")));
					QObject::connect(full_act, &QAction::triggered,
							 [this, lbl = src.source_name, sc, uuid = src.source_uuid]() {
								 pin_tab_for_target(lbl, sc, uuid, "", true);
							 });
					sub->addSeparator();
					for (const auto &b : blocks) {
						QAction *ba = sub->addAction(
							QString("[%1]").arg(QString::fromUtf8(b.title.c_str())));
						QObject::connect(
							ba, &QAction::triggered,
							[this, lbl = b.title, sc, uuid = src.source_uuid,
							 bid = b.id]() { pin_tab_for_target(lbl, sc, uuid, bid, true); });
					}
				}
			}
		}

		if (!sm_scenes.empty())
			menu.addSeparator();

		QAction *create_act = menu.addAction(QString::fromUtf8(obs_module_text("DockTabMenuCreateSource")));
		QObject::connect(create_act, &QAction::triggered, [this]() { open_create_source_dialog(); });

		menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
	}

	void open_tab_context_menu(const std::string &tab_id, const QPoint &global_pos)
	{
		sm_modal_guard_t guard(this);
		const sm_global_config_t cfg = sm_global_config_get();
		int idx = -1;
		for (size_t i = 0; i < cfg.dock_tabs.size(); ++i) {
			if (cfg.dock_tabs[i].id == tab_id) {
				idx = static_cast<int>(i);
				break;
			}
		}
		if (idx < 0)
			return;
		const sm_dock_tab_t tab = cfg.dock_tabs[static_cast<size_t>(idx)];

		QMenu menu(this);
		QAction *ren_act = menu.addAction(QString::fromUtf8(obs_module_text("DockTabMenuRename")));
		QObject::connect(ren_act, &QAction::triggered, [this, tab_id, cur_lbl = tab.title]() {
			bool ok = false;
			const QString next = QInputDialog::getText(
				this, QString::fromUtf8(obs_module_text("DockTabRenameTitle")),
				QString::fromUtf8(obs_module_text("DockTabRenamePrompt")), QLineEdit::Normal,
				QString::fromUtf8(cur_lbl.c_str()), &ok);
			if (ok && !next.trimmed().isEmpty()) {
				sm_global_config_t updated = sm_global_config_get();
				for (auto &t : updated.dock_tabs) {
					if (t.id == tab_id) {
						t.title = next.trimmed().toUtf8().constData();
						break;
					}
				}
				sm_global_config_set(updated);
				sm_global_config_save_default();
				last_tab_bar_key_.clear();
				deferred_refresh_pending_ = true;
			}
		});

		QAction *cfg_act = menu.addAction(QString::fromUtf8(obs_module_text("DockTabMenuConfigureSource")));
		QObject::connect(cfg_act, &QAction::triggered, [this, tab_id]() {
			select_dock_tab(tab_id);
			open_source_profile_dialog();
		});

		QAction *dup_act = menu.addAction(QString::fromUtf8(obs_module_text("DockTabMenuDuplicate")));
		QObject::connect(dup_act, &QAction::triggered, [this, tab]() {
			sm_global_config_t updated = sm_global_config_get();
			sm_dock_tab_t copy = tab;
			copy.id = sm_generate_uuid();
			copy.title += " (2)";
			updated.dock_tabs.push_back(copy);
			sm_global_config_set(updated);
			sm_global_config_save_default();
			last_tab_bar_key_.clear();
			select_dock_tab(copy.id);
		});

		menu.addSeparator();

		QAction *left_act = menu.addAction(QString::fromUtf8(obs_module_text("DockTabMenuMoveLeft")));
		left_act->setEnabled(idx > 0);
		QObject::connect(left_act, &QAction::triggered, [this, idx]() {
			sm_global_config_t updated = sm_global_config_get();
			if (idx > 0 && static_cast<size_t>(idx) < updated.dock_tabs.size()) {
				std::swap(updated.dock_tabs[static_cast<size_t>(idx)],
					  updated.dock_tabs[static_cast<size_t>(idx - 1)]);
				sm_global_config_set(updated);
				sm_global_config_save_default();
				last_tab_bar_key_.clear();
				deferred_refresh_pending_ = true;
			}
		});

		QAction *right_act = menu.addAction(QString::fromUtf8(obs_module_text("DockTabMenuMoveRight")));
		right_act->setEnabled(idx >= 0 && static_cast<size_t>(idx + 1) < cfg.dock_tabs.size());
		QObject::connect(right_act, &QAction::triggered, [this, idx]() {
			sm_global_config_t updated = sm_global_config_get();
			if (idx >= 0 && static_cast<size_t>(idx + 1) < updated.dock_tabs.size()) {
				std::swap(updated.dock_tabs[static_cast<size_t>(idx)],
					  updated.dock_tabs[static_cast<size_t>(idx + 1)]);
				sm_global_config_set(updated);
				sm_global_config_save_default();
				last_tab_bar_key_.clear();
				deferred_refresh_pending_ = true;
			}
		});

		menu.addSeparator();

		QAction *close_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Close, QColor("#ff8a8a"), 14),
						    QString::fromUtf8(obs_module_text("DockTabMenuClose")));
		QObject::connect(close_act, &QAction::triggered, [this, tab_id]() { close_pinned_tab(tab_id); });

		menu.exec(global_pos);
	}

	void close_pinned_tab(const std::string &tab_id)
	{
		sm_global_config_t cfg = sm_global_config_get();
		auto it = std::remove_if(cfg.dock_tabs.begin(), cfg.dock_tabs.end(),
					 [&](const sm_dock_tab_t &t) { return t.id == tab_id; });
		if (it == cfg.dock_tabs.end())
			return;
		cfg.dock_tabs.erase(it, cfg.dock_tabs.end());
		if (active_tab_id_ == tab_id) {
			active_tab_id_ = cfg.dock_tabs_include_auto
						 ? std::string()
						 : (cfg.dock_tabs.empty() ? std::string() : cfg.dock_tabs.front().id);
			cfg.dock_active_tab_id = active_tab_id_;
		}
		sm_global_config_set(cfg);
		sm_global_config_save_default();
		last_tab_bar_key_.clear();
		select_dock_tab(active_tab_id_);
	}

	void reconnect_pinned_tab(const std::string &tab_id)
	{
		sm_modal_guard_t guard(this);
		struct src_opt_t {
			QString display;
			std::string scene;
			std::string uuid;
		};
		std::vector<src_opt_t> opts;
		for (const std::string &sc : sm_list_scenes_with_stream_media()) {
			for (const auto &s : sm_scene_list_stream_media_sources(sc)) {
				opts.push_back({QString("%1 (%2)")
							.arg(QString::fromUtf8(s.source_name.c_str()),
							     QString::fromUtf8(sc.c_str())),
						sc, s.source_uuid});
			}
		}
		if (opts.empty()) {
			show_silent_notice(this, QString::fromUtf8(obs_module_text("DockTabReconnectTitle")),
					   QString::fromUtf8(obs_module_text("DockTabNoSourcesAvailable")));
			return;
		}
		QStringList items;
		for (const auto &o : opts)
			items << o.display;
		bool ok = false;
		const QString chosen = QInputDialog::getItem(
			this, QString::fromUtf8(obs_module_text("DockTabReconnectTitle")),
			QString::fromUtf8(obs_module_text("DockTabReconnectPrompt")), items, 0, false, &ok);
		if (!ok)
			return;
		const int idx = items.indexOf(chosen);
		if (idx < 0 || static_cast<size_t>(idx) >= opts.size())
			return;
		sm_global_config_t cfg = sm_global_config_get();
		for (auto &t : cfg.dock_tabs) {
			if (t.id == tab_id) {
				t.scene_name = opts[static_cast<size_t>(idx)].scene;
				t.source_uuid = opts[static_cast<size_t>(idx)].uuid;
				t.block_id.clear();
				break;
			}
		}
		sm_global_config_set(cfg);
		sm_global_config_save_default();
		last_tab_bar_key_.clear();
		select_dock_tab(tab_id);
	}

	void open_create_source_dialog()
	{
		sm_modal_guard_t guard(this);
		const std::string cur_sc = !last_scene_name_.empty() ? last_scene_name_ : sm_get_active_scene_name();
		sm_create_source_dialog_t dlg(QString::fromUtf8(cur_sc.c_str()), true, this);
		if (dlg.exec() != QDialog::Accepted)
			return;
		const std::string new_uuid =
			sm_create_named_source_in_scene(dlg.scene_name(), dlg.source_name(), dlg.role());
		if (new_uuid.empty())
			return;
		if (dlg.pin_as_tab()) {
			pin_tab_for_target(dlg.source_name(), dlg.scene_name(), new_uuid, "", true);
		} else {
			selected_scene_name_ = dlg.scene_name();
			selected_source_uuid_ = new_uuid;
			persist_target_selection();
			deferred_refresh_pending_ = true;
		}
	}

	void open_source_profile_dialog(int initial_tab = 0)
	{
		sm_modal_guard_t guard(this);
		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
		if (!snap.has_source)
			return;
		sm_source_profile_t init;
		init.source_name = snap.source_name;
		init.source_role = snap.source_role;
		init.sequential_playback = snap.sequential_playback;
		init.playlist_loop = snap.playlist_loop;
		init.isolate_blocks = snap.isolate_blocks;
		init.scene_leave_action = snap.scene_leave_action;
		init.duplicate_policy = snap.duplicate_policy;
		init.default_item_scale = snap.default_item_scale;
		init.default_item_end_behavior = snap.default_item_end_behavior;
		init.default_item_transition = snap.default_item_transition;
		init.default_item_crossfade_ms = snap.default_item_crossfade_ms;
		init.default_item_target_scene = snap.default_item_target_scene;
		init.watch_folder_enabled = snap.watch_folder_enabled;
		init.watch_folder_path = snap.watch_folder_path;
		init.watch_folder_include_images = snap.watch_folder_include_images;
		init.watch_folder_auto_remove_missing = snap.watch_folder_auto_remove_missing;
		init.browser = snap.base_browser;

		sm_source_profile_dialog_t dlg(
			init, [this]() { sm_target_reload_overlay(current_target()); }, initial_tab, this);
		if (dlg.exec() == QDialog::Accepted) {
			sm_target_update_source_profile(current_target(), dlg.result_profile());
			deferred_refresh_pending_ = true;
		}
	}

	void open_add_dropdown_menu(QPushButton *anchor)
	{
		if (!anchor)
			return;
		sm_modal_guard_t guard(this);
		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
		QMenu menu(this);

		QAction *from_pc = menu.addAction(QString::fromUtf8(obs_module_text("DockAddMenuFromComputer")));
		QObject::connect(from_pc, &QAction::triggered, [this]() { prompt_and_add_videos(); });

		// Lightweight "Reuse media from this source" submenu
		QMenu *reuse_menu = menu.addMenu(QString::fromUtf8(obs_module_text("DockAddMenuReuseMedia")));
		const auto unique_media = sm_playlist_collect_unique_media(snap.playlist);
		if (unique_media.empty()) {
			QAction *empty_act =
				reuse_menu->addAction(QString::fromUtf8(obs_module_text("DockAddMenuReuseEmpty")));
			empty_act->setEnabled(false);
		} else {
			for (const auto &u : unique_media) {
				const QString label = QString("%1  (×%2)")
							      .arg(QString::fromUtf8(u.title.c_str()))
							      .arg(u.occurrence_count);
				QAction *ua = reuse_menu->addAction(label);
				QObject::connect(ua, &QAction::triggered, [this, fp = u.file_path]() {
					add_media_files_with_policy({fp});
				});
			}
		}

		menu.addSeparator();

		QAction *new_blk = menu.addAction(QString::fromUtf8(obs_module_text("DockAddMenuNewBlock")));
		QObject::connect(new_blk, &QAction::triggered, [this]() { prompt_and_insert_header(-1); });

		QMenu *tpl_menu = menu.addMenu(QString::fromUtf8(obs_module_text("DockAddMenuFromTemplate")));
		const sm_global_config_t cfg = sm_global_config_get();
		if (cfg.block_templates.empty()) {
			QAction *no_tpl =
				tpl_menu->addAction(QString::fromUtf8(obs_module_text("DockAddMenuNoTemplates")));
			no_tpl->setEnabled(false);
		} else {
			for (const auto &tpl : cfg.block_templates) {
				QAction *ta = tpl_menu->addAction(QString::fromUtf8(tpl.name.c_str()));
				QObject::connect(ta, &QAction::triggered, [this, tpl]() {
					if (sm_target_insert_block_from_template(current_target(), tpl)) {
						const sm_scene_dock_snapshot_t after =
							sm_target_get_snapshot(current_target());
						for (auto it = after.playlist.rbegin(); it != after.playlist.rend();
						     ++it) {
							if (it->item_type == sm_item_type_t::SM_ITEM_HEADER) {
								switch_active_block_tab_if_scoped(it->id, it->title);
								break;
							}
						}
					}
					deferred_refresh_pending_ = true;
				});
			}
		}

		QAction *mgr_tpl = menu.addAction(QString::fromUtf8(obs_module_text("DockAddMenuManageTemplates")));
		QObject::connect(mgr_tpl, &QAction::triggered, [this]() { open_block_templates_dialog(); });

		menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
	}

	void rename_occurrence_by_id(const std::string &id)
	{
		sm_playlist_item_t item;
		if (!find_playlist_item(id, item))
			return;
		if (item.item_type == sm_item_type_t::SM_ITEM_HEADER) {
			edit_header_by_id(id);
			return;
		}
		sm_modal_guard_t guard(this);
		bool ok = false;
		const QString next = QInputDialog::getText(
			this, QString::fromUtf8(obs_module_text("DockRenameOccTitle")),
			QString::fromUtf8(obs_module_text("DockRenameOccPrompt")), QLineEdit::Normal,
			QString::fromUtf8(item.title.c_str()), &ok);
		if (ok && !next.trimmed().isEmpty()) {
			sm_target_rename_item(current_target(), id, next.trimmed().toUtf8().constData());
			deferred_refresh_pending_ = true;
		}
	}

	void save_block_as_template(const std::string &block_id)
	{
		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
		const int bidx = sm_playlist_find_block_index_by_id(snap.playlist, block_id);
		if (bidx < 0)
			return;
		const std::string default_name = snap.playlist[static_cast<size_t>(bidx)].title;
		bool ok = false;
		const QString chosen = QInputDialog::getText(
			this, QString::fromUtf8(obs_module_text("DockBlockSaveTemplateTitle")),
			QString::fromUtf8(obs_module_text("DockBlockSaveTemplatePrompt")), QLineEdit::Normal,
			QString::fromUtf8(default_name.c_str()), &ok);
		if (!ok || chosen.trimmed().isEmpty())
			return;

		const sm_block_template_t tpl = sm_block_extract_template(
			snap.playlist, static_cast<size_t>(bidx), chosen.trimmed().toUtf8().constData());
		if (tpl.items.empty()) {
			show_silent_notice(this, QString::fromUtf8(obs_module_text("DockBlockSaveTemplateTitle")),
					   QString::fromUtf8(obs_module_text("DockBlockSaveTemplateEmpty")));
			return;
		}
		sm_global_config_t cfg = sm_global_config_get();
		cfg.block_templates.push_back(tpl);
		sm_global_config_set(cfg);
		sm_global_config_save_default();
		show_silent_notice(this, QString::fromUtf8(obs_module_text("DockBlockSaveTemplateTitle")),
				   QString::fromUtf8(obs_module_text("DockBlockSaveTemplateOk"))
					   .arg(QString::fromUtf8(tpl.name.c_str()))
					   .arg(static_cast<qulonglong>(tpl.items.size())));
	}

	void open_block_templates_dialog()
	{
		sm_modal_guard_t guard(this);
		sm_block_templates_dialog_t dlg(
			[this](const sm_block_template_t &tpl) {
				if (sm_target_insert_block_from_template(current_target(), tpl)) {
					const sm_scene_dock_snapshot_t after = sm_target_get_snapshot(current_target());
					for (auto it = after.playlist.rbegin(); it != after.playlist.rend(); ++it) {
						if (it->item_type == sm_item_type_t::SM_ITEM_HEADER) {
							switch_active_block_tab_if_scoped(it->id, it->title);
							break;
						}
					}
				}
				deferred_refresh_pending_ = true;
			},
			this);
		dlg.exec();
	}

	QVBoxLayout *root_layout_ = nullptr;
	QWidget *tab_bar_widget_ = nullptr;
	sm_tab_scroll_area_t *tab_scroll_ = nullptr;
	QWidget *tab_strip_container_ = nullptr;
	QHBoxLayout *tab_strip_layout_ = nullptr;
	QPushButton *tab_source_cfg_btn_ = nullptr;
	QPushButton *tab_mode_btn_ = nullptr;
	QWidget *scene_row_widget_ = nullptr;
	QPushButton *src_cfg_btn_ = nullptr;
	QPushButton *scene_mode_btn_ = nullptr;
	QPushButton *scene_settings_btn_ = nullptr;
	QPointer<QPushButton> auto_tab_btn_;
	std::vector<std::pair<std::string, QPointer<QPushButton>>> tab_buttons_;
	std::string active_tab_id_;
	std::string active_tab_block_id_;
	std::string last_tab_bar_key_;
	int tab_tally_poll_counter_ = 0;
	QVBoxLayout *controls_root_ = nullptr;
	QVBoxLayout *player_layout_ = nullptr;
	QComboBox *scene_combo_ = nullptr;
	QComboBox *source_combo_ = nullptr;
	QWidget *deck_controls_widget_ = nullptr;
	QFrame *player_card_ = nullptr;
#if defined(SM_ENABLE_CUE_PREVIEW)
	std::unique_ptr<sm_cue_preview_panel_t> cue_preview_;
#endif
	QPushButton *send_program_btn_ = nullptr;
	QWidget *next_up_row_widget_ = nullptr;
	QLabel *next_prefix_lbl_ = nullptr;
	sm_elided_label_t *next_up_label_ = nullptr;
	QLabel *block_rem_label_ = nullptr;
	QPushButton *next_clear_btn_ = nullptr;
	QWidget *overlay_row_widget_ = nullptr;
	QWidget *search_row_widget_ = nullptr;
	QLineEdit *search_edit_ = nullptr;
	QPushButton *unplayed_filter_btn_ = nullptr;
	QPushButton *color_filter_btn_ = nullptr;
	bool filter_unplayed_only_ = false;
	bool filter_color_active_ = false;
	sm_item_color_t filter_color_ = sm_item_color_t::SM_COLOR_NONE;
	sm_elided_label_t *now_playing_label_ = nullptr;
	QLabel *state_badge_ = nullptr;
	sm_click_slider_t *progress_slider_ = nullptr;
	sm_clickable_label_t *time_label_ = nullptr;
	sm_clickable_label_t *countdown_label_ = nullptr;
	bool compact_timer_mode_ = false;
	QString last_elapsed_total_text_;
	QPushButton *play_pause_btn_ = nullptr;
	QPushButton *overlay_vis_btn_ = nullptr;
	QProgressBar *vu_meter_ = nullptr;
	int displayed_vu_ = 0;
	int last_tally_key_ = -1;
	int last_countdown_tier_ = -1;

	QPushButton *sequential_btn_ = nullptr;
	QPushButton *playlist_loop_btn_ = nullptr;
	QFrame *batch_bar_widget_ = nullptr;
	QLabel *batch_count_label_ = nullptr;
	QScrollArea *list_scroll_ = nullptr;
	QWidget *list_container_ = nullptr;
	QVBoxLayout *list_layout_ = nullptr;
	QLabel *rundown_footer_label_ = nullptr;
	QPushButton *watch_badge_btn_ = nullptr;
	std::unordered_map<std::string, std::unique_ptr<sm_watch_folder_monitor_t>> watch_monitors_;
	std::unordered_map<std::string, std::string> watch_config_keys_;
	int watch_bg_poll_counter_ = 0;
	bool last_narrow_dock_ = false;
	QTimer *poll_timer_ = nullptr;

	std::vector<QPointer<sm_rundown_entry_widget_t>> row_widgets_;
	std::string last_structure_key_;
	std::string selected_scene_name_;
	std::string selected_source_uuid_;
	std::string selected_item_id_;
	std::unordered_set<std::string> selected_item_ids_;
	std::string last_clicked_item_id_;
	uint64_t last_probe_revision_ = 0;
	std::string last_active_item_id_;
	std::string last_scrolled_active_id_;
	std::string last_queued_next_item_id_;
	std::string last_resolved_next_item_id_;
	bool last_has_configured_overlay_ = false;
	std::string last_scene_name_;
	std::string last_source_uuid_;
	size_t cached_playlist_size_ = 0;
	int64_t cached_duration_ms_ = 0;
	int modal_depth_ = 0;
	bool deferred_refresh_pending_ = false;
	bool refresh_queued_ = false;
	bool preview_hook_active_ = false;
	bool seeking_ = false;
	bool syncing_ui_ = false;
};

} // namespace

struct sm_drop_handler_t::impl_t {
	QPointer<sm_preview_event_filter_t> filter;
	QPointer<sm_drop_dock_widget_t> dock;
	bool dock_registered = false;
};

sm_drop_handler_t::~sm_drop_handler_t()
{
	shutdown_ui(false);
}

void sm_drop_handler_t::initialize_ui()
{
	if (!impl_)
		impl_ = new impl_t();

	auto *main_win = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	if (main_win) {
		if (!impl_->filter) {
			impl_->filter = new sm_preview_event_filter_t(main_win);
			impl_->filter->install_on_preview_tree(main_win);
		} else if (!impl_->filter->has_preview_targets()) {
			impl_->filter->install_on_preview_tree(main_win);
		}
	}

	const bool preview_active = is_preview_hook_installed();
	if (!impl_->dock) {
		impl_->dock = new sm_drop_dock_widget_t(preview_active, main_win);
		if (obs_frontend_add_dock_by_id(SM_DOCK_ID, SM_SOURCE_DISPLAY_NAME, impl_->dock)) {
			impl_->dock_registered = true;
		} else {
			blog(LOG_WARNING, "[StreamMedia] Could not register StreamMedia dock");
			delete impl_->dock;
			impl_->dock = nullptr;
		}
	} else {
		impl_->dock->update_hook_status(preview_active);
		impl_->dock->refresh_scene_playlist();
	}
}

void sm_drop_handler_t::shutdown_ui(bool frontend_shutting_down)
{
	if (!impl_)
		return;

	if (impl_->filter) {
		if (!frontend_shutting_down) {
			if (auto *main_win = static_cast<QMainWindow *>(obs_frontend_get_main_window()))
				main_win->removeEventFilter(impl_->filter);
			delete impl_->filter;
		}
		impl_->filter = nullptr;
	}

	if (impl_->dock)
		impl_->dock->shutdown_preview();

	if (impl_->dock_registered) {
		if (!frontend_shutting_down)
			obs_frontend_remove_dock(SM_DOCK_ID);
		impl_->dock = nullptr;
		impl_->dock_registered = false;
	}

	delete impl_;
	impl_ = nullptr;
}

bool sm_drop_handler_t::is_preview_hook_installed() const
{
	return impl_ && impl_->filter && impl_->filter->has_preview_targets();
}

void sm_drop_handler_t::refresh_mode_from_config()
{
	if (impl_ && impl_->dock) {
		impl_->dock->sync_mode_from_config();
		impl_->dock->request_refresh();
	}
}

void sm_drop_handler_t::refresh_scene_playlist()
{
	if (impl_ && impl_->dock)
		impl_->dock->request_refresh();
}

#else

struct sm_drop_handler_t::impl_t {};

sm_drop_handler_t::~sm_drop_handler_t() = default;
void sm_drop_handler_t::initialize_ui() {}
void sm_drop_handler_t::shutdown_ui(bool) {}
bool sm_drop_handler_t::is_preview_hook_installed() const
{
	return false;
}
void sm_drop_handler_t::refresh_mode_from_config() {}
void sm_drop_handler_t::refresh_scene_playlist() {}

#endif

} // namespace sm
