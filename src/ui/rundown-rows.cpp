/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "ui/rundown-rows.h"

#if defined(SM_HAS_OBS) && defined(SM_HAS_FRONTEND) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

#include "ui/theme.h"

#include <obs-module.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include <QApplication>
#include <QContextMenuEvent>
#include <QDrag>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QStringList>
#include <QVBoxLayout>

namespace sm {

namespace {

QPixmap make_translucent_drag_pixmap(QWidget *w)
{
	if (!w)
		return {};
	const QPixmap snap_pm = w->grab();
	if (snap_pm.isNull())
		return {};
	QPixmap ghost(snap_pm.size());
	ghost.setDevicePixelRatio(snap_pm.devicePixelRatio());
	ghost.fill(Qt::transparent);
	QPainter p(&ghost);
	p.setOpacity(0.84);
	p.drawPixmap(0, 0, snap_pm);
	p.end();
	return ghost;
}

QPixmap make_card_thumb_pixmap(const QImage &src)
{
	if (src.isNull())
		return {};
	constexpr int kTargetW = 188;
	constexpr int kTargetH = 104;
	QImage fitted = src.scaled(kTargetW, kTargetH, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	fitted.setDevicePixelRatio(1.0);
	QImage canvas(kTargetW, kTargetH, QImage::Format_ARGB32_Premultiplied);
	canvas.setDevicePixelRatio(1.0);
	canvas.fill(QColor(13, 17, 23));
	QPainter p(&canvas);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);
	const int x = (kTargetW - fitted.width()) / 2;
	const int y = (kTargetH - fitted.height()) / 2;
	p.drawImage(QRect(x, y, fitted.width(), fitted.height()), fitted);
	p.end();
	QPixmap pm = QPixmap::fromImage(canvas);
	pm.setDevicePixelRatio(2.0);
	return pm;
}

class sm_flow_layout_t : public QLayout {
public:
	explicit sm_flow_layout_t(QWidget *parent = nullptr, int margin = 0, int h_spacing = 4, int v_spacing = 4)
		: QLayout(parent), h_space_(h_spacing), v_space_(v_spacing)
	{
		setContentsMargins(margin, margin, margin, margin);
	}
	~sm_flow_layout_t() override
	{
		while (QLayoutItem *item = takeAt(0))
			delete item;
	}
	void addItem(QLayoutItem *item) override { items_.push_back(item); }
	Qt::Orientations expandingDirections() const override { return {}; }
	bool hasHeightForWidth() const override { return true; }
	int heightForWidth(int width) const override { return do_layout(QRect(0, 0, width, 0), true); }
	int count() const override { return static_cast<int>(items_.size()); }
	QLayoutItem *itemAt(int index) const override
	{
		return (index >= 0 && index < static_cast<int>(items_.size())) ? items_[static_cast<size_t>(index)]
									       : nullptr;
	}
	QSize minimumSize() const override
	{
		QSize size;
		for (const QLayoutItem *it : items_)
			size = size.expandedTo(it->minimumSize());
		const QMargins m = contentsMargins();
		return size + QSize(m.left() + m.right(), m.top() + m.bottom());
	}
	void setGeometry(const QRect &rect) override
	{
		QLayout::setGeometry(rect);
		do_layout(rect, false);
	}
	QSize sizeHint() const override { return minimumSize(); }
	QLayoutItem *takeAt(int index) override
	{
		if (index < 0 || index >= static_cast<int>(items_.size()))
			return nullptr;
		QLayoutItem *it = items_[static_cast<size_t>(index)];
		items_.erase(items_.begin() + index);
		return it;
	}

private:
	int do_layout(const QRect &rect, bool test_only) const
	{
		int left = 0, top = 0, right = 0, bottom = 0;
		getContentsMargins(&left, &top, &right, &bottom);
		const QRect eff = rect.adjusted(+left, +top, -right, -bottom);
		int x = eff.x();
		int y = eff.y();
		int line_h = 0;
		for (QLayoutItem *it : items_) {
			const QSize sh = it->sizeHint();
			int next_x = x + sh.width() + h_space_;
			if (next_x - h_space_ > eff.right() && line_h > 0) {
				x = eff.x();
				y += line_h + v_space_;
				next_x = x + sh.width() + h_space_;
				line_h = 0;
			}
			if (!test_only)
				it->setGeometry(QRect(QPoint(x, y), sh));
			x = next_x;
			line_h = std::max(line_h, sh.height());
		}
		return y + line_h - rect.y() + bottom;
	}

	std::vector<QLayoutItem *> items_;
	int h_space_ = 4;
	int v_space_ = 4;
};

} // namespace

// ============================================================================
// sm_playlist_row_widget_t
// ============================================================================

sm_playlist_row_widget_t::sm_playlist_row_widget_t(
	const sm_playlist_item_t &item, int row_number, sm_occurrence_info_t occ_info, bool inside_block,
	sm_item_color_t block_color, bool want_thumbs, sm_row_tally_state_t tally_state, bool is_playing, bool is_next,
	bool is_queued_next, bool is_selected, bool is_expanded, const sm_dock_appearance_t &appear,
	const sm_media_probe_result_t &probe, std::function<void(Qt::KeyboardModifiers)> on_select,
	std::function<void()> on_play_program,
	std::function<void()> on_cue_preview, std::function<void()> on_rename, std::function<void()> on_edit,
	std::function<void()> on_relocate, std::function<void()> on_remove,
	std::function<void(const QPoint &)> on_context_menu, const sm_row_overlay_callbacks_t &overlay_cbs,
	QWidget *parent)
	: sm_rundown_entry_widget_t(parent),
	  item_id_(item.id),
	  base_title_(QString::fromUtf8(item.title.c_str())),
	  appear_(appear),
	  item_played_(item.played),
	  show_played_state_(appear.show_played_state),
	  show_next_indicator_(appear.show_next_indicator),
	  show_row_duration_(appear.show_row_duration),
	  compact_density_(appear.density == sm_dock_density_t::SM_DOCK_DENSITY_COMPACT),
	  inside_block_(inside_block),
	  want_thumbs_(want_thumbs),
	  has_cue_preview_(static_cast<bool>(on_cue_preview)),
	  tally_state_(tally_state),
	  is_playing_(tally_state != sm_row_tally_state_t::SM_ROW_TALLY_IDLE && is_playing),
	  is_next_(is_next),
	  is_queued_next_(is_queued_next),
	  is_selected_(is_selected),
	  is_expanded_(is_expanded),
	  file_missing_(probe.state == sm_probe_state_t::Missing),
	  color_tag_(appear.show_color_tags ? item.color_tag : sm_item_color_t::SM_COLOR_NONE),
	  block_color_(appear.show_color_tags ? block_color : sm_item_color_t::SM_COLOR_NONE),
	  overlay_is_active_item_(overlay_cbs.is_active_item),
	  has_resolved_tpl_def_(overlay_cbs.resolved_template != nullptr),
	  on_edit_gc_(overlay_cbs.on_edit_gc),
	  on_click_tpl_entry_(overlay_cbs.on_click_entry),
	  on_toggle_tpl_links_(overlay_cbs.on_toggle_links),
	  on_clear_tpl_overlay_(overlay_cbs.on_clear_overlay),
	  on_toggle_tpl_overlay_visible_(overlay_cbs.on_toggle_overlay_visible),
	  on_select_(std::move(on_select)),
	  on_context_menu_(std::move(on_context_menu))
{
	if (overlay_cbs.resolved_template)
		resolved_tpl_def_ = *overlay_cbs.resolved_template;
	(void)on_rename;
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const bool compact_density = compact_density_;

	setObjectName("smPlaylistRow");
	setFrameShape(QFrame::StyledPanel);
	setCursor(Qt::PointingHandCursor);
	setToolTip(build_rich_row_tooltip(item, probe, is_queued_next_));
	apply_frame_style();

	auto *outer_col = new QVBoxLayout(this);
	outer_col->setContentsMargins(0, 0, 0, 0);
	outer_col->setSpacing(0);

	auto *main_row = new QHBoxLayout();
	const int left_pad = inside_block_ ? 10 : 6;
	main_row->setContentsMargins(left_pad, compact_density ? 4 : 6, 6, compact_density ? 4 : 6);
	main_row->setSpacing(compact_density ? 5 : 6);

	const int btn_sz = compact_density ? 22 : 24;

	if (appear.show_row_index) {
		idx_lbl_ = new QLabel(QString("%1").arg(row_number, 2, 10, QChar('0')), this);
		idx_lbl_->setFixedWidth(18);
		idx_lbl_->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
		main_row->addWidget(idx_lbl_, 0, Qt::AlignTop);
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
			QString("border: none; background: transparent; color: %1; font-size: 11px; font-weight: 700;")
				.arg(sm_qs(th.prv)));
		played_chk_lbl_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
		title_row->addWidget(played_chk_lbl_, 0, Qt::AlignTop);
	}

	title_label_ = new sm_elided_label_t(base_title_, info_widget);
	title_row->addWidget(title_label_, 1);

	occ_chip_ = make_tag_chip(QString("#%1").arg(occ_info.occurrence_index), sm_qs(th.purple_bg),
				  sm_qs(th.purple_text), info_widget);
	occ_chip_->setVisible(occ_info.total_occurrences > 1);
	title_row->addWidget(occ_chip_, 0, Qt::AlignTop);

	if (show_next_indicator_) {
		next_chip_ = make_tag_chip(QString::fromUtf8(obs_module_text("DockNextBadge")), sm_qs(th.teal_bg),
					   sm_qs(th.teal_text), info_widget);
		next_chip_->setVisible(false);
		title_row->addWidget(next_chip_, 0, Qt::AlignTop);
	}

