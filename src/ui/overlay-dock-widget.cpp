/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "ui/overlay-dock-widget.h"

#if defined(SM_HAS_OBS) && defined(SM_HAS_FRONTEND) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

#include "overlay/overlay-source.h"
#include "overlay/overlay-template.h"
#include "stream-media.h"
#include "ui/overlay-template-dialogs.h"
#include "ui/rundown-rows.h"
#include "ui/theme.h"

#include <obs-module.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFont>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>

namespace sm {

namespace {

QString sm_ovl_tr(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

} // namespace

std::string sm_prompt_create_overlay_source_dialog(QWidget *parent)
{
	QDialog dlg(parent);
	dlg.setWindowTitle(sm_ovl_tr("OverlayDockNewDialogTitle"));
	dlg.setMinimumWidth(380);

	auto *root = new QVBoxLayout(&dlg);
	auto *form = new QFormLayout();

	auto *name_edit = new QLineEdit(QString::fromUtf8(SM_OVERLAY_SOURCE_DISPLAY_NAME), &dlg);
	form->addRow(sm_ovl_tr("OverlayDockSourceNameLabel"), name_edit);

	auto *tpl_combo = new QComboBox(&dlg);
	const auto templates = sm_get_all_overlay_templates();
	for (const auto &t : templates) {
		tpl_combo->addItem(QString::fromUtf8(t.name.c_str()), QString::fromUtf8(t.id.c_str()));
	}
	form->addRow(sm_ovl_tr("OverlayTemplateLabel"), tpl_combo);
	root->addLayout(form);

	auto *btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	QObject::connect(btns, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(btns, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	root->addWidget(btns);

	if (dlg.exec() != QDialog::Accepted)
		return {};

	const std::string name = name_edit->text().trimmed().toUtf8().constData();
	const std::string tid = tpl_combo->currentData().toString().toUtf8().constData();
	return sm_overlay_create_in_editable_scene(name, tid);
}

bool sm_open_overlay_source_editor_dialog(const std::string &overlay_uuid, QWidget *parent)
{
	const sm_overlay_source_snapshot_t snap = sm_overlay_get_snapshot(overlay_uuid);
	if (!snap.found)
		return false;

	QDialog dlg(parent);
	dlg.setWindowTitle(QString("%1 — %2").arg(sm_ovl_tr("OverlayDockEditTitle"),
						  QString::fromUtf8(snap.source_name.c_str())));
	dlg.resize(620, 620);

	auto *root = new QVBoxLayout(&dlg);
	root->setSpacing(8);

	auto *top_form = new QFormLayout();
	auto *tpl_combo = new QComboBox(&dlg);
	const auto templates = sm_get_all_overlay_templates();
	int cur_idx = 0;
	for (size_t i = 0; i < templates.size(); ++i) {
		tpl_combo->addItem(QString::fromUtf8(templates[i].name.c_str()),
				   QString::fromUtf8(templates[i].id.c_str()));
		if (templates[i].id == snap.template_id)
			cur_idx = static_cast<int>(i);
	}
	tpl_combo->setCurrentIndex(cur_idx);
	top_form->addRow(sm_ovl_tr("OverlayTemplateLabel"), tpl_combo);

	auto *audio_chk = new QCheckBox(sm_ovl_tr("BrowserAudioEnabled"), &dlg);
	audio_chk->setChecked(snap.audio_enabled);
	top_form->addRow(QString(), audio_chk);
	root->addLayout(top_form);

	auto *editor = new sm_template_data_editor_widget_t(true, &dlg);
	const auto *initial_def = sm_template_find_by_id(templates, snap.template_id);
	if (!initial_def && !templates.empty())
		initial_def = &templates.front();
	editor->set_template_and_data(initial_def, snap.template_data);
	root->addWidget(editor, 1);

	QObject::connect(tpl_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), [&](int idx) {
		if (idx < 0 || idx >= static_cast<int>(templates.size()))
			return;
		const sm_template_data_t cur_data = editor->collect_data();
		editor->set_template_and_data(&templates[static_cast<size_t>(idx)], cur_data);
	});

	auto *btns = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
	QObject::connect(btns, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(btns, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	root->addWidget(btns);

	if (dlg.exec() != QDialog::Accepted)
		return false;

	const std::string chosen_tid = tpl_combo->currentData().toString().toUtf8().constData();
	const sm_template_data_t updated = editor->collect_data();
	return sm_overlay_update_config(overlay_uuid, chosen_tid, audio_chk->isChecked(), updated);
}

sm_overlay_dock_widget_t::sm_overlay_dock_widget_t(QWidget *parent) : QWidget(parent)
{
	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(8, 8, 8, 8);
	root->setSpacing(6);

	auto *top_wrap = new QVBoxLayout();
	top_wrap->setContentsMargins(0, 0, 0, 0);
	top_wrap->setSpacing(5);

	auto *top_row_1 = new QHBoxLayout();
	top_row_1->setSpacing(5);

	auto *top_row_2 = new QHBoxLayout();
	top_row_2->setSpacing(5);

	scope_scene_btn_ = new QPushButton(sm_ovl_tr("OverlayDockScopeScene"), this);
	scope_scene_btn_->setCheckable(true);
	scope_scene_btn_->setFixedHeight(28);
	scope_scene_btn_->setFocusPolicy(Qt::NoFocus);
	scope_scene_btn_->setCursor(Qt::PointingHandCursor);

	scope_all_btn_ = new QPushButton(sm_ovl_tr("OverlayDockScopeAll"), this);
	scope_all_btn_->setCheckable(true);
	scope_all_btn_->setChecked(true);
	scope_all_btn_->setFixedHeight(28);
	scope_all_btn_->setFocusPolicy(Qt::NoFocus);
	scope_all_btn_->setCursor(Qt::PointingHandCursor);

	new_overlay_btn_ = new QPushButton(sm_ovl_tr("OverlayDockNewBtn"), this);
	new_overlay_btn_->setFixedHeight(28);
	new_overlay_btn_->setFocusPolicy(Qt::NoFocus);
	new_overlay_btn_->setCursor(Qt::PointingHandCursor);

	templates_btn_ = new QPushButton(sm_ovl_tr("OverlayDockTemplatesBtn"), this);
	templates_btn_->setFixedHeight(28);
	templates_btn_->setFocusPolicy(Qt::NoFocus);
	templates_btn_->setCursor(Qt::PointingHandCursor);

	studio_btn_ = new QPushButton(sm_ovl_tr("OverlayDockStudioBtn"), this);
	studio_btn_->setFixedHeight(28);
	studio_btn_->setFocusPolicy(Qt::NoFocus);
	studio_btn_->setCursor(Qt::PointingHandCursor);

	top_row_1->addWidget(scope_scene_btn_);
	top_row_1->addWidget(scope_all_btn_);
	top_row_1->addStretch(1);
	top_row_1->addWidget(new_overlay_btn_);

	top_row_2->addWidget(templates_btn_, 1);
	top_row_2->addWidget(studio_btn_, 1);

	top_wrap->addLayout(top_row_1);
	top_wrap->addLayout(top_row_2);
	root->addLayout(top_wrap);

	scroll_area_ = new QScrollArea(this);
	scroll_area_->setWidgetResizable(true);
	scroll_area_->setFrameShape(QFrame::NoFrame);
	cards_host_ = new QWidget(scroll_area_);
	cards_layout_ = new QVBoxLayout(cards_host_);
	cards_layout_->setContentsMargins(0, 0, 0, 0);
	cards_layout_->setSpacing(8);
	cards_layout_->addStretch(1);
	scroll_area_->setWidget(cards_host_);
	root->addWidget(scroll_area_, 1);

	empty_lbl_ = new QLabel(sm_ovl_tr("OverlayDockEmptyHint"), this);
	empty_lbl_->setWordWrap(true);
	empty_lbl_->setAlignment(Qt::AlignCenter);
	root->addWidget(empty_lbl_);

	QObject::connect(scope_scene_btn_, &QPushButton::clicked, [this]() {
		scope_scene_only_ = true;
		scope_scene_btn_->setChecked(true);
		scope_all_btn_->setChecked(false);
		last_render_sig_.clear();
		rebuild_cards();
	});
	QObject::connect(scope_all_btn_, &QPushButton::clicked, [this]() {
		scope_scene_only_ = false;
		scope_scene_btn_->setChecked(false);
		scope_all_btn_->setChecked(true);
		last_render_sig_.clear();
		rebuild_cards();
	});
	QObject::connect(new_overlay_btn_, &QPushButton::clicked, [this]() {
		++modal_depth_;
		const std::string created_uuid = sm_prompt_create_overlay_source_dialog(this);
		if (!created_uuid.empty()) {
			sm_open_overlay_source_editor_dialog(created_uuid, this);
		}
		--modal_depth_;
		if (!created_uuid.empty()) {
			last_render_sig_.clear();
			rebuild_cards();
		}
	});
	QObject::connect(templates_btn_, &QPushButton::clicked, [this]() {
		++modal_depth_;
		sm_overlay_templates_dialog_t dlg(this);
		dlg.exec();
		--modal_depth_;
		last_render_sig_.clear();
		rebuild_cards();
	});
	QObject::connect(studio_btn_, &QPushButton::clicked, [this]() {
		std::string tpl_id;
		auto list = sm_overlay_list_sources(scope_scene_only_);
		if (list.empty() && scope_scene_only_)
			list = sm_overlay_list_sources(false);
		for (const auto &s : list) {
			if (s.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE && !s.template_id.empty()) {
				tpl_id = s.template_id;
				break;
			}
		}
		sm_open_template_studio(this, tpl_id, tpl_id.empty());
	});

	refresh_theme();
	rebuild_cards();

	poll_timer_ = new QTimer(this);
	poll_timer_->setInterval(250);
	QObject::connect(poll_timer_, &QTimer::timeout, [this]() { poll_tick(); });
	poll_timer_->start();
}

sm_overlay_dock_widget_t::~sm_overlay_dock_widget_t()
{
	shutdown_ui();
}

void sm_overlay_dock_widget_t::shutdown_ui()
{
	shutting_down_ = true;
	if (poll_timer_)
		poll_timer_->stop();
}

void sm_overlay_dock_widget_t::request_refresh()
{
	if (shutting_down_ || modal_depth_ > 0)
		return;
	last_render_sig_.clear();
	rebuild_cards();
}

void sm_overlay_dock_widget_t::refresh_theme()
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const QString pill_style = make_pill_btn_style(th, 11, 10);
	QFont btn_font = font();
	btn_font.setPixelSize(11);
	btn_font.setBold(true);
	const QFontMetrics fm(btn_font);
	auto apply_min_fit = [&](QPushButton *btn) {
		if (!btn)
			return;
		btn->setMinimumWidth(fm.horizontalAdvance(btn->text()) + 24);
	};

	if (scope_scene_btn_) {
		scope_scene_btn_->setStyleSheet(pill_style);
		apply_min_fit(scope_scene_btn_);
	}
	if (scope_all_btn_) {
		scope_all_btn_->setStyleSheet(pill_style);
		apply_min_fit(scope_all_btn_);
	}
	if (templates_btn_) {
		templates_btn_->setStyleSheet(pill_style);
		apply_min_fit(templates_btn_);
	}
	if (studio_btn_) {
		studio_btn_->setStyleSheet(pill_style);
		apply_min_fit(studio_btn_);
	}
	if (new_overlay_btn_) {
		new_overlay_btn_->setStyleSheet(
			QString("QPushButton { background-color: %1; border: 1px solid %2; color: #ffffff; "
				"border-radius: 4px; padding: 0px 10px; min-width: 0px; min-height: 0px; font-size: 11px; font-weight: 700; }"
				"QPushButton:hover { background-color: %3; }")
				.arg(sm_qs(th.accent), sm_qs(th.accent), sm_qs(th.accent_hover)));
		apply_min_fit(new_overlay_btn_);
	}
	if (empty_lbl_) {
		empty_lbl_->setStyleSheet(
			QString("color: %1; font-size: 11px; padding: 16px;").arg(sm_qs(th.text_muted)));
	}
	last_render_sig_.clear();
	rebuild_cards();
}

void sm_overlay_dock_widget_t::poll_tick()
{
	if (shutting_down_ || modal_depth_ > 0 || !isVisible())
		return;
	if (!live_timers_.empty()) {
		const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
					       std::chrono::system_clock::now().time_since_epoch())
					       .count();
		for (const auto &lt : live_timers_) {
			if (lt.label && lt.state.running) {
				lt.label->setText(QString::fromUtf8(
					sm_timer_format_mmss(sm_timer_effective_seconds(lt.state, now_ms)).c_str()));
			}
		}
	}
	rebuild_cards();
}

void sm_overlay_dock_widget_t::rebuild_cards()
{
	if (shutting_down_ || !cards_layout_)
		return;

	const auto sources = sm_overlay_list_sources(scope_scene_only_);
	std::ostringstream sig;
	sig << (scope_scene_only_ ? 'S' : 'A') << '|';
	for (const auto &s : sources) {
		const int rem_sec = s.auto_hide_remaining_ms > 0
					    ? static_cast<int>(std::ceil(static_cast<double>(s.auto_hide_remaining_ms) /
									 1000.0))
					    : 0;
		sig << s.uuid << ':' << s.source_name << ':' << (s.in_program ? 'P' : (s.in_preview ? 'V' : 'I'))
		    << ':' << (s.visible ? '1' : '0') << ':' << (s.preview_active ? 'R' : '0') << ':'
		    << s.template_id << ':' << rem_sec << ':' << s.revision << ';';
	}
	const std::string next_sig = sig.str();
	if (next_sig == last_render_sig_)
		return;
	last_render_sig_ = next_sig;

	live_timers_.clear();
	while (QLayoutItem *it = cards_layout_->takeAt(0)) {
		if (QWidget *w = it->widget())
			w->deleteLater();
		delete it;
	}

	const bool is_empty = sources.empty();
	if (empty_lbl_)
		empty_lbl_->setVisible(is_empty);
	if (scroll_area_)
		scroll_area_->setVisible(!is_empty);
	if (is_empty) {
		cards_layout_->addStretch(1);
		return;
	}

	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const auto templates = sm_get_all_overlay_templates();

	const QString style_idle =
		QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; border-radius: 4px; "
			"padding: 2px 8px; min-width: 0px; min-height: 0px; font-size: 11px; font-weight: 500; }"
			"QPushButton:hover { background-color: %4; border-color: %5; }")
			.arg(sm_qs(th.surface_pill), sm_qs(th.border), sm_qs(th.text_primary), sm_qs(th.prv_soft_bg),
			     sm_qs(th.accent));
	const QString style_live =
		QString("QPushButton { background-color: %1; border: 1px solid %2; color: #ffffff; border-radius: 4px; "
			"padding: 2px 8px; min-width: 0px; min-height: 0px; font-size: 11px; font-weight: 700; }"
			"QPushButton:hover { background-color: %3; }")
			.arg(sm_qs(th.accent), sm_qs(th.accent), sm_qs(th.accent_hover));

	for (const auto &s : sources) {
		auto *card = new QFrame(cards_host_);
		card->setObjectName("smOverlayDockCard");
		card->setStyleSheet(
			QString("QFrame#smOverlayDockCard { background-color: %1; border: 1px solid %2; border-radius: 6px; }")
				.arg(sm_qs(th.surface_card),
				     s.in_program ? sm_qs(th.pgm_border) : sm_qs(th.border_subtle)));

		auto *col = new QVBoxLayout(card);
		col->setContentsMargins(8, 7, 8, 7);
		col->setSpacing(5);

		auto *hdr = new QHBoxLayout();
		hdr->setSpacing(4);

		auto *tally = new QLabel(s.in_program ? "PGM" : (s.in_preview ? "PRV" : "OFF"), card);
		tally->setStyleSheet(
			QString("border: none; border-radius: 3px; padding: 1px 5px; font-size: 9px; font-weight: 800; "
				"background-color: %1; color: #ffffff;")
				.arg(s.in_program ? sm_qs(th.pgm) : (s.in_preview ? sm_qs(th.prv) : sm_qs(th.border))));
		hdr->addWidget(tally);

		auto *title = new QLabel(QString::fromUtf8(s.source_name.c_str()), card);
		title->setStyleSheet(
			QString("border: none; background: transparent; color: %1; font-size: 12px; font-weight: 700;")
				.arg(sm_qs(th.text_primary)));
		hdr->addWidget(title, 1);

		if (s.auto_hide_remaining_ms > 0) {
			const int rem_s = static_cast<int>(
				std::ceil(static_cast<double>(s.auto_hide_remaining_ms) / 1000.0));
			auto *ah = new QLabel(QString("-%1s").arg(rem_s, 2, 10, QChar('0')), card);
			ah->setStyleSheet(
				QString("border: none; border-radius: 3px; padding: 1px 5px; font-size: 10px; font-weight: 700; "
					"background-color: %1; color: %2;")
					.arg(sm_qs(th.amber_bg), sm_qs(th.amber_text)));
			hdr->addWidget(ah);
		}

		const bool has_links = sm_template_data_has_any_links(s.template_data);
		const bool links_on = s.template_data.links_enabled;
		if (has_links) {
			auto *link_btn = new QPushButton(
				sm_ovl_tr(links_on ? "DockGcLinksOnBtn" : "DockGcLinksOffBtn"), card);
			link_btn->setCheckable(true);
			link_btn->setChecked(links_on);
			link_btn->setFixedHeight(22);
			link_btn->setFocusPolicy(Qt::NoFocus);
			link_btn->setCursor(Qt::PointingHandCursor);
			link_btn->setToolTip(sm_ovl_tr(links_on ? "DockGcLinksOnTooltip" : "DockGcLinksOffTooltip"));
			link_btn->setStyleSheet(
				links_on ? QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; "
						   "border-radius: 4px; padding: 0px 6px; min-width: 0px; min-height: 0px; font-size: 10px; font-weight: 700; }")
						   .arg(sm_qs(th.accent_bg), sm_qs(th.accent), sm_qs(th.accent_text))
					 : QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; "
						   "border-radius: 4px; padding: 0px 6px; min-width: 0px; min-height: 0px; font-size: 10px; font-weight: 600; }")
						   .arg(sm_qs(th.surface_pill), sm_qs(th.border), sm_qs(th.text_muted)));
			QObject::connect(link_btn, &QPushButton::clicked,
					 [u = s.uuid, links_on]() { sm_overlay_set_links_enabled(u, !links_on); });
			hdr->addWidget(link_btn);
		}

