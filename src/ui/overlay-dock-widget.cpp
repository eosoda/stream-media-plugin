/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "ui/overlay-dock-widget.h"

#if defined(SM_HAS_OBS) && defined(SM_HAS_FRONTEND) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

#include "automation/stream-automation.h"
#include "overlay/overlay-source.h"
#include "overlay/overlay-template.h"
#include "settings/settings.h"
#include "stream-media.h"
#include "ui/overlay-template-dialogs.h"
#include "ui/theme.h"

#include <obs-module.h>

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFont>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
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

QString suggest_short_overlay_name(const sm_overlay_template_def_t &tpl)
{
	const std::string &id = tpl.id;
	if (id.find("scoreboard") != std::string::npos)
		return QString::fromUtf8("SM Placar");
	if (id.find("breaking") != std::string::npos)
		return QString::fromUtf8("SM Plantão");
	if (id.find("speaker") != std::string::npos)
		return QString::fromUtf8("SM Crédito");
	if (id.find("agenda") != std::string::npos)
		return QString::fromUtf8("SM Pauta");
	if (id.find("news") != std::string::npos)
		return QString::fromUtf8("SM Notícias");
	if (id.find("lower") != std::string::npos)
		return QString::fromUtf8("SM Lower 3rd");
	if (!tpl.name.empty()) {
		QString clean = QString::fromUtf8(tpl.name.c_str()).trimmed();
		const int dash = clean.indexOf(QString::fromUtf8("—"));
		if (dash > 0)
			clean = clean.left(dash).trimmed();
		if (clean.size() > 18)
			clean = clean.left(18).trimmed();
		if (!clean.isEmpty())
			return QStringLiteral("SM ") + clean;
	}
	return QString::fromUtf8(SM_OVERLAY_DEFAULT_INSTANCE_NAME);
}

bool overlay_matches_search(const sm_overlay_source_snapshot_t &s, const sm_overlay_template_def_t *tpl_def,
			    const QString &needle_lower)
{
	if (needle_lower.isEmpty())
		return true;
	if (QString::fromUtf8(s.source_name.c_str()).toLower().contains(needle_lower))
		return true;
	if (QString::fromUtf8(s.scene_name.c_str()).toLower().contains(needle_lower))
		return true;
	if (tpl_def && QString::fromUtf8(tpl_def->name.c_str()).toLower().contains(needle_lower))
		return true;
	for (const auto &sl : s.template_data.slot_list) {
		for (const auto &entry : sl.entries) {
			if (QString::fromUtf8(entry.label_override.c_str()).toLower().contains(needle_lower))
				return true;
			for (const auto &kv : entry.values) {
				if (QString::fromUtf8(kv.second.c_str()).toLower().contains(needle_lower))
					return true;
			}
		}
	}
	return false;
}

void sync_reverse_links_after_entry_edit(
	sm_template_data_t *data, const std::string &slot_key, const std::string &entry_id,
	const std::vector<std::pair<std::string, std::string>> &selected_links)
{
	if (!data)
		return;
	for (const auto &[other_slot_key, chosen_target_id] : selected_links) {
		for (auto &other_sd : data->slot_list) {
			if (other_sd.slot_key != other_slot_key)
				continue;
			for (auto &oe : other_sd.entries) {
				if (oe.id != chosen_target_id) {
					oe.links.erase(
						std::remove_if(oe.links.begin(), oe.links.end(),
							       [&](const sm_template_entry_link_t &lk) {
								       return lk.target_slot_key == slot_key &&
									      lk.target_entry_id == entry_id;
							       }),
						oe.links.end());
				}
			}
		}
	}
	sm_template_cleanup_dangling_links(data);
}