	if (show_row_duration_) {
		dur_lbl_ = new QLabel(info_widget);
		dur_lbl_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
		dur_lbl_->setStyleSheet(QString("border: none; background: transparent; color: %1; font-size: 10px; "
						"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
						.arg(sm_qs(th.text_muted)));
		const int64_t eff_ms = sm_compute_item_effective_duration_ms(
			probe.duration_ms, item.trim_in_ms, item.trim_out_ms, item.speed_percent, item.item_type,
			item.still_duration_ms);
		if (item.item_type == sm_item_type_t::SM_ITEM_IMAGE && item.still_duration_ms <= 0) {
			dur_lbl_->setText(QString::fromUtf8("∞"));
			dur_lbl_->setVisible(true);
		} else if (eff_ms > 0) {
			dur_lbl_->setText(format_ms(eff_ms));
			dur_lbl_->setVisible(true);
		} else {
			dur_lbl_->setVisible(false);
		}
		title_row->addWidget(dur_lbl_, 0, Qt::AlignTop);
	}

	info_col->addLayout(title_row);

	if (file_missing_) {
		auto *missing_label = new QLabel(QString::fromUtf8(obs_module_text("DockMissingFileBadge")), info_widget);
		missing_label->setStyleSheet(QString("border: none; background: transparent; color: %1; "
						     "font-size: 10px; font-weight: 700;")
						     .arg(sm_qs(th.danger_text)));
		info_col->addWidget(missing_label);
	}

	const bool has_note_tag = (appear.show_color_tags && !item.note.empty());
	if (sm_playlist_item_has_visible_metadata(item, appear)) {
		meta_row_widget_ = new QWidget(info_widget);
		meta_row_widget_->setStyleSheet("background: transparent;");
		auto *meta_row = new QHBoxLayout(meta_row_widget_);
		meta_row->setContentsMargins(0, 0, 0, 0);
		meta_row->setSpacing(4);

		if (has_note_tag) {
			note_chip_ = make_tag_chip(QString::fromUtf8(item.note.c_str()), sm_qs(th.surface_pill_hover),
						   sm_qs(th.text_secondary), meta_row_widget_);
			meta_row->addWidget(note_chip_);
		}

		if (appear.show_row_metadata) {
			QStringList base_tags;
			if (item.scale_mode != sm_scale_mode_t::SM_SCALE_FIT)
				base_tags << QString::fromUtf8(sm_scale_mode_to_string(item.scale_mode));
			if (item.end_behavior == sm_end_behavior_t::SM_END_CLEAR_SCREEN)
				base_tags << "Clear";
			if (!item.target_scene_on_end.empty())
				base_tags << QString("→ %1").arg(
					format_target_scene_display(item.target_scene_on_end));

			if (!base_tags.isEmpty()) {
				base_meta_lbl_ = new sm_elided_label_t(base_tags.join(" · "), meta_row_widget_);
				base_meta_lbl_->setStyleSheet(
					QString("border: none; background: transparent; color: %1; font-size: 10px;")
						.arg(sm_qs(th.text_muted)));
				meta_row->addWidget(base_meta_lbl_);
			}

			if (item.item_type == sm_item_type_t::SM_ITEM_IMAGE) {
				meta_row->addWidget(make_tag_chip(QString::fromUtf8(obs_module_text("ItemImageChip")),
								  sm_qs(th.prv_soft_bg), sm_qs(th.prv_soft_text),
								  meta_row_widget_));
			} else {
				const int spd = sm_clamp_speed_percent(item.speed_percent);
				if (spd != 100) {
					meta_row->addWidget(
						make_tag_chip(QString("%1×").arg(QString::number(spd / 100.0, 'g', 3)),
							      sm_qs(th.amber_bg), sm_qs(th.amber_text),
							      meta_row_widget_));
				}
				if (item.trim_in_ms > 0 || item.trim_out_ms > 0)
					meta_row->addWidget(make_tag_chip("TRIM", sm_qs(th.teal_bg),
									  sm_qs(th.teal_text), meta_row_widget_));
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
				meta_row->addWidget(make_tag_chip(QString::fromLatin1(tr_tag), sm_qs(th.amber_bg),
								  sm_qs(th.amber_text), meta_row_widget_));
			}
			if (item.loop)
				meta_row->addWidget(make_tag_chip("LOOP", sm_qs(th.accent_bg), sm_qs(th.accent_text),
								  meta_row_widget_));
			if (item.use_custom_overlay)
				meta_row->addWidget(make_tag_chip("OVL", sm_qs(th.purple_bg), sm_qs(th.purple_text),
								  meta_row_widget_));
			const size_t gc_count = sm_template_data_total_entries(item.overlay_template_data);
			if (gc_count > 0 && item.overlay_mode != sm_item_overlay_mode_t::SM_ITEM_OVERLAY_DISABLED &&
			    item.overlay_mode != sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER) {
				meta_row->addWidget(make_tag_chip(QString("GC %1").arg(static_cast<qulonglong>(gc_count)),
								  sm_qs(th.accent_bg), sm_qs(th.accent_text),
								  meta_row_widget_));
			}
			if (item.stop_stream_on_end)
				meta_row->addWidget(make_tag_chip("END LIVE", sm_qs(th.danger_bg),
								  sm_qs(th.danger_text), meta_row_widget_));
		}
		meta_row->addStretch(1);
		info_col->addWidget(meta_row_widget_);
	}

	main_row->addWidget(info_widget, 1);

	if (file_missing_) {
		auto *reloc_btn = new QPushButton(QString::fromUtf8(obs_module_text("DockBtnRelocate")), this);
		reloc_btn->setFixedHeight(btn_sz - 2);
		reloc_btn->setFocusPolicy(Qt::NoFocus);
		reloc_btn->setCursor(Qt::PointingHandCursor);
		reloc_btn->setStyleSheet(
			QString("QPushButton { background-color: %1; color: #fff; padding: 2px 6px; "
				"min-width: 0px; min-height: 0px; border: none; border-radius: 4px; font-size: 10px; font-weight: 600; }"
				"QPushButton:hover { background-color: %2; }")
				.arg(sm_qs(th.danger), sm_qs(th.pgm_hover)));
		QObject::connect(reloc_btn, &QPushButton::clicked, std::move(on_relocate));
		main_row->addWidget(reloc_btn, 0, Qt::AlignTop);
	}

	outer_col->addLayout(main_row);

	// Expandable inline drawer: optional rich details (96x54 thumb + info) + action buttons
	actions_drawer_ = new QWidget(this);
	actions_drawer_->setObjectName("smRowActionsDrawer");
	auto *drawer_col = new QVBoxLayout(actions_drawer_);
	drawer_col->setContentsMargins(left_pad, compact_density ? 4 : 6, 6, compact_density ? 5 : 6);
	drawer_col->setSpacing(compact_density ? 5 : 6);

	// 1. Modular Details Section (Thumbnail + Rich Info)
	details_section_ = new QWidget(actions_drawer_);
	details_section_->setStyleSheet("background: transparent;");
	auto *details_row = new QHBoxLayout(details_section_);
	details_row->setContentsMargins(0, 0, 0, 0);
	details_row->setSpacing(8);

	if (want_thumbs_ && appear_.expand_show_thumbnail) {
		expand_thumb_btn_ = new QPushButton(details_section_);
		expand_thumb_btn_->setFixedSize(96, 54);
		expand_thumb_btn_->setIconSize(QSize(94, 52));
		expand_thumb_btn_->setFocusPolicy(Qt::NoFocus);
		if (on_cue_preview && !file_missing_) {
			expand_thumb_btn_->setCursor(Qt::PointingHandCursor);
			expand_thumb_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockCueBtnTooltip")));
			QObject::connect(expand_thumb_btn_, &QPushButton::clicked, on_cue_preview);
		} else {
			expand_thumb_btn_->setCursor(Qt::ArrowCursor);
		}
		if (!probe.thumbnail.isNull()) {
			expand_thumb_btn_->setIcon(QIcon(make_card_thumb_pixmap(probe.thumbnail)));
			thumb_loaded_ = true;
		}
		details_row->addWidget(expand_thumb_btn_, 0, Qt::AlignTop);
	}

	details_col_widget_ = new QWidget(details_section_);
	details_col_widget_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	details_col_widget_->setMinimumWidth(0);
	details_col_widget_->setStyleSheet("background: transparent;");
	auto *details_col = new QVBoxLayout(details_col_widget_);
	details_col->setContentsMargins(0, 0, 0, 0);
	details_col->setSpacing(2);

	detail_tech_lbl_ = new QLabel(details_col_widget_);
	detail_tech_lbl_->setWordWrap(true);
	detail_tech_lbl_->setVisible(false);
	details_col->addWidget(detail_tech_lbl_);

	detail_timing_lbl_ = new QLabel(details_col_widget_);
	detail_timing_lbl_->setWordWrap(true);
	detail_timing_lbl_->setVisible(false);
	details_col->addWidget(detail_timing_lbl_);

	detail_auto_lbl_ = new QLabel(details_col_widget_);
	detail_auto_lbl_->setWordWrap(true);
	detail_auto_lbl_->setVisible(false);
	details_col->addWidget(detail_auto_lbl_);

	detail_file_lbl_ = new sm_elided_label_t(QString(), details_col_widget_);
	detail_file_lbl_->setVisible(false);
	details_col->addWidget(detail_file_lbl_);

	detail_note_lbl_ = new QLabel(details_col_widget_);
	detail_note_lbl_->setWordWrap(true);
	detail_note_lbl_->setVisible(false);
	details_col->addWidget(detail_note_lbl_);

	detail_queue_lbl_ = new QLabel(details_col_widget_);
	detail_queue_lbl_->setWordWrap(true);
	detail_queue_lbl_->setVisible(false);
	details_col->addWidget(detail_queue_lbl_);

	// 1a. Live Overlay Template (GC) Controls Panel — placed first so GC pills are immediately accessible
	overlay_controls_section_ = new QWidget(actions_drawer_);
	overlay_controls_section_->setVisible(false);
	drawer_col->addWidget(overlay_controls_section_);

	details_col->addStretch(1);
	details_row->addWidget(details_col_widget_, 1);
	drawer_col->addWidget(details_section_);

	// 2. Action Bar ([PGM] [👁 Preview] [GC]   [⚙] [✕])
	auto *drawer_row = new QHBoxLayout();
	drawer_row->setContentsMargins(0, 0, 0, 0);
	drawer_row->setSpacing(compact_density ? 4 : 5);

	const int drawer_h = compact_density ? 22 : 24;

	if (appear.show_row_pgm_btn && !file_missing_) {
		pgm_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("DockBtnPlayProgram")), actions_drawer_);
		pgm_btn_->setFixedHeight(drawer_h);
		pgm_btn_->setFocusPolicy(Qt::NoFocus);
		pgm_btn_->setCursor(Qt::PointingHandCursor);
		pgm_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnPlayProgramTooltip")));
		QObject::connect(pgm_btn_, &QPushButton::clicked, std::move(on_play_program));
		drawer_row->addWidget(pgm_btn_);
	}

	if (on_cue_preview && !file_missing_) {
		cue_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("DockBtnPreview")), actions_drawer_);
		cue_btn_->setFixedHeight(drawer_h);
		cue_btn_->setFocusPolicy(Qt::NoFocus);
		cue_btn_->setCursor(Qt::PointingHandCursor);
		cue_btn_->setIconSize(QSize(13, 13));
		cue_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockCueBtnTooltip")));
		QObject::connect(cue_btn_, &QPushButton::clicked, std::move(on_cue_preview));
		drawer_row->addWidget(cue_btn_);
	}

	ovl_toggle_btn_ = new QPushButton(actions_drawer_);
	ovl_toggle_btn_->setFixedHeight(drawer_h);
	ovl_toggle_btn_->setFocusPolicy(Qt::NoFocus);
	ovl_toggle_btn_->setCursor(Qt::PointingHandCursor);
	ovl_toggle_btn_->setVisible(false);
	drawer_row->addWidget(ovl_toggle_btn_);

	drawer_row->addStretch(1);

	cfg_btn_ = new QPushButton(actions_drawer_);
	cfg_btn_->setFixedSize(drawer_h, drawer_h);
	cfg_btn_->setFocusPolicy(Qt::NoFocus);
	cfg_btn_->setCursor(Qt::PointingHandCursor);
	cfg_btn_->setIconSize(QSize(13, 13));
	cfg_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnConfigure")));
	QObject::connect(cfg_btn_, &QPushButton::clicked, std::move(on_edit));
	drawer_row->addWidget(cfg_btn_);

	del_btn_ = new QPushButton(actions_drawer_);
	del_btn_->setFixedSize(drawer_h, drawer_h);
	del_btn_->setFocusPolicy(Qt::NoFocus);
	del_btn_->setCursor(Qt::PointingHandCursor);
	del_btn_->setIconSize(QSize(13, 13));
	del_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnRemove")));
	QObject::connect(del_btn_, &QPushButton::clicked, std::move(on_remove));
	drawer_row->addWidget(del_btn_);

	drawer_col->addLayout(drawer_row);
	outer_col->addWidget(actions_drawer_);

	row_progress_bar_ = new QProgressBar(this);
	row_progress_bar_->setRange(0, 1000);
	row_progress_bar_->setValue(0);
	row_progress_bar_->setTextVisible(false);
	row_progress_bar_->setFixedHeight(2);
	row_progress_bar_->setStyleSheet(
		QString("QProgressBar { border: none; background-color: %1; }"
			"QProgressBar::chunk { background-color: %2; }")
			.arg(sm_qs(th.groove_bg), sm_qs(th.amber)));
	outer_col->addWidget(row_progress_bar_);

	update_drawer_style();
	update_secondary_icons();
	update_expanded_details(item, occ_info, is_queued_next_, probe);
	rebuild_overlay_controls(item);
	update_expanded_visuals();
	update_tally_visuals();
}

