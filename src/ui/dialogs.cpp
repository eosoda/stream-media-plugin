/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "ui/dialogs.h"

#if defined(SM_HAS_OBS) && defined(SM_HAS_FRONTEND) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

#include "automation/stream-automation.h"
#include "audio/audio-loudness.h"
#include "dragdrop/drop-handler.h"
#include "media/media-probe-cache.h"
#include "ui/overlay-template-dialogs.h"
#include "ui/theme.h"

#if defined(SM_ENABLE_CUE_PREVIEW)
#include "preview/cue-preview-widget.h"
#endif

#include <obs-module.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include <QAbstractButton>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSpinBox>
#include <QStringList>
#include <QTabWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace sm {

namespace {

QString format_stream_provider_label(const std::string &provider)
{
	if (provider == "aitum-multistream")
		return QString::fromUtf8(obs_module_text("StopStreamProviderAitum"));
	if (provider == "aitum-vertical")
		return QString::fromUtf8(obs_module_text("StopStreamProviderVertical"));
	if (provider == "obs")
		return QString::fromUtf8(obs_module_text("StopStreamObsMainName"));
	return QString::fromUtf8(obs_module_text("StopStreamProviderMulti"));
}

QString format_live_streams_summary()
{
	const auto outputs = sm_automation_list_stream_outputs(false);
	QStringList live;
	for (const auto &o : outputs) {
		if (!o.is_active && !o.is_reconnecting)
			continue;
		const QString d = QString::fromUtf8(o.display_name.c_str());
		if (o.is_obs_main)
			live.append(d);
		else
			live.append(QString("%1 (%2)").arg(d, format_stream_provider_label(o.provider)));
	}
	if (live.isEmpty())
		return QString::fromUtf8(obs_module_text("GlobalSettingsStopStreamNoneLive"));
	return QString::fromUtf8(obs_module_text("GlobalSettingsStopStreamLiveFmt")).arg(live.join(", "));
}

bool keys_match_ci(const std::string &a, const std::string &b)
{
	return QString::fromUtf8(a.c_str()).trimmed().compare(QString::fromUtf8(b.c_str()).trimmed(),
							      Qt::CaseInsensitive) == 0;
}

} // namespace

class sm_stop_stream_target_picker_t : public QWidget {
public:
	explicit sm_stop_stream_target_picker_t(bool allow_inherit, QWidget *parent = nullptr)
		: QWidget(parent), allow_inherit_(allow_inherit)
	{
		const sm_theme_tokens_t th = sm_theme_from_widget(this);
		auto *root = new QVBoxLayout(this);
		root->setContentsMargins(0, 0, 0, 0);
		root->setSpacing(6);

		scope_combo_ = new QComboBox(this);
		if (allow_inherit_) {
			scope_combo_->addItem(
				QString::fromUtf8(obs_module_text("StopStreamScopeInheritShort")),
				static_cast<int>(sm_stop_stream_scope_t::SM_STOP_STREAM_INHERIT_GLOBAL));
		}
		scope_combo_->addItem(QString::fromUtf8(obs_module_text("StopStreamScopeAllActive")),
				      static_cast<int>(sm_stop_stream_scope_t::SM_STOP_STREAM_ALL_ACTIVE));
		scope_combo_->addItem(QString::fromUtf8(obs_module_text("StopStreamScopeObsMainOnly")),
				      static_cast<int>(sm_stop_stream_scope_t::SM_STOP_STREAM_OBS_MAIN_ONLY));
		scope_combo_->addItem(QString::fromUtf8(obs_module_text("StopStreamScopeMultistreamOnly")),
				      static_cast<int>(sm_stop_stream_scope_t::SM_STOP_STREAM_MULTISTREAM_ONLY));
		scope_combo_->addItem(QString::fromUtf8(obs_module_text("StopStreamScopeSpecific")),
				      static_cast<int>(sm_stop_stream_scope_t::SM_STOP_STREAM_SPECIFIC_TARGETS));
		refresh_inherit_label();
		root->addWidget(scope_combo_);

		specific_panel_ = new QWidget(this);
		auto *sp_v = new QVBoxLayout(specific_panel_);
		sp_v->setContentsMargins(0, 2, 0, 0);
		sp_v->setSpacing(5);

		auto *sp_hint =
			new QLabel(QString::fromUtf8(obs_module_text("StopStreamSpecificHint")), specific_panel_);
		sp_hint->setWordWrap(true);
		sp_hint->setStyleSheet(QString("color: %1; font-size: 11px;").arg(sm_qs(th.text_muted)));
		sp_v->addWidget(sp_hint);

		outputs_list_ = new QListWidget(specific_panel_);
		outputs_list_->setMinimumHeight(92);
		outputs_list_->setMaximumHeight(132);
		outputs_list_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		outputs_list_->setWordWrap(true);
		outputs_list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		sp_v->addWidget(outputs_list_);

		auto *add_row = new QHBoxLayout();
		add_row->setContentsMargins(0, 0, 0, 0);
		add_row->setSpacing(6);
		custom_edit_ = new QLineEdit(specific_panel_);
		custom_edit_->setPlaceholderText(QString::fromUtf8(obs_module_text("StopStreamCustomPlaceholder")));
		auto *add_btn = new QPushButton(QString::fromUtf8(obs_module_text("StopStreamAddCustomBtn")),
						specific_panel_);
		configure_compact_text_btn(add_btn, th, 24, 11, 10, false);
		auto *refresh_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("StopStreamRefreshBtn")), specific_panel_);
		configure_compact_text_btn(refresh_btn, th, 24, 11, 10, false);
		add_row->addWidget(custom_edit_, 1);
		add_row->addWidget(add_btn);
		add_row->addWidget(refresh_btn);
		sp_v->addLayout(add_row);
		root->addWidget(specific_panel_);

		QObject::connect(add_btn, &QPushButton::clicked, [this]() { add_custom_target(); });
		QObject::connect(custom_edit_, &QLineEdit::returnPressed, [this]() { add_custom_target(); });
		QObject::connect(refresh_btn, &QPushButton::clicked,
				 [this]() { refresh_outputs(collect_checked_keys()); });
		QObject::connect(scope_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int) {
			sync_specific_visibility();
		});

		refresh_outputs({});
		sync_specific_visibility();
	}

	void refresh_inherit_label()
	{
		if (!allow_inherit_ || !scope_combo_)
			return;
		const int idx =
			scope_combo_->findData(static_cast<int>(sm_stop_stream_scope_t::SM_STOP_STREAM_INHERIT_GLOBAL));
		if (idx < 0)
			return;
		const auto def = sm_global_config_get().stop_stream_default_target;
		const char *sub_key = "StopStreamScopeAllActive";
		switch (def.scope) {
		case sm_stop_stream_scope_t::SM_STOP_STREAM_OBS_MAIN_ONLY:
			sub_key = "StopStreamScopeObsMainOnly";
			break;
		case sm_stop_stream_scope_t::SM_STOP_STREAM_MULTISTREAM_ONLY:
			sub_key = "StopStreamScopeMultistreamOnly";
			break;
		case sm_stop_stream_scope_t::SM_STOP_STREAM_SPECIFIC_TARGETS:
			sub_key = "StopStreamScopeSpecific";
			break;
		case sm_stop_stream_scope_t::SM_STOP_STREAM_ALL_ACTIVE:
		case sm_stop_stream_scope_t::SM_STOP_STREAM_INHERIT_GLOBAL:
		default:
			sub_key = "StopStreamScopeAllActive";
			break;
		}
		scope_combo_->setItemText(idx, QString::fromUtf8(obs_module_text("StopStreamScopeInherit"))
						       .arg(QString::fromUtf8(obs_module_text(sub_key))));
	}

	void set_target(const sm_stop_stream_target_t &target)
	{
		refresh_inherit_label();
		sm_stop_stream_scope_t sc = target.scope;
		if (!allow_inherit_ && sc == sm_stop_stream_scope_t::SM_STOP_STREAM_INHERIT_GLOBAL)
			sc = sm_stop_stream_scope_t::SM_STOP_STREAM_ALL_ACTIVE;
		const int idx = scope_combo_->findData(static_cast<int>(sc));
		if (idx >= 0) {
			const QSignalBlocker blk(scope_combo_);
			scope_combo_->setCurrentIndex(idx);
		}
		refresh_outputs(target.targets);
		sync_specific_visibility();
	}

	sm_stop_stream_target_t collect_target() const
	{
		sm_stop_stream_target_t out;
		out.scope = sm_stop_stream_scope_from_int(scope_combo_->currentData().toInt());
		if (!allow_inherit_ && out.scope == sm_stop_stream_scope_t::SM_STOP_STREAM_INHERIT_GLOBAL)
			out.scope = sm_stop_stream_scope_t::SM_STOP_STREAM_ALL_ACTIVE;
		out.targets = collect_checked_keys();
		return out;
	}

	void refresh_outputs(const std::vector<std::string> &selected_keys)
	{
		if (!outputs_list_)
			return;
		outputs_list_->clear();
		const auto live_and_saved = sm_automation_list_stream_outputs(true);
		auto is_selected = [&](const std::string &raw, const std::string &disp) {
			for (const auto &k : selected_keys) {
				if (keys_match_ci(k, raw) || keys_match_ci(k, disp))
					return true;
			}
			return false;
		};

		for (const auto &o : live_and_saved) {
			const std::string store_key = o.is_obs_main ? std::string(SM_STREAM_TARGET_OBS_MAIN)
								    : o.display_name;
			const QString state_txt =
				o.is_reconnecting
					? QString::fromUtf8(obs_module_text("StopStreamStateReconnecting"))
					: (o.is_active ? QString::fromUtf8(obs_module_text("StopStreamStateOnAir"))
						       : QString::fromUtf8(obs_module_text("StopStreamStateOffline")));
			const QString label =
				o.is_obs_main
					? QString("%1  [%2]")
						  .arg(QString::fromUtf8(o.display_name.c_str()), state_txt)
					: QString("%1  (%2)  [%3]")
						  .arg(QString::fromUtf8(o.display_name.c_str()),
						       format_stream_provider_label(o.provider), state_txt);
			auto *it = new QListWidgetItem(label, outputs_list_);
			it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
			it->setCheckState(is_selected(o.raw_name, o.display_name) ? Qt::Checked : Qt::Unchecked);
			it->setData(Qt::UserRole, QString::fromUtf8(store_key.c_str()));
			it->setData(Qt::UserRole + 1, QString::fromUtf8(o.raw_name.c_str()));
		}

		// Preserve any saved custom names that are currently offline/not discovered
		for (const auto &k : selected_keys) {
			const QString qk = QString::fromUtf8(k.c_str()).trimmed();
			if (qk.isEmpty())
				continue;
			bool exists = false;
			for (const auto &o : live_and_saved) {
				if (keys_match_ci(k, o.raw_name) || keys_match_ci(k, o.display_name)) {
					exists = true;
					break;
				}
			}
			if (exists)
				continue;
			auto *it = new QListWidgetItem(
				QString("%1  [%2]").arg(qk, QString::fromUtf8(obs_module_text("StopStreamStateOffline"))),
				outputs_list_);
			it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
			it->setCheckState(Qt::Checked);
			it->setData(Qt::UserRole, qk);
		}
	}

private:
	void sync_specific_visibility()
	{
		if (!specific_panel_ || !scope_combo_)
			return;
		const bool is_spec = (sm_stop_stream_scope_from_int(scope_combo_->currentData().toInt()) ==
				      sm_stop_stream_scope_t::SM_STOP_STREAM_SPECIFIC_TARGETS);
		if (is_spec && !specific_panel_->isVisible())
			refresh_outputs(collect_checked_keys());
		specific_panel_->setVisible(is_spec);
	}

	std::vector<std::string> collect_checked_keys() const
	{
		std::vector<std::string> out;
		if (!outputs_list_)
			return out;
		for (int i = 0; i < outputs_list_->count(); ++i) {
			const QListWidgetItem *it = outputs_list_->item(i);
			if (!it || it->checkState() != Qt::Checked)
				continue;
			const std::string k = it->data(Qt::UserRole).toString().trimmed().toUtf8().constData();
			if (!k.empty())
				out.push_back(k);
		}
		return out;
	}

	void add_custom_target()
	{
		if (!custom_edit_ || !outputs_list_)
			return;
		const QString name = custom_edit_->text().trimmed();
		if (name.isEmpty())
			return;
		for (int i = 0; i < outputs_list_->count(); ++i) {
			QListWidgetItem *it = outputs_list_->item(i);
			if (!it)
				continue;
			const QString k = it->data(Qt::UserRole).toString().trimmed();
			const QString r = it->data(Qt::UserRole + 1).toString().trimmed();
			if (k.compare(name, Qt::CaseInsensitive) == 0 || r.compare(name, Qt::CaseInsensitive) == 0) {
				it->setCheckState(Qt::Checked);
				outputs_list_->setCurrentItem(it);
				custom_edit_->clear();
				return;
			}
		}
		auto *it = new QListWidgetItem(name, outputs_list_);
		it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
		it->setCheckState(Qt::Checked);
		it->setData(Qt::UserRole, name);
		outputs_list_->setCurrentItem(it);
		custom_edit_->clear();
	}

	bool allow_inherit_ = false;
	QComboBox *scope_combo_ = nullptr;
	QWidget *specific_panel_ = nullptr;
	QListWidget *outputs_list_ = nullptr;
	QLineEdit *custom_edit_ = nullptr;
};

// ============================================================================
// sm_playlist_item_dialog_t
// ============================================================================