std::string prompt_create_overlay_source_impl(QWidget *parent, bool *out_open_editor)
{
	if (out_open_editor)
		*out_open_editor = true;

	QDialog dlg(parent);
	dlg.setWindowTitle(sm_ovl_tr("OverlayDockNewDialogTitle"));
	dlg.setMinimumSize(500, 490);

	const sm_theme_tokens_t th = sm_theme_from_widget(parent ? parent : &dlg);

	auto *root = new QVBoxLayout(&dlg);
	root->setContentsMargins(12, 12, 12, 12);
	root->setSpacing(10);

	auto *mode_lbl = new QLabel(sm_ovl_tr("OverlayNewModeLabel"), &dlg);
	mode_lbl->setStyleSheet("font-weight: 700; font-size: 12px;");
	root->addWidget(mode_lbl);

	auto *mode_row = new QHBoxLayout();
	mode_row->setSpacing(6);
	auto *mode_global_btn = new QPushButton(sm_ovl_tr("OverlayNewModeGlobalBtn"), &dlg);
	mode_global_btn->setCheckable(true);
	mode_global_btn->setChecked(true);
	mode_global_btn->setFixedHeight(28);
	mode_global_btn->setFocusPolicy(Qt::NoFocus);
	mode_global_btn->setCursor(Qt::PointingHandCursor);

	auto *mode_scene_btn = new QPushButton(sm_ovl_tr("OverlayNewModeSceneBtn"), &dlg);
	mode_scene_btn->setCheckable(true);
	mode_scene_btn->setChecked(false);
	mode_scene_btn->setFixedHeight(28);
	mode_scene_btn->setFocusPolicy(Qt::NoFocus);
	mode_scene_btn->setCursor(Qt::PointingHandCursor);

	const QString pill_style = make_pill_btn_style(th, 11, 10);
	mode_global_btn->setStyleSheet(pill_style);
	mode_scene_btn->setStyleSheet(pill_style);
	fit_text_button_width(mode_global_btn, 11, true, 10, 8);
	fit_text_button_width(mode_scene_btn, 11, true, 10, 8);
	mode_row->addWidget(mode_global_btn, 1);
	mode_row->addWidget(mode_scene_btn, 1);
	root->addLayout(mode_row);

	auto *mode_hint = new QLabel(sm_ovl_tr("OverlayNewModeGlobalHint"), &dlg);
	mode_hint->setWordWrap(true);
	mode_hint->setStyleSheet(QString("font-size: 11px; color: %1;").arg(sm_qs(th.text_muted)));
	root->addWidget(mode_hint);

	QObject::connect(mode_global_btn, &QPushButton::clicked, [&]() {
		mode_global_btn->setChecked(true);
		mode_scene_btn->setChecked(false);
		mode_hint->setText(sm_ovl_tr("OverlayNewModeGlobalHint"));
	});
	QObject::connect(mode_scene_btn, &QPushButton::clicked, [&]() {
		mode_global_btn->setChecked(false);
		mode_scene_btn->setChecked(true);
		mode_hint->setText(sm_ovl_tr("OverlayNewModeSceneHint"));
	});

	auto *tpl_lbl = new QLabel(sm_ovl_tr("OverlayNewTemplateListLabel"), &dlg);
	tpl_lbl->setStyleSheet("font-weight: 700; font-size: 12px;");
	root->addWidget(tpl_lbl);

	auto *tpl_list = new QListWidget(&dlg);
	tpl_list->setMinimumHeight(180);
	tpl_list->setSpacing(2);

	const auto templates = sm_get_all_overlay_templates();
	for (const auto &t : templates) {
		const QString badge = t.is_builtin ? sm_ovl_tr("OverlayTemplateBadgeBuiltin")
						   : sm_ovl_tr("OverlayTemplateBadgeCustom");
		QStringList slot_names;
		for (const auto &sd : t.slot_list)
			slot_names << QString::fromUtf8((sd.label.empty() ? sd.key : sd.label).c_str());

		QString line = QString("[%1] %2").arg(badge, QString::fromUtf8(t.name.c_str()));
		QString sub;
		if (!t.description.empty())
			sub = QString::fromUtf8(t.description.c_str());
		if (!slot_names.isEmpty()) {
			const QString sl_str = sm_ovl_tr("OverlayNewSlotsSummaryFmt").arg(slot_names.join(", "));
			sub = sub.isEmpty() ? sl_str : (sub + "\n" + sl_str);
		}
		auto *item = new QListWidgetItem(sub.isEmpty() ? line : (line + "\n" + sub), tpl_list);
		item->setData(Qt::UserRole, QString::fromUtf8(t.id.c_str()));
		tpl_list->addItem(item);
	}
	root->addWidget(tpl_list, 1);

	auto *form = new QFormLayout();
	form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
	auto *name_edit = new QLineEdit(&dlg);
	name_edit->setText(QString::fromUtf8(SM_OVERLAY_DEFAULT_INSTANCE_NAME));
	form->addRow(sm_ovl_tr("OverlayDockSourceNameLabel"), name_edit);
	root->addLayout(form);

	auto *open_editor_chk = new QCheckBox(sm_ovl_tr("OverlayNewOpenEditorCheck"), &dlg);
	open_editor_chk->setChecked(true);
	root->addWidget(open_editor_chk);

	bool user_edited_name = false;
	QObject::connect(name_edit, &QLineEdit::textEdited, [&user_edited_name]() { user_edited_name = true; });
	QObject::connect(tpl_list, &QListWidget::currentRowChanged, [&](int row) {
		if (user_edited_name || row < 0 || row >= static_cast<int>(templates.size()))
			return;
		const QSignalBlocker blk(name_edit);
		name_edit->setText(suggest_short_overlay_name(templates[static_cast<size_t>(row)]));
	});
	if (tpl_list->count() > 0)
		tpl_list->setCurrentRow(0);

	auto *footer = new QHBoxLayout();
	footer->setSpacing(8);
	auto *studio_btn = new QPushButton(sm_ovl_tr("OverlayNewCreateStudioBtn"), &dlg);
	configure_compact_text_btn(studio_btn, th, 28, 11, 10, false);
	QObject::connect(studio_btn, &QPushButton::clicked, [&dlg]() { sm_open_template_studio(&dlg, "", true); });
	footer->addWidget(studio_btn);
	footer->addStretch(1);

	auto *btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	QObject::connect(btns, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(btns, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	footer->addWidget(btns);
	root->addLayout(footer);

	if (dlg.exec() != QDialog::Accepted)
		return {};

	if (out_open_editor)
		*out_open_editor = open_editor_chk->isChecked();

	const int sel_row = tpl_list->currentRow();
	std::string tid;
	if (sel_row >= 0 && sel_row < static_cast<int>(templates.size()))
		tid = templates[static_cast<size_t>(sel_row)].id;
	const std::string name = name_edit->text().trimmed().toUtf8().constData();
	return mode_global_btn->isChecked() ? sm_overlay_create_global(name, tid)
					    : sm_overlay_create_in_editable_scene(name, tid);
}

} // namespace

std::string sm_prompt_create_overlay_source_dialog(QWidget *parent)
{
	return prompt_create_overlay_source_impl(parent, nullptr);
}

bool sm_open_overlay_source_editor_dialog(const std::string &overlay_uuid, QWidget *parent)
{
	const sm_overlay_source_snapshot_t snap = sm_overlay_get_snapshot(overlay_uuid);
	if (!snap.found)
		return false;

	QDialog dlg(parent);
	dlg.setWindowTitle(QString("%1 — %2").arg(sm_ovl_tr("OverlayDockEditTitle"),
						  QString::fromUtf8(snap.source_name.c_str())));
	dlg.setMinimumSize(640, 560);
	dlg.resize(740, 720);

	const sm_theme_tokens_t th = sm_theme_from_widget(parent ? parent : &dlg);

	auto *root = new QVBoxLayout(&dlg);
	root->setContentsMargins(12, 12, 12, 12);
	root->setSpacing(10);

	auto *top_form = new QFormLayout();
	top_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

	auto *tpl_row = new QHBoxLayout();
	tpl_row->setSpacing(6);
	auto *tpl_combo = new QComboBox(&dlg);
	std::vector<sm_overlay_template_def_t> templates = sm_get_all_overlay_templates();
	auto repopulate_combo = [&](const std::string &select_id) {
		templates = sm_get_all_overlay_templates();
		const QSignalBlocker blk(tpl_combo);
		tpl_combo->clear();
		int cur_idx = 0;
		for (size_t i = 0; i < templates.size(); ++i) {
			tpl_combo->addItem(QString::fromUtf8(templates[i].name.c_str()),
					   QString::fromUtf8(templates[i].id.c_str()));
			if (templates[i].id == select_id)
				cur_idx = static_cast<int>(i);
		}
		if (tpl_combo->count() > 0)
			tpl_combo->setCurrentIndex(cur_idx);
	};
	repopulate_combo(snap.template_id);

	auto *mgr_btn = new QPushButton(sm_ovl_tr("OverlayDockTemplatesBtn"), &dlg);
	configure_compact_text_btn(mgr_btn, th, 26, 11, 10, false);

	auto *studio_btn = new QPushButton(sm_ovl_tr("OverlayDockStudioBtn"), &dlg);
	configure_compact_text_btn(studio_btn, th, 26, 11, 10, false);
	studio_btn->setToolTip(sm_ovl_tr("OverlayDockStudioTooltip"));

	tpl_row->addWidget(tpl_combo, 1);
	tpl_row->addWidget(mgr_btn);
	tpl_row->addWidget(studio_btn);
	top_form->addRow(sm_ovl_tr("OverlayTemplateLabel"), tpl_row);

	auto *audio_chk = new QCheckBox(sm_ovl_tr("BrowserAudioEnabled"), &dlg);
	audio_chk->setChecked(snap.audio_enabled);
	top_form->addRow(QString(), audio_chk);
	root->addLayout(top_form);

	auto *scroll = new QScrollArea(&dlg);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	auto *scroll_body = new QWidget(scroll);
	auto *body_lay = new QVBoxLayout(scroll_body);
	body_lay->setContentsMargins(0, 0, 6, 0);
	body_lay->setSpacing(10);

	auto *editor = new sm_template_data_editor_widget_t(true, scroll_body);
	editor->set_video_start_delay_visible(false);
	const auto *initial_def = sm_template_find_by_id(templates, snap.template_id);
	if (!initial_def && !templates.empty())
		initial_def = &templates.front();
	editor->set_template_and_data(initial_def, snap.template_data);
	body_lay->addWidget(editor);

	QObject::connect(tpl_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), [&](int idx) {
		if (idx < 0 || idx >= static_cast<int>(templates.size()))
			return;
		const sm_template_data_t cur_data = editor->collect_data();
		editor->set_template_and_data(&templates[static_cast<size_t>(idx)], cur_data);
	});
	QObject::connect(mgr_btn, &QPushButton::clicked, [&]() {
		const sm_template_data_t cur_data = editor->collect_data();
		const std::string cur_tid = tpl_combo->currentData().toString().toUtf8().toStdString();
		sm_overlay_templates_dialog_t mdlg(&dlg);
		mdlg.exec();
		const std::string next_tid = mdlg.selected_template_id().empty() ? cur_tid : mdlg.selected_template_id();
		repopulate_combo(next_tid);
		const int idx = tpl_combo->currentIndex();
		const auto *next_def =
			(idx >= 0 && idx < static_cast<int>(templates.size())) ? &templates[static_cast<size_t>(idx)]
									       : nullptr;
		editor->set_template_and_data(next_def, cur_data);
	});
	QObject::connect(studio_btn, &QPushButton::clicked, [&]() {
		const std::string tid = tpl_combo->currentData().toString().toUtf8().toStdString();
		sm_open_template_studio(&dlg, tid, tid.empty());
	});

	QListWidget *excluded_list = nullptr;
	if (snap.is_global) {
		auto *excl_toggle = new QPushButton(scroll_body);
		excl_toggle->setFlat(true);
		excl_toggle->setFocusPolicy(Qt::NoFocus);
		excl_toggle->setCursor(Qt::PointingHandCursor);
		excl_toggle->setStyleSheet(
			QString("QPushButton { text-align: left; font-weight: 700; font-size: 11px; color: %1; "
				"border: none; padding: 4px 2px; margin: 0px; min-width: 0px; }")
				.arg(sm_qs(th.text_secondary)));

		auto *excl_box = new QFrame(scroll_body);
		excl_box->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
		excl_box->setObjectName("smExcludedScenesBox");
		excl_box->setStyleSheet(
			QString("QFrame#smExcludedScenesBox { background-color: %1; border: 1px solid %2; "
				"border-radius: 5px; }")
				.arg(sm_qs(th.surface_card), sm_qs(th.border_subtle)));
		auto *excl_lay = new QVBoxLayout(excl_box);
		excl_lay->setContentsMargins(8, 6, 8, 6);
		excl_lay->setSpacing(4);

		auto *hint = new QLabel(sm_ovl_tr("OverlayExcludedScenesHint"), excl_box);
		hint->setWordWrap(true);
		hint->setStyleSheet(QString("border: none; background: transparent; font-size: 11px; color: %1;")
					    .arg(sm_qs(th.text_muted)));
		excl_lay->addWidget(hint);

		excluded_list = new QListWidget(excl_box);
		excluded_list->setMinimumHeight(110);
		excluded_list->setMaximumHeight(160);
		excluded_list->setStyleSheet(
			QString("QListWidget { background-color: %1; border: 1px solid %2; border-radius: 4px; "
				"font-size: 11px; }")
				.arg(sm_qs(th.surface_card_alt), sm_qs(th.border)));

		std::vector<std::string> obs_scenes = sm_automation_list_obs_scenes();
		for (const std::string &ex : snap.excluded_scenes) {
			if (std::find(obs_scenes.begin(), obs_scenes.end(), ex) == obs_scenes.end())
				obs_scenes.push_back(ex);
		}
		if (obs_scenes.empty()) {
			hint->setText(sm_ovl_tr("OverlayExcludedScenesEmpty"));
			excluded_list->setVisible(false);
		} else {
			for (const std::string &sname : obs_scenes) {
				auto *item = new QListWidgetItem(QString::fromUtf8(sname.c_str()), excluded_list);
				item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
				const bool checked = sm_overlay_is_scene_excluded(snap.excluded_scenes, sname);
				item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
				excluded_list->addItem(item);
			}
		}
		excl_lay->addWidget(excluded_list);
		excl_box->setVisible(false);

		auto update_toggle_text = [excl_toggle, excl_box, excluded_list]() {
			int checked_cnt = 0;
			if (excluded_list) {
				for (int i = 0; i < excluded_list->count(); ++i) {
					if (excluded_list->item(i)->checkState() == Qt::Checked)
						++checked_cnt;
				}
			}
			const QString arrow = excl_box->isVisible() ? QString::fromUtf8("▾ ") : QString::fromUtf8("▸ ");
			const QString base = sm_ovl_tr("OverlayExcludedScenesToggle");
			excl_toggle->setText(checked_cnt > 0 ? QString("%1%2 (%3)").arg(arrow, base).arg(checked_cnt)
							     : (arrow + base));
		};
		update_toggle_text();
		QObject::connect(excl_toggle, &QPushButton::clicked, [excl_box, update_toggle_text]() {
			excl_box->setVisible(!excl_box->isVisible());
			update_toggle_text();
		});
		QObject::connect(excluded_list, &QListWidget::itemChanged,
				 [update_toggle_text](QListWidgetItem *) { update_toggle_text(); });

		body_lay->addWidget(excl_toggle);
		body_lay->addWidget(excl_box);
	}

	body_lay->addStretch(1);
	scroll->setWidget(scroll_body);
	root->addWidget(scroll, 1);

	auto *btns = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
	QObject::connect(btns, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	QObject::connect(btns, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	root->addWidget(btns);

	if (dlg.exec() != QDialog::Accepted)
		return false;

	const std::string chosen_tid = tpl_combo->currentData().toString().toUtf8().constData();
	const sm_template_data_t updated = editor->collect_data();
	const bool ok = sm_overlay_update_config(overlay_uuid, chosen_tid, audio_chk->isChecked(), updated);
	if (ok && snap.is_global && excluded_list) {
		std::vector<std::string> next_excluded;
		for (int i = 0; i < excluded_list->count(); ++i) {
			QListWidgetItem *it = excluded_list->item(i);
			if (it && it->checkState() == Qt::Checked)
				next_excluded.push_back(it->text().toUtf8().constData());
		}
		sm_overlay_update_excluded_scenes(overlay_uuid, next_excluded);
	}
	return ok;
}

sm_overlay_dock_widget_t::sm_overlay_dock_widget_t(QWidget *parent) : QWidget(parent)
{
	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(8, 8, 8, 8);
	root->setSpacing(6);

	auto *top_wrap = new QVBoxLayout();
	top_wrap->setContentsMargins(0, 0, 0, 0);
	top_wrap->setSpacing(5);

	// Row 1: Filter pills (All | Global | Scene | On Air) + primary (+ New)
	auto *top_row_1 = new QHBoxLayout();
	top_row_1->setSpacing(3);

	scope_all_btn_ = new QPushButton(sm_ovl_tr("OverlayDockScopeAll"), this);
	scope_all_btn_->setCheckable(true);
	scope_all_btn_->setChecked(true);
	scope_all_btn_->setFixedHeight(28);
	scope_all_btn_->setFocusPolicy(Qt::NoFocus);
	scope_all_btn_->setCursor(Qt::PointingHandCursor);

	scope_global_btn_ = new QPushButton(sm_ovl_tr("OverlayDockScopeGlobal"), this);
	scope_global_btn_->setCheckable(true);
	scope_global_btn_->setFixedHeight(28);
	scope_global_btn_->setFocusPolicy(Qt::NoFocus);
	scope_global_btn_->setCursor(Qt::PointingHandCursor);

	scope_scene_btn_ = new QPushButton(sm_ovl_tr("OverlayDockScopeSceneShort"), this);
	scope_scene_btn_->setCheckable(true);
	scope_scene_btn_->setFixedHeight(28);
	scope_scene_btn_->setFocusPolicy(Qt::NoFocus);
	scope_scene_btn_->setCursor(Qt::PointingHandCursor);

	scope_live_btn_ = new QPushButton(sm_ovl_tr("OverlayDockScopeLive"), this);
	scope_live_btn_->setCheckable(true);
	scope_live_btn_->setFixedHeight(28);
	scope_live_btn_->setFocusPolicy(Qt::NoFocus);
	scope_live_btn_->setCursor(Qt::PointingHandCursor);

	new_overlay_btn_ = new QPushButton(sm_ovl_tr("OverlayDockNewShortBtn"), this);
	new_overlay_btn_->setFixedHeight(28);
	new_overlay_btn_->setFocusPolicy(Qt::NoFocus);
	new_overlay_btn_->setCursor(Qt::PointingHandCursor);

	top_row_1->addWidget(scope_all_btn_);
	top_row_1->addWidget(scope_global_btn_);
	top_row_1->addWidget(scope_scene_btn_);
	top_row_1->addWidget(scope_live_btn_);
	top_row_1->addStretch(1);
	top_row_1->addWidget(new_overlay_btn_);

	// Row 2: Global tools (Templates... | Studio) + Collapse/Expand All toggle
	auto *top_row_2 = new QHBoxLayout();
	top_row_2->setSpacing(5);

	templates_btn_ = new QPushButton(sm_ovl_tr("OverlayDockTemplatesBtn"), this);
	templates_btn_->setFixedHeight(28);
	templates_btn_->setFocusPolicy(Qt::NoFocus);
	templates_btn_->setCursor(Qt::PointingHandCursor);

	studio_btn_ = new QPushButton(sm_ovl_tr("OverlayDockStudioBtn"), this);
	studio_btn_->setFixedHeight(28);
	studio_btn_->setFocusPolicy(Qt::NoFocus);
	studio_btn_->setCursor(Qt::PointingHandCursor);

	collapse_all_btn_ = new QPushButton(this);
	collapse_all_btn_->setFixedSize(28, 28);
	collapse_all_btn_->setFocusPolicy(Qt::NoFocus);
	collapse_all_btn_->setCursor(Qt::PointingHandCursor);
	collapse_all_btn_->setToolTip(sm_ovl_tr("OverlayDockCollapseAllTooltip"));

	top_row_2->addWidget(templates_btn_, 1);
	top_row_2->addWidget(studio_btn_, 1);
	top_row_2->addWidget(collapse_all_btn_);

	// Row 3: Quick search bar
	search_edit_ = new QLineEdit(this);
	search_edit_->setPlaceholderText(sm_ovl_tr("OverlayDockSearchPlaceholder"));
	search_edit_->setClearButtonEnabled(true);
	search_edit_->setFixedHeight(26);

	top_wrap->addLayout(top_row_1);
	top_wrap->addLayout(top_row_2);
	top_wrap->addWidget(search_edit_);

	// Emergency Live Bar (shown only when >= 1 overlay is on air)
	live_bar_ = new QFrame(this);
	live_bar_->setObjectName("smOverlayLiveBar");
	auto *lb_lay = new QHBoxLayout(live_bar_);
	lb_lay->setContentsMargins(8, 4, 6, 4);
	lb_lay->setSpacing(6);
	live_bar_lbl_ = new QLabel(live_bar_);
	hide_all_btn_ = new QPushButton(sm_ovl_tr("OverlayDockHideAllLiveBtn"), live_bar_);
	hide_all_btn_->setFixedHeight(22);
	hide_all_btn_->setFocusPolicy(Qt::NoFocus);
	hide_all_btn_->setCursor(Qt::PointingHandCursor);
	lb_lay->addWidget(live_bar_lbl_, 1);
	lb_lay->addWidget(hide_all_btn_);
	live_bar_->setVisible(false);
	top_wrap->addWidget(live_bar_);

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

	QObject::connect(scope_all_btn_, &QPushButton::clicked,
			 [this]() { set_filter_mode(sm_overlay_dock_filter_t::All); });
	QObject::connect(scope_global_btn_, &QPushButton::clicked,
			 [this]() { set_filter_mode(sm_overlay_dock_filter_t::Global); });
	QObject::connect(scope_scene_btn_, &QPushButton::clicked,
			 [this]() { set_filter_mode(sm_overlay_dock_filter_t::Scene); });
	QObject::connect(scope_live_btn_, &QPushButton::clicked,
			 [this]() { set_filter_mode(sm_overlay_dock_filter_t::Live); });
	QObject::connect(search_edit_, &QLineEdit::textChanged, [this](const QString &t) {
		search_text_ = t.trimmed().toUtf8().toStdString();
		last_render_sig_.clear();
		rebuild_cards();
	});
	QObject::connect(collapse_all_btn_, &QPushButton::clicked, [this]() {
		const bool scene_only = (filter_mode_ == sm_overlay_dock_filter_t::Scene);
		const auto sources = sm_overlay_list_sources(scene_only);
		sm_global_config_t cfg = sm_global_config_get();
		if (all_collapsed_state_) {
			for (const auto &s : sources) {
				cfg.overlay_dock_collapsed.erase(std::remove(cfg.overlay_dock_collapsed.begin(),
									     cfg.overlay_dock_collapsed.end(), s.uuid),
								 cfg.overlay_dock_collapsed.end());
			}
		} else {
			for (const auto &s : sources) {
				if (!sm_overlay_dock_contains_uuid(cfg.overlay_dock_collapsed, s.uuid))
					cfg.overlay_dock_collapsed.push_back(s.uuid);
			}
		}
		sm_global_config_set(cfg);
		sm_global_config_save_default();
		last_render_sig_.clear();
		rebuild_cards();
	});
	QObject::connect(hide_all_btn_, &QPushButton::clicked, [this]() {
		sm_overlay_clear_all(false);
		last_render_sig_.clear();
		rebuild_cards();
	});
	QObject::connect(new_overlay_btn_, &QPushButton::clicked, [this]() {
		++modal_depth_;
		bool open_editor = true;
		const std::string created_uuid = prompt_create_overlay_source_impl(this, &open_editor);
		if (!created_uuid.empty() && open_editor) {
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
		auto list = sm_overlay_list_sources(filter_mode_ == sm_overlay_dock_filter_t::Scene);
		if (list.empty() && filter_mode_ == sm_overlay_dock_filter_t::Scene)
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

void sm_overlay_dock_widget_t::set_filter_mode(sm_overlay_dock_filter_t mode)
{
	filter_mode_ = mode;
	if (scope_all_btn_)
		scope_all_btn_->setChecked(mode == sm_overlay_dock_filter_t::All);
	if (scope_global_btn_)
		scope_global_btn_->setChecked(mode == sm_overlay_dock_filter_t::Global);
	if (scope_scene_btn_)
		scope_scene_btn_->setChecked(mode == sm_overlay_dock_filter_t::Scene);
	if (scope_live_btn_)
		scope_live_btn_->setChecked(mode == sm_overlay_dock_filter_t::Live);
	last_render_sig_.clear();
	rebuild_cards();
}

void sm_overlay_dock_widget_t::refresh_theme()
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const QString filter_pill_style = make_pill_btn_style(th, 11, 7);
	const QString tool_pill_style = make_pill_btn_style(th, 11, 8);

	for (QPushButton *b : {scope_all_btn_, scope_global_btn_, scope_scene_btn_, scope_live_btn_}) {
		if (!b)
			continue;
		b->setStyleSheet(filter_pill_style);
		fit_text_button_width(b, 11, true, 7, 5);
	}
	for (QPushButton *b : {templates_btn_, studio_btn_}) {
		if (!b)
			continue;
		b->setStyleSheet(tool_pill_style);
		fit_text_button_width(b, 11, true, 8, 6);
	}
	if (new_overlay_btn_) {
		new_overlay_btn_->setStyleSheet(make_compact_text_btn_style(th, 11, 9, true));
		fit_text_button_width(new_overlay_btn_, 11, true, 9, 6);
	}
	if (collapse_all_btn_) {
		collapse_all_btn_->setStyleSheet(make_compact_icon_btn_style(th));
		collapse_all_btn_->setIcon(make_dock_icon(all_collapsed_state_ ? sm_dock_icon_t::Down
									       : sm_dock_icon_t::Up,
							  QColor(sm_qs(th.text_secondary)), 13));
		collapse_all_btn_->setIconSize(QSize(13, 13));
	}
	if (search_edit_) {
		search_edit_->setStyleSheet(
			QString("QLineEdit { background-color: %1; border: 1px solid %2; border-radius: 4px; "
				"color: %3; padding: 2px 8px; margin: 0px; font-size: 11px; }"
				"QLineEdit:focus { border-color: %4; }")
				.arg(sm_qs(th.surface_card_alt), sm_qs(th.border), sm_qs(th.text_primary),
				     sm_qs(th.accent)));
	}
	if (live_bar_) {
		live_bar_->setStyleSheet(
			QString("QFrame#smOverlayLiveBar { background-color: %1; border: 1px solid %2; border-radius: 5px; }")
				.arg(sm_qs(th.pgm_soft_bg), sm_qs(th.pgm_border)));
	}
	if (live_bar_lbl_) {
		live_bar_lbl_->setStyleSheet(
			QString("border: none; background: transparent; color: %1; font-size: 11px; font-weight: 700;")
				.arg(sm_qs(th.pgm_soft_text)));
	}
	if (hide_all_btn_) {
		hide_all_btn_->setStyleSheet(
			QString("QPushButton { background-color: %1; border: 1px solid %1; border-radius: 4px; "
				"color: #ffffff; font-size: 10px; font-weight: 700; padding: 0px 8px; margin: 0px; "
				"min-width: 0px; min-height: 0px; }"
				"QPushButton:hover { background-color: %2; border-color: %2; }")
				.arg(sm_qs(th.pgm), sm_qs(th.pgm_hover)));
		fit_text_button_width(hide_all_btn_, 10, true, 8, 6);
	}
	if (empty_lbl_) {
		empty_lbl_->setStyleSheet(
			QString("color: %1; font-size: 11px; padding: 16px;").arg(sm_qs(th.text_muted)));
	}
	last_live_count_ = -1;
	last_render_sig_.clear();
	rebuild_cards();
}

void sm_overlay_dock_widget_t::update_header_controls(int total_count, int live_count, bool all_collapsed)
{
	if (last_live_count_ != live_count) {
		last_live_count_ = live_count;
		if (scope_live_btn_) {
			scope_live_btn_->setText(live_count > 0 ? sm_ovl_tr("OverlayDockScopeLiveCountFmt").arg(live_count)
								: sm_ovl_tr("OverlayDockScopeLive"));
			fit_text_button_width(scope_live_btn_, 11, true, 7, 5);
		}
		if (live_bar_)
			live_bar_->setVisible(live_count > 0);
		if (live_bar_lbl_)
			live_bar_lbl_->setText(sm_ovl_tr("OverlayDockLiveCountFmt").arg(live_count));
		if (hide_all_btn_)
			fit_text_button_width(hide_all_btn_, 10, true, 8, 6);
	}

	if (all_collapsed_state_ != all_collapsed || (collapse_all_btn_ && collapse_all_btn_->icon().isNull())) {
		all_collapsed_state_ = all_collapsed;
		if (collapse_all_btn_) {
			const sm_theme_tokens_t th = sm_theme_from_widget(this);
			collapse_all_btn_->setIcon(
				make_dock_icon(all_collapsed_state_ ? sm_dock_icon_t::Down : sm_dock_icon_t::Up,
					       QColor(sm_qs(th.text_secondary)), 13));
			collapse_all_btn_->setToolTip(
				sm_ovl_tr(all_collapsed_state_ ? "OverlayDockExpandAllTooltip"
							       : "OverlayDockCollapseAllTooltip"));
		}
	}
	if (collapse_all_btn_)
		collapse_all_btn_->setEnabled(total_count > 0);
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

	const bool scene_only = (filter_mode_ == sm_overlay_dock_filter_t::Scene);
	const auto all_in_scope = sm_overlay_list_sources(scene_only);
	const auto all_total = scene_only ? sm_overlay_list_sources(false) : all_in_scope;
	const auto templates = sm_get_all_overlay_templates();
	const sm_global_config_t gcfg = sm_global_config_get();

	int live_count = 0;
	for (const auto &s : all_total) {
		if ((s.visible && s.has_visible_slot) || s.preview_active)
			++live_count;
	}

	const QString needle_lower = QString::fromUtf8(search_text_.c_str()).toLower();
	std::vector<sm_overlay_source_snapshot_t> filtered;
	filtered.reserve(all_in_scope.size());
	for (const auto &s : all_in_scope) {
		const bool is_on_air = (s.visible && s.has_visible_slot) || s.preview_active;
		if (filter_mode_ == sm_overlay_dock_filter_t::Global && !s.is_global)
			continue;
		if (filter_mode_ == sm_overlay_dock_filter_t::Scene && s.is_global)
			continue;
		if (filter_mode_ == sm_overlay_dock_filter_t::Live && !is_on_air)
			continue;
		const auto *tdef = sm_template_find_by_id(templates, s.template_id);
		if (!overlay_matches_search(s, tdef, needle_lower))
			continue;
		filtered.push_back(s);
	}

	std::vector<std::string> filtered_uuids;
	filtered_uuids.reserve(filtered.size());
	for (const auto &s : filtered)
		filtered_uuids.push_back(s.uuid);

	const std::vector<size_t> sorted_indices =
		sm_overlay_dock_sort_indices(filtered_uuids, gcfg.overlay_dock_order, gcfg.overlay_dock_pinned);

	std::vector<std::string> visible_ordered_uuids;
	visible_ordered_uuids.reserve(sorted_indices.size());
	bool all_collapsed = !sorted_indices.empty();
	for (size_t idx : sorted_indices) {
		const std::string &u = filtered[idx].uuid;
		visible_ordered_uuids.push_back(u);
		if (!sm_overlay_dock_contains_uuid(gcfg.overlay_dock_collapsed, u))
			all_collapsed = false;
	}

	update_header_controls(static_cast<int>(all_in_scope.size()), live_count, all_collapsed);

	std::ostringstream sig;
	sig << static_cast<int>(filter_mode_) << '|' << search_text_ << '|' << live_count << '|';
	for (size_t idx : sorted_indices) {
		const auto &s = filtered[idx];
		const int rem_sec = s.auto_hide_remaining_ms > 0
					    ? static_cast<int>(std::ceil(static_cast<double>(s.auto_hide_remaining_ms) /
									 1000.0))
					    : 0;
		const bool pinned = sm_overlay_dock_contains_uuid(gcfg.overlay_dock_pinned, s.uuid);
		const bool collapsed = sm_overlay_dock_contains_uuid(gcfg.overlay_dock_collapsed, s.uuid);
		sig << s.uuid << ':' << s.source_name << ':' << (s.in_program ? 'P' : (s.in_preview ? 'V' : 'I'))
		    << ':' << (s.is_global ? 'G' : 'S') << ':' << (s.suppressed_by_scene ? 'X' : '0') << ':'
		    << (s.visible ? '1' : '0') << ':' << (s.has_visible_slot ? '1' : '0') << ':'
		    << (s.preview_active ? 'R' : '0') << ':' << (pinned ? 'F' : 'N') << ':' << (collapsed ? 'C' : 'E')
		    << ':' << s.template_id << ':' << rem_sec << ':' << s.revision << ';';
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

	const bool is_empty = sorted_indices.empty();
	if (empty_lbl_) {
		empty_lbl_->setText(all_in_scope.empty() ? sm_ovl_tr("OverlayDockEmptyHint")
							 : sm_ovl_tr("OverlayDockNoMatchesHint"));
		empty_lbl_->setVisible(is_empty);
	}
	if (scroll_area_)
		scroll_area_->setVisible(!is_empty);
	if (is_empty) {
		cards_layout_->addStretch(1);
		return;
	}

	for (size_t idx : sorted_indices) {
		const auto &s = filtered[idx];
		const bool pinned = sm_overlay_dock_contains_uuid(gcfg.overlay_dock_pinned, s.uuid);
		const bool collapsed = sm_overlay_dock_contains_uuid(gcfg.overlay_dock_collapsed, s.uuid);
		cards_layout_->addWidget(build_card_widget(s, templates, visible_ordered_uuids, pinned, collapsed));
	}
	cards_layout_->addStretch(1);
}

QWidget *sm_overlay_dock_widget_t::build_card_widget(const sm_overlay_source_snapshot_t &s,
						       const std::vector<sm_overlay_template_def_t> &templates,
						       const std::vector<std::string> &visible_ordered_uuids,
						       bool is_pinned, bool is_collapsed)
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const auto *tpl_def = sm_template_find_by_id(templates, s.template_id);
	const bool is_live = (s.visible && s.has_visible_slot);
	const bool is_on_air = is_live || s.preview_active;

	auto *card = new QFrame(cards_host_);
	card->setObjectName("smOverlayDockCard");
	const QString border_col = is_on_air ? sm_qs(th.pgm_border)
					     : (s.in_program ? sm_qs(th.accent_border) : sm_qs(th.border_subtle));
	card->setStyleSheet(
		QString("QFrame#smOverlayDockCard { background-color: %1; border: 1px solid %2; border-radius: 6px; }")
			.arg(sm_qs(th.surface_card), border_col));

	auto *col = new QVBoxLayout(card);
	col->setContentsMargins(8, 7, 8, 7);
	col->setSpacing(5);

	// ---- Header Row 1: Collapse chevron + Tally + Title + Auto-hide + Edit + More ----
	auto *hdr_top = new QHBoxLayout();
	hdr_top->setSpacing(4);

	auto *chev_btn = new QPushButton(card);
	chev_btn->setFixedSize(20, 22);
	chev_btn->setIcon(make_dock_icon(is_collapsed ? sm_dock_icon_t::Next : sm_dock_icon_t::Down,
					 QColor(sm_qs(th.text_muted)), 11));
	chev_btn->setIconSize(QSize(11, 11));
	chev_btn->setFocusPolicy(Qt::NoFocus);
	chev_btn->setCursor(Qt::PointingHandCursor);
	chev_btn->setStyleSheet("QPushButton { background: transparent; border: none; padding: 0px; margin: 0px; "
				"min-width: 0px; min-height: 0px; }");
	auto toggle_collapse = [this, u = s.uuid]() {
		sm_global_config_t cfg = sm_global_config_get();
		sm_overlay_dock_toggle_uuid(&cfg.overlay_dock_collapsed, u);
		sm_global_config_set(cfg);
		sm_global_config_save_default();
		last_render_sig_.clear();
		rebuild_cards();
	};
	QObject::connect(chev_btn, &QPushButton::clicked, toggle_collapse);
	hdr_top->addWidget(chev_btn);

	const QString tally_txt = is_on_air ? QStringLiteral("NO AR")
					    : (s.is_global ? sm_ovl_tr("OverlayBadgeGlobal")
							   : (s.in_program ? QStringLiteral("PGM")
									   : (s.in_preview ? QStringLiteral("PRV")
											   : QStringLiteral("OFF"))));
	const QString tally_bg = is_on_air ? sm_qs(th.pgm)
					   : (s.is_global ? sm_qs(th.accent)
							  : (s.in_program ? sm_qs(th.accent)
									  : (s.in_preview ? sm_qs(th.prv) : sm_qs(th.border))));
	auto *tally = new QLabel(tally_txt, card);
	tally->setStyleSheet(QString("border: none; border-radius: 3px; padding: 1px 5px; font-size: 9px; "
				     "font-weight: 800; background-color: %1; color: #ffffff;")
				     .arg(tally_bg));
	hdr_top->addWidget(tally);

	if (is_on_air && s.is_global) {
		auto *g_pill = new QLabel(sm_ovl_tr("OverlayBadgeGlobal"), card);
		g_pill->setStyleSheet(
			QString("border: none; border-radius: 3px; padding: 1px 5px; font-size: 9px; font-weight: 800; "
				"background-color: %1; color: %2;")
				.arg(sm_qs(th.accent_bg), sm_qs(th.is_dark ? th.text_on_accent : th.accent_text)));
		hdr_top->addWidget(g_pill);
	}
	if (s.is_global && s.suppressed_by_scene) {
		auto *sp = new QLabel(sm_ovl_tr("OverlayBadgeSuppressed"), card);
		sp->setToolTip(sm_ovl_tr("OverlayBadgeSuppressedTooltip"));
		sp->setStyleSheet(
			QString("border: none; border-radius: 3px; padding: 1px 5px; font-size: 9px; font-weight: 800; "
				"background-color: %1; color: %2;")
				.arg(sm_qs(th.amber_bg), sm_qs(th.amber_text)));
		hdr_top->addWidget(sp);
	}

	const QString full_title = QString::fromUtf8(s.source_name.c_str());
	const QString disp_title = is_pinned ? (QString::fromUtf8("★ ") + full_title) : full_title;
	auto *title = new sm_elided_label_t(disp_title, card);
	title->setToolTip(full_title);
	title->setStyleSheet(
		QString("border: none; background: transparent; color: %1; font-size: 12px; font-weight: 700;")
			.arg(sm_qs(th.text_primary)));
	hdr_top->addWidget(title, 1);

	if (s.auto_hide_remaining_ms > 0) {
		const int rem_s = static_cast<int>(std::ceil(static_cast<double>(s.auto_hide_remaining_ms) / 1000.0));
		auto *ah = new QLabel(QString("-%1s").arg(rem_s, 2, 10, QChar('0')), card);
		ah->setStyleSheet(
			QString("border: none; border-radius: 3px; padding: 1px 5px; font-size: 10px; font-weight: 700; "
				"background-color: %1; color: %2;")
				.arg(sm_qs(th.amber_bg), sm_qs(th.amber_text)));
		hdr_top->addWidget(ah);
	}

	auto *edit_btn = new QPushButton(card);
	edit_btn->setFixedSize(24, 24);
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
	hdr_top->addWidget(edit_btn);

	auto *more_btn = new QPushButton(card);
	more_btn->setFixedSize(24, 24);
	more_btn->setIcon(make_dock_icon(sm_dock_icon_t::More, QColor(sm_qs(th.text_secondary)), 13));
	more_btn->setIconSize(QSize(13, 13));
	more_btn->setToolTip(sm_ovl_tr("OverlayDockCardMenuTooltip"));
	more_btn->setFocusPolicy(Qt::NoFocus);
	more_btn->setCursor(Qt::PointingHandCursor);
	more_btn->setStyleSheet(make_compact_icon_btn_style(th));
	QObject::connect(more_btn, &QPushButton::clicked,
			 [this, s, visible_ordered_uuids, is_pinned, more_btn]() {
				 open_card_menu(s, visible_ordered_uuids, is_pinned,
						more_btn->mapToGlobal(QPoint(0, more_btn->height())));
			 });
	hdr_top->addWidget(more_btn);
	col->addLayout(hdr_top);

	// ---- Header Row 2 (Always visible even when collapsed): Template / Live summary + Links + Show/Hide ----
	auto *hdr_sub = new QHBoxLayout();
	hdr_sub->setSpacing(4);

	QString sub_txt = tpl_def ? QString::fromUtf8(tpl_def->name.c_str())
				  : QString::fromUtf8(s.template_id.c_str());
	QString sub_tip = sub_txt;
	if (is_collapsed) {
		QString active_summary;
		for (const auto &sd : s.template_data.slot_list) {
			if (!sd.visible || sd.active_entry_id.empty())
				continue;
			const sm_template_slot_def_t *sdef = nullptr;
			if (tpl_def) {
				for (const auto &d : tpl_def->slot_list) {
					if (d.key == sd.slot_key) {
						sdef = &d;
						break;
					}
				}
			}
			for (const auto &e : sd.entries) {
				if (e.id == sd.active_entry_id) {
					active_summary = QString::fromUtf8(
						sm_template_format_entry_label(sdef, e).c_str());
					break;
				}
			}
			if (!active_summary.isEmpty())
				break;
		}
		if (is_live && !active_summary.isEmpty()) {
			sub_txt = QString::fromUtf8("● ") + active_summary;
			sub_tip = QString("%1 — %2").arg(sub_tip, active_summary);
		} else {
			sub_tip = QString("%1 (%2)").arg(sub_tip, sm_ovl_tr("OverlayDockEmptyCollapsedHint"));
		}
	}
	auto *tpl_lbl = new sm_elided_label_t(sub_txt, card);
	tpl_lbl->setToolTip(sub_tip);
	tpl_lbl->setStyleSheet(
		QString("border: none; background: transparent; color: %1; font-size: 10px;")
			.arg((is_collapsed && is_live) ? sm_qs(th.text_primary) : sm_qs(th.text_muted)));
	hdr_sub->addWidget(tpl_lbl, 1);

	const bool has_links = sm_template_data_has_any_links(s.template_data);
	const bool links_on = s.template_data.links_enabled;
	if (has_links) {
		auto *link_btn =
			new QPushButton(sm_ovl_tr(links_on ? "DockGcLinksOnBtn" : "DockGcLinksOffBtn"), card);
		link_btn->setCheckable(true);
		link_btn->setChecked(links_on);
		link_btn->setFixedHeight(22);
		link_btn->setFocusPolicy(Qt::NoFocus);
		link_btn->setCursor(Qt::PointingHandCursor);
		link_btn->setToolTip(sm_ovl_tr(links_on ? "DockGcLinksOnTooltip" : "DockGcLinksOffTooltip"));
		link_btn->setStyleSheet(
			links_on ? QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; "
					   "border-radius: 4px; padding: 0px 6px; margin: 0px; min-width: 0px; min-height: 0px; font-size: 10px; font-weight: 700; }")
					   .arg(sm_qs(th.accent_bg), sm_qs(th.accent),
						sm_qs(th.is_dark ? th.text_on_accent : th.accent_text))
				 : QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; "
					   "border-radius: 4px; padding: 0px 6px; margin: 0px; min-width: 0px; min-height: 0px; font-size: 10px; font-weight: 600; }")
					   .arg(sm_qs(th.surface_pill), sm_qs(th.border), sm_qs(th.text_muted)));
		fit_text_button_width(link_btn, 10, links_on, 6, 6);
		QObject::connect(link_btn, &QPushButton::clicked,
				 [u = s.uuid, links_on]() { sm_overlay_set_links_enabled(u, !links_on); });
		hdr_sub->addWidget(link_btn);
	}

	auto *vis_btn = new QPushButton(sm_ovl_tr(is_live ? "DockGcHideAllBtn" : "OverlayDockShowBtn"), card);
	vis_btn->setFixedHeight(22);
	vis_btn->setFocusPolicy(Qt::NoFocus);
	vis_btn->setCursor(Qt::PointingHandCursor);
	vis_btn->setToolTip(sm_ovl_tr(is_live ? "DockOverlayHideBtn" : "DockOverlayShowBtn"));
	if (is_live) {
		vis_btn->setStyleSheet(
			QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; "
				"border-radius: 4px; padding: 0px 8px; margin: 0px; min-width: 0px; min-height: 0px; font-size: 10px; font-weight: 700; }"
				"QPushButton:hover { background-color: %4; color: #ffffff; }")
				.arg(sm_qs(th.danger_bg), sm_qs(th.danger_border), sm_qs(th.danger_text),
				     sm_qs(th.pgm)));
	} else {
		vis_btn->setStyleSheet(
			QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; "
				"border-radius: 4px; padding: 0px 8px; margin: 0px; min-width: 0px; min-height: 0px; font-size: 10px; font-weight: 600; }"
				"QPushButton:hover { background-color: %4; border-color: %5; color: %6; }")
				.arg(sm_qs(th.surface_pill), sm_qs(th.border), sm_qs(th.text_secondary),
				     sm_qs(th.surface_pill_hover), sm_qs(th.accent), sm_qs(th.text_primary)));
	}
	fit_text_button_width(vis_btn, 10, is_live, 8, 6);
	QObject::connect(vis_btn, &QPushButton::clicked, [s, is_live]() {
		if (is_live) {
			sm_overlay_clear(s.uuid);
			return;
		}
		if (!s.visible)
			sm_overlay_set_visible(s.uuid, true);
		if (!s.has_visible_slot) {
			for (const auto &sd : s.template_data.slot_list) {
				if (sd.entries.empty())
					continue;
				std::string eid = sd.active_entry_id;
				if (eid.empty())
					eid = sd.entries.front().id;
				sm_overlay_click_entry(s.uuid, sd.slot_key, eid, true, false);
				return;
			}
		}
	});
	hdr_sub->addWidget(vis_btn);
	col->addLayout(hdr_sub);

	if (is_collapsed)
		return card;

	// ---- Live Preview indicator banner ----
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
		configure_compact_text_btn(clr_prv_btn, th, 20, 10, 6, false);
		QObject::connect(clr_prv_btn, &QPushButton::clicked,
				 [u = s.uuid]() { sm_overlay_clear_preview(u); });
		prv_bar->addWidget(clr_prv_btn);
		col->addLayout(prv_bar);
	}

	// ---- Slots + Responsive Flow Chips + Quick "+" Add ----
	std::vector<std::string> ordered_keys;
	if (tpl_def) {
		for (const auto &sd : tpl_def->slot_list)
			ordered_keys.push_back(sd.key);
	}
	for (const auto &sd : s.template_data.slot_list) {
		if (std::find(ordered_keys.begin(), ordered_keys.end(), sd.slot_key) == ordered_keys.end())
			ordered_keys.push_back(sd.slot_key);
	}

	const QString chip_idle_style = make_compact_text_btn_style(th, 11, 8, false);
	const QString chip_live_style = make_compact_text_btn_style(th, 11, 8, true);

	bool any_entries = false;
	for (const std::string &skey : ordered_keys) {
		const sm_template_slot_data_t *sdata = nullptr;
		for (const auto &sd : s.template_data.slot_list) {
			if (sd.slot_key == skey) {
				sdata = &sd;
				break;
			}
		}

		const sm_template_slot_def_t *sdef = nullptr;
		if (tpl_def) {
			for (const auto &d : tpl_def->slot_list) {
				if (d.key == skey) {
					sdef = &d;
					break;
				}
			}
		}

		const bool has_entries = (sdata && !sdata->entries.empty());
		if (!has_entries && !sdef)
			continue;
		if (has_entries)
			any_entries = true;

		// Slot header row with "+" quick add button
		auto *slot_hdr = new QHBoxLayout();
		slot_hdr->setContentsMargins(0, 2, 0, 0);
		slot_hdr->setSpacing(4);
		auto *slbl = new QLabel(QString::fromUtf8((sdef && !sdef->label.empty() ? sdef->label : skey).c_str()),
					card);
		slbl->setStyleSheet(
			QString("border: none; background: transparent; color: %1; font-size: 10px; font-weight: 700;")
				.arg(sm_qs(th.text_muted)));
		slot_hdr->addWidget(slbl, 1);

		if (tpl_def) {
			auto *add_slot_btn = new QPushButton(card);
			add_slot_btn->setFixedSize(20, 20);
			add_slot_btn->setIcon(
				make_dock_icon(sm_dock_icon_t::Plus, QColor(sm_qs(th.text_secondary)), 11));
			add_slot_btn->setIconSize(QSize(11, 11));
			add_slot_btn->setToolTip(sm_ovl_tr("OverlayDockSlotAddEntryTooltip"));
			add_slot_btn->setFocusPolicy(Qt::NoFocus);
			add_slot_btn->setCursor(Qt::PointingHandCursor);
			add_slot_btn->setStyleSheet(make_compact_icon_btn_style(th));
			QObject::connect(add_slot_btn, &QPushButton::clicked,
					 [this, u = s.uuid, skey]() { add_entry_to_slot(u, skey); });
			slot_hdr->addWidget(add_slot_btn);
		}
		col->addLayout(slot_hdr);

		if (!has_entries)
			continue;

		auto *flow_holder = new QWidget(card);
		flow_holder->setStyleSheet("border: none; background: transparent;");
		auto *flow = new sm_flow_layout_t(flow_holder, 0, 4, 4);

		for (const auto &entry : sdata->entries) {
			const bool is_live_on =
				(s.visible && sdata->visible && sdata->active_entry_id == entry.id);
			const bool linked = sm_template_entry_has_links(s.template_data, skey, entry.id);
			const QString full_label = QString::fromUtf8(sm_template_format_entry_label(sdef, entry).c_str());
			QString chip_txt = full_label;
			if (chip_txt.size() > 26)
				chip_txt = chip_txt.left(25) + QString::fromUtf8("…");
			if (linked && links_on)
				chip_txt += QString::fromUtf8(" 🔗");

			auto *ebtn = new QPushButton(chip_txt, flow_holder);
			ebtn->setFixedHeight(26);
			ebtn->setFocusPolicy(Qt::NoFocus);
			ebtn->setCursor(Qt::PointingHandCursor);
			ebtn->setToolTip(full_label);
			ebtn->setStyleSheet(is_live_on ? chip_live_style : chip_idle_style);
			fit_text_button_width(ebtn, 11, is_live_on, 8, 8);
			ebtn->setMinimumWidth(std::min(ebtn->minimumWidth(), 220));
			ebtn->setContextMenuPolicy(Qt::CustomContextMenu);

			QObject::connect(ebtn, &QPushButton::clicked, [u = s.uuid, skey, eid = entry.id]() {
				sm_overlay_click_entry(u, skey, eid, true, true);
			});
			QObject::connect(ebtn, &QPushButton::customContextMenuRequested,
					 [this, u = s.uuid, skey, eid = entry.id, is_live_on, ebtn](const QPoint &pt) {
						 open_chip_menu(u, skey, eid, is_live_on, ebtn->mapToGlobal(pt));
					 });
			flow->addWidget(ebtn);
		}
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
				auto *w_flow = new sm_flow_layout_t(w_bar, 6, 8, 4);

				const QString sq_btn_style =
					QString("QPushButton { background-color: %1; border: 1px solid %2; color: %3; "
						"border-radius: 3px; padding: 0px; margin: 0px; min-width: 0px; min-height: 0px; font-size: 11px; font-weight: 700; }"
						"QPushButton:hover { border-color: %4; background-color: %5; }")
						.arg(sm_qs(th.surface_pill), sm_qs(th.border), sm_qs(th.text_primary),
						     sm_qs(th.accent), sm_qs(th.prv_soft_bg));

				const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
							       std::chrono::system_clock::now().time_since_epoch())
							       .count();

				for (const auto *sf : widget_fields) {
					if (sf->type == sm_template_field_type_t::Counter) {
						auto *grp = new QWidget(w_bar);
						grp->setStyleSheet("border: none; background: transparent;");
						auto *gl = new QHBoxLayout(grp);
						gl->setContentsMargins(0, 0, 0, 0);
						gl->setSpacing(4);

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
						const std::string raw_val =
							sm_template_entry_get_value(*active_entry, sf->key, "0");

						auto *clbl = new QLabel(QString::fromUtf8(lbl_str.c_str()), grp);
						clbl->setStyleSheet(
							QString("border: none; background: transparent; color: %1; font-size: 10px; font-weight: 700;")
								.arg(sm_qs(th.text_secondary)));
						gl->addWidget(clbl);

						auto *dec_btn = new QPushButton("-", grp);
						dec_btn->setFixedSize(22, 22);
						dec_btn->setFocusPolicy(Qt::NoFocus);
						dec_btn->setCursor(Qt::PointingHandCursor);
						dec_btn->setStyleSheet(sq_btn_style);
						QObject::connect(dec_btn, &QPushButton::clicked,
								 [u = s.uuid, skey, eid = active_entry->id,
								  fk = sf->key]() {
									 sm_overlay_adjust_counter(u, skey, eid, fk,
												   -1);
								 });
						gl->addWidget(dec_btn);

						auto *val_lbl = new QLabel(
							QString::fromUtf8(raw_val.empty() ? "0" : raw_val.c_str()),
							grp);
						val_lbl->setStyleSheet(
							QString("border: none; background: transparent; color: %1; font-size: 12px; font-weight: 800; "
								"font-family: \"Cascadia Mono\", \"Consolas\", monospace; min-width: 18px;")
								.arg(sm_qs(th.text_primary)));
						val_lbl->setAlignment(Qt::AlignCenter);
						gl->addWidget(val_lbl);

						auto *inc_btn = new QPushButton("+", grp);
						inc_btn->setFixedSize(22, 22);
						inc_btn->setFocusPolicy(Qt::NoFocus);
						inc_btn->setCursor(Qt::PointingHandCursor);
						inc_btn->setStyleSheet(sq_btn_style);
						QObject::connect(inc_btn, &QPushButton::clicked,
								 [u = s.uuid, skey, eid = active_entry->id,
								  fk = sf->key]() {
									 sm_overlay_adjust_counter(u, skey, eid, fk, 1);
								 });
						gl->addWidget(inc_btn);
						w_flow->addWidget(grp);
					} else if (sf->type == sm_template_field_type_t::Timer) {
						auto *grp = new QWidget(w_bar);
						grp->setStyleSheet("border: none; background: transparent;");
						auto *gl = new QHBoxLayout(grp);
						gl->setContentsMargins(0, 0, 0, 0);
						gl->setSpacing(4);

						const sm_timer_state_t st = sm_timer_state_parse(
							sm_template_entry_get_value(*active_entry, sf->key,
										    sf->default_value));
						const std::string disp =
							sm_timer_format_mmss(sm_timer_effective_seconds(st, now_ms));

						auto *tlbl = new QLabel(QString::fromUtf8(disp.c_str()), grp);
						tlbl->setStyleSheet(
							QString("border: none; border-radius: 3px; padding: 1px 6px; font-size: 11px; font-weight: 700; "
								"font-family: \"Cascadia Mono\", \"Consolas\", monospace; background-color: %1; color: %2;")
								.arg(st.running ? sm_qs(th.pgm)
										: sm_qs(th.surface_pill),
								     st.running ? QString("#ffffff")
										: sm_qs(th.text_primary)));
						gl->addWidget(tlbl);
						live_timers_.push_back({tlbl, st});

						auto *tog_btn =
							new QPushButton(QString::fromUtf8(st.running ? "⏸" : "▶"), grp);
						tog_btn->setFixedSize(22, 22);
						tog_btn->setFocusPolicy(Qt::NoFocus);
						tog_btn->setCursor(Qt::PointingHandCursor);
						tog_btn->setStyleSheet(sq_btn_style);
						QObject::connect(tog_btn, &QPushButton::clicked,
								 [u = s.uuid, skey, eid = active_entry->id,
								  fk = sf->key]() {
									 sm_overlay_control_timer(u, skey, eid, fk,
												  "toggle");
								 });
						gl->addWidget(tog_btn);

						auto *rst_btn = new QPushButton(QString::fromUtf8("↺"), grp);
						rst_btn->setFixedSize(22, 22);
						rst_btn->setFocusPolicy(Qt::NoFocus);
						rst_btn->setCursor(Qt::PointingHandCursor);
						rst_btn->setStyleSheet(sq_btn_style);
						QObject::connect(rst_btn, &QPushButton::clicked,
								 [u = s.uuid, skey, eid = active_entry->id,
								  fk = sf->key]() {
									 sm_overlay_control_timer(u, skey, eid, fk,
												  "reset", 0);
								 });
						gl->addWidget(rst_btn);
						w_flow->addWidget(grp);
					}
				}
				col->addWidget(w_bar);
			}
		}
	}

	if (!any_entries) {
		auto *hint = new QLabel(sm_ovl_tr("OverlayDockNoEntriesHint"), card);
		hint->setWordWrap(true);
		hint->setStyleSheet(
			QString("border: none; background: transparent; color: %1; font-size: 10px; font-style: italic;")
				.arg(sm_qs(th.text_muted)));
		col->addWidget(hint);
	}

	return card;
}