void sm_playlist_row_widget_t::apply_incremental_update(const sm_playlist_item_t &item, int row_number,
							sm_occurrence_info_t occ_info, sm_row_tally_state_t tally_state,
							bool is_active_item, bool is_playing, bool is_next,
							bool is_queued_next, bool is_selected, bool is_expanded,
							const sm_media_probe_result_t &probe)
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

	if (expand_thumb_btn_ && !thumb_loaded_ && !probe.thumbnail.isNull()) {
		expand_thumb_btn_->setIcon(QIcon(make_card_thumb_pixmap(probe.thumbnail)));
		thumb_loaded_ = true;
	}

	if (dur_lbl_) {
		const int64_t eff_ms = sm_compute_item_effective_duration_ms(
			probe.duration_ms, item.trim_in_ms, item.trim_out_ms, item.speed_percent, item.item_type,
			item.still_duration_ms);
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
	const bool expanded_changed = (is_expanded_ != is_expanded);
	const bool visuals_changed =
		(base_title_ != next_title || item_played_ != item.played || tally_state_ != tally_state ||
		 is_playing_ != next_playing || is_next_ != is_next || is_queued_next_ != is_queued_next ||
		 is_selected_ != is_selected || expanded_changed);

	base_title_ = next_title;
	item_played_ = item.played;
	tally_state_ = tally_state;
	is_playing_ = next_playing;
	is_next_ = is_next;
	is_queued_next_ = is_queued_next;
	is_selected_ = is_selected;
	is_expanded_ = is_expanded;

	update_expanded_details(item, occ_info, is_queued_next_, probe);
	if (overlay_is_active_item_ != is_active_item) {
		overlay_is_active_item_ = is_active_item;
		rebuild_overlay_controls(item);
	}
	if (expanded_changed)
		update_expanded_visuals();

	setToolTip(build_rich_row_tooltip(item, probe, is_queued_next_));
	if (visuals_changed)
		update_tally_visuals();
}

void sm_playlist_row_widget_t::set_live_state(sm_row_tally_state_t tally_state, bool is_playing, bool is_next,
					      int permille, const QString &accent_color)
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

void sm_playlist_row_widget_t::set_selected(bool selected)
{
	if (is_selected_ == selected)
		return;
	is_selected_ = selected;
	apply_frame_style();
}

void sm_playlist_row_widget_t::set_expanded(bool expanded)
{
	if (is_expanded_ == expanded)
		return;
	is_expanded_ = expanded;
	update_expanded_visuals();
	apply_frame_style();
}

void sm_playlist_row_widget_t::set_drop_insert_pos(sm_drop_insert_pos_t pos)
{
	if (drop_insert_pos_ == pos)
		return;
	drop_insert_pos_ = pos;
	apply_frame_style();
}

void sm_playlist_row_widget_t::refresh_theme()
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	if (played_chk_lbl_) {
		played_chk_lbl_->setStyleSheet(
			QString("border: none; background: transparent; color: %1; font-size: 11px; font-weight: 700;")
				.arg(sm_qs(th.prv)));
	}
	if (dur_lbl_) {
		dur_lbl_->setStyleSheet(QString("border: none; background: transparent; color: %1; font-size: 10px; "
						"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
						.arg(sm_qs(th.text_muted)));
	}
	if (base_meta_lbl_) {
		base_meta_lbl_->setStyleSheet(
			QString("border: none; background: transparent; color: %1; font-size: 10px;")
				.arg(sm_qs(th.text_muted)));
	}
	update_drawer_style();
	update_secondary_icons();
	update_tally_visuals();
}

void sm_playlist_row_widget_t::set_progress_permille(int permille, const QString &accent_color)
{
	if (!row_progress_bar_)
		return;
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	row_progress_bar_->setValue(std::clamp(permille, 0, 1000));
	const QString key = accent_color + (th.is_dark ? "|D" : "|L");
	if (last_progress_color_ != key) {
		last_progress_color_ = key;
		row_progress_bar_->setStyleSheet(QString("QProgressBar { border: none; background-color: %1; }"
							 "QProgressBar::chunk { background-color: %2; }")
							 .arg(sm_qs(th.groove_bg), accent_color));
	}
}

void sm_playlist_row_widget_t::mousePressEvent(QMouseEvent *event)
{
	if (event && event->button() == Qt::LeftButton) {
		drag_start_pos_ = event->position().toPoint();
		drag_armed_ = true;
		did_drag_ = false;
	}
	QFrame::mousePressEvent(event);
}

void sm_playlist_row_widget_t::mouseMoveEvent(QMouseEvent *event)
{
	if (drag_armed_ && event && (event->buttons() & Qt::LeftButton) && !item_id_.empty()) {
		const QPoint cur_pos = event->position().toPoint();
		if ((cur_pos - drag_start_pos_).manhattanLength() >= QApplication::startDragDistance()) {
			drag_armed_ = false;
			did_drag_ = true;
			auto *drag = new QDrag(this);
			auto *mime = new QMimeData();
			mime->setData(SM_MIME_ITEM_ID, QByteArray::fromStdString(item_id_));
			drag->setMimeData(mime);
			const QPixmap ghost = make_translucent_drag_pixmap(this);
			if (!ghost.isNull()) {
				drag->setPixmap(ghost);
				drag->setHotSpot(cur_pos);
			}
			drag->exec(Qt::MoveAction);
			return;
		}
	}
	QFrame::mouseMoveEvent(event);
}

void sm_playlist_row_widget_t::mouseReleaseEvent(QMouseEvent *event)
{
	const bool click = (drag_armed_ && !did_drag_ && event && event->button() == Qt::LeftButton);
	drag_armed_ = false;
	did_drag_ = false;
	if (click && on_select_) {
		on_select_(event->modifiers());
		event->accept();
		return;
	}
	QFrame::mouseReleaseEvent(event);
}

void sm_playlist_row_widget_t::mouseDoubleClickEvent(QMouseEvent *event)
{
	// Treat rapid second click as a normal single click (expand/collapse/select) instead of playing to PGM
	mousePressEvent(event);
}

void sm_playlist_row_widget_t::contextMenuEvent(QContextMenuEvent *event)
{
	drag_armed_ = false;
	if (event && on_context_menu_) {
		on_context_menu_(event->globalPos());
		event->accept();
		return;
	}
	QFrame::contextMenuEvent(event);
}