sm_playlist_item_dialog_t::sm_playlist_item_dialog_t(const sm_playlist_item_t &item, QWidget *parent, bool has_prev,
						     bool has_next, sm_item_nav_cb_t on_navigate, int initial_tab,
						     const sm_browser_settings_t &source_browser)
	: QDialog(parent), item_(item), source_browser_(source_browser), on_navigate_(std::move(on_navigate))
{
	overlay_registry_ = sm_get_all_overlay_templates();
	setWindowTitle(QString::fromUtf8(obs_module_text("ItemModalTitle")));
	setMinimumWidth(680);

	const sm_theme_tokens_t th = sm_theme_from_widget(this);

	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(12, 12, 12, 12);
	root->setSpacing(10);

	// ---- Persistent Identity Header (always visible across all 3 tabs) ----
	auto *identity_card = new QFrame(this);
	identity_card->setFrameShape(QFrame::StyledPanel);
	identity_card->setStyleSheet(QString("QFrame { border: 1px solid %1; border-radius: 6px; "
					     "background-color: %2; }")
					     .arg(sm_qs(th.border), sm_qs(th.surface_card)));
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
		QString("border: 1px solid %1; border-radius: 4px; background-color: %2;")
			.arg(sm_qs(th.border_subtle), sm_qs(th.thumb_bg)));
	thumb_col->addWidget(header_thumb_label_);

	file_status_label_ = new QLabel(identity_card);
	file_status_label_->setAlignment(Qt::AlignCenter);
	file_status_label_->setStyleSheet("border: none; background: transparent; font-size: 10px; font-weight: 700;");
	thumb_col->addWidget(file_status_label_);

	file_meta_label_ = new QLabel(identity_card);
	file_meta_label_->setAlignment(Qt::AlignCenter);
	file_meta_label_->setStyleSheet(
		QString("border: none; background: transparent; font-size: 10px; color: %1; "
			"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
			.arg(sm_qs(th.text_muted)));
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
	title_row->addLayout(create_color_pills_row(identity_card, color_group_, item_.color_tag, th, 24));
	id_fields->addLayout(title_row);

	auto *file_row = new QHBoxLayout();
	file_row->setSpacing(4);
	file_edit_ = new QLineEdit(QString::fromUtf8(item_.file_path.c_str()), identity_card);
	auto *file_browse = new QPushButton(QString::fromUtf8(obs_module_text("ItemBrowseBtn")), identity_card);
	configure_compact_text_btn(file_browse, th, 24, 11, 10, false);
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
	configure_compact_text_btn(open_folder_btn_, th, 24, 11, 8, false);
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

	const QString seg_style = make_dialog_seg_btn_style(th);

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
		b->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Fixed);
		b->setStyleSheet(seg_style);
		fit_text_button_width(b, 11, true, 8, 6);
		scale_group_->addButton(b, static_cast<int>(opt.mode));
		if (opt.mode == item_.scale_mode)
			b->setChecked(true);
		scale_row->addWidget(b);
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
		fit_text_button_width(b, 11, true, 8, 6);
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
	preset_lbl->setStyleSheet(QString("color: %1; font-size: 11px;").arg(sm_qs(th.text_muted)));
	fade_presets->addWidget(preset_lbl);
	for (int ms : {0, 300, 500, 1000}) {
		auto *pb = new QPushButton(ms == 0 ? "0 ms" : QString("%1 ms").arg(ms), trans_group);
		configure_compact_text_btn(pb, th, 22, 11, 8, false);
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
		configure_compact_text_btn(sb, th, 22, 11, 8, false);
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
	auto *man_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemStillManualBtn")), still_row_widget_);
	configure_compact_text_btn(man_btn, th, 22, 11, 8, false);
	QObject::connect(man_btn, &QPushButton::clicked, [this]() { still_dur_spin_->setValue(0.0); });
	still_presets->addWidget(man_btn);
	for (int sec : {5, 10, 15, 30}) {
		auto *pb = new QPushButton(QString("%1 s").arg(sec), still_row_widget_);
		configure_compact_text_btn(pb, th, 22, 11, 8, false);
		QObject::connect(pb, &QPushButton::clicked,
				 [this, sec]() { still_dur_spin_->setValue(static_cast<double>(sec)); });
		still_presets->addWidget(pb);
	}
	still_presets->addStretch(1);
	still_col->addLayout(still_presets);
	still_row_label_ = new QLabel(QString::fromUtf8(obs_module_text("ItemStillDurationLabel")), trans_group);
	vform->addRow(still_row_label_, still_row_widget_);

	video_layout->addWidget(trans_group);

	audio_group_ = new QGroupBox(QString::fromUtf8(obs_module_text("ItemAudioGroupTitle")), tab_video);
	auto *aform = new QFormLayout(audio_group_);
	aform->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
	aform->setSpacing(6);

	auto *gain_row = new QHBoxLayout();
	gain_row->setSpacing(6);
	audio_gain_spin_ = new QDoubleSpinBox(audio_group_);
	audio_gain_spin_->setRange(-24.0, 12.0);
	audio_gain_spin_->setDecimals(1);
	audio_gain_spin_->setSingleStep(0.5);
	audio_gain_spin_->setSuffix(" dB");
	audio_gain_spin_->setValue(sm_clamp_gain_db(item_.audio_gain_db));
	gain_row->addWidget(audio_gain_spin_, 1);
	auto *gain_zero_btn = new QPushButton("0 dB", audio_group_);
	configure_compact_text_btn(gain_zero_btn, th, 24, 11, 8, false);
	QObject::connect(gain_zero_btn, &QPushButton::clicked, [this]() { audio_gain_spin_->setValue(0.0); });
	gain_row->addWidget(gain_zero_btn);
	aform->addRow(QString::fromUtf8(obs_module_text("ItemAudioGainLabel")), gain_row);

	auto *norm_col = new QVBoxLayout();
	norm_col->setSpacing(3);
	audio_norm_combo_ = new QComboBox(audio_group_);
	audio_norm_combo_->addItem(QString::fromUtf8(obs_module_text("ItemAudioNormInherit")),
				   static_cast<int>(sm_audio_norm_mode_t::SM_AUDIO_NORM_INHERIT));
	audio_norm_combo_->addItem(QString::fromUtf8(obs_module_text("ItemAudioNormForceOn")),
				   static_cast<int>(sm_audio_norm_mode_t::SM_AUDIO_NORM_FORCE_ON));
	audio_norm_combo_->addItem(QString::fromUtf8(obs_module_text("ItemAudioNormForceOff")),
				   static_cast<int>(sm_audio_norm_mode_t::SM_AUDIO_NORM_FORCE_OFF));
	if (const int nidx = audio_norm_combo_->findData(static_cast<int>(item_.audio_norm_mode)); nidx >= 0)
		audio_norm_combo_->setCurrentIndex(nidx);
	norm_col->addWidget(audio_norm_combo_);
	audio_lufs_status_lbl_ = new QLabel(audio_group_);
	audio_lufs_status_lbl_->setWordWrap(true);
	audio_lufs_status_lbl_->setStyleSheet(
		QString("color: %1; font-size: 10px; font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
			.arg(sm_qs(th.text_muted)));
	norm_col->addWidget(audio_lufs_status_lbl_);
	aform->addRow(QString::fromUtf8(obs_module_text("ItemAudioNormLabel")), norm_col);
	QObject::connect(audio_norm_combo_, &QComboBox::currentIndexChanged,
			 [this](int) { update_audio_lufs_label(); });

	auto *fade_out_col = new QVBoxLayout();
	fade_out_col->setSpacing(4);
	audio_fade_out_spin_ = new QSpinBox(audio_group_);
	audio_fade_out_spin_->setRange(-1, 2000);
	audio_fade_out_spin_->setSingleStep(50);
	audio_fade_out_spin_->setSuffix(" ms");
	audio_fade_out_spin_->setSpecialValueText(QString::fromUtf8(obs_module_text("ItemAudioFadeOutInherit")));
	audio_fade_out_spin_->setValue((item_.audio_fade_out_ms < 0) ? -1
								     : sm_clamp_fade_out_ms(item_.audio_fade_out_ms));
	fade_out_col->addWidget(audio_fade_out_spin_);
	auto *fo_presets = new QHBoxLayout();
	fo_presets->setSpacing(4);
	auto *fo_inh_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemAudioFadeOutInheritBtn")), audio_group_);
	configure_compact_text_btn(fo_inh_btn, th, 22, 11, 8, false);
	QObject::connect(fo_inh_btn, &QPushButton::clicked, [this]() { audio_fade_out_spin_->setValue(-1); });
	fo_presets->addWidget(fo_inh_btn);
	for (int ms : {0, 250, 500}) {
		auto *pb = new QPushButton(QString("%1 ms").arg(ms), audio_group_);
		configure_compact_text_btn(pb, th, 22, 11, 8, false);
		QObject::connect(pb, &QPushButton::clicked, [this, ms]() { audio_fade_out_spin_->setValue(ms); });
		fo_presets->addWidget(pb);
	}
	fo_presets->addStretch(1);
	fade_out_col->addLayout(fo_presets);
	aform->addRow(QString::fromUtf8(obs_module_text("ItemAudioFadeOutLabel")), fade_out_col);

	video_layout->addWidget(audio_group_);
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
	configure_compact_text_btn(clear_trim_btn, th, 24, 11, 8, false);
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
	effective_dur_label_->setStyleSheet(QString("color: %1; font-size: 11px; "
						    "font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
						    .arg(sm_qs(th.text_muted)));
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

	cue_overlay_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("ItemCueShowOverlayCheck")), cue_group);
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
	end_group->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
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

	auto *stop_target_lbl = new QLabel(QString::fromUtf8(obs_module_text("StopStreamTargetLabel")), end_group);
	stop_stream_picker_ = new sm_stop_stream_target_picker_t(true, end_group);
	stop_stream_picker_->set_target(item_.stop_stream_target);
	end_form->addRow(stop_target_lbl, stop_stream_picker_);

	auto sync_item_stop_picker = [this, stop_target_lbl]() {
		const bool en = stop_stream_check_ && stop_stream_check_->isChecked();
		stop_target_lbl->setVisible(en);
		if (stop_stream_picker_)
			stop_stream_picker_->setVisible(en);
	};
	sync_item_stop_picker();
	QObject::connect(stop_stream_check_, &QCheckBox::toggled, [sync_item_stop_picker](bool) {
		sync_item_stop_picker();
	});

	auto *prio_hint = new QLabel(QString::fromUtf8(obs_module_text("ItemEndPriorityHint")), end_group);
	prio_hint->setWordWrap(true);
	prio_hint->setStyleSheet(QString("color: %1; font-size: 11px;").arg(sm_qs(th.text_muted)));
	end_form->addRow(prio_hint);
	auto_layout->addWidget(end_group);
	auto_layout->addStretch(1);
	tabs_->addTab(tab_auto, QString::fromUtf8(obs_module_text("ItemTabAutomation")));

	// Tab 4: Overlay & GC (Redesigned in v1.4.7: Data on top, CTA if empty, Advanced settings below)
	auto *tab_ov_scroll = new QScrollArea(tabs_);
	tab_ov_scroll->setWidgetResizable(true);
	tab_ov_scroll->setFrameShape(QFrame::NoFrame);
	auto *tab_ov = new QWidget(tab_ov_scroll);
	auto *ov_tab_layout = new QVBoxLayout(tab_ov);
	ov_tab_layout->setSpacing(10);

	// 1. Template Selection Top Bar (Always at top)
	ov_tpl_picker_row_widget_ = new QWidget(tab_ov);
	auto *tpl_pick_row = new QHBoxLayout(ov_tpl_picker_row_widget_);
	tpl_pick_row->setContentsMargins(0, 0, 0, 0);
	tpl_pick_row->setSpacing(6);
	auto *tpl_lbl = new QLabel(QString::fromUtf8(obs_module_text("OverlayTemplateSelectLabel")), ov_tpl_picker_row_widget_);
	tpl_lbl->setStyleSheet("font-weight: 600; font-size: 11px;");
	ov_tpl_combo_ = new QComboBox(ov_tpl_picker_row_widget_);
	auto *mgr_btn = new QPushButton(QString::fromUtf8(obs_module_text("OverlayManageTemplatesBtn")),
					ov_tpl_picker_row_widget_);
	configure_compact_text_btn(mgr_btn, th, 24, 11, 10, false);
	QObject::connect(mgr_btn, &QPushButton::clicked, [this]() {
		sm_overlay_templates_dialog_t dlg(this);
		dlg.exec();
		const std::string keep =
			dlg.selected_template_id().empty()
				? ov_tpl_combo_->currentData().toString().toUtf8().toStdString()
				: dlg.selected_template_id();
		refresh_overlay_template_combo(keep);
		sync_overlay_mode_ui();
	});
	auto *prev_tpl_btn = new QPushButton(QString::fromUtf8(obs_module_text("OverlayTemplatesPreviewBtn")),
					     ov_tpl_picker_row_widget_);
	configure_compact_text_btn(prev_tpl_btn, th, 24, 11, 10, false);
	QObject::connect(prev_tpl_btn, &QPushButton::clicked, [this]() {
		const std::string tid = ov_tpl_combo_->currentData().toString().toUtf8().toStdString();
		if (const auto *def = sm_template_find_by_id(overlay_registry_, tid); def && !def->html_path.empty())
			QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromUtf8(def->html_path.c_str())));
	});
	tpl_pick_row->addWidget(tpl_lbl);
	tpl_pick_row->addWidget(ov_tpl_combo_, 1);
	tpl_pick_row->addWidget(mgr_btn);
	tpl_pick_row->addWidget(prev_tpl_btn);
	ov_tab_layout->addWidget(ov_tpl_picker_row_widget_);

	// 2. Dynamic CTA Panel (Shown when no template is configured)
	ov_cta_panel_ = new QWidget(tab_ov);
	ov_cta_panel_->setStyleSheet("background: rgba(255, 255, 255, 0.04); border: 1px dashed rgba(255, 255, 255, 0.18); border-radius: 8px;");
	auto *cta_layout = new QVBoxLayout(ov_cta_panel_);
	cta_layout->setContentsMargins(16, 16, 16, 16);
	cta_layout->setSpacing(8);

	auto *cta_title = new QLabel(QString::fromUtf8(obs_module_text("OverlayNoTemplateTitle")), ov_cta_panel_);
	cta_title->setStyleSheet("font-weight: bold; font-size: 13px; border: none; background: transparent;");
	auto *cta_hint = new QLabel(QString::fromUtf8(obs_module_text("OverlayNoTemplateHint")), ov_cta_panel_);
	cta_hint->setWordWrap(true);
	cta_hint->setStyleSheet(QString("color: %1; font-size: 11px; border: none; background: transparent;").arg(sm_qs(th.text_muted)));
	cta_layout->addWidget(cta_title);
	cta_layout->addWidget(cta_hint);

	auto *cta_btns = new QHBoxLayout();
	cta_btns->setSpacing(8);
	auto *cta_choose = new QPushButton(QString::fromUtf8(obs_module_text("OverlayNoTemplateChoose")), ov_cta_panel_);
	configure_compact_text_btn(cta_choose, th, 28, 11, 12, true);
	QObject::connect(cta_choose, &QPushButton::clicked, [this]() {
		ov_tpl_combo_->showPopup();
	});

	auto *cta_import = new QPushButton(QString::fromUtf8(obs_module_text("OverlayNoTemplateImport")), ov_cta_panel_);
	configure_compact_text_btn(cta_import, th, 28, 11, 12, false);
	QObject::connect(cta_import, &QPushButton::clicked, [mgr_btn]() {
		mgr_btn->click();
	});

	auto *cta_br = new QPushButton(QString::fromUtf8(obs_module_text("OverlayNoTemplateUseBrowser")), ov_cta_panel_);
	configure_compact_text_btn(cta_br, th, 28, 11, 12, false);
	QObject::connect(cta_br, &QPushButton::clicked, [this]() {
		ov_mode_combo_->setCurrentIndex(ov_mode_combo_->findData(static_cast<int>(sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER)));
		sync_overlay_mode_ui();
		ov_adv_container_->setVisible(true);
		ov_adv_toggle_btn_->setText(QString::fromUtf8("▾ ") + QString::fromUtf8(obs_module_text("ItemOverlayAdvancedGroup")));
		scroll_reveal_expanded_section(ov_adv_toggle_btn_, ov_adv_container_);
	});

	cta_btns->addWidget(cta_choose);
	cta_btns->addWidget(cta_import);
	cta_btns->addWidget(cta_br);
	cta_btns->addStretch(1);
	cta_layout->addLayout(cta_btns);
	ov_tab_layout->addWidget(ov_cta_panel_);

	// 3. Dynamic Template Data Editor (Slots and Linking on top!)
	ov_tpl_editor_ = new sm_template_data_editor_widget_t(false, tab_ov);
	ov_tab_layout->addWidget(ov_tpl_editor_);

	// 4. Collapsible Advanced Settings Section
	ov_adv_toggle_btn_ = new QPushButton(QString::fromUtf8("▸ ") + QString::fromUtf8(obs_module_text("ItemOverlayAdvancedGroup")), tab_ov);
	configure_collapsible_section_btn(ov_adv_toggle_btn_, th);
	ov_tab_layout->addWidget(ov_adv_toggle_btn_);

	ov_adv_container_ = new QWidget(tab_ov);
	ov_adv_container_->setVisible(false);
	auto *adv_layout = new QVBoxLayout(ov_adv_container_);
	adv_layout->setContentsMargins(0, 0, 0, 0);
	adv_layout->setSpacing(8);

	auto *ov_mode_grp = new QGroupBox(QString::fromUtf8(obs_module_text("ItemOverlayModeGroup")), ov_adv_container_);
	ov_mode_grp->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
	auto *ov_mode_form = new QFormLayout(ov_mode_grp);
	ov_mode_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

	ov_mode_combo_ = new QComboBox(ov_mode_grp);
	ov_mode_combo_->addItem(QString::fromUtf8(obs_module_text("ItemOverlayModeInherit")),
				static_cast<int>(sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT));
	ov_mode_combo_->addItem(QString::fromUtf8(obs_module_text("ItemOverlayModeTemplate")),
				static_cast<int>(sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE));
	ov_mode_combo_->addItem(QString::fromUtf8(obs_module_text("ItemOverlayModeBrowser")),
				static_cast<int>(sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER));
	ov_mode_combo_->addItem(QString::fromUtf8(obs_module_text("ItemOverlayModeDisabled")),
				static_cast<int>(sm_item_overlay_mode_t::SM_ITEM_OVERLAY_DISABLED));
	const sm_item_overlay_mode_t init_ov_mode =
		(item_.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT && item_.use_custom_overlay)
			? sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER
			: item_.overlay_mode;
	if (const int midx = ov_mode_combo_->findData(static_cast<int>(init_ov_mode)); midx >= 0)
		ov_mode_combo_->setCurrentIndex(midx);
	ov_mode_form->addRow(QString::fromUtf8(obs_module_text("OverlayModeLabel")), ov_mode_combo_);

	ov_inherit_hint_lbl_ = new QLabel(ov_mode_grp);
	ov_inherit_hint_lbl_->setWordWrap(true);
	ov_inherit_hint_lbl_->setStyleSheet(QString("color: %1; font-size: 11px;").arg(sm_qs(th.text_muted)));
	ov_mode_form->addRow(QString(), ov_inherit_hint_lbl_);

	ov_visible_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("ItemOverlayVisibleCheck")), ov_mode_grp);
	ov_visible_check_->setChecked(item_.overlay_visible);
	ov_mode_form->addRow(QString(), ov_visible_check_);
	adv_layout->addWidget(ov_mode_grp);

	// Browser Source Panel (shown when mode == SM_ITEM_OVERLAY_BROWSER)
	ov_browser_panel_ = new QWidget(ov_adv_container_);
	auto *ov_br_v = new QVBoxLayout(ov_browser_panel_);
	ov_br_v->setContentsMargins(0, 0, 0, 0);
	overlay_group_ = new QGroupBox(QString::fromUtf8(obs_module_text("ItemCustomOverlayGroup")), ov_browser_panel_);
	overlay_group_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
	overlay_group_->setCheckable(false);

	auto *ov_form = new QFormLayout(overlay_group_);
	ov_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

	ov_local_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("ItemOverlayLocalCheck")), overlay_group_);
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
	auto *tpl_btn = new QPushButton(QString::fromUtf8(obs_module_text("BrowserTemplateUseBtn")), overlay_group_);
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
				ov_visible_check_->setChecked(true);
				ov_local_check_->setChecked(true);
				ov_file_edit_->setText(QString::fromUtf8(resolved));
				bfree(resolved);
			});
		}
		menu.exec(tpl_btn->mapToGlobal(QPoint(0, tpl_btn->height())));
	});
	ov_tpl_row->addWidget(tpl_btn);

	ov_open_html_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("BrowserOpenHtmlBtn")), overlay_group_);
	ov_open_html_btn_->setFocusPolicy(Qt::NoFocus);
	QObject::connect(ov_open_html_btn_, &QPushButton::clicked, [this]() {
		open_browser_target_in_system(ov_local_check_->isChecked(), ov_url_edit_->text(), ov_file_edit_->text());
	});
	ov_tpl_row->addWidget(ov_open_html_btn_);
	ov_tpl_row->addStretch(1);
	ov_form->addRow("", ov_tpl_row);

	ov_br_start_combo_ = new QComboBox(overlay_group_);
	ov_br_start_combo_->addItem(QString::fromUtf8(obs_module_text("OverlayStartInherit")),
				    static_cast<int>(sm_template_start_behavior_t::SM_TPL_START_INHERIT));
	ov_br_start_combo_->addItem(QString::fromUtf8(obs_module_text("OverlayStartAutoShow")),
				    static_cast<int>(sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW));
	ov_br_start_combo_->addItem(QString::fromUtf8(obs_module_text("OverlayStartManual")),
				    static_cast<int>(sm_template_start_behavior_t::SM_TPL_START_MANUAL));
	if (const int bidx = ov_br_start_combo_->findData(
		    static_cast<int>(item_.overlay_template_data.start_behavior));
	    bidx >= 0) {
		ov_br_start_combo_->setCurrentIndex(bidx);
	}
	ov_form->addRow(QString::fromUtf8(obs_module_text("OverlayStartBehaviorLabel")), ov_br_start_combo_);

	auto *ov_br_delay_row = new QHBoxLayout();
	ov_br_delay_row->setSpacing(6);
	ov_br_delay_inherit_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("OverlayStartInherit")),
						   overlay_group_);
	ov_br_delay_spin_ = new QDoubleSpinBox(overlay_group_);
	ov_br_delay_spin_->setRange(0.0, 60.0);
	ov_br_delay_spin_->setSingleStep(0.5);
	ov_br_delay_spin_->setDecimals(1);
	ov_br_delay_spin_->setSuffix(" s");
	ov_br_delay_spin_->setSpecialValueText(QString::fromUtf8(obs_module_text("OverlayStartDelayImmediate")));
	ov_br_delay_spin_->setToolTip(QString::fromUtf8(obs_module_text("OverlayStartDelayTooltip")));
	{
		const bool inherit_delay = (item_.overlay_template_data.start_delay_ms < 0);
		ov_br_delay_inherit_check_->setChecked(inherit_delay);
		const int ms = inherit_delay ? SM_TPL_DEFAULT_START_DELAY_MS
					     : item_.overlay_template_data.start_delay_ms;
		ov_br_delay_spin_->setValue(static_cast<double>(ms) / 1000.0);
		ov_br_delay_spin_->setEnabled(!inherit_delay);
	}
	QObject::connect(ov_br_delay_inherit_check_, &QCheckBox::toggled,
			 [this](bool inherit) { ov_br_delay_spin_->setEnabled(!inherit); });
	ov_br_delay_row->addWidget(ov_br_delay_inherit_check_);
	ov_br_delay_row->addWidget(ov_br_delay_spin_, 1);
	ov_form->addRow(QString::fromUtf8(obs_module_text("OverlayStartDelayLabel")), ov_br_delay_row);

	ov_br_v->addWidget(overlay_group_);
	adv_layout->addWidget(ov_browser_panel_);

	ov_tab_layout->addWidget(ov_adv_container_);
	ov_tab_layout->addStretch(1);

	QObject::connect(ov_adv_toggle_btn_, &QPushButton::clicked, [this]() {
		const bool exp = !ov_adv_container_->isVisible();
		ov_adv_container_->setVisible(exp);
		ov_adv_toggle_btn_->setText((exp ? QString::fromUtf8("▾ ") : QString::fromUtf8("▸ ")) +
					    QString::fromUtf8(obs_module_text("ItemOverlayAdvancedGroup")));
		if (exp)
			scroll_reveal_expanded_section(ov_adv_toggle_btn_, ov_adv_container_);
	});

	tab_ov_scroll->setWidget(tab_ov);
	tabs_->addTab(tab_ov_scroll, QString::fromUtf8(obs_module_text("ItemTabOverlayGC")));

	refresh_overlay_template_combo(item_.overlay_template_id.empty() ? source_browser_.template_id
									: item_.overlay_template_id);
	sync_overlay_mode_ui(false);
	update_overlay_fields();
	QObject::connect(ov_mode_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged),
			 [this](int) { sync_overlay_mode_ui(true); });
	QObject::connect(ov_tpl_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int) {
		const std::string tid = ov_tpl_combo_->currentData().toString().toUtf8().toStdString();
		if (!tid.empty() && ov_mode_combo_) {
			const sm_item_overlay_mode_t cur_mode =
				sm_item_overlay_mode_from_int(ov_mode_combo_->currentData().toInt());
			if (cur_mode != sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE) {
				const int midx = ov_mode_combo_->findData(
					static_cast<int>(sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE));
				if (midx >= 0)
					ov_mode_combo_->setCurrentIndex(midx);
			}
		}
		sync_overlay_mode_ui(true);
	});
	QObject::connect(ov_local_check_, &QCheckBox::toggled, [this](bool) { update_overlay_fields(); });
	QObject::connect(ov_url_edit_, &QLineEdit::textChanged, [this](const QString &) { update_overlay_fields(); });
	QObject::connect(ov_file_edit_, &QLineEdit::textChanged, [this](const QString &) { update_overlay_fields(); });

	if (initial_tab >= 0 && initial_tab < tabs_->count())
		tabs_->setCurrentIndex(initial_tab);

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
	save_btn_->setStyleSheet(make_dialog_primary_btn_style(th));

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

