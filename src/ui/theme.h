/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "settings/settings.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#if defined(SM_HAS_OBS) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include <QColor>
#include <QIcon>
#include <QLabel>
#include <QLayout>
#include <QList>
#include <QRect>
#include <QScrollArea>
#include <QSlider>
#include <QString>

class QButtonGroup;
class QComboBox;
class QEvent;
class QHBoxLayout;
class QLayoutItem;
class QMouseEvent;
class QPaintEvent;
class QPushButton;
class QWheelEvent;
class QWidget;
#endif

namespace sm {

struct sm_media_probe_result_t;

bool sm_theme_is_dark_luminance(int r, int g, int b);

struct sm_theme_tokens_t {
	bool is_dark = true;

	// Surfaces
	std::string surface_card;
	std::string surface_card_alt;
	std::string surface_row;
	std::string surface_row_hover;
	std::string surface_header;
	std::string surface_header_hover;
	std::string surface_pill;
	std::string surface_pill_hover;
	std::string surface_overlay_solid;
	std::string surface_toast;
	std::string thumb_bg;
	std::string drop_overlay_bg;

	// Borders
	std::string border;
	std::string border_subtle;
	std::string border_hover;
	std::string border_dashed;

	// Text & Icons
	std::string text_primary;
	std::string text_secondary;
	std::string text_muted;
	std::string text_dim;
	std::string text_on_accent;
	std::string icon_primary;
	std::string icon_muted;

	// Broadcast Semantics
	std::string pgm;
	std::string pgm_hover;
	std::string pgm_bg;
	std::string pgm_bg_hover;
	std::string pgm_border;
	std::string pgm_soft_bg;
	std::string pgm_soft_text;

	std::string prv;
	std::string prv_bg;
	std::string prv_bg_hover;
	std::string prv_border;
	std::string prv_soft_bg;
	std::string prv_soft_text;

	std::string amber;
	std::string amber_bg;
	std::string amber_bg_hover;
	std::string amber_border;
	std::string amber_text;

	std::string accent;
	std::string accent_bg;
	std::string accent_hover;
	std::string accent_border;
	std::string accent_text;

	std::string teal;
	std::string teal_bg;
	std::string teal_border;
	std::string teal_text;

	std::string purple_bg;
	std::string purple_text;

	std::string danger;
	std::string danger_bg;
	std::string danger_border;
	std::string danger_text;

	std::string groove_bg;
	std::string handle_bg;
	std::string handle_hover;
};

sm_theme_tokens_t sm_theme_tokens_for_mode(bool dark);
bool sm_compute_send_program_enabled(bool in_program, bool studio_mode_active);
bool sm_playlist_item_has_visible_metadata(const sm_playlist_item_t &item, const sm_dock_appearance_t &appear);
std::string sm_accordion_next_expanded_id(const std::string &current_expanded_id, const std::string &clicked_id,
					  bool multi_select_modifier);
std::string sm_format_media_tech_info(uint32_t width, uint32_t height, uint32_t fps_x100, bool is_image);
bool sm_should_show_expanded_filename(const std::string &title, const std::string &file_path);
bool sm_expanded_card_has_text_details(const sm_dock_appearance_t &appear);
bool sm_expanded_card_has_any_details(const sm_dock_appearance_t &appear);

#if defined(SM_HAS_OBS) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

inline constexpr const char *SM_MIME_ITEM_ID = "application/x-streammedia-item-id";

inline QString sm_qs(const std::string &s)
{
	return QString::fromUtf8(s.c_str());
}

sm_theme_tokens_t sm_theme_from_widget(const QWidget *widget);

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
	Headphones,
	Sliders,
	Sequential,
	Loop,
	FilterUnplayed,
	StopStream,
};

QIcon make_dock_icon(sm_dock_icon_t type, const QColor &color, int size = 16);
QIcon make_color_swatch_icon(sm_item_color_t color, bool is_dark = true, int size = 14);
QIcon make_tally_dot_icon(const QColor &color, int size = 10);
QLabel *make_tag_chip(const QString &text, const QString &bg_rgba, const QString &fg_hex, QWidget *parent);

QString make_slim_slider_style(const QString &accent_color, const sm_theme_tokens_t &th);
QString make_dialog_seg_btn_style(const sm_theme_tokens_t &th);
QString make_dialog_primary_btn_style(const sm_theme_tokens_t &th);
QString make_compact_icon_btn_style(const sm_theme_tokens_t &th);
QString make_pill_btn_style(const sm_theme_tokens_t &th, int font_px = 10, int h_pad = 8);
QString make_compact_text_btn_style(const sm_theme_tokens_t &th, int font_px = 11, int h_pad = 10, bool primary = false);
void fit_text_button_width(QPushButton *btn, int font_px = 11, bool bold = false, int h_pad = 10, int extra_px = 8);
void configure_compact_text_btn(QPushButton *btn, const sm_theme_tokens_t &th, int height_px = 26, int font_px = 11,
				int h_pad = 10, bool primary = false);