void sm_playlist_row_widget_t::update_drawer_style()
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	if (actions_drawer_) {
		actions_drawer_->setStyleSheet(
			QString("QWidget#smRowActionsDrawer { "
				"background-color: transparent; "
				"border: none; "
				"border-top: 1px solid %1; }")
				.arg(sm_qs(th.border_subtle)));
	}
	if (expand_thumb_btn_) {
		if (has_cue_preview_ && !file_missing_) {
			expand_thumb_btn_->setStyleSheet(
				QString("QPushButton { padding: 0px; min-width: 96px; max-width: 96px; "
					"min-height: 54px; max-height: 54px; border-radius: 4px; "
					"border: 1px solid %1; background-color: %2; }"
					"QPushButton:hover { border-color: %3; }")
					.arg(sm_qs(th.border_subtle), sm_qs(th.thumb_bg), sm_qs(th.prv_border)));
		} else {
			expand_thumb_btn_->setStyleSheet(
				QString("QPushButton { padding: 0px; min-width: 96px; max-width: 96px; "
					"min-height: 54px; max-height: 54px; border-radius: 4px; "
					"border: 1px solid %1; background-color: %2; }")
					.arg(sm_qs(th.border_subtle), sm_qs(th.thumb_bg)));
		}
	}
	const QString mono_secondary =
		QString("border: none; background: transparent; color: %1; font-size: 10px; "
			"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
			.arg(sm_qs(th.text_secondary));
	const QString regular_secondary =
		QString("border: none; background: transparent; color: %1; font-size: 10px;")
			.arg(sm_qs(th.text_secondary));
	const QString regular_muted =
		QString("border: none; background: transparent; color: %1; font-size: 10px;")
			.arg(sm_qs(th.text_muted));
	if (detail_tech_lbl_)
		detail_tech_lbl_->setStyleSheet(mono_secondary);
	if (detail_timing_lbl_)
		detail_timing_lbl_->setStyleSheet(mono_secondary);
	if (detail_auto_lbl_)
		detail_auto_lbl_->setStyleSheet(regular_secondary);
	if (detail_file_lbl_)
		detail_file_lbl_->setStyleSheet(
			QString("border: none; background: transparent; color: %1; font-size: 10px; "
				"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
				.arg(sm_qs(th.text_muted)));
	if (detail_note_lbl_)
		detail_note_lbl_->setStyleSheet(
			QString("border: none; border-radius: 3px; padding: 2px 5px; background-color: %1; "
				"color: %2; font-size: 10px;")
				.arg(sm_qs(th.surface_pill), sm_qs(th.text_secondary)));
	if (detail_queue_lbl_)
		detail_queue_lbl_->setStyleSheet(regular_muted);
}

void sm_playlist_row_widget_t::update_expanded_visuals()
{
	if (title_label_)
		title_label_->set_max_lines((is_expanded_ && appear_.expand_full_title) ? 3 : 1);
	if (actions_drawer_)
		actions_drawer_->setVisible(is_expanded_);
	if (meta_row_widget_) {
		const bool hide_meta = (is_expanded_ && appear_.expand_hide_compact_meta &&
					sm_expanded_card_has_text_details(appear_));
		meta_row_widget_->setVisible(!hide_meta);
	}
	updateGeometry();
}

void sm_playlist_row_widget_t::update_expanded_details(const sm_playlist_item_t &item, sm_occurrence_info_t occ_info,
						       bool is_queued_next, const sm_media_probe_result_t &probe)
{
	const bool is_img = (item.item_type == sm_item_type_t::SM_ITEM_IMAGE);
	bool any_text = false;

	if (detail_tech_lbl_) {
		QString tech_txt;
		if (appear_.expand_show_tech_info) {
			const std::string formatted =
				sm_format_media_tech_info(probe.video_width, probe.video_height, probe.fps_x100, is_img);
			if (!formatted.empty())
				tech_txt = QString::fromUtf8(formatted.c_str());
			if (is_img) {
				const QString img_lbl = QString::fromUtf8(obs_module_text("ItemImageChip"));
				tech_txt = tech_txt.isEmpty() ? img_lbl : QString("%1 · %2").arg(tech_txt, img_lbl);
			}
		}
		detail_tech_lbl_->setText(tech_txt);
		detail_tech_lbl_->setVisible(!tech_txt.isEmpty());
		any_text = any_text || !tech_txt.isEmpty();
	}

	if (detail_timing_lbl_) {
		QStringList parts;
		if (appear_.expand_show_timing_audio) {
			if (is_img) {
				if (item.still_duration_ms > 0)
					parts << QString("%1 %2")
							 .arg(QString::fromUtf8(obs_module_text("DockExpandDurationLabel")),
							      format_ms(item.still_duration_ms));
				else
					parts << QString::fromUtf8(obs_module_text("ItemStillManualBtn"));
			} else {
				if (item.trim_in_ms > 0 || item.trim_out_ms > 0) {
					const QString out_str =
						item.trim_out_ms > 0 ? format_ms(item.trim_out_ms) : QString("END");
					parts << QString("%1 %2 → %3")
							 .arg(QString::fromUtf8(obs_module_text("DockExpandTrimLabel")),
							      format_ms(item.trim_in_ms), out_str);
				} else if (appear_.expand_show_tech_info && probe.duration_ms > 0) {
					parts << QString("%1 %2")
							 .arg(QString::fromUtf8(obs_module_text("DockExpandDurationLabel")),
							      format_ms(probe.duration_ms));
				}
				const int spd = sm_clamp_speed_percent(item.speed_percent);
				if (spd != 100)
					parts << QString("%1×").arg(QString::number(spd / 100.0, 'g', 3));
				const int vol = static_cast<int>(std::llround(sm_clamp_volume_percent(item.volume_percent)));
				if (vol != 100)
					parts << QString("%1 %2%")
							 .arg(QString::fromUtf8(obs_module_text("DockExpandVolLabel")))
							 .arg(vol);
				if (std::fabs(item.audio_gain_db) >= 0.05) {
					parts << QString("%1%2 dB")
							 .arg(item.audio_gain_db > 0.0 ? "+" : "",
							      QString::number(item.audio_gain_db, 'f', 1));
				}
				if (item.audio_norm_mode == sm_audio_norm_mode_t::SM_AUDIO_NORM_FORCE_ON)
					parts << QString("LUFS ON");
				else if (item.audio_norm_mode == sm_audio_norm_mode_t::SM_AUDIO_NORM_FORCE_OFF)
					parts << QString("LUFS OFF");
			}
		}
		const QString timing_txt = parts.join(QString::fromUtf8(" · "));
		detail_timing_lbl_->setText(timing_txt);
		detail_timing_lbl_->setVisible(!timing_txt.isEmpty());
		any_text = any_text || !timing_txt.isEmpty();
	}

	if (detail_auto_lbl_) {
		QStringList parts;
		if (appear_.expand_show_automations) {
			if (item.scale_mode != sm_scale_mode_t::SM_SCALE_FIT)
				parts << QString::fromUtf8(sm_scale_mode_to_string(item.scale_mode));
			if (item.crossfade_ms > 0) {
				const char *tr_lbl = "Crossfade";
				switch (item.transition_type) {
				case sm_transition_type_t::SM_TRANSITION_DIP_TO_BLACK:
					tr_lbl = "Dip";
					break;
				case sm_transition_type_t::SM_TRANSITION_SLIDE_LEFT:
					tr_lbl = "Slide";
					break;
				case sm_transition_type_t::SM_TRANSITION_WIPE_LEFT:
					tr_lbl = "Wipe";
					break;
				case sm_transition_type_t::SM_TRANSITION_CROSSFADE:
				default:
					tr_lbl = "Crossfade";
					break;
				}
				parts << QString("%1 %2ms").arg(QString::fromLatin1(tr_lbl)).arg(item.crossfade_ms);
			}
			if (item.end_behavior == sm_end_behavior_t::SM_END_CLEAR_SCREEN)
				parts << QString::fromUtf8(obs_module_text("DockExpandClearScreen"));
			if (!item.target_scene_on_end.empty())
				parts << QString("→ %1").arg(format_target_scene_display(item.target_scene_on_end));
			if (item.loop)
				parts << "LOOP";
			if (item.use_custom_overlay)
				parts << QString::fromUtf8(obs_module_text("DockExpandCustomOverlay"));
			if (item.stop_stream_on_end)
				parts << QString::fromUtf8(obs_module_text("DockExpandStopStream"));
		}
		const QString auto_txt = parts.join(QString::fromUtf8(" · "));
		detail_auto_lbl_->setText(auto_txt);
		detail_auto_lbl_->setVisible(!auto_txt.isEmpty());
		any_text = any_text || !auto_txt.isEmpty();
	}

	if (detail_file_lbl_) {
		QString fname_txt;
		if (appear_.expand_show_filename && sm_should_show_expanded_filename(item.title, item.file_path)) {
			const QString base = QFileInfo(QString::fromUtf8(item.file_path.c_str())).fileName();
			if (!base.isEmpty())
				fname_txt = QString("%1 %2").arg(QString::fromUtf8(obs_module_text("DockExpandFilePrefix")),
								 base);
		}
		detail_file_lbl_->setText(fname_txt);
		detail_file_lbl_->setVisible(!fname_txt.isEmpty());
		any_text = any_text || !fname_txt.isEmpty();
	}

	if (detail_note_lbl_) {
		QString note_txt;
		if (appear_.expand_show_note && !item.note.empty())
			note_txt = QString::fromUtf8(item.note.c_str());
		detail_note_lbl_->setText(note_txt);
		detail_note_lbl_->setVisible(!note_txt.isEmpty());
		any_text = any_text || !note_txt.isEmpty();
	}

	if (detail_queue_lbl_) {
		QStringList qparts;
		if (appear_.expand_show_queue_status) {
			if (item.played)
				qparts << QString::fromUtf8("✓ %1").arg(
					QString::fromUtf8(obs_module_text("DockExpandStatusPlayed")));
			if (is_queued_next)
				qparts << QString::fromUtf8(obs_module_text("DockExpandStatusQueuedNext"));
			if (occ_info.total_occurrences > 1)
				qparts << QString("#%1/%2").arg(occ_info.occurrence_index).arg(occ_info.total_occurrences);
		}
		const QString q_txt = qparts.join(QString::fromUtf8(" · "));
		detail_queue_lbl_->setText(q_txt);
		detail_queue_lbl_->setVisible(!q_txt.isEmpty());
		any_text = any_text || !q_txt.isEmpty();
	}

	const bool show_thumb = (expand_thumb_btn_ != nullptr && appear_.expand_show_thumbnail);
	if (expand_thumb_btn_) {
		expand_thumb_btn_->setVisible(show_thumb);
		// Keep resolution / FPS / duration in the thumbnail tooltip
		QStringList tip_parts;
		const std::string tech_str =
			sm_format_media_tech_info(probe.video_width, probe.video_height, probe.fps_x100, is_img);
		if (!tech_str.empty())
			tip_parts << QString::fromUtf8(tech_str.c_str());
		if (is_img) {
			if (item.still_duration_ms > 0)
				tip_parts << format_ms(item.still_duration_ms);
			else
				tip_parts << QString::fromUtf8(obs_module_text("ItemStillManualBtn"));
		} else if (probe.duration_ms > 0) {
			tip_parts << format_ms(probe.duration_ms);
		}
		QString thumb_tip = tip_parts.join(QString::fromUtf8(" · "));
		if (!file_missing_) {
			const QString cue_hint = QString::fromUtf8(obs_module_text("DockCueBtnTooltip"));
			thumb_tip = thumb_tip.isEmpty() ? cue_hint : QString("%1\n%2").arg(thumb_tip, cue_hint);
		}
		if (!thumb_tip.isEmpty())
			expand_thumb_btn_->setToolTip(thumb_tip);
	}
	if (details_col_widget_)
		details_col_widget_->setVisible(any_text);
	if (details_section_)
		details_section_->setVisible(show_thumb || any_text);
}

void sm_playlist_row_widget_t::rebuild_overlay_controls(const sm_playlist_item_t &item)
{
	if (!overlay_controls_section_)
		return;

	if (QLayout *old_l = overlay_controls_section_->layout()) {
		auto clear_layout_recursive = [](auto &&self, QLayout *lay) -> void {
			while (QLayoutItem *it = lay->takeAt(0)) {
				if (QLayout *child_lay = it->layout())
					self(self, child_lay);
				if (QWidget *w = it->widget())
					w->deleteLater();
				delete it;
			}
		};
		clear_layout_recursive(clear_layout_recursive, old_l);
		delete old_l;
	}

	const bool allow_tpl = (item.overlay_mode != sm_item_overlay_mode_t::SM_ITEM_OVERLAY_DISABLED &&
				item.overlay_mode != sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER);
	const size_t total_entries = sm_template_data_total_entries(item.overlay_template_data);
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	if (!appear_.expand_show_overlay_controls || !allow_tpl || total_entries == 0) {
		overlay_controls_section_->setVisible(false);
		if (ovl_toggle_btn_) {
			const bool show_add_gc = (appear_.expand_show_overlay_controls && allow_tpl &&
						  total_entries == 0 && static_cast<bool>(on_edit_gc_));
			ovl_toggle_btn_->setVisible(show_add_gc);
			if (show_add_gc) {
				ovl_toggle_btn_->setText(QString::fromUtf8(obs_module_text("DockExpandAddGcBtn")));
				ovl_toggle_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnItemGCTooltip")));
				ovl_toggle_btn_->setStyleSheet(
					QString("QPushButton { background-color: %1; color: %2; border: 1px dashed %3; "
						"border-radius: 4px; padding: 0px 8px; font-weight: 600; font-size: 10px; min-width: 0px; min-height: 0px; }"
						"QPushButton:hover { background-color: %4; color: %5; border-style: solid; border-color: %6; }")
						.arg(sm_qs(th.surface_pill), sm_qs(th.text_muted), sm_qs(th.border),
						     sm_qs(th.surface_pill_hover), sm_qs(th.text_primary),
						     sm_qs(th.accent)));
				ovl_toggle_btn_->disconnect();
				QObject::connect(ovl_toggle_btn_, &QPushButton::clicked, [cb = on_edit_gc_]() { cb(); });
			}
		}
		return;
	}

	overlay_controls_section_->setStyleSheet(
		QString("QWidget#smOverlayControlsBox { background-color: %1; border: 1px solid %2; border-radius: 5px; }")
			.arg(sm_qs(th.surface_card), sm_qs(th.border_subtle)));
	overlay_controls_section_->setObjectName("smOverlayControlsBox");

	auto *box = new QVBoxLayout(overlay_controls_section_);
	box->setContentsMargins(7, 6, 7, 6);
	box->setSpacing(5);

	// Header row: Template Name + [🔗 Links] + [Ocultar] + [✎]
	auto *hdr = new QHBoxLayout();
	hdr->setContentsMargins(0, 0, 0, 0);
	hdr->setSpacing(4);

	const QString tpl_title =
		has_resolved_tpl_def_ ? QString::fromUtf8(resolved_tpl_def_.name.c_str())
				      : QString::fromUtf8(obs_module_text("OverlayModeTemplate"));
	const QString mode_tag = overlay_is_active_item_ ? QString::fromUtf8(obs_module_text("DockGcLiveTag"))
							 : QString::fromUtf8(obs_module_text("DockGcPreArmTag"));
	auto *hdr_lbl = new QLabel(QString("GC · %1 (%2)").arg(tpl_title, mode_tag), overlay_controls_section_);
	hdr_lbl->setStyleSheet(
		QString("border: none; background: transparent; color: %1; font-size: 10px; font-weight: 700;")
			.arg(sm_qs(th.text_muted)));
	hdr->addWidget(hdr_lbl, 1);

	const bool has_links = sm_template_data_has_any_links(item.overlay_template_data);
	const bool links_on = item.overlay_template_data.links_enabled;
	if (has_links && on_toggle_tpl_links_) {
		auto *link_btn = new QPushButton(
			QString::fromUtf8(obs_module_text(links_on ? "DockGcLinksOnBtn" : "DockGcLinksOffBtn")),
			overlay_controls_section_);
		link_btn->setCheckable(true);
		link_btn->setChecked(links_on);
		link_btn->setFixedHeight(22);
		link_btn->setFocusPolicy(Qt::NoFocus);
		link_btn->setCursor(Qt::PointingHandCursor);
		link_btn->setToolTip(
			QString::fromUtf8(obs_module_text(links_on ? "DockGcLinksOnTooltip" : "DockGcLinksOffTooltip")));
		link_btn->setStyleSheet(
			links_on ? QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; "
					   "border-radius: 4px; padding: 0px 7px; min-width: 0px; min-height: 0px; font-size: 10px; font-weight: 700; }"
					   "QPushButton:hover { background-color: %4; color: #ffffff; }")
					   .arg(sm_qs(th.accent_bg), sm_qs(th.accent), sm_qs(th.accent_text), sm_qs(th.accent))
				 : QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; "
					   "border-radius: 4px; padding: 0px 7px; min-width: 0px; min-height: 0px; font-size: 10px; font-weight: 600; }"
					   "QPushButton:hover { background-color: %4; color: %5; }")
					   .arg(sm_qs(th.surface_pill), sm_qs(th.border), sm_qs(th.text_muted),
						sm_qs(th.surface_pill_hover), sm_qs(th.text_primary)));
		QObject::connect(link_btn, &QPushButton::clicked, [cb = on_toggle_tpl_links_, links_on]() {
			cb(!links_on);
		});
		hdr->addWidget(link_btn);
	}

	if (on_edit_gc_) {
		auto *edit_gc_btn = new QPushButton(overlay_controls_section_);
		edit_gc_btn->setFixedSize(22, 22);
		edit_gc_btn->setIcon(make_dock_icon(sm_dock_icon_t::Pencil, QColor(sm_qs(th.text_secondary)), 12));
		edit_gc_btn->setIconSize(QSize(12, 12));
		edit_gc_btn->setFocusPolicy(Qt::NoFocus);
		edit_gc_btn->setCursor(Qt::PointingHandCursor);
		edit_gc_btn->setToolTip(QString::fromUtf8(obs_module_text("DockBtnItemGCTooltip")));
		edit_gc_btn->setStyleSheet(make_compact_icon_btn_style(th));
		QObject::connect(edit_gc_btn, &QPushButton::clicked, [cb = on_edit_gc_]() { cb(); });
		hdr->addWidget(edit_gc_btn);
	}

	box->addLayout(hdr);

	if (ovl_toggle_btn_) {
		const bool show_toggle = overlay_is_active_item_ && allow_tpl && (total_entries > 0);
		ovl_toggle_btn_->setVisible(show_toggle);
		if (show_toggle) {
			const bool has_vis = sm_template_data_has_visible_slot(item.overlay_template_data);
			ovl_toggle_btn_->setText(QString::fromUtf8(obs_module_text(has_vis ? "DockOverlayHideBtn" : "DockOverlayShowBtn")));
			ovl_toggle_btn_->setStyleSheet(
				has_vis ? QString("QPushButton { background-color: %1; color: %2; border: 1px solid %3; "
						  "border-radius: 4px; padding: 0px 8px; font-weight: 700; font-size: 11px; min-width: 0px; min-height: 0px; }"
						  "QPushButton:hover { background-color: %4; color: #ffffff; }")
						  .arg(sm_qs(th.amber_bg), sm_qs(th.amber_text), sm_qs(th.amber_border), sm_qs(th.amber))
					: QString("QPushButton { background-color: %1; color: %2; border: 1px solid %3; "
						  "border-radius: 4px; padding: 0px 8px; font-weight: 600; font-size: 11px; min-width: 0px; min-height: 0px; }"
						  "QPushButton:hover { background-color: %4; color: %5; }")
						  .arg(sm_qs(th.surface_pill), sm_qs(th.text_secondary), sm_qs(th.border), sm_qs(th.surface_pill_hover), sm_qs(th.text_primary)));
			ovl_toggle_btn_->disconnect();
			if (on_toggle_tpl_overlay_visible_) {
				QObject::connect(ovl_toggle_btn_, &QPushButton::clicked, [this, has_vis]() {
					on_toggle_tpl_overlay_visible_(!has_vis);
				});
			}
		}
	}

	// Order slots by template schema first, then any extra slots present in item data
	std::vector<std::string> ordered_keys;
	if (has_resolved_tpl_def_) {
		for (const auto &sd : resolved_tpl_def_.slot_list)
			ordered_keys.push_back(sd.key);
	}
	for (const auto &sd : item.overlay_template_data.slot_list) {
		if (std::find(ordered_keys.begin(), ordered_keys.end(), sd.slot_key) == ordered_keys.end())
			ordered_keys.push_back(sd.slot_key);
	}

	const QString style_idle =
		QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; border-radius: 4px; "
			"padding: 2px 8px; min-width: 0px; min-height: 0px; font-size: 11px; font-weight: 500; }"
			"QPushButton:hover { background-color: %4; border-color: %5; }")
			.arg(sm_qs(th.surface_pill), sm_qs(th.border), sm_qs(th.text_primary),
			     sm_qs(th.prv_soft_bg), sm_qs(th.accent));
	const QString style_armed =
		QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; border-radius: 4px; "
			"padding: 2px 8px; min-width: 0px; min-height: 0px; font-size: 11px; font-weight: 700; }"
			"QPushButton:hover { border-color: %4; }")
			.arg(sm_qs(th.prv_soft_bg), sm_qs(th.prv_border), sm_qs(th.prv_soft_text),
			     sm_qs(th.accent));
	const QString style_live =
		QString("QPushButton { background-color: %1; border: 1px solid %2; color: #ffffff; border-radius: 4px; "
			"padding: 2px 8px; min-width: 0px; min-height: 0px; font-size: 11px; font-weight: 700; }"
			"QPushButton:hover { background-color: %3; }")
			.arg(sm_qs(th.accent), sm_qs(th.accent), sm_qs(th.accent_hover));

	for (const std::string &skey : ordered_keys) {
		const sm_template_slot_data_t *sdata = nullptr;
		for (const auto &sd : item.overlay_template_data.slot_list) {
			if (sd.slot_key == skey) {
				sdata = &sd;
				break;
			}
		}
		if (!sdata || sdata->entries.empty())
			continue;

		const sm_template_slot_def_t *sdef = nullptr;
		if (has_resolved_tpl_def_) {
			for (const auto &d : resolved_tpl_def_.slot_list) {
				if (d.key == skey) {
					sdef = &d;
					break;
				}
			}
		}

		auto *slbl = new QLabel(
			QString::fromUtf8((sdef && !sdef->label.empty() ? sdef->label : skey).c_str()),
			overlay_controls_section_);
		slbl->setStyleSheet(
			QString("border: none; background: transparent; color: %1; font-size: 10px; font-weight: 600;")
				.arg(sm_qs(th.text_muted)));
		box->addWidget(slbl);

		auto *flow_holder = new QWidget(overlay_controls_section_);
		flow_holder->setStyleSheet("border: none; background: transparent;");
		auto *flow = new sm_flow_layout_t(flow_holder, 0, 4, 4);

		for (const auto &entry : sdata->entries) {
			const bool is_selected = (!sdata->active_entry_id.empty() && sdata->active_entry_id == entry.id);
			const bool is_live_on = (overlay_is_active_item_ && is_selected && sdata->visible);
			const bool linked =
				sm_template_entry_has_links(item.overlay_template_data, skey, entry.id);

			QString btn_txt = QString::fromUtf8(sm_template_format_entry_label(sdef, entry).c_str());
			if (btn_txt.size() > 38)
				btn_txt = btn_txt.left(37) + QString::fromUtf8("…");
			if (linked && links_on)
				btn_txt += QString::fromUtf8(" 🔗");

			auto *ebtn = new QPushButton(btn_txt, flow_holder);
			ebtn->setFixedHeight(22);
			ebtn->setFocusPolicy(Qt::NoFocus);
			ebtn->setCursor(Qt::PointingHandCursor);
			ebtn->setStyleSheet(is_live_on ? style_live : (is_selected ? style_armed : style_idle));
			const QString full_lbl = QString::fromUtf8(sm_template_format_entry_label(sdef, entry).c_str());
			ebtn->setToolTip(overlay_is_active_item_
						 ? (is_live_on ? QString::fromUtf8(obs_module_text("DockGcBtnActiveTooltip"))
									 .arg(full_lbl)
							       : QString::fromUtf8(obs_module_text("DockGcBtnLiveTooltip"))
									 .arg(full_lbl))
						 : QString::fromUtf8(obs_module_text("DockGcBtnPreArmTooltip"))
							   .arg(full_lbl));
			if (on_click_tpl_entry_) {
				QObject::connect(ebtn, &QPushButton::clicked,
						 [cb = on_click_tpl_entry_, skey, eid = entry.id]() { cb(skey, eid); });
			}
			flow->addWidget(ebtn);
		}
		box->addWidget(flow_holder);
	}

	overlay_controls_section_->setVisible(true);
}