sm_playlist_item_dialog_t::~sm_playlist_item_dialog_t()
{
	if (probe_poll_timer_)
		probe_poll_timer_->stop();
#if defined(SM_ENABLE_CUE_PREVIEW)
	if (trim_preview_)
		trim_preview_->stop_and_release();
#endif
}

void sm_playlist_item_dialog_t::done(int r)
{
	if (probe_poll_timer_)
		probe_poll_timer_->stop();
#if defined(SM_ENABLE_CUE_PREVIEW)
	if (trim_preview_)
		trim_preview_->stop_and_release();
#endif
	QDialog::done(r);
}

int64_t sm_playlist_item_dialog_t::current_trim_in_ms() const
{
	return std::max<int64_t>(0, static_cast<int64_t>(std::llround(trim_in_spin_->value() * 1000.0)));
}

int64_t sm_playlist_item_dialog_t::current_trim_out_ms() const
{
	return std::max<int64_t>(0, static_cast<int64_t>(std::llround(trim_out_spin_->value() * 1000.0)));
}

int64_t sm_playlist_item_dialog_t::current_cue_remaining_ms() const
{
	return std::max<int64_t>(0, static_cast<int64_t>(std::llround(cue_remaining_spin_->value() * 1000.0)));
}

sm_playlist_item_t sm_playlist_item_dialog_t::build_live_overlay_item_snapshot() const
{
	sm_playlist_item_t out = item_;
	out.overlay_mode = ov_mode_combo_ ? sm_item_overlay_mode_from_int(ov_mode_combo_->currentData().toInt())
					  : sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT;
	out.use_custom_overlay = (out.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER);
	out.overlay_visible = ov_visible_check_ ? ov_visible_check_->isChecked() : item_.overlay_visible;
	out.overlay_is_local_file = ov_local_check_ ? ov_local_check_->isChecked() : item_.overlay_is_local_file;
	out.overlay_url = ov_url_edit_ ? ov_url_edit_->text().trimmed().toUtf8().constData() : item_.overlay_url;
	out.overlay_local_file = ov_file_edit_ ? ov_file_edit_->text().trimmed().toUtf8().constData()
					       : item_.overlay_local_file;
	if (out.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE && ov_tpl_combo_)
		out.overlay_template_id = ov_tpl_combo_->currentData().toString().toUtf8().toStdString();
	else
		out.overlay_template_id.clear();
	if (ov_tpl_editor_ && out.overlay_mode != sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER) {
		out.overlay_template_data = ov_tpl_editor_->collect_data();
	} else if (out.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER) {
		if (ov_br_start_combo_) {
			out.overlay_template_data.start_behavior =
				sm_template_start_behavior_from_int(ov_br_start_combo_->currentData().toInt());
		}
		if (ov_br_delay_inherit_check_ && ov_br_delay_inherit_check_->isChecked()) {
			out.overlay_template_data.start_delay_ms = -1;
		} else if (ov_br_delay_spin_) {
			out.overlay_template_data.start_delay_ms =
				static_cast<int>(std::lround(ov_br_delay_spin_->value() * 1000.0));
		}
	}
	return out;
}

#if defined(SM_ENABLE_CUE_PREVIEW)
void sm_playlist_item_dialog_t::load_trim_preview_if_ready()
{
	if (!trim_preview_)
		return;
	const std::string path = file_edit_->text().trimmed().toUtf8().constData();
	if (sm_drop_is_compatible_video_file(path) && QFileInfo::exists(QString::fromUtf8(path.c_str()))) {
		const sm_playlist_item_t live_ov = build_live_overlay_item_snapshot();
		trim_preview_->load_file(path, current_trim_in_ms(), current_trim_out_ms(),
					 current_cue_remaining_ms(), &live_ov, &source_browser_);
	} else {
		trim_preview_->stop_and_release();
	}
}
#endif

void sm_playlist_item_dialog_t::update_tab_indicators()
{
	if (!tabs_)
		return;
	const bool trim_active = (current_trim_in_ms() > 0 || current_trim_out_ms() > 0 ||
				  cue_remaining_spin_->value() > 0.001);
	const bool auto_active = (!scene_combo_->currentData().toString().isEmpty() || stop_stream_check_->isChecked());
	const sm_item_overlay_mode_t ov_mode =
		ov_mode_combo_ ? sm_item_overlay_mode_from_int(ov_mode_combo_->currentData().toInt())
			       : sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT;
	const bool ov_active = (ov_mode != sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT ||
				sm_template_data_total_entries(item_.overlay_template_data) > 0);

	QString t2 = QString::fromUtf8(obs_module_text("ItemTabTrimCue"));
	if (trim_active)
		t2 += " •";
	tabs_->setTabText(1, t2);

	QString t3 = QString::fromUtf8(obs_module_text("ItemTabAutomation"));
	if (auto_active)
		t3 += " •";
	tabs_->setTabText(2, t3);

	if (tabs_->count() > 3) {
		QString t4 = QString::fromUtf8(obs_module_text("ItemTabOverlayGC"));
		if (ov_active)
			t4 += " •";
		tabs_->setTabText(3, t4);
	}
}

void sm_playlist_item_dialog_t::update_file_status()
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const QString path = file_edit_->text().trimmed();
	const std::string utf8 = path.toUtf8().constData();
	const QFileInfo fi(path);
	const sm_media_probe_result_t probe =
		sm_media_probe_cache_t::instance().request_or_get(utf8, current_trim_in_ms(), true);
	if (probe.duration_ms > 0 && known_duration_ms_ <= 0)
		known_duration_ms_ = probe.duration_ms;

	if (header_thumb_label_) {
		if (!probe.thumbnail.isNull()) {
			QImage fitted =
				probe.thumbnail.scaled(176, 100, Qt::KeepAspectRatio, Qt::SmoothTransformation);
			fitted.setDevicePixelRatio(1.0);
			QImage canvas(176, 100, QImage::Format_ARGB32_Premultiplied);
			canvas.setDevicePixelRatio(1.0);
			canvas.fill(QColor(13, 17, 23));
			QPainter p(&canvas);
			p.setRenderHint(QPainter::SmoothPixmapTransform, true);
			const int x = (176 - fitted.width()) / 2;
			const int y = (100 - fitted.height()) / 2;
			p.drawImage(QRect(x, y, fitted.width(), fitted.height()), fitted);
			p.end();
			QPixmap pm = QPixmap::fromImage(canvas);
			pm.setDevicePixelRatio(2.0);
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
			QString("border: none; background: transparent; font-size: 11px; font-weight: 700; color: %1;")
				.arg(sm_qs(th.prv_soft_text)));
		if (file_meta_label_) {
			const QString dur_str = (known_duration_ms_ > 0) ? format_ms(known_duration_ms_) : "--:--";
			file_meta_label_->setText(QString::fromUtf8(obs_module_text("ItemHeaderMetaFormat"))
							  .arg(dur_str, QString::number(mb, 'f', 1)));
		}
		open_folder_btn_->setEnabled(true);
	} else {
		file_status_label_->setText(QString::fromUtf8(obs_module_text("ItemFileMissingStatus")));
		file_status_label_->setStyleSheet(
			QString("border: none; background: transparent; font-size: 11px; font-weight: 700; color: %1;")
				.arg(sm_qs(th.danger_text)));
		if (file_meta_label_)
			file_meta_label_->setText(QFileInfo(path).fileName());
		open_folder_btn_->setEnabled(!path.isEmpty() && QFileInfo::exists(fi.absolutePath()));
	}
	update_audio_lufs_label();
}

void sm_playlist_item_dialog_t::update_audio_lufs_label()
{
	if (!audio_lufs_status_lbl_)
		return;
	if (is_current_file_image()) {
		audio_lufs_status_lbl_->clear();
		return;
	}
	const sm_global_config_t gcfg = sm_global_config_get();
	const auto mode = audio_norm_combo_
				  ? sm_audio_norm_mode_from_int(audio_norm_combo_->currentData().toInt())
				  : item_.audio_norm_mode;
	const bool active = (mode == sm_audio_norm_mode_t::SM_AUDIO_NORM_FORCE_ON) ||
			    (mode == sm_audio_norm_mode_t::SM_AUDIO_NORM_INHERIT && gcfg.audio_normalize_enabled);

	const std::string path = file_edit_ ? file_edit_->text().trimmed().toUtf8().constData() : std::string();
	double lufs = 0.0;
	bool attempted = false;
	const bool has_lufs = sm_media_probe_cache_t::instance().cached_lufs(path, &lufs, &attempted);

	if (has_lufs) {
		const double corr = sm_compute_lufs_gain_db(lufs, gcfg.audio_target_lufs, gcfg.audio_max_gain_db);
		const QString sign = (corr >= 0.0) ? "+" : "";
		QString txt = QString::fromUtf8(obs_module_text("ItemAudioLufsMeasuredFmt"))
				      .arg(QString::number(lufs, 'f', 1), sign + QString::number(corr, 'f', 1),
					   QString::number(sm_clamp_target_lufs(gcfg.audio_target_lufs), 'f', 0));
		if (!active)
			txt += QString(" (%1)").arg(QString::fromUtf8(obs_module_text("ItemAudioLufsDisabledSuffix")));
		audio_lufs_status_lbl_->setText(txt);
	} else if (attempted) {
		audio_lufs_status_lbl_->setText(
			QString::fromUtf8(obs_module_text(active ? "ItemAudioLufsRealtimeFallback"
								 : "ItemAudioLufsNotApplicableOff")));
	} else {
		audio_lufs_status_lbl_->setText(QString::fromUtf8(obs_module_text("ItemAudioLufsScanning")));
	}
}

