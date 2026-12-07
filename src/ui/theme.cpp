/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "ui/theme.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>

#if defined(SM_HAS_OBS) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include "media/media-probe-cache.h"

#if defined(SM_HAS_FRONTEND)
#include <obs-frontend-api.h>
#endif
#include <obs-module.h>

#include <QApplication>
#include <QButtonGroup>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QPixmap>
#include <QPointer>
#include <QPolygonF>
#include <QPushButton>
#include <QScrollBar>
#include <QStringList>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QTextLayout>
#include <QTextOption>
#include <QTimer>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QWidget>
#endif

namespace sm {

bool sm_theme_is_dark_luminance(int r, int g, int b)
{
	const double cr = static_cast<double>(std::clamp(r, 0, 255));
	const double cg = static_cast<double>(std::clamp(g, 0, 255));
	const double cb = static_cast<double>(std::clamp(b, 0, 255));
	const double luma = 0.2126 * cr + 0.7152 * cg + 0.0722 * cb;
	return luma < 128.0;
}

sm_theme_tokens_t sm_theme_tokens_for_mode(bool dark)
{
	sm_theme_tokens_t t;
	t.is_dark = dark;
	if (dark) {
		t.surface_card = "rgba(255, 255, 255, 0.03)";
		t.surface_card_alt = "rgba(255, 255, 255, 0.025)";
		t.surface_row = "rgba(255, 255, 255, 0.025)";
		t.surface_row_hover = "rgba(255, 255, 255, 0.055)";
		t.surface_header = "rgba(255, 255, 255, 0.06)";
		t.surface_header_hover = "rgba(255, 255, 255, 0.10)";
		t.surface_pill = "rgba(255, 255, 255, 0.045)";
		t.surface_pill_hover = "rgba(255, 255, 255, 0.12)";
		t.surface_overlay_solid = "#262933";
		t.surface_toast = "#1f2633";
		t.thumb_bg = "#14171d";
		t.drop_overlay_bg = "rgba(20, 32, 52, 0.86)";

		t.border = "#2e3340";
		t.border_subtle = "rgba(255, 255, 255, 0.08)";
		t.border_hover = "rgba(255, 255, 255, 0.18)";
		t.border_dashed = "#4a5568";

		t.text_primary = "#eef2f7";
		t.text_secondary = "#cfd6e2";
		t.text_muted = "#9aa3b2";
		t.text_dim = "#6e7787";
		t.text_on_accent = "#ffffff";
		t.icon_primary = "#e8ecf3";
		t.icon_muted = "#9aa3b2";

		t.pgm = "#d94336";
		t.pgm_hover = "#e04837";
		t.pgm_bg = "rgba(217, 67, 54, 0.14)";
		t.pgm_bg_hover = "rgba(217, 67, 54, 0.20)";
		t.pgm_border = "rgba(217, 67, 54, 0.78)";
		t.pgm_soft_bg = "rgba(201, 59, 43, 0.45)";
		t.pgm_soft_text = "#ffd4cf";

		t.prv = "#2f9e5a";
		t.prv_bg = "rgba(47, 158, 90, 0.11)";
		t.prv_bg_hover = "rgba(47, 158, 90, 0.16)";
		t.prv_border = "rgba(47, 158, 90, 0.70)";
		t.prv_soft_bg = "rgba(47, 158, 90, 0.35)";
		t.prv_soft_text = "#c7f0d6";

		t.amber = "#e5a93c";
		t.amber_bg = "rgba(229, 169, 60, 0.13)";
		t.amber_bg_hover = "rgba(229, 169, 60, 0.20)";
		t.amber_border = "rgba(229, 169, 60, 0.70)";
		t.amber_text = "#f6cf71";

		t.accent = "#5b8def";
		t.accent_bg = "rgba(59, 130, 246, 0.28)";
		t.accent_hover = "rgba(59, 130, 246, 0.46)";
		t.accent_border = "#63b3ed";
		t.accent_text = "#dbeafe";

		t.teal = "#38b2ac";
		t.teal_bg = "rgba(56, 178, 172, 0.24)";
		t.teal_border = "rgba(79, 209, 197, 0.55)";
		t.teal_text = "#81e6d9";

		t.purple_bg = "rgba(159, 122, 234, 0.24)";
		t.purple_text = "#d6bcfa";

		t.danger = "#d9534f";
		t.danger_bg = "rgba(217, 67, 54, 0.16)";
		t.danger_border = "rgba(239, 68, 68, 0.55)";
		t.danger_text = "#ff8a8a";

		t.groove_bg = "rgba(255, 255, 255, 0.12)";
		t.handle_bg = "#f0f4fa";
		t.handle_hover = "#ffffff";
	} else {
		t.surface_card = "rgba(0, 0, 0, 0.035)";
		t.surface_card_alt = "rgba(0, 0, 0, 0.025)";
		t.surface_row = "rgba(255, 255, 255, 0.74)";
		t.surface_row_hover = "rgba(255, 255, 255, 0.96)";
		t.surface_header = "rgba(0, 0, 0, 0.06)";
		t.surface_header_hover = "rgba(0, 0, 0, 0.10)";
		t.surface_pill = "rgba(0, 0, 0, 0.05)";
		t.surface_pill_hover = "rgba(0, 0, 0, 0.11)";
		t.surface_overlay_solid = "#eef1f6";
		t.surface_toast = "#e3eaf6";
		t.thumb_bg = "#d8dee8";
		t.drop_overlay_bg = "rgba(224, 236, 255, 0.92)";

		t.border = "rgba(0, 0, 0, 0.16)";
		t.border_subtle = "rgba(0, 0, 0, 0.10)";
		t.border_hover = "rgba(0, 0, 0, 0.24)";
		t.border_dashed = "rgba(0, 0, 0, 0.30)";

		t.text_primary = "#1a202c";
		t.text_secondary = "#2d3748";
		t.text_muted = "#4a5568";
		t.text_dim = "#718096";
		t.text_on_accent = "#ffffff";
		t.icon_primary = "#1a202c";
		t.icon_muted = "#4a5568";

		t.pgm = "#c93b2b";
		t.pgm_hover = "#b33022";
		t.pgm_bg = "rgba(201, 59, 43, 0.12)";
		t.pgm_bg_hover = "rgba(201, 59, 43, 0.18)";
		t.pgm_border = "rgba(201, 59, 43, 0.70)";
		t.pgm_soft_bg = "rgba(201, 59, 43, 0.18)";
		t.pgm_soft_text = "#9b1c1c";

		t.prv = "#25854b";
		t.prv_bg = "rgba(37, 133, 75, 0.12)";
		t.prv_bg_hover = "rgba(37, 133, 75, 0.18)";
		t.prv_border = "rgba(37, 133, 75, 0.65)";
		t.prv_soft_bg = "rgba(37, 133, 75, 0.18)";
		t.prv_soft_text = "#166534";

		t.amber = "#c98a1c";
		t.amber_bg = "rgba(217, 152, 26, 0.14)";
		t.amber_bg_hover = "rgba(217, 152, 26, 0.22)";
		t.amber_border = "rgba(196, 127, 12, 0.72)";
		t.amber_text = "#854d0e";

		t.accent = "#2563eb";
		t.accent_bg = "rgba(37, 99, 235, 0.16)";
		t.accent_hover = "rgba(37, 99, 235, 0.26)";
		t.accent_border = "#2563eb";
		t.accent_text = "#1e40af";

		t.teal = "#0d9488";
		t.teal_bg = "rgba(13, 148, 136, 0.14)";
		t.teal_border = "rgba(13, 148, 136, 0.55)";
		t.teal_text = "#115e59";

		t.purple_bg = "rgba(124, 58, 237, 0.14)";
		t.purple_text = "#5b21b6";

		t.danger = "#dc2626";
		t.danger_bg = "rgba(220, 38, 38, 0.12)";
		t.danger_border = "rgba(220, 38, 38, 0.50)";
		t.danger_text = "#b91c1c";

		t.groove_bg = "rgba(0, 0, 0, 0.14)";
		t.handle_bg = "#2563eb";
		t.handle_hover = "#1d4ed8";
	}
	return t;
}

bool sm_compute_send_program_enabled(bool in_program, bool studio_mode_active)
{
	return studio_mode_active && !in_program;
}

bool sm_playlist_item_has_visible_metadata(const sm_playlist_item_t &item, const sm_dock_appearance_t &appear)
{
	if (appear.show_color_tags && !item.note.empty())
		return true;
	if (!appear.show_row_metadata)
		return false;
	if (item.item_type == sm_item_type_t::SM_ITEM_IMAGE)
		return true;
	if (item.scale_mode != sm_scale_mode_t::SM_SCALE_FIT)
		return true;
	if (item.end_behavior == sm_end_behavior_t::SM_END_CLEAR_SCREEN)
		return true;
	if (!item.target_scene_on_end.empty())
		return true;
	if (sm_clamp_speed_percent(item.speed_percent) != 100)
		return true;
	if (item.trim_in_ms > 0 || item.trim_out_ms > 0)
		return true;
	if (item.crossfade_ms > 0)
		return true;
	if (item.loop || item.use_custom_overlay || item.stop_stream_on_end)
		return true;
	return false;
}

std::string sm_accordion_next_expanded_id(const std::string &current_expanded_id, const std::string &clicked_id,
					  bool multi_select_modifier)
{
	if (multi_select_modifier || clicked_id.empty())
		return {};
	if (current_expanded_id == clicked_id)
		return {};
	return clicked_id;
}

std::string sm_format_media_tech_info(uint32_t width, uint32_t height, uint32_t fps_x100, bool is_image)
{
	std::string out;
	if (width > 0 && height > 0) {
		out = std::to_string(width) + "\xC3\x97" + std::to_string(height);
	}
	if (!is_image && fps_x100 > 0) {
		char fps_buf[32]{};
		if (fps_x100 % 100 == 0) {
			std::snprintf(fps_buf, sizeof(fps_buf), "%u fps", fps_x100 / 100);
		} else if (fps_x100 % 10 == 0) {
			std::snprintf(fps_buf, sizeof(fps_buf), "%u.%u fps", fps_x100 / 100, (fps_x100 % 100) / 10);
		} else {
			std::snprintf(fps_buf, sizeof(fps_buf), "%u.%02u fps", fps_x100 / 100, fps_x100 % 100);
		}
		if (!out.empty())
			out += " \xC2\xB7 ";
		out += fps_buf;
	}
	return out;
}

bool sm_should_show_expanded_filename(const std::string &title, const std::string &file_path)
{
	if (file_path.empty())
		return false;
	// A playlist can keep Windows separators even when opened on Linux.
	const auto separator = file_path.find_last_of("/\\");
	const std::filesystem::path p = sm_path_from_utf8(file_path.substr(separator == std::string::npos ? 0 : separator + 1));
	const std::string fname = sm_path_to_utf8(p.filename());
	const std::string stem = sm_path_to_utf8(p.stem());
	if (fname.empty())
		return false;

	auto norm = [](const std::string &s) -> std::string {
		size_t b = 0;
		while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b])))
			++b;
		size_t e = s.size();
		while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1])))
			--e;
		std::string res = s.substr(b, e - b);
		std::transform(res.begin(), res.end(), res.begin(),
			       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return res;
	};

	const std::string nt = norm(title);
	if (nt.empty())
		return false;
	return nt != norm(stem) && nt != norm(fname);
}