		auto *vis_btn = new QPushButton(
			sm_ovl_tr((s.visible && s.has_visible_slot) ? "DockGcHideAllBtn" : "DockOverlayShowBtn"), card);
		vis_btn->setFixedHeight(22);
		vis_btn->setFocusPolicy(Qt::NoFocus);
		vis_btn->setCursor(Qt::PointingHandCursor);
		vis_btn->setStyleSheet(
			QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; "
				"border-radius: 4px; padding: 0px 6px; min-width: 0px; min-height: 0px; font-size: 10px; font-weight: 600; }")
				.arg(sm_qs(th.surface_pill), sm_qs(th.border), sm_qs(th.text_secondary)));
		QObject::connect(vis_btn, &QPushButton::clicked, [u = s.uuid, vis = s.visible, has_vis = s.has_visible_slot]() {
			if (vis && has_vis)
				sm_overlay_clear(u);
			else
				sm_overlay_set_visible(u, !vis);
		});
		hdr->addWidget(vis_btn);

		auto *edit_btn = new QPushButton(card);
		edit_btn->setFixedSize(22, 22);
		edit_btn->setIcon(make_dock_icon(sm_dock_icon_t::Pencil, QColor(sm_qs(th.text_secondary)), 12));
		edit_btn->setIconSize(QSize(12, 12));
		edit_btn->setToolTip(sm_ovl_tr("OverlayDockEditBtn"));
		edit_btn->setFocusPolicy(Qt::NoFocus);
		edit_btn->setCursor(Qt::PointingHandCursor);
		edit_btn->setStyleSheet(make_compact_icon_btn_style(th));
		QObject::connect(edit_btn, &QPushButton::clicked, [this, u = s.uuid]() {
			++modal_depth_;
			const bool changed = sm_open_overlay_source_editor_dialog(u, this);
			--modal_depth_;
			if (changed) {
				last_render_sig_.clear();
				rebuild_cards();
			}
		});
		hdr->addWidget(edit_btn);
		col->addLayout(hdr);