bool sm_playlist_item_dialog_t::is_current_file_image() const
{
	const std::string path = file_edit_ ? file_edit_->text().trimmed().toUtf8().constData() : std::string();
	return sm_drop_is_compatible_image_file(path);
}

int64_t sm_playlist_item_dialog_t::current_still_duration_ms() const
{
	return still_dur_spin_
		       ? std::max<int64_t>(0, static_cast<int64_t>(std::llround(still_dur_spin_->value() * 1000.0)))
		       : 0;
}

void sm_playlist_item_dialog_t::update_media_type_ui()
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
	if (audio_group_)
		audio_group_->setVisible(!is_img);
	if (trim_in_spin_)
		trim_in_spin_->setEnabled(!is_img);
	if (trim_out_spin_)
		trim_out_spin_->setEnabled(!is_img);
}

void sm_playlist_item_dialog_t::update_effective_duration_label()
{
	if (is_current_file_image()) {
		const int64_t s_ms = current_still_duration_ms();
		if (s_ms > 0) {
			effective_dur_label_->setText(
				QString::fromUtf8(obs_module_text("ItemTrimEffectiveDuration")).arg(format_ms(s_ms)));
		} else {
			effective_dur_label_->setText(
				QString("%1: %2")
					.arg(QString::fromUtf8(obs_module_text("ItemImageChip")),
					     QString::fromUtf8(obs_module_text("ItemStillManualBtn"))));
		}
		return;
	}
	const int spd = speed_spin_ ? sm_clamp_speed_percent(speed_spin_->value()) : 100;
	const int64_t eff_ms = sm_compute_item_effective_duration_ms(
		known_duration_ms_, current_trim_in_ms(), current_trim_out_ms(), spd, sm_item_type_t::SM_ITEM_VIDEO, 0);

	if (eff_ms > 0) {
		effective_dur_label_->setText(
			QString::fromUtf8(obs_module_text("ItemTrimEffectiveDuration")).arg(format_ms(eff_ms)));
	} else {
		effective_dur_label_->setText(QString::fromUtf8(obs_module_text("ItemTrimEffectiveUnknown")));
	}
}

sm_item_edit_validation_t sm_playlist_item_dialog_t::update_live_validation()
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const std::string path = file_edit_->text().trimmed().toUtf8().constData();
	const bool is_img = sm_drop_is_compatible_image_file(path);
	const bool ext_ok = !path.empty() && sm_drop_is_compatible_media_file(path);
	const sm_item_edit_validation_t v = sm_validate_playlist_item_edit(
		path, ext_ok, is_img ? 0 : current_trim_in_ms(), is_img ? 0 : current_trim_out_ms(),
		loop_check_->isChecked(), stop_stream_check_->isChecked());

	if (!v.valid) {
		const QString msg = v.error_invalid_file ? QString::fromUtf8(obs_module_text("ItemErrorInvalidMedia"))
							 : QString::fromUtf8(obs_module_text("ItemErrorInvalidTrim"));
		validation_banner_->setText(msg);
		validation_banner_->setStyleSheet(
			QString("padding: 6px 8px; border-radius: 4px; font-size: 11px; font-weight: 600; "
				"background-color: %1; border: 1px solid %2; color: %3;")
				.arg(sm_qs(th.danger_bg), sm_qs(th.danger_border), sm_qs(th.danger_text)));
		validation_banner_->setVisible(true);
	} else if (v.warn_loop_overrides_stop_stream) {
		validation_banner_->setText(QString::fromUtf8(obs_module_text("ItemWarnLoopOverridesStop")));
		validation_banner_->setStyleSheet(
			QString("padding: 6px 8px; border-radius: 4px; font-size: 11px; font-weight: 600; "
				"background-color: %1; border: 1px solid %2; color: %3;")
				.arg(sm_qs(th.amber_bg), sm_qs(th.amber_border), sm_qs(th.amber_text)));
		validation_banner_->setVisible(true);
	} else {
		validation_banner_->setVisible(false);
	}

	if (save_btn_)
		save_btn_->setEnabled(v.valid);
	return v;
}

void sm_playlist_item_dialog_t::restore_item_defaults()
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
	if (audio_gain_spin_)
		audio_gain_spin_->setValue(0.0);
	if (audio_norm_combo_)
		audio_norm_combo_->setCurrentIndex(0);
	if (audio_fade_out_spin_)
		audio_fade_out_spin_->setValue(-1);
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
	if (ov_mode_combo_)
		ov_mode_combo_->setCurrentIndex(0);
	item_.overlay_template_data = sm_template_data_t{};
	ov_visible_check_->setChecked(true);
	ov_local_check_->setChecked(false);
	ov_url_edit_->clear();
	ov_file_edit_->clear();
	sync_overlay_mode_ui();
	update_effective_duration_label();
	update_live_validation();
	update_tab_indicators();
}

bool sm_playlist_item_dialog_t::validate_and_collect()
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
	if (stop_stream_picker_)
		item_.stop_stream_target = stop_stream_picker_->collect_target();
	item_.trim_in_ms = is_img ? 0 : current_trim_in_ms();
	item_.trim_out_ms = is_img ? 0 : current_trim_out_ms();
	item_.crossfade_ms = sm_clamp_crossfade_ms(crossfade_spin_->value());
	if (transition_combo_)
		item_.transition_type = sm_transition_type_from_int(transition_combo_->currentData().toInt());
	item_.speed_percent = speed_spin_ ? sm_clamp_speed_percent(speed_spin_->value()) : 100;
	item_.still_duration_ms = is_img ? current_still_duration_ms() : 0;
	item_.audio_gain_db = (!is_img && audio_gain_spin_) ? sm_clamp_gain_db(audio_gain_spin_->value()) : 0.0;
	item_.audio_norm_mode =
		(!is_img && audio_norm_combo_)
			? sm_audio_norm_mode_from_int(audio_norm_combo_->currentData().toInt())
			: sm_audio_norm_mode_t::SM_AUDIO_NORM_INHERIT;
	if (!is_img && audio_fade_out_spin_) {
		const int fo = audio_fade_out_spin_->value();
		item_.audio_fade_out_ms = (fo < 0) ? -1 : sm_clamp_fade_out_ms(fo);
	} else {
		item_.audio_fade_out_ms = -1;
	}
	if (color_group_)
		item_.color_tag = sm_item_color_from_int(color_group_->checkedId());
	if (note_edit_)
		item_.note = note_edit_->text().trimmed().toUtf8().constData();
	item_.target_scene_on_end = scene_combo_->currentData().toString().trimmed().toUtf8().constData();
	item_.cue_remaining_ms =
		std::max<int64_t>(0, static_cast<int64_t>(std::llround(cue_remaining_spin_->value() * 1000.0)));
	item_.cue_show_overlay = cue_overlay_check_->isChecked();

	const sm_playlist_item_t ov_snap = build_live_overlay_item_snapshot();
	item_.overlay_mode = ov_snap.overlay_mode;
	item_.use_custom_overlay = ov_snap.use_custom_overlay;
	item_.overlay_visible = ov_snap.overlay_visible;
	item_.overlay_is_local_file = ov_snap.overlay_is_local_file;
	item_.overlay_url = ov_snap.overlay_url;
	item_.overlay_local_file = ov_snap.overlay_local_file;
	item_.overlay_template_id = ov_snap.overlay_template_id;
	item_.overlay_template_data = ov_snap.overlay_template_data;
	return true;
}

void sm_playlist_item_dialog_t::refresh_overlay_template_combo(const std::string &select_id)
{
	if (!ov_tpl_combo_)
		return;
	overlay_registry_ = sm_get_all_overlay_templates();
	const QSignalBlocker blk(ov_tpl_combo_);
	ov_tpl_combo_->clear();
	ov_tpl_combo_->addItem(QString::fromUtf8(obs_module_text("OverlayTemplateNone")), QString());
	int sel = 0;
	for (size_t i = 0; i < overlay_registry_.size(); ++i) {
		const auto &t = overlay_registry_[i];
		ov_tpl_combo_->addItem(QString::fromUtf8(t.name.c_str()), QString::fromUtf8(t.id.c_str()));
		if (!select_id.empty() && t.id == select_id)
			sel = static_cast<int>(i + 1);
	}
	ov_tpl_combo_->setCurrentIndex(sel);
}

void sm_playlist_item_dialog_t::sync_overlay_mode_ui(bool preserve_editor_edits)
{
	if (!ov_mode_combo_)
		return;
	if (preserve_editor_edits && ov_tpl_editor_ && ov_tpl_editor_->isVisible())
		item_.overlay_template_data = ov_tpl_editor_->collect_data();

	const sm_item_overlay_mode_t mode = sm_item_overlay_mode_from_int(ov_mode_combo_->currentData().toInt());
	const bool is_inherit = (mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT);
	const bool is_tpl_override = (mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE);
	const bool is_browser = (mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER);
	const bool is_disabled = (mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_DISABLED);

	const bool effective_is_template =
		is_tpl_override ||
		(is_inherit && source_browser_.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE);

	std::string eff_tpl_id;
	if (is_tpl_override && ov_tpl_combo_)
		eff_tpl_id = ov_tpl_combo_->currentData().toString().toUtf8().toStdString();
	else if (is_inherit && source_browser_.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE)
		eff_tpl_id = source_browser_.template_id;

	const sm_overlay_template_def_t *tpl_def =
		eff_tpl_id.empty() ? nullptr : sm_template_find_by_id(overlay_registry_, eff_tpl_id);

	if (ov_tpl_picker_row_widget_)
		ov_tpl_picker_row_widget_->setVisible(true);
	if (ov_visible_check_)
		ov_visible_check_->setVisible(is_tpl_override || is_browser);
	if (ov_browser_panel_)
		ov_browser_panel_->setVisible(is_browser);

	const bool show_cta = (!is_browser && !is_disabled && tpl_def == nullptr);
	if (ov_cta_panel_)
		ov_cta_panel_->setVisible(show_cta);

	if (ov_inherit_hint_lbl_) {
		if (is_inherit) {
			if (source_browser_.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE) {
				const QString tname = tpl_def ? QString::fromUtf8(tpl_def->name.c_str())
							      : (eff_tpl_id.empty() ? QString::fromUtf8(obs_module_text("OverlayTemplateNone"))
										    : QString::fromUtf8(eff_tpl_id.c_str()));
				ov_inherit_hint_lbl_->setText(
					QString::fromUtf8(obs_module_text("ItemOverlayInheritTemplateHint")).arg(tname));
			} else {
				ov_inherit_hint_lbl_->setText(
					QString::fromUtf8(obs_module_text("ItemOverlayInheritBrowserHint")));
			}
			ov_inherit_hint_lbl_->setVisible(true);
		} else if (is_disabled) {
			ov_inherit_hint_lbl_->setText(QString::fromUtf8(obs_module_text("ItemOverlayDisabledHint")));
			ov_inherit_hint_lbl_->setVisible(true);
		} else {
			ov_inherit_hint_lbl_->setVisible(false);
		}
	}

	if (ov_tpl_editor_) {
		const bool show_editor = (effective_is_template && tpl_def != nullptr);
		ov_tpl_editor_->setVisible(show_editor);
		if (show_editor)
			ov_tpl_editor_->set_template_and_data(tpl_def, item_.overlay_template_data);
	}
	update_tab_indicators();
}

void sm_playlist_item_dialog_t::update_overlay_fields()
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

void sm_playlist_item_dialog_t::navigate_relative(int delta)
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

void sm_playlist_item_dialog_t::load_item_into_ui(const sm_playlist_item_t &next_item, bool has_prev, bool has_next)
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
	const QSignalBlocker b_ov_mode(ov_mode_combo_);
	const QSignalBlocker b_ov_tpl(ov_tpl_combo_);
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
		if (const int tidx = transition_combo_->findData(static_cast<int>(item_.transition_type)); tidx >= 0)
			transition_combo_->setCurrentIndex(tidx);
	}
	crossfade_spin_->setValue(sm_clamp_crossfade_ms(item_.crossfade_ms));
	if (speed_spin_)
		speed_spin_->setValue(sm_clamp_speed_percent(item_.speed_percent));
	if (still_dur_spin_)
		still_dur_spin_->setValue(static_cast<double>(std::max<int64_t>(0, item_.still_duration_ms)) / 1000.0);
	if (audio_gain_spin_)
		audio_gain_spin_->setValue(sm_clamp_gain_db(item_.audio_gain_db));
	if (audio_norm_combo_) {
		if (const int nidx = audio_norm_combo_->findData(static_cast<int>(item_.audio_norm_mode)); nidx >= 0)
			audio_norm_combo_->setCurrentIndex(nidx);
	}
	if (audio_fade_out_spin_) {
		audio_fade_out_spin_->setValue((item_.audio_fade_out_ms < 0)
							 ? -1
							 : sm_clamp_fade_out_ms(item_.audio_fade_out_ms));
	}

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
	if (stop_stream_picker_)
		stop_stream_picker_->set_target(item_.stop_stream_target);

	const sm_item_overlay_mode_t next_ov_mode =
		(item_.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT && item_.use_custom_overlay)
			? sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER
			: item_.overlay_mode;
	if (ov_mode_combo_) {
		if (const int midx = ov_mode_combo_->findData(static_cast<int>(next_ov_mode)); midx >= 0)
			ov_mode_combo_->setCurrentIndex(midx);
	}
	refresh_overlay_template_combo(item_.overlay_template_id.empty() ? source_browser_.template_id
									: item_.overlay_template_id);
	ov_visible_check_->setChecked(item_.overlay_visible);
	ov_local_check_->setChecked(item_.overlay_is_local_file);
	ov_url_edit_->setText(QString::fromUtf8(item_.overlay_url.c_str()));
	ov_file_edit_->setText(QString::fromUtf8(item_.overlay_local_file.c_str()));
	if (ov_br_start_combo_) {
		const QSignalBlocker sb(ov_br_start_combo_);
		const int bidx = ov_br_start_combo_->findData(
			static_cast<int>(item_.overlay_template_data.start_behavior));
		ov_br_start_combo_->setCurrentIndex(bidx >= 0 ? bidx : 0);
	}
	if (ov_br_delay_inherit_check_ && ov_br_delay_spin_) {
		const QSignalBlocker b1(ov_br_delay_inherit_check_);
		const QSignalBlocker b2(ov_br_delay_spin_);
		const bool inherit_delay = (item_.overlay_template_data.start_delay_ms < 0);
		ov_br_delay_inherit_check_->setChecked(inherit_delay);
		const int ms = inherit_delay ? SM_TPL_DEFAULT_START_DELAY_MS
					     : item_.overlay_template_data.start_delay_ms;
		ov_br_delay_spin_->setValue(static_cast<double>(ms) / 1000.0);
		ov_br_delay_spin_->setEnabled(!inherit_delay);
	}
	if (ov_tpl_editor_) {
		const std::string eff_tid =
			(next_ov_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE &&
			 !item_.overlay_template_id.empty())
				? item_.overlay_template_id
				: source_browser_.template_id;
		const sm_overlay_template_def_t *tpl_def = sm_template_find_by_id(overlay_registry_, eff_tid);
		if (!tpl_def && !overlay_registry_.empty())
			tpl_def = &overlay_registry_.front();
		ov_tpl_editor_->set_template_and_data(tpl_def, item_.overlay_template_data);
	}
	sync_overlay_mode_ui();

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

// ============================================================================
// sm_batch_edit_dialog_t
// ============================================================================