bool sm_expanded_card_has_text_details(const sm_dock_appearance_t &appear)
{
	return appear.expand_show_tech_info || appear.expand_show_timing_audio || appear.expand_show_automations ||
	       appear.expand_show_note || appear.expand_show_filename || appear.expand_show_queue_status;
}

bool sm_expanded_card_has_any_details(const sm_dock_appearance_t &appear)
{
	return appear.expand_show_thumbnail || sm_expanded_card_has_text_details(appear);
}

#if defined(SM_HAS_OBS) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

sm_theme_tokens_t sm_theme_from_widget(const QWidget *widget)
{
	(void)widget;
#if defined(SM_HAS_FRONTEND)
	return sm_theme_tokens_for_mode(obs_frontend_is_theme_dark());
#else
	const QPalette pal = QApplication::palette();
	const QColor win = pal.color(QPalette::Window);
	return sm_theme_tokens_for_mode(sm_theme_is_dark_luminance(win.red(), win.green(), win.blue()));
#endif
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

QString format_ms_precise(int64_t ms)
{
	if (ms < 0)
		ms = 0;
	const int64_t total_sec = ms / 1000;
	const int64_t mins = total_sec / 60;
	const int64_t secs = total_sec % 60;
	const int64_t tenths = (ms % 1000) / 100;
	return QString("%1:%2.%3").arg(mins, 2, 10, QChar('0')).arg(secs, 2, 10, QChar('0')).arg(tenths);
}

QIcon make_dock_icon(sm_dock_icon_t type, const QColor &color, int size)
{
	const int scale = 3;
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
		body << QPointF(s * 0.68, s * 0.18) << QPointF(s * 0.82, s * 0.32) << QPointF(s * 0.36, s * 0.78)
		     << QPointF(s * 0.20, s * 0.80) << QPointF(s * 0.22, s * 0.64);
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
	case sm_dock_icon_t::Headphones: {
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
	case sm_dock_icon_t::Sliders: {
		p.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap));
		p.drawLine(QPointF(s * 0.16, s * 0.25), QPointF(s * 0.84, s * 0.25));
		p.drawLine(QPointF(s * 0.16, s * 0.50), QPointF(s * 0.84, s * 0.50));
		p.drawLine(QPointF(s * 0.16, s * 0.75), QPointF(s * 0.84, s * 0.75));
		p.setPen(Qt::NoPen);
		p.setBrush(color);
		const double kr = std::max(2.0, s * 0.11);
		p.drawEllipse(QPointF(s * 0.66, s * 0.25), kr, kr);
		p.drawEllipse(QPointF(s * 0.34, s * 0.50), kr, kr);
		p.drawEllipse(QPointF(s * 0.62, s * 0.75), kr, kr);
		break;
	}
	case sm_dock_icon_t::Sequential: {
		p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(Qt::NoBrush);
		p.drawLine(QPointF(s * 0.14, s * 0.26), QPointF(s * 0.54, s * 0.26));
		p.drawLine(QPointF(s * 0.14, s * 0.50), QPointF(s * 0.54, s * 0.50));
		p.drawLine(QPointF(s * 0.14, s * 0.74), QPointF(s * 0.48, s * 0.74));
		p.drawLine(QPointF(s * 0.74, s * 0.22), QPointF(s * 0.74, s * 0.78));
		p.drawLine(QPointF(s * 0.60, s * 0.64), QPointF(s * 0.74, s * 0.78));
		p.drawLine(QPointF(s * 0.88, s * 0.64), QPointF(s * 0.74, s * 0.78));
		break;
	}
	case sm_dock_icon_t::Loop: {
		p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(Qt::NoBrush);
		p.drawLine(QPointF(s * 0.20, s * 0.44), QPointF(s * 0.20, s * 0.30));
		p.drawLine(QPointF(s * 0.20, s * 0.30), QPointF(s * 0.78, s * 0.30));
		p.drawLine(QPointF(s * 0.64, s * 0.17), QPointF(s * 0.80, s * 0.30));
		p.drawLine(QPointF(s * 0.64, s * 0.43), QPointF(s * 0.80, s * 0.30));
		p.drawLine(QPointF(s * 0.80, s * 0.56), QPointF(s * 0.80, s * 0.70));
		p.drawLine(QPointF(s * 0.80, s * 0.70), QPointF(s * 0.22, s * 0.70));
		p.drawLine(QPointF(s * 0.36, s * 0.57), QPointF(s * 0.20, s * 0.70));
		p.drawLine(QPointF(s * 0.36, s * 0.83), QPointF(s * 0.20, s * 0.70));
		break;
	}
	case sm_dock_icon_t::FilterUnplayed: {
		p.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(QRectF(s * 0.18, s * 0.18, s * 0.64, s * 0.64), 2.5, 2.5);
		p.drawLine(QPointF(s * 0.34, s * 0.52), QPointF(s * 0.46, s * 0.64));
		p.drawLine(QPointF(s * 0.46, s * 0.64), QPointF(s * 0.68, s * 0.38));
		break;
	}
	case sm_dock_icon_t::StopStream: {
		p.setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(Qt::NoBrush);
		p.drawArc(QRectF(s * 0.20, s * 0.22, s * 0.60, s * 0.60), 130 * 16, 280 * 16);
		p.drawLine(QPointF(s * 0.50, s * 0.15), QPointF(s * 0.50, s * 0.48));
		break;
	}
	}

	p.end();
	return QIcon(pm);
}