void sm_playlist_row_widget_t::update_secondary_icons()
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const QColor muted_col(sm_qs(th.icon_muted));
	const QColor eye_col(sm_qs(th.prv_soft_text));
	if (pgm_btn_) {
		pgm_btn_->setStyleSheet(
			QString("QPushButton { background-color: %1; color: #ffffff; font-weight: 700; "
				"font-size: 10px; padding: 0px 10px; min-width: 0px; min-height: 0px; border: none; border-radius: 4px; }"
				"QPushButton:hover { background-color: %2; }")
				.arg(sm_qs(th.pgm), sm_qs(th.pgm_hover)));
	}
	if (cue_btn_) {
		cue_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Eye, eye_col, 14));
		cue_btn_->setStyleSheet(
			QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; "
				"border-radius: 4px; padding: 0px 8px; min-width: 0px; min-height: 0px; font-size: 11px; font-weight: 600; }"
				"QPushButton:hover { background-color: %4; border-color: %5; }")
				.arg(sm_qs(th.surface_pill), sm_qs(th.border), sm_qs(th.prv_soft_text),
				     sm_qs(th.prv_soft_bg), sm_qs(th.prv_border)));
	}
	if (cfg_btn_) {
		cfg_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Gear, muted_col, 16));
		cfg_btn_->setStyleSheet(
			QString("QPushButton { background: transparent; border: 1px solid transparent; "
				"border-radius: 4px; padding: 0px; min-width: 0px; min-height: 0px; }"
				"QPushButton:hover { background-color: %1; border-color: %2; }")
				.arg(sm_qs(th.surface_pill_hover), sm_qs(th.border_hover)));
	}
	if (del_btn_) {
		del_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Close, muted_col, 16));
		del_btn_->setStyleSheet(
			QString("QPushButton { background: transparent; border: 1px solid transparent; "
				"border-radius: 4px; padding: 0px; min-width: 0px; min-height: 0px; }"
				"QPushButton:hover { background-color: %1; border-color: %2; }")
				.arg(sm_qs(th.danger_bg), sm_qs(th.danger_border)));
	}
}