sm_batch_edit_dialog_t::sm_batch_edit_dialog_t(int selected_count, QWidget *parent) : QDialog(parent)
{
	setWindowTitle(QString::fromUtf8(obs_module_text("BatchEditTitle")).arg(selected_count));
	setMinimumWidth(600);

	const sm_theme_tokens_t th = sm_theme_from_widget(this);

	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(12, 12, 12, 12);
	root->setSpacing(10);

	auto *top_row = new QHBoxLayout();
	auto *hint = new QLabel(QString::fromUtf8(obs_module_text("BatchEditHint")), this);
	hint->setWordWrap(true);
	hint->setStyleSheet(QString("color: %1; font-size: 11px;").arg(sm_qs(th.text_muted)));
	top_row->addWidget(hint, 1);

	auto *all_btn = new QPushButton(QString::fromUtf8(obs_module_text("BatchEditSelectAllBtn")), this);
	configure_compact_text_btn(all_btn, th, 22, 11, 8, false);
	auto *none_btn = new QPushButton(QString::fromUtf8(obs_module_text("BatchEditSelectNoneBtn")), this);
	configure_compact_text_btn(none_btn, th, 22, 11, 8, false);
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
	auto *c_row = create_color_pills_row(color_pills_widget_, color_group_, sm_item_color_t::SM_COLOR_NONE, th, 20);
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
		for (QCheckBox *c : {chk_scale_, chk_end_, chk_transition_, chk_crossfade_, chk_speed_, chk_color_,
				     chk_note_, chk_played_, chk_target_scene_}) {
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
	apply_btn->setStyleSheet(make_dialog_primary_btn_style(th));
	QObject::connect(cancel_btn, &QPushButton::clicked, this, &QDialog::reject);
	QObject::connect(apply_btn, &QPushButton::clicked, this, &QDialog::accept);
	btn_row->addWidget(cancel_btn);
	btn_row->addWidget(apply_btn);
	root->addLayout(btn_row);
}

sm_batch_item_patch_t sm_batch_edit_dialog_t::patch() const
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

// ============================================================================
// Duplicate helpers
// ============================================================================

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

	QDialog dlg(parent);
	dlg.setWindowTitle(QString::fromUtf8(obs_module_text("DupConfirmTitle")));
	dlg.setMinimumWidth(380);
	auto *root = new QVBoxLayout(&dlg);
	root->setSpacing(12);

	int chosen_action = 0;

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

// ============================================================================
// sm_block_header_dialog_t
// ============================================================================

sm_block_header_dialog_t::sm_block_header_dialog_t(const sm_playlist_item_t &initial_item,
						   const std::vector<sm_playlist_item_t> &playlist,
						   std::function<void()> on_save_template, QWidget *parent)
	: QDialog(parent), item_(initial_item)
{
	setWindowTitle(QString::fromUtf8(obs_module_text("DockBlockDialogTitle")));
	setMinimumWidth(460);

	const sm_theme_tokens_t th = sm_theme_from_widget(this);

	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(12, 12, 12, 12);
	root->setSpacing(10);

	const int blk_idx = initial_item.id.empty() ? -1 : sm_playlist_find_block_index_by_id(playlist, initial_item.id);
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
				probe.duration_ms, it.trim_in_ms, it.trim_out_ms, it.speed_percent, it.item_type,
				it.still_duration_ms);
		}
		auto *summary_lbl = new QLabel(QString::fromUtf8(obs_module_text("DockBlockSummaryFormat"))
						       .arg(item_count)
						       .arg(format_ms(total_ms)),
					       this);
		summary_lbl->setStyleSheet(
			QString("padding: 6px 10px; border-radius: 5px; border: 1px solid %1; "
				"background-color: %2; color: %3; font-size: 11px; "
				"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
				.arg(sm_qs(th.border), sm_qs(th.surface_card), sm_qs(th.text_secondary)));
		root->addWidget(summary_lbl);
	}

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
	auto *color_row = create_color_pills_row(grp_id, color_group_, initial_item.color_tag, th, 22);
	color_row->addStretch(1);
	form1->addRow(QString::fromUtf8(obs_module_text("DockBlockColorLabel")), color_row);
	root->addWidget(grp_id);

	auto *grp_pb = new QGroupBox(QString::fromUtf8(obs_module_text("DockBlockGroupPlayback")), this);
	auto *form = new QFormLayout(grp_pb);
	form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
	form->setSpacing(8);

	seq_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("DockBlockSequentialCheck")), grp_pb);
	seq_check_->setChecked(initial_item.block_sequential);
	form->addRow(QString(), seq_check_);

	end_action_combo_ = new QComboBox(grp_pb);
	populate_block_end_action_combo(end_action_combo_);
	if (const int eidx = end_action_combo_->findData(static_cast<int>(initial_item.block_end_action)); eidx >= 0)
		end_action_combo_->setCurrentIndex(eidx);
	form->addRow(QString::fromUtf8(obs_module_text("DockBlockEndActionLabel")), end_action_combo_);

	end_screen_lbl_ = new QLabel(QString::fromUtf8(obs_module_text("DockBlockEndScreenLabel")), grp_pb);
	end_screen_combo_ = new QComboBox(grp_pb);
	end_screen_combo_->addItem(QString::fromUtf8(obs_module_text("EndBehaviorFreeze")),
				   static_cast<int>(sm_end_behavior_t::SM_END_FREEZE_LAST_FRAME));
	end_screen_combo_->addItem(QString::fromUtf8(obs_module_text("EndBehaviorClear")),
				   static_cast<int>(sm_end_behavior_t::SM_END_CLEAR_SCREEN));
	if (const int sidx = end_screen_combo_->findData(static_cast<int>(initial_item.block_end_screen)); sidx >= 0)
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

	auto *blk_stop_lbl = new QLabel(QString::fromUtf8(obs_module_text("StopStreamTargetLabel")), grp_pb);
	stop_stream_picker_ = new sm_stop_stream_target_picker_t(true, grp_pb);
	stop_stream_picker_->set_target(initial_item.stop_stream_target);
	form->addRow(blk_stop_lbl, stop_stream_picker_);
	root->addWidget(grp_pb);

	auto update_conditional_rows = [this, blk_stop_lbl]() {
		const sm_block_end_action_t act =
			sm_block_end_action_from_int(end_action_combo_->currentData().toInt());
		const bool show_screen = (act == sm_block_end_action_t::SM_BLOCK_END_STOP ||
					  act == sm_block_end_action_t::SM_BLOCK_END_PLAY_FIRST_ONCE);
		const bool show_scene = (act == sm_block_end_action_t::SM_BLOCK_END_SWITCH_SCENE);
		const bool show_target = (act == sm_block_end_action_t::SM_BLOCK_END_PLAY_TARGET);
		const bool show_stop_target = (act == sm_block_end_action_t::SM_BLOCK_END_STOP_STREAM);
		end_screen_lbl_->setVisible(show_screen);
		end_screen_combo_->setVisible(show_screen);
		end_scene_lbl_->setVisible(show_scene);
		end_scene_combo_->setVisible(show_scene);
		end_target_lbl_->setVisible(show_target);
		end_target_combo_->setVisible(show_target);
		blk_stop_lbl->setVisible(show_stop_target);
		if (stop_stream_picker_)
			stop_stream_picker_->setVisible(show_stop_target);
	};
	QObject::connect(end_action_combo_, &QComboBox::currentIndexChanged,
			 [update_conditional_rows](int) { update_conditional_rows(); });
	update_conditional_rows();

	auto *btn_row = new QHBoxLayout();
	if (on_save_template) {
		auto *tpl_btn = new QPushButton(QString::fromUtf8(obs_module_text("DockBlockSaveTemplateBtn")), this);
		QObject::connect(tpl_btn, &QPushButton::clicked, std::move(on_save_template));
		btn_row->addWidget(tpl_btn);
	}
	btn_row->addStretch(1);
	auto *cancel_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemCancelBtn")), this);
	auto *ok_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemSaveBtn")), this);
	ok_btn->setDefault(true);
	ok_btn->setStyleSheet(make_dialog_primary_btn_style(th));
	QObject::connect(cancel_btn, &QPushButton::clicked, this, &QDialog::reject);
	QObject::connect(ok_btn, &QPushButton::clicked, this, &QDialog::accept);
	btn_row->addWidget(cancel_btn);
	btn_row->addWidget(ok_btn);
	root->addLayout(btn_row);

	title_edit_->selectAll();
	title_edit_->setFocus();
}

sm_playlist_item_t sm_block_header_dialog_t::result_item() const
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
	if (stop_stream_picker_)
		out.stop_stream_target = stop_stream_picker_->collect_target();
	return out;
}

// ============================================================================
// sm_source_profile_dialog_t
// ============================================================================