QIcon make_color_swatch_icon(sm_item_color_t color, bool is_dark, int size)
{
	const int sz = std::max(10, size);
	const int scale = 3;
	QPixmap pm(sz * scale, sz * scale);
	pm.setDevicePixelRatio(static_cast<qreal>(scale));
	pm.fill(Qt::transparent);
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing, true);
	const qreal inset = 1.5;
	const qreal side = static_cast<qreal>(sz) - inset * 2.0;
	const qreal rad = std::max<qreal>(2.5, side * 0.24);
	const char *hex = sm_item_color_hex(color);
	if (hex && hex[0] != '\0') {
		p.setPen(QPen(is_dark ? QColor(255, 255, 255, 70) : QColor(0, 0, 0, 70), 1.0));
		p.setBrush(QColor(QString::fromLatin1(hex)));
		p.drawRoundedRect(QRectF(inset, inset, side, side), rad, rad);
	} else {
		p.setPen(QPen(QColor(is_dark ? "#8b95a7" : "#4a5568"), 1.25, Qt::DashLine, Qt::RoundCap, Qt::RoundJoin));
		p.setBrush(Qt::NoBrush);
		p.drawRoundedRect(QRectF(inset, inset, side, side), rad, rad);
	}
	p.end();
	return QIcon(pm);
}