void sm_playlist_row_widget_t::update_tally_visuals()
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const bool is_live = (tally_state_ != sm_row_tally_state_t::SM_ROW_TALLY_IDLE);
	const bool is_pgm = (tally_state_ == sm_row_tally_state_t::SM_ROW_TALLY_PROGRAM);
	const bool show_played = (show_played_state_ && item_played_ && !is_live);

	if (idx_lbl_) {
		QString color = sm_qs(th.text_dim);
		int weight = 600;
		if (is_pgm) {
			color = sm_qs(th.pgm);
			weight = 700;
		} else if (is_live) {
			color = is_playing_ ? sm_qs(th.amber) : sm_qs(th.prv);
			weight = 700;
		} else if (is_next_ && show_next_indicator_) {
			color = sm_qs(th.teal_text);
			weight = 700;
		}
		idx_lbl_->setStyleSheet(QString("border: none; background: transparent; "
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
		const int px = compact_density_ ? 11 : 12;
		if (is_pgm) {
			const QString prefix = QString::fromUtf8(obs_module_text("DockOnAirPrefix"));
			title_label_->setText(QString("%1 · %2").arg(prefix, base_title_));
			title_label_->setStyleSheet(
				QString("border: none; background: transparent; font-size: %1px; font-weight: 700; color: %2;")
					.arg(px)
					.arg(sm_qs(th.text_primary)));
		} else if (is_live) {
			const QString prefix = QString::fromUtf8(obs_module_text("DockTallyPreview"));
			title_label_->setText(QString("%1 · %2").arg(prefix, base_title_));
			title_label_->setStyleSheet(
				QString("border: none; background: transparent; font-size: %1px; font-weight: 700; color: %2;")
					.arg(px)
					.arg(sm_qs(th.text_primary)));
		} else if (show_played) {
			title_label_->setText(base_title_);
			title_label_->setStyleSheet(
				QString("border: none; background: transparent; font-size: %1px; font-weight: 500; color: %2;")
					.arg(px)
					.arg(sm_qs(th.text_muted)));
		} else {
			title_label_->setText(base_title_);
			title_label_->setStyleSheet(
				QString("border: none; background: transparent; font-size: %1px; font-weight: 600; color: %2;")
					.arg(px)
					.arg(sm_qs(th.text_primary)));
		}
	}

	if (row_progress_bar_)
		row_progress_bar_->setVisible(is_live);

	if (cue_btn_)
		cue_btn_->setVisible(!is_live && !file_missing_);

	apply_frame_style();
}

void sm_playlist_row_widget_t::apply_frame_style()
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const char *tag_hex = sm_item_color_hex(color_tag_);
	const bool has_color = (tag_hex && tag_hex[0] != '\0');
	const char *blk_hex = sm_item_color_hex(block_color_);
	const bool has_blk_color = (inside_block_ && blk_hex && blk_hex[0] != '\0');
	const QString blk_margin = inside_block_ ? QString("margin-left: 6px; ") : QString();

	if (drop_insert_pos_ == sm_drop_insert_pos_t::Above) {
		setStyleSheet(QString("QFrame#smPlaylistRow { %1border: 1px solid %2; border-top: 2px solid %3; "
				      "border-radius: 5px; background-color: %4; }")
				      .arg(blk_margin, sm_qs(th.accent), sm_qs(th.accent_border), sm_qs(th.accent_bg)));
	} else if (drop_insert_pos_ == sm_drop_insert_pos_t::Below) {
		setStyleSheet(QString("QFrame#smPlaylistRow { %1border: 1px solid %2; border-bottom: 2px solid %3; "
				      "border-radius: 5px; background-color: %4; }")
				      .arg(blk_margin, sm_qs(th.accent), sm_qs(th.accent_border), sm_qs(th.accent_bg)));
	} else if (tally_state_ == sm_row_tally_state_t::SM_ROW_TALLY_PROGRAM) {
		const QString border_col = is_selected_ ? sm_qs(th.danger_text) : sm_qs(th.pgm_border);
		setStyleSheet(QString("QFrame#smPlaylistRow { %2border: 1px solid %1; border-left: 3px solid %3; "
				      "border-radius: 5px; background-color: %4; }"
				      "QFrame#smPlaylistRow:hover { background-color: %5; }")
				      .arg(border_col, blk_margin, sm_qs(th.pgm), sm_qs(th.pgm_bg),
					   sm_qs(th.pgm_bg_hover)));
	} else if (tally_state_ == sm_row_tally_state_t::SM_ROW_TALLY_PREVIEW) {
		if (is_playing_) {
			const QString border_col = is_selected_ ? sm_qs(th.amber_text) : sm_qs(th.amber_border);
			setStyleSheet(
				QString("QFrame#smPlaylistRow { %2border: 1px solid %1; border-left: 3px solid %3; "
					"border-radius: 5px; background-color: %4; }"
					"QFrame#smPlaylistRow:hover { background-color: %5; }")
					.arg(border_col, blk_margin, sm_qs(th.amber), sm_qs(th.amber_bg),
					     sm_qs(th.amber_bg_hover)));
		} else {
			const QString border_col = is_selected_ ? sm_qs(th.prv_soft_text) : sm_qs(th.prv_border);
			setStyleSheet(
				QString("QFrame#smPlaylistRow { %2border: 1px solid %1; border-left: 3px solid %3; "
					"border-radius: 5px; background-color: %4; }"
					"QFrame#smPlaylistRow:hover { background-color: %5; }")
					.arg(border_col, blk_margin, sm_qs(th.prv), sm_qs(th.prv_bg),
					     sm_qs(th.prv_bg_hover)));
		}
	} else if (file_missing_) {
		setStyleSheet(QString("QFrame#smPlaylistRow { %1border: 1px solid %2; border-left: 3px solid %3; "
				      "border-radius: 5px; background-color: %4; }")
				      .arg(blk_margin, sm_qs(th.danger_border), sm_qs(th.danger), sm_qs(th.danger_bg)));
	} else if (is_selected_) {
		const QString left = has_color ? QString("border-left: 3px solid %1; ").arg(tag_hex)
					       : QString("border-left: 3px solid %1; ").arg(sm_qs(th.accent));
		setStyleSheet(QString("QFrame#smPlaylistRow { %2border: 1px solid %3; %1"
				      "border-radius: 5px; background-color: %4; }")
				      .arg(left, blk_margin, sm_qs(th.accent), sm_qs(th.accent_bg)));
	} else if (has_color) {
		setStyleSheet(QString("QFrame#smPlaylistRow { %2border: 1px solid %3; "
				      "border-left: 3px solid %1; border-radius: 5px; background-color: %4; }"
				      "QFrame#smPlaylistRow:hover { border: 1px solid %5; "
				      "border-left: 3px solid %1; background-color: %6; }")
				      .arg(tag_hex, blk_margin, sm_qs(th.border_subtle), sm_qs(th.surface_row),
					   sm_qs(th.border_hover), sm_qs(th.surface_row_hover)));
	} else if (has_blk_color) {
		setStyleSheet(QString("QFrame#smPlaylistRow { %2border: 1px solid %3; "
				      "border-left: 2px solid %1; border-radius: 5px; background-color: %4; }"
				      "QFrame#smPlaylistRow:hover { border: 1px solid %5; "
				      "border-left: 2px solid %1; background-color: %6; }")
				      .arg(blk_hex, blk_margin, sm_qs(th.border_subtle), sm_qs(th.surface_row),
					   sm_qs(th.border_hover), sm_qs(th.surface_row_hover)));
	} else {
		setStyleSheet(QString("QFrame#smPlaylistRow { %1border: 1px solid %2; border-radius: 5px; "
				      "background-color: %3; }"
				      "QFrame#smPlaylistRow:hover { border: 1px solid %4; background-color: %5; }")
				      .arg(blk_margin, sm_qs(th.border_subtle), sm_qs(th.surface_row),
					   sm_qs(th.border_hover), sm_qs(th.surface_row_hover)));
	}
}