sm_source_profile_dialog_t::sm_source_profile_dialog_t(const sm_source_profile_t &initial,
						       std::function<void()> on_reload_browser, int initial_tab,
						       QWidget *parent)
	: QDialog(parent), profile_(initial)
{
	setWindowTitle(QString::fromUtf8(obs_module_text("SourceProfileDialogTitle")));
	setMinimumWidth(680);

	const sm_theme_tokens_t th = sm_theme_from_widget(this);

	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(12, 12, 12, 12);
	root->setSpacing(10);

	auto *tabs = new QTabWidget(this);
	const QString seg_style = make_dialog_seg_btn_style(th);

	// ======== Tab 1: Profile & Behavior ========
	auto *tab1_scroll = new QScrollArea(tabs);
	tab1_scroll->setWidgetResizable(true);
	tab1_scroll->setFrameShape(QFrame::NoFrame);
	tab1_scroll->setStyleSheet("QScrollArea { background: transparent; border: none; }");
	auto *tab1 = new QWidget(tab1_scroll);
	tab1->setStyleSheet("background: transparent;");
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
		fit_text_button_width(b, 11, true, 8, 6);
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
	role_desc_lbl_->setStyleSheet(QString("color: %1; font-size: 11px;").arg(sm_qs(th.text_muted)));
	role_col->addWidget(role_desc_lbl_);
	form1->addRow(QString::fromUtf8(obs_module_text("SourceProfileRoleLabel")), role_col);

	seq_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("DockSequentialPlayback")), tab1);
	seq_check_->setChecked(initial.sequential_playback);
	form1->addRow(QString(), seq_check_);

	loop_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("DockPlaylistLoop")), tab1);
	loop_check_->setChecked(initial.playlist_loop);
	form1->addRow(QString(), loop_check_);

	stop_playlist_end_check_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("SourceProfileStopPlaylistEndCheck")), tab1);
	stop_playlist_end_check_->setChecked(initial.stop_stream_on_playlist_end);
	form1->addRow(QString(), stop_playlist_end_check_);

	stop_playlist_conflict_lbl_ =
		new QLabel(QString::fromUtf8(obs_module_text("SourceProfileStopPlaylistLoopConflict")), tab1);
	stop_playlist_conflict_lbl_->setWordWrap(true);
	stop_playlist_conflict_lbl_->setStyleSheet(
		QString("color: %1; font-size: 11px;").arg(sm_qs(th.amber_text)));
	form1->addRow(QString(), stop_playlist_conflict_lbl_);

	auto *src_stop_lbl = new QLabel(QString::fromUtf8(obs_module_text("StopStreamTargetLabel")), tab1);
	stop_playlist_picker_ = new sm_stop_stream_target_picker_t(true, tab1);
	stop_playlist_picker_->set_target(initial.playlist_stop_stream_target);
	form1->addRow(src_stop_lbl, stop_playlist_picker_);

	auto sync_src_stop_ui = [this, src_stop_lbl]() {
		const bool armed = stop_playlist_end_check_ && stop_playlist_end_check_->isChecked();
		const bool loop_on = loop_check_ && loop_check_->isChecked();
		src_stop_lbl->setVisible(armed);
		if (stop_playlist_picker_)
			stop_playlist_picker_->setVisible(armed);
		if (stop_playlist_conflict_lbl_)
			stop_playlist_conflict_lbl_->setVisible(armed && loop_on);
	};
	sync_src_stop_ui();
	QObject::connect(stop_playlist_end_check_, &QCheckBox::toggled,
			 [sync_src_stop_ui](bool) { sync_src_stop_ui(); });
	QObject::connect(loop_check_, &QCheckBox::toggled, [sync_src_stop_ui](bool) { sync_src_stop_ui(); });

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
	tab1_scroll->setWidget(tab1);
	tabs->addTab(tab1_scroll, QString::fromUtf8(obs_module_text("SourceProfileTabBehavior")));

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
		b->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Fixed);
		b->setStyleSheet(seg_style);
		fit_text_button_width(b, 11, true, 8, 6);
		scale_group_->addButton(b, static_cast<int>(opt.first));
		if (opt.first == initial.default_item_scale)
			b->setChecked(true);
		scale_row->addWidget(b);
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
		fit_text_button_width(b, 11, true, 8, 6);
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
	if (const int idx = trans_combo_->findData(static_cast<int>(initial.default_item_transition)); idx >= 0)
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
		configure_compact_text_btn(pb, th, 22, 11, 8, false);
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
	    idx >= 0) {
		scene_combo_->setCurrentIndex(idx);
	}
	form2->addRow(QString::fromUtf8(obs_module_text("SourceProfileDefaultTargetSceneLabel")), scene_combo_);

	apply_existing_check_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("SourceProfileApplyDefaultsExistingCheck")), tab2);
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
	configure_compact_text_btn(wf_browse_btn, th, 24, 11, 10, false);
	QObject::connect(wf_browse_btn, &QPushButton::clicked, [this]() {
		const QString start = wf_path_edit_->text().trimmed();
		const QString dir = QFileDialog::getExistingDirectory(
			this, QString::fromUtf8(obs_module_text("WatchFolderDialogTitle")), start);
		if (!dir.isEmpty())
			wf_path_edit_->setText(dir);
	});
	auto *wf_open_btn =
		new QPushButton(QString::fromUtf8(obs_module_text("SourceProfileWatchOpenFolderBtn")), tab3);
	configure_compact_text_btn(wf_open_btn, th, 24, 11, 8, false);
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

	wf_images_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("WatchFolderIncludeImagesCheck")), tab3);
	wf_images_check_->setChecked(initial.watch_folder_include_images);
	t3_layout->addWidget(wf_images_check_);

	wf_autoremove_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("WatchFolderAutoRemoveCheck")), tab3);
	wf_autoremove_check_->setChecked(initial.watch_folder_auto_remove_missing);
	t3_layout->addWidget(wf_autoremove_check_);

	auto *wf_hint = new QLabel(QString::fromUtf8(obs_module_text("WatchFolderSafetyHint")), tab3);
	wf_hint->setWordWrap(true);
	wf_hint->setStyleSheet(QString("color: %1; font-size: 11px;").arg(sm_qs(th.text_muted)));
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

	// ======== Tab 4: Overlay / Browser Layer (Template de Overlay padrão vs Browser Source) ========
	auto *tab4_scroll = new QScrollArea(tabs);
	tab4_scroll->setWidgetResizable(true);
	tab4_scroll->setFrameShape(QFrame::NoFrame);
	auto *tab4 = new QWidget(tab4_scroll);
	auto *t4_layout = new QVBoxLayout(tab4);
	t4_layout->setSpacing(10);

	br_group_ = new QGroupBox(QString::fromUtf8(obs_module_text("SourceProfileBrowserGroup")), tab4);
	br_group_->setCheckable(true);
	br_group_->setChecked(initial.browser.enabled);

	auto *br_root = new QVBoxLayout(br_group_);
	br_root->setSpacing(8);

	// 2-option segmented selector: Template de Overlay (Padrão) vs Browser Source
	auto *mode_row = new QHBoxLayout();
	mode_row->setSpacing(6);
	br_mode_group_ = new QButtonGroup(this);
	br_mode_group_->setExclusive(true);
	auto *btn_mode_tpl = new QPushButton(QString::fromUtf8(obs_module_text("OverlayModeTemplate")), br_group_);
	btn_mode_tpl->setCheckable(true);
	btn_mode_tpl->setFixedHeight(28);
	btn_mode_tpl->setStyleSheet(seg_style);
	fit_text_button_width(btn_mode_tpl, 11, true, 8, 6);
	auto *btn_mode_br = new QPushButton(QString::fromUtf8(obs_module_text("OverlayModeBrowser")), br_group_);
	btn_mode_br->setCheckable(true);
	btn_mode_br->setFixedHeight(28);
	btn_mode_br->setStyleSheet(seg_style);
	fit_text_button_width(btn_mode_br, 11, true, 8, 6);
	br_mode_group_->addButton(btn_mode_tpl, static_cast<int>(sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE));
	br_mode_group_->addButton(btn_mode_br, static_cast<int>(sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER));
	if (initial.browser.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER)
		btn_mode_br->setChecked(true);
	else
		btn_mode_tpl->setChecked(true);
	mode_row->addWidget(btn_mode_tpl, 1);
	mode_row->addWidget(btn_mode_br, 1);
	br_root->addLayout(mode_row);

	// Panel A: Template de Overlay (Default Template for Source/Scene + Defaults + Optional Scene Entries)
	br_tpl_panel_ = new QWidget(br_group_);
	auto *tpl_v = new QVBoxLayout(br_tpl_panel_);
	tpl_v->setContentsMargins(0, 0, 0, 0);
	tpl_v->setSpacing(8);

	auto *tpl_pick_row = new QHBoxLayout();
	tpl_pick_row->setSpacing(6);
	br_tpl_combo_ = new QComboBox(br_tpl_panel_);
	auto *br_mgr_btn = new QPushButton(QString::fromUtf8(obs_module_text("OverlayManageTemplatesBtn")),
					   br_tpl_panel_);
	configure_compact_text_btn(br_mgr_btn, th, 24, 11, 10, false);
	auto *br_prev_btn = new QPushButton(QString::fromUtf8(obs_module_text("OverlayTemplatesPreviewBtn")),
					    br_tpl_panel_);
	configure_compact_text_btn(br_prev_btn, th, 24, 11, 10, false);
	tpl_pick_row->addWidget(new QLabel(QString::fromUtf8(obs_module_text("OverlayTemplateSelectLabel")),
					   br_tpl_panel_));
	tpl_pick_row->addWidget(br_tpl_combo_, 1);
	tpl_pick_row->addWidget(br_mgr_btn);
	tpl_pick_row->addWidget(br_prev_btn);
	tpl_v->addLayout(tpl_pick_row);

	br_tpl_editor_ = new sm_template_data_editor_widget_t(true, br_tpl_panel_);
	br_tpl_editor_->set_advanced_collapsed(false);
	tpl_v->addWidget(br_tpl_editor_);
	br_root->addWidget(br_tpl_panel_);

	auto reload_br_templates = [this](const std::string &select_id, bool preserve_edits) {
		if (preserve_edits && br_tpl_editor_)
			profile_.browser.template_data = br_tpl_editor_->collect_data();
		br_registry_ = sm_get_all_overlay_templates();
		const QSignalBlocker blk(br_tpl_combo_);
		br_tpl_combo_->clear();
		br_tpl_combo_->addItem(QString::fromUtf8(obs_module_text("OverlayTemplateNone")), QString());
		int sel = 0;
		for (size_t i = 0; i < br_registry_.size(); ++i) {
			br_tpl_combo_->addItem(QString::fromUtf8(br_registry_[i].name.c_str()),
					       QString::fromUtf8(br_registry_[i].id.c_str()));
			if (!select_id.empty() && br_registry_[i].id == select_id)
				sel = static_cast<int>(i + 1);
		}
		if (br_tpl_combo_->count() > 0)
			br_tpl_combo_->setCurrentIndex(sel);
		const std::string tid = br_tpl_combo_->currentData().toString().toUtf8().toStdString();
		const auto *def = tid.empty() ? nullptr : sm_template_find_by_id(br_registry_, tid);
		br_tpl_editor_->set_template_and_data(def, profile_.browser.template_data);
	};
	reload_br_templates(initial.browser.template_id, false);

	QObject::connect(br_tpl_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), [this, reload_br_templates](int) {
		const std::string tid = br_tpl_combo_->currentData().toString().toUtf8().toStdString();
		reload_br_templates(tid, true);
	});
	QObject::connect(br_mgr_btn, &QPushButton::clicked, [this, reload_br_templates]() {
		sm_overlay_templates_dialog_t dlg(this);
		dlg.exec();
		const std::string keep =
			dlg.selected_template_id().empty()
				? br_tpl_combo_->currentData().toString().toUtf8().toStdString()
				: dlg.selected_template_id();
		reload_br_templates(keep, true);
	});
	QObject::connect(br_prev_btn, &QPushButton::clicked, [this]() {
		const std::string tid = br_tpl_combo_->currentData().toString().toUtf8().toStdString();
		if (const auto *def = sm_template_find_by_id(br_registry_, tid); def && !def->html_path.empty())
			QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromUtf8(def->html_path.c_str())));
	});

	// Panel B: Free Browser Source (URL / Local HTML)
	br_browser_panel_ = new QWidget(br_group_);
	auto *br_form = new QFormLayout(br_browser_panel_);
	br_form->setContentsMargins(0, 0, 0, 0);
	br_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
	br_form->setSpacing(8);

	br_local_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("BrowserIsLocalFile")), br_browser_panel_);
	br_local_check_->setChecked(initial.browser.is_local_file);
	br_form->addRow(QString(), br_local_check_);

	br_url_edit_ = new QLineEdit(QString::fromUtf8(initial.browser.url.c_str()), br_browser_panel_);
	br_url_edit_->setPlaceholderText("https://...");
	br_form->addRow(QString::fromUtf8(obs_module_text("BrowserUrl")), br_url_edit_);

	auto *br_file_row = new QHBoxLayout();
	br_file_row->setSpacing(4);
	br_file_edit_ = new QLineEdit(QString::fromUtf8(initial.browser.local_file.c_str()), br_browser_panel_);
	auto *br_browse = new QPushButton(QString::fromUtf8(obs_module_text("ItemBrowseBtn")), br_browser_panel_);
	configure_compact_text_btn(br_browse, th, 24, 11, 10, false);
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
	auto *br_tpl_btn = new QPushButton(QString::fromUtf8(obs_module_text("BrowserTemplateUseBtn")),
					   br_browser_panel_);
	configure_compact_text_btn(br_tpl_btn, th, 24, 11, 10, false);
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
	auto *br_open_html_btn = new QPushButton(QString::fromUtf8(obs_module_text("BrowserOpenHtmlBtn")),
						 br_browser_panel_);
	configure_compact_text_btn(br_open_html_btn, th, 24, 11, 10, false);
	QObject::connect(br_open_html_btn, &QPushButton::clicked, [this]() {
		open_browser_target_in_system(br_local_check_->isChecked(), br_url_edit_->text(), br_file_edit_->text());
	});
	auto update_br_fields = [this, br_open_html_btn]() {
		const bool is_local = br_local_check_->isChecked();
		br_url_edit_->setEnabled(!is_local);
		br_file_edit_->setEnabled(is_local);
		br_open_html_btn->setEnabled(
			can_open_browser_target(is_local, br_url_edit_->text(), br_file_edit_->text()));
	};
	update_br_fields();
	QObject::connect(br_local_check_, &QCheckBox::toggled, [update_br_fields](bool) { update_br_fields(); });
	QObject::connect(br_url_edit_, &QLineEdit::textChanged, [update_br_fields](const QString &) {
		update_br_fields();
	});
	QObject::connect(br_file_edit_, &QLineEdit::textChanged, [update_br_fields](const QString &) {
		update_br_fields();
	});
	br_tpl_row->addWidget(br_open_html_btn);
	br_tpl_row->addStretch(1);
	br_form->addRow(QString(), br_tpl_row);

	br_br_start_combo_ = new QComboBox(br_browser_panel_);
	br_br_start_combo_->addItem(QString::fromUtf8(obs_module_text("OverlayStartAutoShow")),
				    static_cast<int>(sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW));
	br_br_start_combo_->addItem(QString::fromUtf8(obs_module_text("OverlayStartManual")),
				    static_cast<int>(sm_template_start_behavior_t::SM_TPL_START_MANUAL));
	if (initial.browser.template_data.start_behavior == sm_template_start_behavior_t::SM_TPL_START_MANUAL) {
		if (const int bidx = br_br_start_combo_->findData(
			    static_cast<int>(sm_template_start_behavior_t::SM_TPL_START_MANUAL));
		    bidx >= 0) {
			br_br_start_combo_->setCurrentIndex(bidx);
		}
	}
	br_form->addRow(QString::fromUtf8(obs_module_text("OverlayStartBehaviorLabel")), br_br_start_combo_);

	br_br_delay_spin_ = new QDoubleSpinBox(br_browser_panel_);
	br_br_delay_spin_->setRange(0.0, 60.0);
	br_br_delay_spin_->setSingleStep(0.5);
	br_br_delay_spin_->setDecimals(1);
	br_br_delay_spin_->setSuffix(" s");
	br_br_delay_spin_->setSpecialValueText(QString::fromUtf8(obs_module_text("OverlayStartDelayImmediate")));
	br_br_delay_spin_->setToolTip(QString::fromUtf8(obs_module_text("OverlayStartDelayTooltip")));
	{
		const int ms = initial.browser.template_data.start_delay_ms >= 0
				       ? initial.browser.template_data.start_delay_ms
				       : SM_TPL_DEFAULT_START_DELAY_MS;
		br_br_delay_spin_->setValue(static_cast<double>(ms) / 1000.0);
	}
	br_form->addRow(QString::fromUtf8(obs_module_text("OverlayStartDelayLabel")), br_br_delay_spin_);

	br_root->addWidget(br_browser_panel_);

	// Shared Browser Layer canvas/render controls (visibility, resolution, FPS, transparency, audio, reload)
	auto *shared_form = new QFormLayout();
	shared_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
	shared_form->setSpacing(6);

	auto *vis_row = new QHBoxLayout();
	br_visible_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("BrowserVisible")), br_group_);
	br_visible_check_->setChecked(initial.browser.visible);
	vis_row->addWidget(br_visible_check_);
	if (on_reload_browser) {
		auto *br_reload_btn = new QPushButton(QString::fromUtf8(obs_module_text("BrowserReload")), br_group_);
		configure_compact_text_btn(br_reload_btn, th, 24, 11, 10, false);
		QObject::connect(br_reload_btn, &QPushButton::clicked, std::move(on_reload_browser));
		vis_row->addStretch(1);
		vis_row->addWidget(br_reload_btn);
	} else {
		vis_row->addStretch(1);
	}
	shared_form->addRow(QString(), vis_row);

	br_auto_res_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("BrowserAutoResolution")), br_group_);
	br_auto_res_check_->setChecked(initial.browser.auto_resolution);
	shared_form->addRow(QString(), br_auto_res_check_);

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
	shared_form->addRow(QString::fromUtf8(obs_module_text("SourceProfileBrowserResLabel")), res_row);

	auto *br_opts_row = new QHBoxLayout();
	br_opts_row->setSpacing(12);
	br_transparent_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("BrowserTransparent")), br_group_);
	br_transparent_check_->setChecked(initial.browser.transparent);
	br_audio_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("BrowserAudioEnabled")), br_group_);
	br_audio_check_->setChecked(initial.browser.audio_enabled);
	br_opts_row->addWidget(br_transparent_check_);
	br_opts_row->addWidget(br_audio_check_);
	br_opts_row->addStretch(1);
	shared_form->addRow(QString(), br_opts_row);
	br_root->addLayout(shared_form);

	auto sync_br_fields = [this, br_browse]() {
		const bool is_tpl = (sm_overlay_mode_from_int(br_mode_group_->checkedId()) ==
				     sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE);
		br_tpl_panel_->setVisible(is_tpl);
		br_browser_panel_->setVisible(!is_tpl);
		const bool loc = br_local_check_->isChecked();
		br_url_edit_->setEnabled(!loc);
		br_file_edit_->setEnabled(loc);
		br_browse->setEnabled(loc);
		const bool manual_res = !br_auto_res_check_->isChecked();
		br_width_spin_->setEnabled(manual_res);
		br_height_spin_->setEnabled(manual_res);
	};
	QObject::connect(br_mode_group_, &QButtonGroup::idClicked, [sync_br_fields](int) { sync_br_fields(); });
	QObject::connect(br_local_check_, &QCheckBox::toggled, sync_br_fields);
	QObject::connect(br_auto_res_check_, &QCheckBox::toggled, sync_br_fields);
	sync_br_fields();

	t4_layout->addWidget(br_group_);
	t4_layout->addStretch(1);
	tab4_scroll->setWidget(tab4);
	tabs->addTab(tab4_scroll, QString::fromUtf8(obs_module_text("SourceProfileTabBrowserLayer")));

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
	save_btn->setStyleSheet(make_dialog_primary_btn_style(th));
	QObject::connect(cancel_btn, &QPushButton::clicked, this, &QDialog::reject);
	QObject::connect(save_btn, &QPushButton::clicked, this, &QDialog::accept);
	btn_row->addWidget(cancel_btn);
	btn_row->addWidget(save_btn);
	root->addLayout(btn_row);
}

sm_source_profile_t sm_source_profile_dialog_t::result_profile() const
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
	p.stop_stream_on_playlist_end = stop_playlist_end_check_ && stop_playlist_end_check_->isChecked();
	if (stop_playlist_picker_)
		p.playlist_stop_stream_target = stop_playlist_picker_->collect_target();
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
	p.browser.overlay_mode = br_mode_group_ ? sm_overlay_mode_from_int(br_mode_group_->checkedId())
						: sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE;
	if (br_tpl_combo_ && br_tpl_combo_->count() > 0)
		p.browser.template_id = br_tpl_combo_->currentData().toString().toUtf8().toStdString();
	if (p.browser.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE) {
		if (br_tpl_editor_)
			p.browser.template_data = br_tpl_editor_->collect_data();
	} else {
		p.browser.template_data = profile_.browser.template_data;
		if (br_br_start_combo_) {
			p.browser.template_data.start_behavior =
				sm_template_start_behavior_from_int(br_br_start_combo_->currentData().toInt());
		}
		if (br_br_delay_spin_) {
			p.browser.template_data.start_delay_ms =
				static_cast<int>(std::lround(br_br_delay_spin_->value() * 1000.0));
		}
	}
	p.browser.visible = br_visible_check_ ? br_visible_check_->isChecked() : true;
	p.browser.is_local_file = br_local_check_ ? br_local_check_->isChecked() : false;
	p.browser.url = br_url_edit_ ? br_url_edit_->text().trimmed().toUtf8().constData() : std::string();
	p.browser.local_file = br_file_edit_ ? br_file_edit_->text().trimmed().toUtf8().constData() : std::string();
	p.browser.auto_resolution = br_auto_res_check_ ? br_auto_res_check_->isChecked() : true;
	p.browser.width = br_width_spin_ ? static_cast<uint32_t>(br_width_spin_->value()) : SM_DEFAULT_CANVAS_WIDTH;
	p.browser.height = br_height_spin_ ? static_cast<uint32_t>(br_height_spin_->value()) : SM_DEFAULT_CANVAS_HEIGHT;
	p.browser.fps = br_fps_spin_ ? sm_clamp_fps(br_fps_spin_->value()) : 30;
	p.browser.transparent = br_transparent_check_ ? br_transparent_check_->isChecked() : true;
	p.browser.audio_enabled = br_audio_check_ ? br_audio_check_->isChecked() : false;
	return p;
}

// ============================================================================
// sm_block_templates_dialog_t
// ============================================================================

sm_block_templates_dialog_t::sm_block_templates_dialog_t(std::function<void(const sm_block_template_t &)> on_insert,
							 QWidget *parent)
	: QDialog(parent), on_insert_(std::move(on_insert))
{
	setWindowTitle(QString::fromUtf8(obs_module_text("BlockTemplatesDialogTitle")));
	setMinimumSize(540, 410);

	const sm_theme_tokens_t th = sm_theme_from_widget(this);

	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(12, 12, 12, 12);
	root->setSpacing(10);

	list_ = new QListWidget(this);
	root->addWidget(list_, 2);

	empty_lbl_ = new QLabel(QString::fromUtf8(obs_module_text("BlockTemplatesEmptyHint")), this);
	empty_lbl_->setAlignment(Qt::AlignCenter);
	empty_lbl_->setWordWrap(true);
	empty_lbl_->setStyleSheet(QString("color: %1; padding: 16px;").arg(sm_qs(th.text_muted)));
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
	const QColor icon_col(sm_qs(th.text_secondary));
	const QString compact_style = make_compact_icon_btn_style(th);
	item_up_btn_ = new QPushButton(preview_group_);
	item_up_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Up, icon_col, 12));
	item_up_btn_->setIconSize(QSize(12, 12));
	item_up_btn_->setFixedSize(24, 24);
	item_up_btn_->setToolTip(QString::fromUtf8(obs_module_text("BlockTemplatesItemUpTooltip")));
	item_down_btn_ = new QPushButton(preview_group_);
	item_down_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Down, icon_col, 12));
	item_down_btn_->setIconSize(QSize(12, 12));
	item_down_btn_->setFixedSize(24, 24);
	item_down_btn_->setToolTip(QString::fromUtf8(obs_module_text("BlockTemplatesItemDownTooltip")));
	item_del_btn_ = new QPushButton(preview_group_);
	item_del_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Close, icon_col, 12));
	item_del_btn_->setIconSize(QSize(12, 12));
	item_del_btn_->setFixedSize(24, 24);
	item_del_btn_->setToolTip(QString::fromUtf8(obs_module_text("BlockTemplatesItemRemoveTooltip")));
	for (QPushButton *b : {item_up_btn_, item_down_btn_, item_del_btn_}) {
		b->setFocusPolicy(Qt::NoFocus);
		b->setCursor(Qt::PointingHandCursor);
		b->setStyleSheet(compact_style);
		prev_btns->addWidget(b);
	}
	prev_btns->addStretch(1);
	prev_layout->addLayout(prev_btns);
	root->addWidget(preview_group_, 1);

	auto *btn_row = new QHBoxLayout();
	insert_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("BlockTemplatesInsertBtn")), this);
	insert_btn_->setDefault(true);
	insert_btn_->setStyleSheet(make_dialog_primary_btn_style(th));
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
			QString::fromUtf8(obs_module_text("BlockTemplatesRenamePrompt")), QLineEdit::Normal, cur, &ok);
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
	QObject::connect(list_, &QListWidget::itemDoubleClicked, [this](QListWidgetItem *) { insert_btn_->click(); });

	btn_row->addWidget(duplicate_btn_);
	btn_row->addWidget(rename_btn_);
	btn_row->addWidget(delete_btn_);
	btn_row->addStretch(1);
	btn_row->addWidget(close_btn);
	btn_row->addWidget(insert_btn_);
	root->addLayout(btn_row);

	reload_list(0);
}