QIcon make_tally_dot_icon(const QColor &color, int size)
{
	const int scale = 3;
	QPixmap pm(size * scale, size * scale);
	pm.fill(Qt::transparent);
	pm.setDevicePixelRatio(static_cast<qreal>(scale));
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setPen(Qt::NoPen);
	p.setBrush(color);
	const qreal r = (static_cast<qreal>(size) - 2.0) * 0.5;
	p.drawEllipse(QPointF(static_cast<qreal>(size) * 0.5, static_cast<qreal>(size) * 0.5), r, r);
	p.end();
	return QIcon(pm);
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

QString make_slim_slider_style(const QString &accent_color, const sm_theme_tokens_t &th)
{
	return QString(
		       "QSlider::groove:horizontal { border: none; height: 4px; border-radius: 2px; "
		       "background-color: %2; }"
		       "QSlider::sub-page:horizontal { border: none; height: 4px; border-radius: 2px; "
		       "background-color: %1; }"
		       "QSlider::handle:horizontal { background-color: %3; border: none; width: 10px; "
		       "height: 10px; margin: -3px 0; border-radius: 5px; }"
		       "QSlider::handle:horizontal:hover { background-color: %4; width: 12px; height: 12px; "
		       "margin: -4px 0; border-radius: 6px; }")
		.arg(accent_color, sm_qs(th.groove_bg), sm_qs(th.handle_bg), sm_qs(th.handle_hover));
}

QString make_dialog_seg_btn_style(const sm_theme_tokens_t &th)
{
	return QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 4px; "
		       "color: %3; font-size: 11px; font-weight: 600; padding: 3px 8px; margin: 0px; min-width: 0px; min-height: 0px; }"
		       "QPushButton:hover { background-color: %4; }"
		       "QPushButton:checked { background-color: %5; border: 1px solid %6; color: %7; }")
		.arg(sm_qs(th.surface_pill), sm_qs(th.border_subtle), sm_qs(th.text_secondary),
		     sm_qs(th.surface_pill_hover), sm_qs(th.accent_bg), sm_qs(th.accent_border),
		     sm_qs(th.is_dark ? th.text_on_accent : th.accent_text));
}

QString make_dialog_primary_btn_style(const sm_theme_tokens_t &th)
{
	return QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 4px; "
		       "color: %3; font-weight: 700; padding: 4px 16px; margin: 0px; min-width: 0px; min-height: 0px; }"
		       "QPushButton:hover { background-color: %4; }"
		       "QPushButton:disabled { background-color: %5; border-color: %6; color: %7; }")
		.arg(sm_qs(th.is_dark ? "rgba(43, 108, 176, 0.55)" : "#2563eb"), sm_qs(th.accent_border),
		     sm_qs(th.text_on_accent), sm_qs(th.is_dark ? "rgba(43, 108, 176, 0.78)" : "#1d4ed8"),
		     sm_qs(th.surface_pill), sm_qs(th.border_subtle), sm_qs(th.text_dim));
}

QString make_compact_icon_btn_style(const sm_theme_tokens_t &th)
{
	return QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 4px; "
		       "color: %3; padding: 0px; margin: 0px; min-width: 0px; min-height: 0px; }"
		       "QPushButton:hover { background-color: %4; border-color: %5; color: %6; }"
		       "QPushButton:checked { background-color: %7; border-color: %8; color: %6; }"
		       "QPushButton:disabled { opacity: 0.4; }")
		.arg(sm_qs(th.surface_pill), sm_qs(th.border_subtle), sm_qs(th.text_secondary),
		     sm_qs(th.surface_pill_hover), sm_qs(th.accent), sm_qs(th.text_primary), sm_qs(th.accent_bg),
		     sm_qs(th.accent));
}