// ============================================================================
// sm_header_row_widget_t
// ============================================================================

sm_header_row_widget_t::sm_header_row_widget_t(
	const sm_playlist_item_t &item, int64_t block_duration_ms, int block_item_count, int block_active_pos,
	bool is_selected, bool is_expanded, bool is_active_block, bool has_playable_items,
	const sm_dock_appearance_t &appear, std::function<void()> on_toggle_collapse,
	std::function<void()> on_toggle_expand, std::function<void()> on_play_block,
	std::function<void()> on_play_block_program, std::function<void()> on_add_to_block,
	std::function<void()> on_edit, std::function<void()> on_remove,
	std::function<void(const QPoint &)> on_context_menu, QWidget *parent)
	: sm_rundown_entry_widget_t(parent),
	  item_id_(item.id),
	  collapsed_(item.header_collapsed),
	  is_selected_(is_selected),
	  is_expanded_(is_expanded),
	  is_active_block_(is_active_block),
	  compact_density_(appear.density == sm_dock_density_t::SM_DOCK_DENSITY_COMPACT),
	  last_block_duration_ms_(block_duration_ms),
	  last_block_item_count_(block_item_count),
	  last_block_active_pos_(block_active_pos),
	  color_tag_(appear.show_color_tags ? item.color_tag : sm_item_color_t::SM_COLOR_NONE),
	  on_toggle_expand_(std::move(on_toggle_expand)),
	  on_context_menu_(std::move(on_context_menu))
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const bool compact = compact_density_;
	setObjectName("smHeaderRow");
	setFrameShape(QFrame::StyledPanel);
	setCursor(Qt::PointingHandCursor);
	setToolTip(QString::fromUtf8(item.title.c_str()));
	apply_frame_style();

	auto *outer_col = new QVBoxLayout(this);
	outer_col->setContentsMargins(0, 0, 0, 0);
	outer_col->setSpacing(0);

	auto *main_row = new QHBoxLayout();
	main_row->setContentsMargins(6, compact ? 3 : 4, 6, compact ? 3 : 4);
	main_row->setSpacing(4);

	chevron_btn_ = new QPushButton(collapsed_ ? QString::fromUtf8("▸") : QString::fromUtf8("▾"), this);
	chevron_btn_->setFixedSize(18, 18);
	chevron_btn_->setFocusPolicy(Qt::NoFocus);
	chevron_btn_->setCursor(Qt::PointingHandCursor);
	chevron_btn_->setStyleSheet(
		QString("QPushButton { border: none; background: transparent; color: %1; font-size: 11px; "
			"font-weight: 700; padding: 0px; min-width: 0px; min-height: 0px; border-radius: 3px; }"
			"QPushButton:hover { background-color: %2; }")
			.arg(sm_qs(th.text_muted), sm_qs(th.surface_pill_hover)));
	QObject::connect(chevron_btn_, &QPushButton::clicked,
			 [cb = std::move(on_toggle_collapse)]() { if (cb) cb(); });
	main_row->addWidget(chevron_btn_);

	title_lbl_ = new sm_elided_label_t(QString::fromUtf8(item.title.c_str()).toUpper(), this);
	title_lbl_->setStyleSheet(QString("border: none; background: transparent; color: %1; "
					  "font-size: 10px; font-weight: 700; letter-spacing: 0.4px;")
					  .arg(sm_qs(th.text_secondary)));
	main_row->addWidget(title_lbl_, 1);

	end_badge_lbl_ = make_tag_chip(QString(), sm_qs(th.amber_bg), sm_qs(th.amber_text), this);
	update_end_badge(item);
	main_row->addWidget(end_badge_lbl_);

	dur_lbl_ = new QLabel(this);
	dur_lbl_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
	update_duration_label(block_duration_ms, block_item_count, block_active_pos, is_active_block);
	main_row->addWidget(dur_lbl_);

	outer_col->addLayout(main_row);

	// Expandable action drawer (revealed on click in Accordion mode)
	actions_drawer_ = new QWidget(this);
	actions_drawer_->setObjectName("smHeaderActionsDrawer");
	auto *drawer_row = new QHBoxLayout(actions_drawer_);
	drawer_row->setContentsMargins(6, compact ? 3 : 4, 6, compact ? 4 : 5);
	drawer_row->setSpacing(compact ? 3 : 4);

	const int drawer_h = compact ? 22 : 24;
	play_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("DockBtnPlay")), actions_drawer_);
	play_btn_->setFixedHeight(drawer_h);
	play_btn_->setIconSize(QSize(12, 12));
	play_btn_->setFocusPolicy(Qt::NoFocus);
	play_btn_->setCursor(has_playable_items ? Qt::PointingHandCursor : Qt::ArrowCursor);
	play_btn_->setEnabled(has_playable_items);
	QObject::connect(play_btn_, &QPushButton::clicked, std::move(on_play_block));
	drawer_row->addWidget(play_btn_);

	if (appear.show_row_pgm_btn) {
		pgm_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("DockBtnPlayProgram")), actions_drawer_);
		pgm_btn_->setFixedHeight(drawer_h);
		pgm_btn_->setFocusPolicy(Qt::NoFocus);
		pgm_btn_->setCursor(has_playable_items ? Qt::PointingHandCursor : Qt::ArrowCursor);
		pgm_btn_->setEnabled(has_playable_items);
		pgm_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBlockPgmTooltip")));
		QObject::connect(pgm_btn_, &QPushButton::clicked, std::move(on_play_block_program));
		drawer_row->addWidget(pgm_btn_);
	}

	drawer_row->addStretch(1);

	if (on_add_to_block) {
		add_btn_ = new QPushButton(actions_drawer_);
		add_btn_->setFixedSize(drawer_h, drawer_h);
		add_btn_->setFocusPolicy(Qt::NoFocus);
		add_btn_->setCursor(Qt::PointingHandCursor);
		add_btn_->setIconSize(QSize(12, 12));
		add_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBlockAddTooltip")));
		QObject::connect(add_btn_, &QPushButton::clicked, std::move(on_add_to_block));
		drawer_row->addWidget(add_btn_);
	}

	edit_btn_ = new QPushButton(actions_drawer_);
	edit_btn_->setFixedSize(drawer_h, drawer_h);
	edit_btn_->setFocusPolicy(Qt::NoFocus);
	edit_btn_->setCursor(Qt::PointingHandCursor);
	edit_btn_->setIconSize(QSize(12, 12));
	edit_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBlockConfigTooltip")));
	QObject::connect(edit_btn_, &QPushButton::clicked, std::move(on_edit));
	drawer_row->addWidget(edit_btn_);

	del_btn_ = new QPushButton(actions_drawer_);
	del_btn_->setFixedSize(drawer_h, drawer_h);
	del_btn_->setFocusPolicy(Qt::NoFocus);
	del_btn_->setCursor(Qt::PointingHandCursor);
	del_btn_->setIconSize(QSize(12, 12));
	del_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBlockRemoveAction")));
	QObject::connect(del_btn_, &QPushButton::clicked, std::move(on_remove));
	drawer_row->addWidget(del_btn_);

	actions_drawer_->setVisible(is_expanded_);
	outer_col->addWidget(actions_drawer_);

	update_drawer_style();
	update_icons();
}

void sm_header_row_widget_t::apply_incremental_update(const sm_playlist_item_t &item, int64_t block_duration_ms,
						      int block_item_count, int block_active_pos, bool is_selected,
						      bool is_expanded, bool is_active_block,
						      bool has_playable_items)
{
	collapsed_ = item.header_collapsed;
	if (chevron_btn_)
		chevron_btn_->setText(collapsed_ ? QString::fromUtf8("▸") : QString::fromUtf8("▾"));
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
	const bool style_dirty = (is_selected_ != is_selected || is_active_block_ != is_active_block || is_expanded_ != is_expanded);
	is_selected_ = is_selected;
	is_expanded_ = is_expanded;
	is_active_block_ = is_active_block;
	if (actions_drawer_)
		actions_drawer_->setVisible(is_expanded_);
	if (style_dirty)
		apply_frame_style();
}

void sm_header_row_widget_t::set_selected(bool selected)
{
	if (is_selected_ == selected)
		return;
	is_selected_ = selected;
	apply_frame_style();
}

void sm_header_row_widget_t::set_expanded(bool expanded)
{
	if (is_expanded_ == expanded)
		return;
	is_expanded_ = expanded;
	if (actions_drawer_)
		actions_drawer_->setVisible(is_expanded_);
	apply_frame_style();
}