void sm_overlay_dock_widget_t::open_card_menu(const sm_overlay_source_snapshot_t &s,
					      const std::vector<std::string> &visible_ordered_uuids,
					      bool is_pinned, const QPoint &global_pos)
{
	++modal_depth_;
	QMenu menu(this);

	QAction *edit_act = menu.addAction(sm_ovl_tr("OverlayDockEditBtn"));
	QAction *ren_act = menu.addAction(sm_ovl_tr("OverlayDockMenuRename"));
	menu.addSeparator();
	QAction *pin_act = menu.addAction(sm_ovl_tr(is_pinned ? "OverlayDockMenuUnpin" : "OverlayDockMenuPin"));
	QAction *up_act = menu.addAction(sm_ovl_tr("OverlayDockMenuMoveUp"));
	QAction *down_act = menu.addAction(sm_ovl_tr("OverlayDockMenuMoveDown"));
	menu.addSeparator();
	QAction *reload_act = menu.addAction(sm_ovl_tr("OverlayDockMenuReload"));
	QAction *studio_act = menu.addAction(sm_ovl_tr("OverlayDockMenuOpenStudio"));
	menu.addSeparator();
	QAction *remove_act = menu.addAction(
		sm_ovl_tr(s.is_global ? "OverlayDockMenuDeleteGlobal" : "OverlayDockMenuRemoveScene"));

	QAction *chosen = menu.exec(global_pos);

	bool need_rebuild = false;
	if (chosen == edit_act) {
		if (sm_open_overlay_source_editor_dialog(s.uuid, this))
			need_rebuild = true;
	} else if (chosen == ren_act) {
		bool ok = false;
		const QString next = QInputDialog::getText(
			this, sm_ovl_tr("OverlayDockRenameTitle"), sm_ovl_tr("OverlayDockRenamePrompt"),
			QLineEdit::Normal, QString::fromUtf8(s.source_name.c_str()), &ok);
		if (ok && !next.trimmed().isEmpty()) {
			if (sm_overlay_rename_source(s.uuid, next.trimmed().toUtf8().constData()))
				need_rebuild = true;
		}
	} else if (chosen == pin_act) {
		sm_global_config_t cfg = sm_global_config_get();
		sm_overlay_dock_toggle_uuid(&cfg.overlay_dock_pinned, s.uuid);
		sm_global_config_set(cfg);
		sm_global_config_save_default();
		sm_overlay_sync_global_z_order();
		need_rebuild = true;
	} else if (chosen == up_act || chosen == down_act) {
		sm_global_config_t cfg = sm_global_config_get();
		if (sm_overlay_dock_move_order(&cfg.overlay_dock_order, visible_ordered_uuids, cfg.overlay_dock_pinned,
					       s.uuid, (chosen == up_act) ? -1 : 1)) {
			sm_global_config_set(cfg);
			sm_global_config_save_default();
			sm_overlay_sync_global_z_order();
			need_rebuild = true;
		}
	} else if (chosen == reload_act) {
		sm_overlay_reload(s.uuid);
	} else if (chosen == studio_act) {
		sm_open_template_studio(this, s.template_id, s.template_id.empty());
	} else if (chosen == remove_act) {
		QMessageBox box(this);
		box.setIcon(QMessageBox::NoIcon);
		box.setWindowTitle(
			sm_ovl_tr(s.is_global ? "OverlayDockMenuDeleteGlobal" : "OverlayDockMenuRemoveScene"));
		box.setText(sm_ovl_tr(s.is_global ? "OverlayDockDeleteGlobalConfirm" : "OverlayDockRemoveConfirm")
				    .arg(QString::fromUtf8(s.source_name.c_str())));
		box.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
		box.setDefaultButton(QMessageBox::No);
		if (box.exec() == QMessageBox::Yes) {
			const bool deleted = s.is_global ? sm_overlay_delete_global(s.uuid)
							 : sm_overlay_remove_from_editable_scene(s.uuid);
			if (deleted)
				need_rebuild = true;
		}
	}

	--modal_depth_;
	if (need_rebuild) {
		last_render_sig_.clear();
		rebuild_cards();
	}
}