QString make_pill_btn_style(const sm_theme_tokens_t &th, int font_px, int h_pad)
{
	return QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 4px; "
		       "color: %3; font-size: %4px; font-weight: 600; padding: 0px %5px; margin: 0px; "
		       "min-width: 0px; min-height: 0px; }"
		       "QPushButton:hover { background-color: %6; border-color: %7; color: %8; }"
		       "QPushButton:checked { background-color: %9; border-color: %10; color: %11; }")
		.arg(sm_qs(th.surface_pill), sm_qs(th.border), sm_qs(th.text_secondary))
		.arg(font_px)
		.arg(h_pad)
		.arg(sm_qs(th.surface_pill_hover), sm_qs(th.accent), sm_qs(th.text_primary), sm_qs(th.accent_bg),
		     sm_qs(th.accent), sm_qs(th.is_dark ? th.text_on_accent : th.accent_text));
}

QString make_compact_text_btn_style(const sm_theme_tokens_t &th, int font_px, int h_pad, bool primary)
{
	if (primary) {
		return QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 4px; "
			       "color: #ffffff; font-size: %3px; font-weight: 700; padding: 0px %4px; margin: 0px; "
			       "min-width: 0px; min-height: 0px; }"
			       "QPushButton:hover { background-color: %5; border-color: %5; }"
			       "QPushButton:disabled { background-color: %6; border-color: %7; color: %8; }")
			.arg(sm_qs(th.accent), sm_qs(th.accent))
			.arg(font_px)
			.arg(h_pad)
			.arg(sm_qs(th.accent_hover), sm_qs(th.surface_pill), sm_qs(th.border_subtle),
			     sm_qs(th.text_dim));
	}
	return QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 4px; "
		       "color: %3; font-size: %4px; font-weight: 600; padding: 0px %5px; margin: 0px; "
		       "min-width: 0px; min-height: 0px; }"
		       "QPushButton:hover { background-color: %6; border-color: %7; color: %8; }"
		       "QPushButton:checked { background-color: %9; border-color: %10; color: %11; }"
		       "QPushButton:disabled { background-color: transparent; border-color: %12; color: %13; }")
		.arg(sm_qs(th.surface_pill), sm_qs(th.border), sm_qs(th.text_primary))
		.arg(font_px)
		.arg(h_pad)
		.arg(sm_qs(th.surface_pill_hover), sm_qs(th.accent), sm_qs(th.text_primary), sm_qs(th.accent_bg),
		     sm_qs(th.accent), sm_qs(th.is_dark ? th.text_on_accent : th.accent_text),
		     sm_qs(th.border_subtle), sm_qs(th.text_dim));
}

void fit_text_button_width(QPushButton *btn, int font_px, bool bold, int h_pad, int extra_px)
{
	if (!btn)
		return;
	QFont f = btn->font();
	if (font_px > 0)
		f.setPixelSize(font_px);
	if (bold)
		f.setBold(true);
	const QFontMetrics fm(f);
	const int text_w = btn->text().isEmpty() ? 0 : fm.horizontalAdvance(btn->text());
	int icon_w = 0;
	if (!btn->icon().isNull()) {
		icon_w = btn->iconSize().width() + (btn->text().isEmpty() ? 0 : 6);
	}
	const int min_w = text_w + icon_w + (h_pad * 2) + extra_px;
	btn->setMinimumWidth(std::max(min_w, 24));
	const QSizePolicy sp = btn->sizePolicy();
	if (sp.horizontalPolicy() != QSizePolicy::MinimumExpanding && sp.horizontalPolicy() != QSizePolicy::Expanding)
		btn->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
}

void configure_compact_text_btn(QPushButton *btn, const sm_theme_tokens_t &th, int height_px, int font_px, int h_pad,
				bool primary)
{
	if (!btn)
		return;
	if (height_px > 0)
		btn->setFixedHeight(height_px);
	btn->setFocusPolicy(Qt::NoFocus);
	btn->setCursor(Qt::PointingHandCursor);
	btn->setStyleSheet(make_compact_text_btn_style(th, font_px, h_pad, primary));
	fit_text_button_width(btn, font_px, true, h_pad, 8);
}

void configure_collapsible_section_btn(QPushButton *btn, const sm_theme_tokens_t &th)
{
	if (!btn)
		return;
	btn->setFlat(false);
	btn->setFixedHeight(30);
	btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	btn->setFocusPolicy(Qt::NoFocus);
	btn->setCursor(Qt::PointingHandCursor);
	btn->setStyleSheet(
		QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 5px; "
			"color: %3; text-align: left; font-size: 11px; font-weight: 700; "
			"padding: 0px 12px; margin: 0px; min-width: 0px; min-height: 0px; }"
			"QPushButton:hover { background-color: %4; border-color: %5; }"
			"QPushButton:pressed { background-color: %6; border-color: %5; }")
			.arg(sm_qs(th.surface_card_alt), sm_qs(th.border_subtle), sm_qs(th.text_primary),
			     sm_qs(th.surface_pill_hover), sm_qs(th.border_hover), sm_qs(th.surface_card)));
}