void sm_block_templates_dialog_t::move_template_item(int dir)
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

void sm_block_templates_dialog_t::remove_template_item()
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

void sm_block_templates_dialog_t::update_preview(int row, int select_item)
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
		preview_list_->setCurrentRow(std::clamp(select_item, 0, static_cast<int>(tpl.items.size()) - 1));
	}
}

void sm_block_templates_dialog_t::reload_list(int select_row)
{
	const bool dark = sm_theme_from_widget(this).is_dark;
	list_->clear();
	const sm_global_config_t cfg = sm_global_config_get();
	for (const auto &tpl : cfg.block_templates) {
		const QString label = QString("%1  (%2)")
					      .arg(QString::fromUtf8(tpl.name.c_str()),
						   QString::fromUtf8(obs_module_text("BlockTemplatesItemCount"))
							   .arg(static_cast<qulonglong>(tpl.items.size())));
		auto *item = new QListWidgetItem(make_color_swatch_icon(tpl.color_tag, dark), label);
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

// ============================================================================
// sm_create_source_dialog_t
// ============================================================================

sm_create_source_dialog_t::sm_create_source_dialog_t(const QString &default_scene, bool show_pin_check, QWidget *parent)
	: QDialog(parent)
{
	setWindowTitle(QString::fromUtf8(obs_module_text("CreateSourceDialogTitle")));
	setMinimumWidth(440);

	const sm_theme_tokens_t th = sm_theme_from_widget(this);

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
	const QString seg_style = make_dialog_seg_btn_style(th);
	auto add_role_btn = [&](const char *key, sm_source_role_t role, bool checked) {
		auto *b = new QPushButton(QString::fromUtf8(obs_module_text(key)), this);
		b->setCheckable(true);
		b->setChecked(checked);
		b->setFixedHeight(28);
		b->setStyleSheet(seg_style);
		fit_text_button_width(b, 11, true, 8, 6);
		role_group_->addButton(b, static_cast<int>(role));
		role_row->addWidget(b, 1);
	};
	add_role_btn("SourceProfileRoleSegments", sm_source_role_t::SM_ROLE_INDIVIDUAL, true);
	add_role_btn("SourceProfileRoleIntervals", sm_source_role_t::SM_ROLE_SEQUENCES, false);
	add_role_btn("SourceProfileRoleCustom", sm_source_role_t::SM_ROLE_CUSTOM, false);
	role_col->addLayout(role_row);

	role_desc_lbl_ = new QLabel(role_description_text(sm_source_role_t::SM_ROLE_INDIVIDUAL), this);
	role_desc_lbl_->setWordWrap(true);
	role_desc_lbl_->setStyleSheet(QString("color: %1; font-size: 11px;").arg(sm_qs(th.text_muted)));
	role_col->addWidget(role_desc_lbl_);
	QObject::connect(role_group_, &QButtonGroup::idClicked,
			 [this](int id) { role_desc_lbl_->setText(role_description_text(sm_source_role_from_int(id))); });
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
	ok_btn->setStyleSheet(make_dialog_primary_btn_style(th));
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

std::string sm_create_source_dialog_t::source_name() const
{
	return name_edit_->text().trimmed().toUtf8().constData();
}

std::string sm_create_source_dialog_t::scene_name() const
{
	return scene_combo_->currentData().toString().toUtf8().constData();
}

sm_source_role_t sm_create_source_dialog_t::role() const
{
	return sm_source_role_from_int(role_group_->checkedId());
}

bool sm_create_source_dialog_t::pin_as_tab() const
{
	return pin_check_ && pin_check_->isChecked();
}

// ============================================================================
// sm_global_settings_dialog_t
// ============================================================================

sm_global_settings_dialog_t::sm_global_settings_dialog_t(bool preview_hook_active, QWidget *parent) : QDialog(parent)
{
	setWindowTitle(QString::fromUtf8(obs_module_text("GlobalSettingsTitle")));
	setMinimumWidth(640);

	const sm_theme_tokens_t th = sm_theme_from_widget(this);

	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(12, 12, 12, 12);
	root->setSpacing(10);

	auto *tabs = new QTabWidget(this);

	// ---- Tab 1: General & Operation ----
	auto *tab_general_scroll = new QScrollArea(tabs);
	tab_general_scroll->setWidgetResizable(true);
	tab_general_scroll->setFrameShape(QFrame::NoFrame);
	tab_general_scroll->setStyleSheet("QScrollArea { background: transparent; border: none; }");
	auto *tab_general = new QWidget(tab_general_scroll);
	tab_general->setStyleSheet("background: transparent;");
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

	dock_tabs_auto_check_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("DockTabsIncludeAutoCheck")), interaction_group);
	iform->addRow(QString(), dock_tabs_auto_check_);

	hotkey_action_combo_ = new QComboBox(interaction_group);
	hotkey_action_combo_->addItem(QString::fromUtf8(obs_module_text("GlobalSettingsHotkeyPreview")), 0);
	hotkey_action_combo_->addItem(QString::fromUtf8(obs_module_text("GlobalSettingsHotkeyProgram")), 1);
	iform->addRow(QString::fromUtf8(obs_module_text("GlobalSettingsHotkeyActionLabel")), hotkey_action_combo_);

	auto *flags_row = new QHBoxLayout();
	flags_row->setSpacing(12);
	dock_shortcuts_check_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsDockKeyboardShortcuts")),
			      interaction_group);
	confirm_destructive_check_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsConfirmDestructive")), interaction_group);
	flags_row->addWidget(dock_shortcuts_check_);
	flags_row->addWidget(confirm_destructive_check_);
	flags_row->addStretch(1);
	iform->addRow(QString(), flags_row);
	gen_layout->addWidget(interaction_group);

	// Pinned Dock Tabs Manager
	tabs_mgr_group_ = new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsGroupTabs")), tab_general);
	auto *tm_layout = new QVBoxLayout(tabs_mgr_group_);
	tm_layout->setSpacing(6);
	auto *tm_hint = new QLabel(QString::fromUtf8(obs_module_text("GlobalSettingsTabsHint")), tabs_mgr_group_);
	tm_hint->setWordWrap(true);
	tm_hint->setStyleSheet(QString("color: %1; font-size: 11px;").arg(sm_qs(th.text_muted)));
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
	tab_up_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("GlobalSettingsTabsUpBtn")), tabs_mgr_group_);
	tab_down_btn_ =
		new QPushButton(QString::fromUtf8(obs_module_text("GlobalSettingsTabsDownBtn")), tabs_mgr_group_);
	tab_del_btn_ =
		new QPushButton(QString::fromUtf8(obs_module_text("GlobalSettingsTabsRemoveBtn")), tabs_mgr_group_);
	for (QPushButton *b : {tab_ren_btn_, tab_up_btn_, tab_down_btn_, tab_del_btn_}) {
		configure_compact_text_btn(b, th, 24, 11, 10, false);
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
			std::swap(working_tabs_[static_cast<size_t>(row)], working_tabs_[static_cast<size_t>(row - 1)]);
			refresh_tabs_list_widget(row - 1);
		}
	});
	QObject::connect(tab_down_btn_, &QPushButton::clicked, [this]() {
		const int row = tabs_list_->currentRow();
		if (row >= 0 && static_cast<size_t>(row + 1) < working_tabs_.size()) {
			std::swap(working_tabs_[static_cast<size_t>(row)], working_tabs_[static_cast<size_t>(row + 1)]);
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

	auto *bottom_groups = new QHBoxLayout();
	bottom_groups->setSpacing(10);

	auto *countdown_group =
		new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsCountdownGroup")), tab_general);
	auto *cd_form = new QFormLayout(countdown_group);
	countdown_warn_spin_ = new QSpinBox(countdown_group);
	countdown_warn_spin_->setRange(0, 300);
	countdown_warn_spin_->setSuffix(" s");
	cd_form->addRow(QString::fromUtf8(obs_module_text("GlobalSettingsCountdownWarnLabel")), countdown_warn_spin_);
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
	stop_on_leave_check_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsStopOnSceneLeave")), safety_group);
	safety_layout->addWidget(stop_on_leave_check_);
	preload_next_check_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsPreloadNextVideo")), safety_group);
	safety_layout->addWidget(preload_next_check_);
	safety_strict_check_ = new QCheckBox(QString::fromUtf8(obs_module_text("SafetyStrictMode")), safety_group);
	safety_layout->addWidget(safety_strict_check_);
	safety_layout->addStretch(1);
	bottom_groups->addWidget(safety_group, 1);

	gen_layout->addLayout(bottom_groups);

	auto *stop_stream_group =
		new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsStopStreamGroup")), tab_general);
	stop_stream_group->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
	auto *ss_layout = new QVBoxLayout(stop_stream_group);
	ss_layout->setSpacing(6);
	auto *ss_desc =
		new QLabel(QString::fromUtf8(obs_module_text("GlobalSettingsStopStreamDesc")), stop_stream_group);
	ss_desc->setWordWrap(true);
	ss_desc->setStyleSheet(QString("color: %1; font-size: 11px;").arg(sm_qs(th.text_muted)));
	ss_layout->addWidget(ss_desc);

	stop_stream_picker_ = new sm_stop_stream_target_picker_t(false, stop_stream_group);
	ss_layout->addWidget(stop_stream_picker_);

	auto *ss_live_row = new QHBoxLayout();
	ss_live_row->setSpacing(6);
	stop_stream_live_lbl_ = new QLabel(format_live_streams_summary(), stop_stream_group);
	stop_stream_live_lbl_->setWordWrap(true);
	stop_stream_live_lbl_->setStyleSheet(QString("color: %1; font-size: 11px;").arg(sm_qs(th.text_secondary)));
	auto *ss_live_ref_btn =
		new QPushButton(QString::fromUtf8(obs_module_text("StopStreamRefreshBtn")), stop_stream_group);
	configure_compact_text_btn(ss_live_ref_btn, th, 22, 10, 8, false);
	QObject::connect(ss_live_ref_btn, &QPushButton::clicked, [this]() {
		if (stop_stream_live_lbl_)
			stop_stream_live_lbl_->setText(format_live_streams_summary());
		if (stop_stream_picker_)
			stop_stream_picker_->refresh_outputs(stop_stream_picker_->collect_target().targets);
	});
	ss_live_row->addWidget(stop_stream_live_lbl_, 1);
	ss_live_row->addWidget(ss_live_ref_btn);
	ss_layout->addLayout(ss_live_row);
	gen_layout->addWidget(stop_stream_group);

	gen_layout->addStretch(1);
	tab_general_scroll->setWidget(tab_general);
	tabs->addTab(tab_general_scroll, QString::fromUtf8(obs_module_text("GlobalSettingsTabGeneral")));

	// ---- Tab 2: Dock Appearance ----
	auto *tab_appear_scroll = new QScrollArea(tabs);
	tab_appear_scroll->setWidgetResizable(true);
	tab_appear_scroll->setFrameShape(QFrame::NoFrame);
	tab_appear_scroll->setStyleSheet("QScrollArea { background: transparent; border: none; }");
	auto *tab_appear = new QWidget(tab_appear_scroll);
	tab_appear->setStyleSheet("background: transparent;");
	auto *appear_layout = new QVBoxLayout(tab_appear);
	appear_layout->setSpacing(8);

	auto *top_bar = new QHBoxLayout();
	top_bar->setSpacing(6);
	top_bar->addWidget(new QLabel(QString::fromUtf8(obs_module_text("GlobalSettingsDensityLabel")), tab_appear));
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
	configure_compact_text_btn(preset_full_btn, th, 24, 11, 10, false);
	auto *preset_compact_btn =
		new QPushButton(QString::fromUtf8(obs_module_text("GlobalSettingsPresetCompactLive")), tab_appear);
	configure_compact_text_btn(preset_compact_btn, th, 24, 11, 10, false);
	QObject::connect(preset_full_btn, &QPushButton::clicked,
			 [this]() { apply_appearance_to_checks(sm_dock_appearance_preset_full()); });
	QObject::connect(preset_compact_btn, &QPushButton::clicked,
			 [this]() { apply_appearance_to_checks(sm_dock_appearance_preset_compact_live()); });
	top_bar->addWidget(preset_full_btn);
	top_bar->addWidget(preset_compact_btn);
	appear_layout->addLayout(top_bar);

	auto *grp_player =
		new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsAppearPlayerGroup")), tab_appear);
	auto *g_player = new QGridLayout(grp_player);
	g_player->setSpacing(5);
	chk_show_player_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowPlayerCard")), grp_player);
	chk_show_send_pgm_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowSendProgramBtn")), grp_player);
	chk_show_overlay_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowOverlayRow")), grp_player);
	chk_show_vu_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowVuMeter")), grp_player);
	chk_show_countdown_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowCountdown")), grp_player);
	chk_show_next_indicator_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowNextIndicator")), grp_player);
	std::vector<QCheckBox *> player_checks = {
		chk_show_player_,   chk_show_send_pgm_,       chk_show_overlay_,
		chk_show_vu_,       chk_show_countdown_,      chk_show_next_indicator_,
	};
#if defined(SM_ENABLE_CUE_PREVIEW)
	chk_show_cue_preview_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowCuePreview")), grp_player);
	player_checks.push_back(chk_show_cue_preview_);
#endif
	for (size_t i = 0; i < player_checks.size(); ++i)
		g_player->addWidget(player_checks[i], static_cast<int>(i / 2), static_cast<int>(i % 2));
	appear_layout->addWidget(grp_player);

	auto *grp_toolbar =
		new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsAppearToolbarGroup")), tab_appear);
	auto *g_toolbar = new QGridLayout(grp_toolbar);
	g_toolbar->setSpacing(5);
	chk_show_list_modes_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowListModes")), grp_toolbar);
	chk_show_search_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowSearchBar")), grp_toolbar);
	chk_show_io_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowImportExport")), grp_toolbar);
	chk_show_rundown_footer_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowRundownFooter")), grp_toolbar);
	g_toolbar->addWidget(chk_show_list_modes_, 0, 0);
	g_toolbar->addWidget(chk_show_search_, 0, 1);
	g_toolbar->addWidget(chk_show_io_, 1, 0);
	g_toolbar->addWidget(chk_show_rundown_footer_, 1, 1);
	appear_layout->addWidget(grp_toolbar);

	auto *grp_list = new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsAppearListGroup")), tab_appear);
	auto *g_list = new QGridLayout(grp_list);
	g_list->setSpacing(5);
	chk_show_row_index_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowRowIndex")), grp_list);
	chk_show_color_tags_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowColorTags")), grp_list);
	chk_show_row_meta_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowRowMetadata")), grp_list);
	chk_show_row_duration_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowRowDuration")), grp_list);
	chk_show_played_state_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowPlayedState")), grp_list);
	chk_show_row_pgm_ = new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsShowRowPgmBtn")), grp_list);
	std::vector<QCheckBox *> list_checks = {
		chk_show_row_index_,    chk_show_color_tags_,   chk_show_row_meta_,
		chk_show_row_duration_, chk_show_played_state_, chk_show_row_pgm_,
	};
	for (size_t i = 0; i < list_checks.size(); ++i)
		g_list->addWidget(list_checks[i], static_cast<int>(i / 2), static_cast<int>(i % 2));
	appear_layout->addWidget(grp_list);

	auto *grp_expand =
		new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsAppearExpandGroup")), tab_appear);
	auto *g_expand = new QGridLayout(grp_expand);
	g_expand->setSpacing(5);
	chk_expand_thumb_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsExpandShowThumbnail")), grp_expand);
	chk_expand_full_title_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsExpandFullTitle")), grp_expand);
	chk_expand_tech_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsExpandShowTechInfo")), grp_expand);
	chk_expand_timing_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsExpandShowTimingAudio")), grp_expand);
	chk_expand_auto_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsExpandShowAutomations")), grp_expand);
	chk_expand_note_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsExpandShowNote")), grp_expand);
	chk_expand_filename_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsExpandShowFilename")), grp_expand);
	chk_expand_queue_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsExpandShowQueueStatus")), grp_expand);
	chk_expand_hide_meta_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsExpandHideCompactMeta")), grp_expand);
	chk_expand_overlay_controls_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsExpandShowOverlayControls")), grp_expand);
	std::vector<QCheckBox *> expand_checks = {
		chk_expand_thumb_,   chk_expand_full_title_, chk_expand_tech_,
		chk_expand_timing_,  chk_expand_auto_,       chk_expand_note_,
		chk_expand_filename_, chk_expand_queue_,     chk_expand_hide_meta_,
		chk_expand_overlay_controls_,
	};
	for (size_t i = 0; i < expand_checks.size(); ++i)
		g_expand->addWidget(expand_checks[i], static_cast<int>(i / 2), static_cast<int>(i % 2));
	appear_layout->addWidget(grp_expand);

	appear_layout->addStretch(1);
	tab_appear_scroll->setWidget(tab_appear);
	tabs->addTab(tab_appear_scroll, QString::fromUtf8(obs_module_text("GlobalSettingsTabAppearance")));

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
		QString("padding: 6px 8px; border-radius: 4px; background-color: %1; font-size: 11px; color: %2;")
			.arg(sm_qs(th.surface_card), sm_qs(th.text_muted)));
	status_lbl->setWordWrap(true);
	dnd_form->addRow(status_lbl);

	mode_combo_ = new QComboBox(dnd_group);
	mode_combo_->addItem(QString::fromUtf8(obs_module_text("DropModeStreamMediaDefault")),
			     static_cast<int>(sm_drop_mode_t::SM_DROP_MODE_STREAM_MEDIA_DEFAULT));
	mode_combo_->addItem(QString::fromUtf8(obs_module_text("DropModePreserveObs")),
			     static_cast<int>(sm_drop_mode_t::SM_DROP_MODE_PRESERVE_OBS));
	mode_combo_->addItem(QString::fromUtf8(obs_module_text("DropModeAsk")),
			     static_cast<int>(sm_drop_mode_t::SM_DROP_MODE_ASK));
	dnd_form->addRow(QString::fromUtf8(obs_module_text("DropPreviewModeLabel")), mode_combo_);

	preview_action_combo_ = new QComboBox(dnd_group);
	preview_action_combo_->addItem(QString::fromUtf8(obs_module_text("DockPreviewActionAddAndPlay")),
				       static_cast<int>(sm_preview_drop_action_t::SM_PREVIEW_DROP_ADD_AND_PLAY));
	preview_action_combo_->addItem(QString::fromUtf8(obs_module_text("DockPreviewActionAddOnly")),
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

	auto *audio_group = new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsAudioGroup")), tab_audio);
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
	audio_form->addRow(QString::fromUtf8(obs_module_text("GlobalSettingsAudioAntiPopMsLabel")), anti_pop_spin_);

	QObject::connect(anti_pop_check_, &QCheckBox::toggled, anti_pop_spin_, &QSpinBox::setEnabled);

	forward_browser_audio_check_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsAudioForwardBrowserCheck")),
			      audio_group);
	audio_form->addRow(forward_browser_audio_check_);

	audio_tab_layout->addWidget(audio_group);

	auto *lufs_group = new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsAudioNormGroup")), tab_audio);
	auto *lufs_form = new QFormLayout(lufs_group);
	lufs_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
	lufs_form->setSpacing(8);

	audio_norm_check_ =
		new QCheckBox(QString::fromUtf8(obs_module_text("GlobalSettingsAudioNormCheck")), lufs_group);
	lufs_form->addRow(audio_norm_check_);

	audio_target_lufs_combo_ = new QComboBox(lufs_group);
	audio_target_lufs_combo_->addItem(QString::fromUtf8(obs_module_text("GlobalSettingsLufsTarget23")), -23.0);
	audio_target_lufs_combo_->addItem(QString::fromUtf8(obs_module_text("GlobalSettingsLufsTarget18")), -18.0);
	audio_target_lufs_combo_->addItem(QString::fromUtf8(obs_module_text("GlobalSettingsLufsTarget16")), -16.0);
	audio_target_lufs_combo_->addItem(QString::fromUtf8(obs_module_text("GlobalSettingsLufsTarget14")), -14.0);
	lufs_form->addRow(QString::fromUtf8(obs_module_text("GlobalSettingsAudioTargetLufsLabel")),
			  audio_target_lufs_combo_);

	audio_max_gain_spin_ = new QDoubleSpinBox(lufs_group);
	audio_max_gain_spin_->setRange(0.0, 24.0);
	audio_max_gain_spin_->setDecimals(1);
	audio_max_gain_spin_->setSingleStep(1.0);
	audio_max_gain_spin_->setSuffix(" dB");
	lufs_form->addRow(QString::fromUtf8(obs_module_text("GlobalSettingsAudioMaxGainLabel")),
			  audio_max_gain_spin_);

	auto *lufs_hint = new QLabel(QString::fromUtf8(obs_module_text("GlobalSettingsAudioNormHint")), lufs_group);
	lufs_hint->setWordWrap(true);
	lufs_hint->setStyleSheet(QString("color: %1; font-size: 11px;").arg(sm_qs(th.text_muted)));
	lufs_form->addRow(lufs_hint);
	audio_tab_layout->addWidget(lufs_group);

	auto *fade_group = new QGroupBox(QString::fromUtf8(obs_module_text("GlobalSettingsAudioFadeGroup")), tab_audio);
	auto *fade_form = new QFormLayout(fade_group);
	fade_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
	fade_form->setSpacing(8);

	audio_fade_out_spin_ = new QSpinBox(fade_group);
	audio_fade_out_spin_->setRange(0, 2000);
	audio_fade_out_spin_->setSingleStep(50);
	audio_fade_out_spin_->setSuffix(" ms");
	audio_fade_out_spin_->setSpecialValueText(QString::fromUtf8(obs_module_text("GlobalSettingsAudioFadeOff")));
	fade_form->addRow(QString::fromUtf8(obs_module_text("GlobalSettingsAudioFadeMsLabel")),
			  audio_fade_out_spin_);

	auto *fade_hint = new QLabel(QString::fromUtf8(obs_module_text("GlobalSettingsAudioFadeHint")), fade_group);
	fade_hint->setWordWrap(true);
	fade_hint->setStyleSheet(QString("color: %1; font-size: 11px;").arg(sm_qs(th.text_muted)));
	fade_form->addRow(fade_hint);
	audio_tab_layout->addWidget(fade_group);

	audio_tab_layout->addStretch(1);
	tabs->addTab(tab_audio, QString::fromUtf8(obs_module_text("GlobalSettingsTabAudio")));

	root->addWidget(tabs, 1);

	auto *btn_row = new QHBoxLayout();
	auto *restore_btn = new QPushButton(QString::fromUtf8(obs_module_text("GlobalSettingsRestoreDefaults")), this);
	QObject::connect(restore_btn, &QPushButton::clicked, [this]() {
		sm_global_config_t defaults;
		const sm_global_config_t cur = sm_global_config_get();
		defaults.dock_scene_name = cur.dock_scene_name;
		defaults.dock_source_uuid = cur.dock_source_uuid;
		defaults.dock_tabs = working_tabs_;
		defaults.block_templates = cur.block_templates;
		defaults.overlay_templates = cur.overlay_templates;
		load_config_into_ui(defaults);
	});
	btn_row->addWidget(restore_btn);
	btn_row->addStretch(1);

	auto *cancel_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemCancelBtn")), this);
	auto *save_btn = new QPushButton(QString::fromUtf8(obs_module_text("ItemSaveBtn")), this);
	save_btn->setDefault(true);
	save_btn->setStyleSheet(make_dialog_primary_btn_style(th));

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
		updated.hotkey_play_to_program = (hotkey_action_combo_->currentData().toInt() == 1);
		updated.dock_keyboard_shortcuts = dock_shortcuts_check_->isChecked();
		updated.confirm_destructive_actions = confirm_destructive_check_->isChecked();
		updated.stop_on_scene_leave = stop_on_leave_check_->isChecked();
		updated.preload_next_video = preload_next_check_->isChecked();
		updated.safety_strict_mode = safety_strict_check_->isChecked();
		if (stop_stream_picker_)
			updated.stop_stream_default_target = stop_stream_picker_->collect_target();
		updated.countdown_warn_sec = sm_clamp_countdown_sec(countdown_warn_spin_->value());
		updated.countdown_critical_sec = sm_clamp_countdown_sec(countdown_crit_spin_->value());
		updated.audio_anti_pop_enabled = anti_pop_check_->isChecked();
		updated.audio_anti_pop_ms = sm_clamp_anti_pop_ms(anti_pop_spin_->value());
		updated.audio_forward_browser = forward_browser_audio_check_->isChecked();
		updated.audio_normalize_enabled = audio_norm_check_->isChecked();
		updated.audio_target_lufs = sm_clamp_target_lufs(audio_target_lufs_combo_->currentData().toDouble());
		updated.audio_max_gain_db = sm_clamp_max_gain_db(audio_max_gain_spin_->value());
		updated.audio_fade_out_ms = sm_clamp_fade_out_ms(audio_fade_out_spin_->value());

		updated.dock_appearance.density = sm_dock_density_from_int(density_combo_->currentData().toInt());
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
		updated.dock_appearance.show_played_state = chk_show_played_state_->isChecked();
		updated.dock_appearance.show_color_tags = chk_show_color_tags_->isChecked();
		updated.dock_appearance.show_next_indicator = chk_show_next_indicator_->isChecked();
		updated.dock_appearance.expand_show_thumbnail = chk_expand_thumb_->isChecked();
		updated.dock_appearance.expand_full_title = chk_expand_full_title_->isChecked();
		updated.dock_appearance.expand_show_tech_info = chk_expand_tech_->isChecked();
		updated.dock_appearance.expand_show_timing_audio = chk_expand_timing_->isChecked();
		updated.dock_appearance.expand_show_automations = chk_expand_auto_->isChecked();
		updated.dock_appearance.expand_show_note = chk_expand_note_->isChecked();
		updated.dock_appearance.expand_show_filename = chk_expand_filename_->isChecked();
		updated.dock_appearance.expand_show_queue_status = chk_expand_queue_->isChecked();
		updated.dock_appearance.expand_hide_compact_meta = chk_expand_hide_meta_->isChecked();
		updated.dock_appearance.expand_show_overlay_controls = chk_expand_overlay_controls_->isChecked();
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

void sm_global_settings_dialog_t::refresh_tabs_list_widget(int select_row)
{
	if (!tabs_list_)
		return;
	tabs_list_->clear();
	for (const auto &t : working_tabs_) {
		QString lbl = QString("%1  —  %2")
				      .arg(QString::fromUtf8(t.title.c_str()), QString::fromUtf8(t.scene_name.c_str()));
		if (!t.block_id.empty())
			lbl += "  [Bloco]";
		tabs_list_->addItem(lbl);
	}
	const bool has_tabs = !working_tabs_.empty();
	if (!has_tabs) {
		auto *empty_it = new QListWidgetItem(QString::fromUtf8(obs_module_text("GlobalSettingsTabsEmpty")));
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

void sm_global_settings_dialog_t::apply_appearance_to_checks(const sm_dock_appearance_t &a)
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
	chk_show_played_state_->setChecked(a.show_played_state);
	chk_show_color_tags_->setChecked(a.show_color_tags);
	chk_show_next_indicator_->setChecked(a.show_next_indicator);
	chk_expand_thumb_->setChecked(a.expand_show_thumbnail);
	chk_expand_full_title_->setChecked(a.expand_full_title);
	chk_expand_tech_->setChecked(a.expand_show_tech_info);
	chk_expand_timing_->setChecked(a.expand_show_timing_audio);
	chk_expand_auto_->setChecked(a.expand_show_automations);
	chk_expand_note_->setChecked(a.expand_show_note);
	chk_expand_filename_->setChecked(a.expand_show_filename);
	chk_expand_queue_->setChecked(a.expand_show_queue_status);
	chk_expand_hide_meta_->setChecked(a.expand_hide_compact_meta);
	chk_expand_overlay_controls_->setChecked(a.expand_show_overlay_controls);
#if defined(SM_ENABLE_CUE_PREVIEW)
	if (chk_show_cue_preview_)
		chk_show_cue_preview_->setChecked(a.show_cue_preview);
#endif
}

void sm_global_settings_dialog_t::load_config_into_ui(const sm_global_config_t &cfg)
{
	working_tabs_ = cfg.dock_tabs;
	refresh_tabs_list_widget(0);

	if (const int idx = dock_mode_combo_->findData(static_cast<int>(cfg.dock_mode)); idx >= 0)
		dock_mode_combo_->setCurrentIndex(idx);
	dock_tabs_auto_check_->setChecked(cfg.dock_tabs_include_auto);
	dock_tabs_auto_check_->setVisible(cfg.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_TABS);

	if (const int idx = mode_combo_->findData(static_cast<int>(cfg.drop_mode)); idx >= 0)
		mode_combo_->setCurrentIndex(idx);
	if (const int idx = preview_action_combo_->findData(static_cast<int>(cfg.preview_drop_action)); idx >= 0)
		preview_action_combo_->setCurrentIndex(idx);
	prefer_sm_check_->setChecked(cfg.prefer_stream_media);

	hotkey_action_combo_->setCurrentIndex(cfg.hotkey_play_to_program ? 1 : 0);
	dock_shortcuts_check_->setChecked(cfg.dock_keyboard_shortcuts);
	confirm_destructive_check_->setChecked(cfg.confirm_destructive_actions);
	stop_on_leave_check_->setChecked(cfg.stop_on_scene_leave);
	preload_next_check_->setChecked(cfg.preload_next_video);
	safety_strict_check_->setChecked(cfg.safety_strict_mode);
	if (stop_stream_picker_)
		stop_stream_picker_->set_target(cfg.stop_stream_default_target);
	if (stop_stream_live_lbl_)
		stop_stream_live_lbl_->setText(format_live_streams_summary());

	countdown_warn_spin_->setValue(sm_clamp_countdown_sec(cfg.countdown_warn_sec));
	countdown_crit_spin_->setValue(sm_clamp_countdown_sec(cfg.countdown_critical_sec));

	anti_pop_check_->setChecked(cfg.audio_anti_pop_enabled);
	anti_pop_spin_->setValue(sm_clamp_anti_pop_ms(cfg.audio_anti_pop_ms));
	anti_pop_spin_->setEnabled(cfg.audio_anti_pop_enabled);
	forward_browser_audio_check_->setChecked(cfg.audio_forward_browser);
	audio_norm_check_->setChecked(cfg.audio_normalize_enabled);
	{
		int best_idx = 2; // default -16.0 LUFS
		double best_diff = 999.0;
		const double t = sm_clamp_target_lufs(cfg.audio_target_lufs);
		for (int i = 0; i < audio_target_lufs_combo_->count(); ++i) {
			const double d = std::fabs(audio_target_lufs_combo_->itemData(i).toDouble() - t);
			if (d < best_diff) {
				best_diff = d;
				best_idx = i;
			}
		}
		audio_target_lufs_combo_->setCurrentIndex(best_idx);
	}
	audio_max_gain_spin_->setValue(sm_clamp_max_gain_db(cfg.audio_max_gain_db));
	audio_fade_out_spin_->setValue(sm_clamp_fade_out_ms(cfg.audio_fade_out_ms));

	apply_appearance_to_checks(cfg.dock_appearance);
}

} // namespace sm

#endif // SM_HAS_OBS && SM_HAS_FRONTEND && SM_HAS_QT && !SM_STANDALONE_TESTS