		const auto *tpl_def = sm_template_find_by_id(templates, s.template_id);
		if (tpl_def) {
			auto *tpl_lbl = new QLabel(QString::fromUtf8(tpl_def->name.c_str()), card);
			tpl_lbl->setStyleSheet(
				QString("border: none; background: transparent; color: %1; font-size: 10px;")
					.arg(sm_qs(th.text_muted)));
			col->addWidget(tpl_lbl);
		}

		if (s.preview_active) {
			auto *prv_bar = new QHBoxLayout();
			prv_bar->setContentsMargins(0, 0, 0, 0);
			prv_bar->setSpacing(6);
			auto *prv_lbl = new QLabel(sm_ovl_tr("OverlayDockPreviewActiveBadge"), card);
			prv_lbl->setStyleSheet(
				QString("border: none; border-radius: 3px; padding: 2px 6px; font-size: 10px; font-weight: 700; "
					"background-color: %1; color: %2;")
					.arg(sm_qs(th.amber_bg), sm_qs(th.amber_text)));
			prv_bar->addWidget(prv_lbl, 1);
			auto *clr_prv_btn = new QPushButton(sm_ovl_tr("OverlayDockClearPreviewBtn"), card);
			clr_prv_btn->setFixedHeight(20);
			clr_prv_btn->setFocusPolicy(Qt::NoFocus);
			clr_prv_btn->setCursor(Qt::PointingHandCursor);
			clr_prv_btn->setStyleSheet(
				QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; "
					"border-radius: 3px; padding: 0px 6px; min-width: 0px; min-height: 0px; font-size: 10px; font-weight: 600; }")
					.arg(sm_qs(th.surface_pill), sm_qs(th.border), sm_qs(th.text_primary)));
			QObject::connect(clr_prv_btn, &QPushButton::clicked,
					 [u = s.uuid]() { sm_overlay_clear_preview(u); });
			prv_bar->addWidget(clr_prv_btn);
			col->addLayout(prv_bar);
		}

		// Render slot buttons
		std::vector<std::string> ordered_keys;
		if (tpl_def) {
			for (const auto &sd : tpl_def->slot_list)
				ordered_keys.push_back(sd.key);
		}
		for (const auto &sd : s.template_data.slot_list) {
			if (std::find(ordered_keys.begin(), ordered_keys.end(), sd.slot_key) == ordered_keys.end())
				ordered_keys.push_back(sd.slot_key);
		}

		bool any_entries = false;
		for (const std::string &skey : ordered_keys) {
			const sm_template_slot_data_t *sdata = nullptr;
			for (const auto &sd : s.template_data.slot_list) {
				if (sd.slot_key == skey) {
					sdata = &sd;
					break;
				}
			}
			if (!sdata || sdata->entries.empty())
				continue;
			any_entries = true;

			const sm_template_slot_def_t *sdef = nullptr;
			if (tpl_def) {
				for (const auto &d : tpl_def->slot_list) {
					if (d.key == skey) {
						sdef = &d;
						break;
					}
				}
			}

			auto *slbl = new QLabel(
				QString::fromUtf8((sdef && !sdef->label.empty() ? sdef->label : skey).c_str()), card);
			slbl->setStyleSheet(
				QString("border: none; background: transparent; color: %1; font-size: 10px; font-weight: 600;")
					.arg(sm_qs(th.text_muted)));
			col->addWidget(slbl);

			auto *flow_holder = new QWidget(card);
			flow_holder->setStyleSheet("border: none; background: transparent;");
			auto *rows_v = new QVBoxLayout(flow_holder);
			rows_v->setContentsMargins(0, 0, 0, 0);
			rows_v->setSpacing(4);
			QHBoxLayout *cur_row = nullptr;
			int col_in_row = 0;

			for (const auto &entry : sdata->entries) {
				any_entries = true;
				if (!cur_row || col_in_row >= 3) {
					if (cur_row)
						cur_row->addStretch(1);
					cur_row = new QHBoxLayout();
					cur_row->setContentsMargins(0, 0, 0, 0);
					cur_row->setSpacing(4);
					rows_v->addLayout(cur_row);
					col_in_row = 0;
				}
				const bool is_live_on = (s.visible && sdata->visible && sdata->active_entry_id == entry.id);
				const bool linked = sm_template_entry_has_links(s.template_data, skey, entry.id);
				QString txt = QString::fromUtf8(sm_template_format_entry_label(sdef, entry).c_str());
				if (txt.size() > 38)
					txt = txt.left(37) + QString::fromUtf8("…");
				if (linked && links_on)
					txt += QString::fromUtf8(" 🔗");

				auto *ebtn = new QPushButton(txt, flow_holder);
				ebtn->setFixedHeight(22);
				ebtn->setFocusPolicy(Qt::NoFocus);
				ebtn->setCursor(Qt::PointingHandCursor);
				ebtn->setStyleSheet(is_live_on ? style_live : style_idle);
				QObject::connect(ebtn, &QPushButton::clicked, [u = s.uuid, skey, eid = entry.id]() {
					sm_overlay_click_entry(u, skey, eid, true, true);
				});
				cur_row->addWidget(ebtn);
				++col_in_row;
			}
			if (cur_row)
				cur_row->addStretch(1);
			col->addWidget(flow_holder);

			// Quick live scoreboard (+1 / -1) and timer (Play / Pause / Reset) widget controls
			if (sdef && !sdata->entries.empty()) {
				const sm_template_entry_t *active_entry = nullptr;
				if (!sdata->active_entry_id.empty()) {
					for (const auto &cand : sdata->entries) {
						if (cand.id == sdata->active_entry_id) {
							active_entry = &cand;
							break;
						}
					}
				}
				if (!active_entry)
					active_entry = &sdata->entries.front();

				std::vector<const sm_template_subfield_def_t *> widget_fields;
				for (const auto &sf : sdef->subfields) {
					if (sf.type == sm_template_field_type_t::Counter ||
					    sf.type == sm_template_field_type_t::Timer) {
						widget_fields.push_back(&sf);
					}
				}
				if (!widget_fields.empty() && active_entry) {
					auto *w_bar = new QFrame(card);
					w_bar->setStyleSheet(
						QString("QFrame { background-color: %1; border: 1px solid %2; border-radius: 5px; }")
							.arg(sm_qs(th.surface_card_alt), sm_qs(th.border_subtle)));
					auto *w_lay = new QHBoxLayout(w_bar);
					w_lay->setContentsMargins(6, 4, 6, 4);
					w_lay->setSpacing(6);

					const QString sq_btn_style =
						QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; "
							"border-radius: 3px; padding: 0px; min-width: 0px; min-height: 0px; font-size: 11px; font-weight: 700; }"
							"QPushButton:hover { border-color: %4; background-color: %5; }")
							.arg(sm_qs(th.surface_pill), sm_qs(th.border),
							     sm_qs(th.text_primary), sm_qs(th.accent),
							     sm_qs(th.prv_soft_bg));

					const int64_t now_ms =
						std::chrono::duration_cast<std::chrono::milliseconds>(
							std::chrono::system_clock::now().time_since_epoch())
							.count();

					for (const auto *sf : widget_fields) {
						if (sf->type == sm_template_field_type_t::Counter) {
							std::string lbl_str = sf->label.empty() ? sf->key : sf->label;
							if (sf->key == "ptsA") {
								const std::string t =
									sm_template_entry_get_value(*active_entry, "timeA");
								if (!t.empty())
									lbl_str = t;
							} else if (sf->key == "ptsB") {
								const std::string t =
									sm_template_entry_get_value(*active_entry, "timeB");
								if (!t.empty())
									lbl_str = t;
							}
							const std::string raw_val = sm_template_entry_get_value(
								*active_entry, sf->key, "0");

							auto *clbl = new QLabel(
								QString::fromUtf8(lbl_str.c_str()), w_bar);
							clbl->setStyleSheet(
								QString("border: none; background: transparent; color: %1; font-size: 10px; font-weight: 700;")
									.arg(sm_qs(th.text_secondary)));
							w_lay->addWidget(clbl);

							auto *dec_btn = new QPushButton("-", w_bar);
							dec_btn->setFixedSize(20, 20);
							dec_btn->setFocusPolicy(Qt::NoFocus);
							dec_btn->setCursor(Qt::PointingHandCursor);
							dec_btn->setStyleSheet(sq_btn_style);
							QObject::connect(
								dec_btn, &QPushButton::clicked,
								[u = s.uuid, skey, eid = active_entry->id,
								 fk = sf->key]() {
									sm_overlay_adjust_counter(u, skey, eid, fk, -1);
								});
							w_lay->addWidget(dec_btn);

							auto *val_lbl = new QLabel(
								QString::fromUtf8(raw_val.empty() ? "0" : raw_val.c_str()),
								w_bar);
							val_lbl->setStyleSheet(
								QString("border: none; background: transparent; color: %1; font-size: 12px; font-weight: 800; "
									"font-family: \"Cascadia Mono\", \"Consolas\", monospace; min-width: 16px;")
									.arg(sm_qs(th.text_primary)));
							val_lbl->setAlignment(Qt::AlignCenter);
							w_lay->addWidget(val_lbl);

							auto *inc_btn = new QPushButton("+", w_bar);
							inc_btn->setFixedSize(20, 20);
							inc_btn->setFocusPolicy(Qt::NoFocus);
							inc_btn->setCursor(Qt::PointingHandCursor);
							inc_btn->setStyleSheet(sq_btn_style);
							QObject::connect(
								inc_btn, &QPushButton::clicked,
								[u = s.uuid, skey, eid = active_entry->id,
								 fk = sf->key]() {
									sm_overlay_adjust_counter(u, skey, eid, fk, 1);
								});
							w_lay->addWidget(inc_btn);
						} else if (sf->type == sm_template_field_type_t::Timer) {
							const sm_timer_state_t st = sm_timer_state_parse(
								sm_template_entry_get_value(*active_entry, sf->key,
											    sf->default_value));
							const std::string disp = sm_timer_format_mmss(
								sm_timer_effective_seconds(st, now_ms));

							auto *tlbl = new QLabel(QString::fromUtf8(disp.c_str()), w_bar);
							tlbl->setStyleSheet(
								QString("border: none; border-radius: 3px; padding: 1px 5px; font-size: 11px; font-weight: 700; "
									"font-family: \"Cascadia Mono\", \"Consolas\", monospace; background-color: %1; color: %2;")
									.arg(st.running ? sm_qs(th.pgm)
											: sm_qs(th.surface_pill),
									     st.running ? QString("#ffffff")
											: sm_qs(th.text_primary)));
							w_lay->addWidget(tlbl);
							live_timers_.push_back({tlbl, st});

							auto *tog_btn = new QPushButton(
								QString::fromUtf8(st.running ? "⏸" : "▶"), w_bar);
							tog_btn->setFixedSize(20, 20);
							tog_btn->setFocusPolicy(Qt::NoFocus);
							tog_btn->setCursor(Qt::PointingHandCursor);
							tog_btn->setStyleSheet(sq_btn_style);
							QObject::connect(
								tog_btn, &QPushButton::clicked,
								[u = s.uuid, skey, eid = active_entry->id,
								 fk = sf->key]() {
									sm_overlay_control_timer(u, skey, eid, fk,
												 "toggle");
								});
							w_lay->addWidget(tog_btn);

							auto *rst_btn = new QPushButton(QString::fromUtf8("↺"), w_bar);
							rst_btn->setFixedSize(20, 20);
							rst_btn->setFocusPolicy(Qt::NoFocus);
							rst_btn->setCursor(Qt::PointingHandCursor);
							rst_btn->setStyleSheet(sq_btn_style);
							QObject::connect(
								rst_btn, &QPushButton::clicked,
								[u = s.uuid, skey, eid = active_entry->id,
								 fk = sf->key]() {
									sm_overlay_control_timer(u, skey, eid, fk,
												 "reset", 0);
								});
							w_lay->addWidget(rst_btn);
						}
					}
					w_lay->addStretch(1);
					col->addWidget(w_bar);
				}
			}
		}

		if (!any_entries) {
			auto *hint = new QLabel(sm_ovl_tr("OverlayDockNoEntriesHint"), card);
			hint->setStyleSheet(
				QString("border: none; background: transparent; color: %1; font-size: 10px; font-style: italic;")
					.arg(sm_qs(th.text_muted)));
			col->addWidget(hint);
		}

		cards_layout_->addWidget(card);
	}

	cards_layout_->addStretch(1);
}

} // namespace sm

#endif