void scroll_reveal_expanded_section(QWidget *toggle_btn, QWidget *content_widget)
{
	if (!content_widget)
		return;

	QScrollArea *scroll_area = nullptr;
	for (QWidget *w = content_widget->parentWidget(); w; w = w->parentWidget()) {
		if ((scroll_area = qobject_cast<QScrollArea *>(w)) != nullptr)
			break;
	}
	if (!scroll_area && toggle_btn) {
		for (QWidget *w = toggle_btn->parentWidget(); w; w = w->parentWidget()) {
			if ((scroll_area = qobject_cast<QScrollArea *>(w)) != nullptr)
				break;
		}
	}
	if (!scroll_area)
		return;

	QPointer<QScrollArea> sa(scroll_area);
	QPointer<QWidget> btn(toggle_btn);
	QPointer<QWidget> content(content_widget);
	QTimer::singleShot(0, sa, [sa, btn, content]() {
		if (!sa || !content || !content->isVisible())
			return;
		QWidget *scroll_widget = sa->widget();
		QScrollBar *sb = sa->verticalScrollBar();
		if (!scroll_widget || !sb || !sa->viewport())
			return;

		for (QWidget *w = content.data(); w; w = w->parentWidget()) {
			if (QLayout *lay = w->layout())
				lay->activate();
			if (w == scroll_widget)
				break;
		}
		scroll_widget->updateGeometry();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);

		const int viewport_h = sa->viewport()->height();
		if (viewport_h <= 0 || sb->maximum() <= sb->minimum())
			return;

		const int toggle_top =
			btn ? btn->mapTo(scroll_widget, QPoint(0, 0)).y() : content->mapTo(scroll_widget, QPoint(0, 0)).y();
		const int content_bottom = content->mapTo(scroll_widget, QPoint(0, content->height())).y();
		const int reveal_bottom = content_bottom - viewport_h + 16;
		const int keep_toggle_top = std::max(0, toggle_top - 8);
		const int target = std::clamp(std::min(reveal_bottom, keep_toggle_top), sb->minimum(), sb->maximum());
		if (target > sb->value())
			sb->setValue(target);
	});
}

void populate_color_tag_combo(QComboBox *combo, bool is_dark)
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
		combo->addItem(make_color_swatch_icon(e.color, is_dark), QString::fromUtf8(obs_module_text(e.key)),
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

QString format_target_scene_display(const std::string &target_scene)
{
	if (target_scene.empty())
		return {};
	if (target_scene == SM_TARGET_SCENE_PREVIOUS)
		return QString::fromUtf8(obs_module_text("ItemTargetScenePrevious"));
	return QString::fromUtf8(target_scene.c_str());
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
				    const sm_theme_tokens_t &th, int pill_size)
{
	auto *row = new QHBoxLayout();
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(4);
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
	const int sz = std::max(22, pill_size);
	const int icon_px = std::max(12, sz - 8);
	const QString sel_border = th.is_dark ? "#ffffff" : "#111827";
	const QString pill_style =
		QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 5px; "
			"padding: 0px; margin: 0px; min-width: 0px; min-height: 0px; }"
			"QPushButton:hover { background-color: %3; border-color: %4; }"
			"QPushButton:checked { background-color: %5; border: 2px solid %6; }"
			"QPushButton:disabled { opacity: 0.35; }")
			.arg(sm_qs(th.surface_pill), sm_qs(th.border_subtle), sm_qs(th.surface_pill_hover),
			     sm_qs(th.border_hover), sm_qs(th.accent_bg), sel_border);
	for (const auto &opt : kColorOpts) {
		auto *cb = new QPushButton(parent);
		cb->setCheckable(true);
		cb->setFixedSize(sz, sz);
		cb->setFocusPolicy(Qt::NoFocus);
		cb->setCursor(Qt::PointingHandCursor);
		cb->setToolTip(QString::fromUtf8(obs_module_text(opt.key)));
		cb->setIcon(make_color_swatch_icon(opt.color, th.is_dark, icon_px));
		cb->setIconSize(QSize(icon_px, icon_px));
		cb->setStyleSheet(pill_style);
		group->addButton(cb, static_cast<int>(opt.color));
		if (opt.color == initial_color)
			cb->setChecked(true);
		row->addWidget(cb);
	}
	return row;
}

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

sm_elided_label_t::sm_elided_label_t(const QString &text, QWidget *parent) : QLabel(text, parent)
{
	setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	setMinimumWidth(0);
}

void sm_elided_label_t::set_max_lines(int max_lines)
{
	const int clamped = std::max(1, max_lines);
	if (max_lines_ == clamped)
		return;
	max_lines_ = clamped;
	setSizePolicy(QSizePolicy::Ignored, max_lines_ > 1 ? QSizePolicy::Minimum : QSizePolicy::Preferred);
	updateGeometry();
	update();
}

bool sm_elided_label_t::hasHeightForWidth() const
{
	return max_lines_ > 1;
}

int sm_elided_label_t::compute_wrapped_height(int avail_width) const
{
	const QMargins m = contentsMargins();
	const int fm_h = fontMetrics().height();
	if (max_lines_ <= 1)
		return fm_h + m.top() + m.bottom();
	const int w = std::max(24, avail_width - m.left() - m.right());
	QString txt = text();
	txt.replace('\n', ' ');
	if (txt.isEmpty())
		return fm_h + m.top() + m.bottom();

	QTextLayout layout(txt, font());
	QTextOption opt;
	opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
	layout.setTextOption(opt);
	layout.beginLayout();
	qreal total_h = 0.0;
	int count = 0;
	while (count < max_lines_) {
		QTextLine line = layout.createLine();
		if (!line.isValid())
			break;
		line.setLineWidth(static_cast<qreal>(w));
		line.setPosition(QPointF(0.0, total_h));
		total_h += line.height();
		++count;
	}
	layout.endLayout();
	const int px = std::max(fm_h, static_cast<int>(std::ceil(total_h)));
	return px + m.top() + m.bottom();
}