void sm_overlay_dock_widget_t::add_entry_to_slot(const std::string &uuid, const std::string &slot_key)
{
	const sm_overlay_source_snapshot_t snap = sm_overlay_get_snapshot(uuid);
	if (!snap.found)
		return;
	const auto templates = sm_get_all_overlay_templates();
	const auto *tpl_def = sm_template_find_by_id(templates, snap.template_id);
	if (!tpl_def)
		return;

	++modal_depth_;
	sm_template_entry_t out_entry;
	std::vector<std::pair<std::string, std::string>> sel_links;
	const bool accepted = sm_open_template_entry_editor_dialog(*tpl_def, slot_key, sm_template_entry_t{},
								   snap.template_data, &out_entry, &sel_links, this);
	--modal_depth_;
	if (!accepted)
		return;

	sm_template_data_t next_data = snap.template_data;
	sm_template_slot_data_t *target_slot = nullptr;
	for (auto &sd : next_data.slot_list) {
		if (sd.slot_key == slot_key) {
			target_slot = &sd;
			break;
		}
	}
	if (!target_slot) {
		sm_template_slot_data_t created;
		created.slot_key = slot_key;
		next_data.slot_list.push_back(std::move(created));
		target_slot = &next_data.slot_list.back();
	}
	target_slot->entries.push_back(out_entry);
	if (sm_global_config_get().overlay_auto_link_on_create && tpl_def->slot_list.size() >= 2)
		sm_template_auto_link_new_entry(&next_data, slot_key, out_entry.id);
	sync_reverse_links_after_entry_edit(&next_data, slot_key, out_entry.id, sel_links);

	sm_overlay_update_config(uuid, snap.template_id, snap.audio_enabled, next_data);
	last_render_sig_.clear();
	rebuild_cards();
}