void configure_collapsible_section_btn(QPushButton *btn, const sm_theme_tokens_t &th);
void scroll_reveal_expanded_section(QWidget *toggle_btn, QWidget *content_widget);

QString format_ms(int64_t ms);
QString format_ms_precise(int64_t ms);

void populate_color_tag_combo(QComboBox *combo, bool is_dark = true);
void populate_transition_type_combo(QComboBox *combo);
void populate_block_end_action_combo(QComboBox *combo);
QString format_block_end_badge(const sm_playlist_item_t &hdr);
QString format_target_scene_display(const std::string &target_scene);
QString build_rich_row_tooltip(const sm_playlist_item_t &item, const sm_media_probe_result_t &probe,
			       bool is_queued_next);
void open_browser_target_in_system(bool is_local, const QString &url_text, const QString &file_text);
bool can_open_browser_target(bool is_local, const QString &url_text, const QString &file_text);
QString role_description_text(sm_source_role_t role);
QHBoxLayout *create_color_pills_row(QWidget *parent, QButtonGroup *group, sm_item_color_t initial_color,
				    const sm_theme_tokens_t &th, int pill_size = 24);
void show_silent_notice(QWidget *parent, const QString &title, const QString &message);

class sm_elided_label_t : public QLabel {
public:
	explicit sm_elided_label_t(const QString &text = QString(), QWidget *parent = nullptr);

	void set_max_lines(int max_lines);
	int max_lines() const { return max_lines_; }

	bool hasHeightForWidth() const override;
	int heightForWidth(int width) const override;
	QSize sizeHint() const override;
	QSize minimumSizeHint() const override;

protected:
	void paintEvent(QPaintEvent *event) override;

private:
	int compute_wrapped_height(int avail_width) const;
	int max_lines_ = 1;
};

class sm_clickable_label_t : public QLabel {
public:
	explicit sm_clickable_label_t(const QString &text, QWidget *parent = nullptr);
	void set_on_click(std::function<void()> cb);

protected:
	void mouseReleaseEvent(QMouseEvent *e) override;

private:
	std::function<void()> on_click_;
};

class sm_tab_scroll_area_t : public QScrollArea {
public:
	explicit sm_tab_scroll_area_t(QWidget *parent = nullptr);

protected:
	void wheelEvent(QWheelEvent *e) override;
};

class sm_click_slider_t : public QSlider {
public:
	explicit sm_click_slider_t(Qt::Orientation orientation, QWidget *parent = nullptr);

	void set_precise_tooltip(bool precise);
	void set_timeline_markers(int64_t duration_ms, int64_t trim_in_ms, int64_t trim_out_ms,
				  int64_t cue_remaining_ms);

protected:
	void paintEvent(QPaintEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void leaveEvent(QEvent *event) override;

private:
	int64_t duration_ms_ = 0;
	int64_t trim_in_ms_ = 0;
	int64_t trim_out_ms_ = 0;
	int64_t cue_remaining_ms_ = 0;
	bool precise_tooltip_ = false;
};

class sm_flow_layout_t : public QLayout {
public:
	explicit sm_flow_layout_t(QWidget *parent, int margin = 0, int h_spacing = 4, int v_spacing = 4);
	explicit sm_flow_layout_t(int margin = 0, int h_spacing = 4, int v_spacing = 4);
	~sm_flow_layout_t() override;

	void addItem(QLayoutItem *item) override;
	int horizontalSpacing() const;
	int verticalSpacing() const;
	Qt::Orientations expandingDirections() const override;
	bool hasHeightForWidth() const override;
	int heightForWidth(int width) const override;
	int count() const override;
	QLayoutItem *itemAt(int index) const override;
	QSize minimumSize() const override;
	void setGeometry(const QRect &rect) override;
	QSize sizeHint() const override;
	QLayoutItem *takeAt(int index) override;

private:
	int do_layout(const QRect &rect, bool test_only) const;

	QList<QLayoutItem *> items_;
	int h_space_ = 4;
	int v_space_ = 4;
};

#endif // SM_HAS_OBS && SM_HAS_QT && !SM_STANDALONE_TESTS

} // namespace sm