int sm_elided_label_t::heightForWidth(int width) const
{
	if (max_lines_ <= 1)
		return QLabel::heightForWidth(width);
	return compute_wrapped_height(width);
}

QSize sm_elided_label_t::sizeHint() const
{
	if (max_lines_ <= 1)
		return QLabel::sizeHint();
	const int ref_w = (width() > 24) ? width() : 200;
	return QSize(QLabel::sizeHint().width(), compute_wrapped_height(ref_w));
}

QSize sm_elided_label_t::minimumSizeHint() const
{
	if (max_lines_ <= 1)
		return QLabel::minimumSizeHint();
	const QMargins m = contentsMargins();
	return QSize(0, fontMetrics().height() + m.top() + m.bottom());
}

void sm_elided_label_t::paintEvent(QPaintEvent *)
{
	QPainter p(this);
	const QRect cr = contentsRect();
	if (cr.width() <= 0 || cr.height() <= 0)
		return;
	p.setFont(font());
	p.setPen(palette().color(foregroundRole()));

	if (max_lines_ <= 1) {
		const QString elided = fontMetrics().elidedText(text(), Qt::ElideRight, cr.width());
		p.drawText(cr, static_cast<int>(alignment()) | Qt::TextSingleLine, elided);
		return;
	}

	QString txt = text();
	txt.replace('\n', ' ');
	if (txt.isEmpty())
		return;

	QTextLayout layout(txt, font());
	QTextOption opt;
	opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
	layout.setTextOption(opt);
	layout.beginLayout();

	qreal y = 0.0;
	int line_idx = 0;
	int last_start = 0;
	int last_len = 0;
	qreal last_y = 0.0;
	qreal last_h = static_cast<qreal>(fontMetrics().height());
	bool has_overflow = false;

	while (line_idx < max_lines_) {
		QTextLine line = layout.createLine();
		if (!line.isValid())
			break;
		line.setLineWidth(static_cast<qreal>(cr.width()));
		line.setPosition(QPointF(0.0, y));
		last_start = line.textStart();
		last_len = line.textLength();
		last_y = y;
		last_h = line.height();
		y += line.height();
		++line_idx;
		if (line_idx == max_lines_ && (last_start + last_len) < txt.size()) {
			has_overflow = true;
			break;
		}
	}
	layout.endLayout();

	const int drawn_lines = layout.lineCount();
	const int full_draw_count = has_overflow ? std::max(0, drawn_lines - 1) : drawn_lines;
	for (int i = 0; i < full_draw_count; ++i) {
		layout.lineAt(i).draw(&p, QPointF(static_cast<qreal>(cr.left()), static_cast<qreal>(cr.top())));
	}
	if (has_overflow && drawn_lines > 0) {
		const QString remaining = txt.mid(last_start);
		const QString elided = fontMetrics().elidedText(remaining, Qt::ElideRight, cr.width());
		const QRect last_rect(cr.left(), cr.top() + static_cast<int>(std::floor(last_y)), cr.width(),
				      static_cast<int>(std::ceil(last_h)) + 2);
		p.drawText(last_rect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, elided);
	}
}

sm_clickable_label_t::sm_clickable_label_t(const QString &text, QWidget *parent) : QLabel(text, parent)
{
	setCursor(Qt::PointingHandCursor);
}

void sm_clickable_label_t::set_on_click(std::function<void()> cb)
{
	on_click_ = std::move(cb);
}

void sm_clickable_label_t::mouseReleaseEvent(QMouseEvent *e)
{
	if (e && e->button() == Qt::LeftButton && rect().contains(e->position().toPoint()) && on_click_) {
		on_click_();
		e->accept();
		return;
	}
	QLabel::mouseReleaseEvent(e);
}

sm_tab_scroll_area_t::sm_tab_scroll_area_t(QWidget *parent) : QScrollArea(parent) {}

void sm_tab_scroll_area_t::wheelEvent(QWheelEvent *e)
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

sm_click_slider_t::sm_click_slider_t(Qt::Orientation orientation, QWidget *parent) : QSlider(orientation, parent)
{
	setMouseTracking(true);
}

void sm_click_slider_t::set_precise_tooltip(bool precise)
{
	precise_tooltip_ = precise;
}