void sm_overlay_dock_widget_t::open_chip_menu(const std::string &uuid, const std::string &slot_key,
					      const std::string &entry_id, bool is_live_on, const QPoint &global_pos)
{
	++modal_depth_;
	QMenu menu(this);
	QAction *toggle_act = menu.addAction(sm_ovl_tr(is_live_on ? "OverlayDockChipHide" : "OverlayDockChipShow"));
	menu.addSeparator();
	QAction *edit_act = menu.addAction(sm_ovl_tr("OverlayDockChipEdit"));
	QAction *dup_act = menu.addAction(sm_ovl_tr("OverlayDockChipDuplicate"));
	QAction *del_act = menu.addAction(sm_ovl_tr("OverlayDockChipDelete"));

	QAction *chosen = menu.exec(global_pos);

	bool need_rebuild = false;
	if (chosen == toggle_act) {
		sm_overlay_click_entry(uuid, slot_key, entry_id, true, true);
		need_rebuild = true;
	} else if (chosen == edit_act || chosen == dup_act || chosen == del_act) {
		const sm_overlay_source_snapshot_t snap = sm_overlay_get_snapshot(uuid);
		if (snap.found) {
			const auto templates = sm_get_all_overlay_templates();
			const auto *tpl_def = sm_template_find_by_id(templates, snap.template_id);
			sm_template_data_t next_data = snap.template_data;

			sm_template_slot_data_t *target_slot = nullptr;
			for (auto &sd : next_data.slot_list) {
				if (sd.slot_key == slot_key) {
					target_slot = &sd;
					break;
				}
			}
			if (target_slot) {
				for (size_t i = 0; i < target_slot->entries.size(); ++i) {
					if (target_slot->entries[i].id != entry_id)
						continue;
					if (chosen == edit_act && tpl_def) {
						sm_template_entry_t edited;
						std::vector<std::pair<std::string, std::string>> sel_links;
						if (sm_open_template_entry_editor_dialog(
							    *tpl_def, slot_key, target_slot->entries[i], next_data,
							    &edited, &sel_links, this)) {
							target_slot->entries[i] = edited;
							sync_reverse_links_after_entry_edit(&next_data, slot_key,
											    edited.id, sel_links);
							sm_overlay_update_config(uuid, snap.template_id,
										 snap.audio_enabled, next_data);
							need_rebuild = true;
						}
					} else if (chosen == dup_act) {
						sm_template_entry_t copy = target_slot->entries[i];
						copy.id = sm_generate_uuid();
						copy.links.clear();
						target_slot->entries.insert(
							target_slot->entries.begin() + static_cast<ptrdiff_t>(i + 1),
							std::move(copy));
						sm_overlay_update_config(uuid, snap.template_id, snap.audio_enabled,
									 next_data);
						need_rebuild = true;
					} else if (chosen == del_act) {
						target_slot->entries.erase(target_slot->entries.begin() +
									   static_cast<ptrdiff_t>(i));
						sm_template_cleanup_dangling_links(&next_data);
						sm_overlay_update_config(uuid, snap.template_id, snap.audio_enabled,
									 next_data);
						need_rebuild = true;
					}
					break;
				}
			}
		}
	}

	--modal_depth_;
	if (need_rebuild) {
		last_render_sig_.clear();
		rebuild_cards();
	}
}

} // namespace sm

#endif