void sm_header_row_widget_t::set_drop_insert_pos(sm_drop_insert_pos_t pos)
{
	if (drop_insert_pos_ == pos)
		return;
	drop_insert_pos_ = pos;
	apply_frame_style();
}

void sm_header_row_widget_t::refresh_theme()
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	if (chevron_btn_) {
		chevron_btn_->setStyleSheet(
			QString("QPushButton { border: none; background: transparent; color: %1; font-size: 11px; "
				"font-weight: 700; padding: 0px; min-width: 0px; min-height: 0px; border-radius: 3px; }"
				"QPushButton:hover { background-color: %2; }")
				.arg(sm_qs(th.text_muted), sm_qs(th.surface_pill_hover)));
	}
	if (title_lbl_) {
		title_lbl_->setStyleSheet(QString("border: none; background: transparent; color: %1; "
						  "font-size: 10px; font-weight: 700; letter-spacing: 0.4px;")
						  .arg(sm_qs(th.text_secondary)));
	}
	if (end_badge_lbl_) {
		end_badge_lbl_->setStyleSheet(
			QString("border: none; border-radius: 3px; padding: 1px 4px; font-size: 9px; "
				"font-weight: 700; background-color: %1; color: %2;")
				.arg(sm_qs(th.amber_bg), sm_qs(th.amber_text)));
	}
	update_drawer_style();
	update_icons();
	update_duration_label(last_block_duration_ms_, last_block_item_count_, last_block_active_pos_,
			      is_active_block_);
	apply_frame_style();
}

void sm_header_row_widget_t::mousePressEvent(QMouseEvent *event)
{
	if (event && event->button() == Qt::LeftButton) {
		drag_start_pos_ = event->position().toPoint();
		drag_armed_ = true;
		did_drag_ = false;
	}
	QFrame::mousePressEvent(event);
}

void sm_header_row_widget_t::mouseMoveEvent(QMouseEvent *event)
{
	if (drag_armed_ && event && (event->buttons() & Qt::LeftButton) && !item_id_.empty()) {
		const QPoint cur_pos = event->position().toPoint();
		if ((cur_pos - drag_start_pos_).manhattanLength() >= QApplication::startDragDistance()) {
			drag_armed_ = false;
			did_drag_ = true;
			auto *drag = new QDrag(this);
			auto *mime = new QMimeData();
			mime->setData(SM_MIME_ITEM_ID, QByteArray::fromStdString(item_id_));
			drag->setMimeData(mime);
			const QPixmap ghost = make_translucent_drag_pixmap(this);
			if (!ghost.isNull()) {
				drag->setPixmap(ghost);
				drag->setHotSpot(cur_pos);
			}
			drag->exec(Qt::MoveAction);
			return;
		}
	}
	QFrame::mouseMoveEvent(event);
}

void sm_header_row_widget_t::mouseReleaseEvent(QMouseEvent *event)
{
	const bool click = (drag_armed_ && !did_drag_ && event && event->button() == Qt::LeftButton);
	drag_armed_ = false;
	did_drag_ = false;
	if (click && on_toggle_expand_) {
		on_toggle_expand_();
		event->accept();
		return;
	}
	QFrame::mouseReleaseEvent(event);
}

void sm_header_row_widget_t::contextMenuEvent(QContextMenuEvent *event)
{
	drag_armed_ = false;
	if (event && on_context_menu_) {
		on_context_menu_(event->globalPos());
		event->accept();
		return;
	}
	QFrame::contextMenuEvent(event);
}

void sm_header_row_widget_t::update_drawer_style()
{
	if (!actions_drawer_)
		return;
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	actions_drawer_->setStyleSheet(
		QString("QWidget#smHeaderActionsDrawer { "
			"background-color: transparent; "
			"border: none; "
			"border-top: 1px solid %1; }")
			.arg(sm_qs(th.border_subtle)));
}

void sm_header_row_widget_t::update_icons()
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	if (play_btn_) {
		play_btn_->setText(QString::fromUtf8(obs_module_text("DockBtnPlay")));
		play_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Play, QColor(sm_qs(th.accent_text)), 13));
		play_btn_->setStyleSheet(
			QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 4px; "
				"padding: 0px 8px; min-width: 0px; min-height: 0px; color: %3; font-size: 11px; font-weight: 600; }"
				"QPushButton:hover { background-color: %4; }"
				"QPushButton:disabled { background-color: %5; color: %6; border-color: %7; }")
				.arg(sm_qs(th.accent_bg), sm_qs(th.accent_border), sm_qs(th.accent_text),
				     sm_qs(th.accent_hover), sm_qs(th.surface_pill), sm_qs(th.text_dim),
				     sm_qs(th.border_subtle)));
	}
	if (pgm_btn_) {
		pgm_btn_->setStyleSheet(
			QString("QPushButton { background-color: %1; color: #ffffff; font-weight: 700; "
				"font-size: 10px; padding: 0px 8px; min-width: 0px; min-height: 0px; border: none; border-radius: 4px; }"
				"QPushButton:hover { background-color: %2; }"
				"QPushButton:disabled { background-color: %3; color: %4; }")
				.arg(sm_qs(th.pgm), sm_qs(th.pgm_hover), sm_qs(th.surface_pill), sm_qs(th.text_dim)));
	}
	if (add_btn_) {
		add_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Plus, QColor(sm_qs(th.accent_text)), 13));
		add_btn_->setStyleSheet(
			QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 4px; "
				"padding: 0px; min-width: 0px; min-height: 0px; }"
				"QPushButton:hover { background-color: %3; }")
				.arg(sm_qs(th.accent_bg), sm_qs(th.accent_border), sm_qs(th.accent_hover)));
	}
	if (edit_btn_) {
		edit_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Gear, QColor(sm_qs(th.icon_muted)), 13));
		edit_btn_->setStyleSheet(
			QString("QPushButton { background: transparent; border: 1px solid transparent; "
				"border-radius: 4px; padding: 0px; min-width: 0px; min-height: 0px; }"
				"QPushButton:hover { background-color: %1; border-color: %2; }")
				.arg(sm_qs(th.surface_pill_hover), sm_qs(th.border_hover)));
	}
	if (del_btn_) {
		del_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Close, QColor(sm_qs(th.icon_muted)), 13));
		del_btn_->setStyleSheet(
			QString("QPushButton { background: transparent; border: 1px solid transparent; "
				"border-radius: 4px; padding: 0px; min-width: 0px; min-height: 0px; }"
				"QPushButton:hover { background-color: %1; border-color: %2; }")
				.arg(sm_qs(th.danger_bg), sm_qs(th.danger_border)));
	}
}

void sm_header_row_widget_t::update_end_badge(const sm_playlist_item_t &item)
{
	if (!end_badge_lbl_)
		return;
	const QString badge = format_block_end_badge(item);
	end_badge_lbl_->setText(badge);
	end_badge_lbl_->setVisible(!badge.isEmpty());
}

void sm_header_row_widget_t::update_duration_label(int64_t block_duration_ms, int block_item_count,
						   int block_active_pos, bool is_active_block)
{
	last_block_duration_ms_ = block_duration_ms;
	last_block_item_count_ = block_item_count;
	last_block_active_pos_ = block_active_pos;
	if (!dur_lbl_)
		return;
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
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
		const QString col = (is_active_block && block_active_pos > 0) ? sm_qs(th.amber_text)
									      : sm_qs(th.text_muted);
		dur_lbl_->setStyleSheet(QString("border: none; background: transparent; color: %1; font-size: 10px; "
						"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
						.arg(col));
		dur_lbl_->setText(label_text);
		dur_lbl_->setVisible(true);
	} else {
		dur_lbl_->setVisible(false);
	}
}

void sm_header_row_widget_t::apply_frame_style()
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const char *tag_hex = sm_item_color_hex(color_tag_);
	const bool has_color = (tag_hex && tag_hex[0] != '\0');
	if (drop_insert_pos_ == sm_drop_insert_pos_t::Above) {
		setStyleSheet(QString("QFrame#smHeaderRow { border: 1px solid %1; border-top: 2px solid %2; "
				      "border-radius: 4px; background-color: %3; }")
				      .arg(sm_qs(th.accent), sm_qs(th.accent_border), sm_qs(th.accent_bg)));
	} else if (drop_insert_pos_ == sm_drop_insert_pos_t::Below) {
		setStyleSheet(QString("QFrame#smHeaderRow { border: 1px solid %1; border-bottom: 2px solid %2; "
				      "border-radius: 4px; background-color: %3; }")
				      .arg(sm_qs(th.accent), sm_qs(th.accent_border), sm_qs(th.accent_bg)));
	} else if (is_active_block_) {
		const QString left_col = has_color ? QString::fromLatin1(tag_hex) : sm_qs(th.amber);
		setStyleSheet(QString("QFrame#smHeaderRow { border: 1px solid %1; "
				      "border-left: 3px solid %2; border-radius: 4px; background-color: %3; }"
				      "QFrame#smHeaderRow:hover { background-color: %4; }")
				      .arg(sm_qs(th.amber_border), left_col, sm_qs(th.amber_bg),
					   sm_qs(th.amber_bg_hover)));
	} else if (is_selected_) {
		const QString left_col = has_color ? QString::fromLatin1(tag_hex) : sm_qs(th.accent);
		setStyleSheet(QString("QFrame#smHeaderRow { border: 1px solid %1; "
				      "border-left: 3px solid %2; border-radius: 4px; background-color: %3; }"
				      "QFrame#smHeaderRow:hover { background-color: %4; }")
				      .arg(sm_qs(th.accent_border), left_col, sm_qs(th.accent_bg),
					   sm_qs(th.accent_bg)));
	} else if (has_color) {
		setStyleSheet(QString("QFrame#smHeaderRow { border: 1px solid %1; "
				      "border-left: 3px solid %2; border-radius: 4px; background-color: %3; }"
				      "QFrame#smHeaderRow:hover { background-color: %4; }")
				      .arg(sm_qs(th.border_subtle), tag_hex, sm_qs(th.surface_header),
					   sm_qs(th.surface_header_hover)));
	} else {
		setStyleSheet(QString("QFrame#smHeaderRow { border: 1px solid %1; border-radius: 4px; "
				      "background-color: %2; }"
				      "QFrame#smHeaderRow:hover { background-color: %3; }")
				      .arg(sm_qs(th.border_subtle), sm_qs(th.surface_header),
					   sm_qs(th.surface_header_hover)));
	}
}

} // namespace sm

#endif // SM_HAS_OBS && SM_HAS_FRONTEND && SM_HAS_QT && !SM_STANDALONE_TESTS