void sm_click_slider_t::set_timeline_markers(int64_t duration_ms, int64_t trim_in_ms, int64_t trim_out_ms,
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

void sm_click_slider_t::paintEvent(QPaintEvent *event)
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
		const double ratio =
			std::clamp(static_cast<double>(ms) / static_cast<double>(duration_ms_), 0.0, 1.0);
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

void sm_click_slider_t::mousePressEvent(QMouseEvent *event)
{
	if (event && event->button() == Qt::LeftButton && orientation() == Qt::Horizontal) {
		QStyleOptionSlider opt;
		initStyleOption(&opt);
		const QRect groove = style()->subControlRect(QStyle::CC_Slider, &opt, QStyle::SC_SliderGroove, this);
		if (groove.width() > 0) {
			const int x = std::clamp(event->position().toPoint().x() - groove.x(), 0, groove.width());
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

void sm_click_slider_t::mouseMoveEvent(QMouseEvent *event)
{
	if (event && orientation() == Qt::Horizontal) {
		QStyleOptionSlider opt;
		initStyleOption(&opt);
		const QRect groove = style()->subControlRect(QStyle::CC_Slider, &opt, QStyle::SC_SliderGroove, this);
		if (groove.width() > 0) {
			const int x = std::clamp(event->position().toPoint().x() - groove.x(), 0, groove.width());
			if (duration_ms_ > 0 && isEnabled()) {
				const double ratio = std::clamp(
					static_cast<double>(x) / static_cast<double>(groove.width()), 0.0, 1.0);
				const int64_t hover_ms =
					static_cast<int64_t>(std::llround(ratio * static_cast<double>(duration_ms_)));
				const QString tip = precise_tooltip_ ? format_ms_precise(hover_ms)
								     : format_ms(hover_ms);
				QToolTip::showText(event->globalPosition().toPoint(), tip, this);
			}
			if ((event->buttons() & Qt::LeftButton) && isSliderDown()) {
				const int val = QStyle::sliderValueFromPosition(minimum(), maximum(), x, groove.width(),
										invertedAppearance());
				setSliderPosition(val);
				setValue(val);
				event->accept();
				return;
			}
		}
	}
	QSlider::mouseMoveEvent(event);
}

void sm_click_slider_t::mouseReleaseEvent(QMouseEvent *event)
{
	if (event && event->button() == Qt::LeftButton && isSliderDown()) {
		setSliderDown(false);
		event->accept();
		return;
	}
	QSlider::mouseReleaseEvent(event);
}

void sm_click_slider_t::leaveEvent(QEvent *event)
{
	QToolTip::hideText();
	QSlider::leaveEvent(event);
}

sm_flow_layout_t::sm_flow_layout_t(QWidget *parent, int margin, int h_spacing, int v_spacing)
	: QLayout(parent), h_space_(h_spacing), v_space_(v_spacing)
{
	setContentsMargins(margin, margin, margin, margin);
}

sm_flow_layout_t::sm_flow_layout_t(int margin, int h_spacing, int v_spacing)
	: h_space_(h_spacing), v_space_(v_spacing)
{
	setContentsMargins(margin, margin, margin, margin);
}

sm_flow_layout_t::~sm_flow_layout_t()
{
	QLayoutItem *item = nullptr;
	while ((item = takeAt(0)) != nullptr)
		delete item;
}

void sm_flow_layout_t::addItem(QLayoutItem *item)
{
	items_.append(item);
}

int sm_flow_layout_t::horizontalSpacing() const
{
	return h_space_;
}

int sm_flow_layout_t::verticalSpacing() const
{
	return v_space_;
}

Qt::Orientations sm_flow_layout_t::expandingDirections() const
{
	return {};
}

bool sm_flow_layout_t::hasHeightForWidth() const
{
	return true;
}

int sm_flow_layout_t::heightForWidth(int width) const
{
	return do_layout(QRect(0, 0, width, 0), true);
}

int sm_flow_layout_t::count() const
{
	return static_cast<int>(items_.size());
}

QLayoutItem *sm_flow_layout_t::itemAt(int index) const
{
	return (index >= 0 && index < items_.size()) ? items_.value(index) : nullptr;
}

QLayoutItem *sm_flow_layout_t::takeAt(int index)
{
	if (index >= 0 && index < items_.size())
		return items_.takeAt(index);
	return nullptr;
}

QSize sm_flow_layout_t::minimumSize() const
{
	QSize size;
	for (const QLayoutItem *item : items_) {
		if (item)
			size = size.expandedTo(item->minimumSize());
	}
	const QMargins m = contentsMargins();
	size += QSize(m.left() + m.right(), m.top() + m.bottom());
	return size;
}

QSize sm_flow_layout_t::sizeHint() const
{
	return minimumSize();
}

void sm_flow_layout_t::setGeometry(const QRect &rect)
{
	QLayout::setGeometry(rect);
	do_layout(rect, false);
}

int sm_flow_layout_t::do_layout(const QRect &rect, bool test_only) const
{
	int left = 0, top = 0, right = 0, bottom = 0;
	getContentsMargins(&left, &top, &right, &bottom);
	const QRect effective_rect = rect.adjusted(+left, +top, -right, -bottom);
	int x = effective_rect.x();
	int y = effective_rect.y();
	int line_height = 0;
	const int max_w = std::max(1, effective_rect.width());

	for (QLayoutItem *item : items_) {
		if (!item)
			continue;
		const QWidget *wid = item->widget();
		if (wid && wid->isHidden())
			continue;
		QSize item_sz = item->sizeHint();
		if (item_sz.width() <= 0)
			item_sz = item->minimumSize();
		const int w = std::min(item_sz.width(), max_w);
		const int h = item_sz.height();
		const int space_x = horizontalSpacing();
		const int space_y = verticalSpacing();

		int next_x = x + w + space_x;
		if (next_x - space_x > effective_rect.right() + 1 && line_height > 0) {
			x = effective_rect.x();
			y = y + line_height + space_y;
			next_x = x + w + space_x;
			line_height = 0;
		}
		if (!test_only)
			item->setGeometry(QRect(QPoint(x, y), QSize(w, h)));
		x = next_x;
		line_height = std::max(line_height, h);
	}
	return y + line_height - rect.y() + bottom;
}

#endif // SM_HAS_OBS && SM_HAS_QT && !SM_STANDALONE_TESTS

} // namespace sm
