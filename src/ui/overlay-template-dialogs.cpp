/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "ui/overlay-template-dialogs.h"

#if defined(SM_HAS_OBS) && defined(SM_HAS_FRONTEND) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

#include "stream-media.h"
#include "ui/theme.h"

#include <QCheckBox>
#include <QColor>
#include <QColorDialog>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QSplitter>
#include <QTextCursor>
#include <QTextOption>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

#include <obs-module.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace sm {

namespace {

QString sm_tr(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

void sm_silent_notice(QWidget *parent, const QString &title, const QString &text)
{
	QMessageBox box(parent);
	box.setIcon(QMessageBox::NoIcon);
	box.setWindowTitle(title);
	box.setText(text);
	box.setStandardButtons(QMessageBox::Ok);
	box.exec();
}

bool sm_silent_confirm(QWidget *parent, const QString &title, const QString &text)
{
	QMessageBox box(parent);
	box.setIcon(QMessageBox::NoIcon);
	box.setWindowTitle(title);
	box.setText(text);
	box.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
	box.setDefaultButton(QMessageBox::No);
	return box.exec() == QMessageBox::Yes;
}

void split_select_option(const std::string &raw, std::string *out_val, std::string *out_lbl)
{
	const size_t sep = raw.find('|');
	if (sep == std::string::npos) {
		*out_val = raw;
		*out_lbl = raw;
	} else {
		*out_val = raw.substr(0, sep);
		*out_lbl = raw.substr(sep + 1);
	}
}

void style_color_swatch(QPushButton *btn, const QString &hex)
{
	const QColor c(hex);
	const QString bg = c.isValid() ? c.name() : QString("#2563eb");
	btn->setStyleSheet(QString("QPushButton { background-color: %1; border: 1px solid rgba(255,255,255,0.28); "
				   "border-radius: 4px; padding: 0px; margin: 0px; min-width: 0px; min-height: 0px; }")
				   .arg(bg));
}

sm_template_slot_data_t &ensure_slot_data(sm_template_data_t *data, const std::string &slot_key)
{
	for (auto &sl : data->slot_list) {
		if (sl.slot_key == slot_key)
			return sl;
	}
	sm_template_slot_data_t created;
	created.slot_key = slot_key;
	data->slot_list.push_back(std::move(created));
	return data->slot_list.back();
}

const sm_template_slot_def_t *find_slot_def(const sm_overlay_template_def_t &def, const std::string &slot_key)
{
	for (const auto &s : def.slot_list) {
		if (s.key == slot_key)
			return &s;
	}
	return nullptr;
}

class sm_template_entry_editor_dialog_t : public QDialog {
public:
	sm_template_entry_editor_dialog_t(const sm_overlay_template_def_t &tpl_def, const std::string &slot_key,
					  const sm_template_entry_t &initial_entry,
					  const sm_template_data_t &all_data, QWidget *parent = nullptr)
		: QDialog(parent), tpl_def_(tpl_def), slot_key_(slot_key), entry_(initial_entry)
	{
		if (entry_.id.empty())
			entry_.id = sm_generate_uuid();

		const sm_template_slot_def_t *slot_def = find_slot_def(tpl_def_, slot_key_);
		setWindowTitle(sm_tr("OverlayEntryEditorTitle") +
			       (slot_def ? (" — " + QString::fromUtf8(slot_def->label.c_str())) : QString()));
		setMinimumWidth(460);

		auto *root = new QVBoxLayout(this);
		root->setSpacing(10);

		auto *fields_group = new QGroupBox(sm_tr("OverlayEntryFieldsGroup"), this);
		auto *form = new QFormLayout(fields_group);
		form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

		if (slot_def && !slot_def->subfields.empty()) {
			for (const auto &sf : slot_def->subfields) {
				const std::string cur = sm_template_entry_get_value(entry_, sf.key, sf.default_value);
				field_widget_t fw;
				fw.key = sf.key;
				fw.type = sf.type;
				const QString lbl = QString::fromUtf8(sf.label.c_str()) + (sf.required ? " *" : "");

				if (sf.type == sm_template_field_type_t::Bool) {
					fw.check = new QCheckBox(QString::fromUtf8(sf.label.c_str()), fields_group);
					fw.check->setChecked(cur == "true" || cur == "1");
					form->addRow(QString(), fw.check);
				} else if (sf.type == sm_template_field_type_t::Select) {
					fw.combo = new QComboBox(fields_group);
					int sel_idx = 0;
					for (size_t i = 0; i < sf.select_options.size(); ++i) {
						std::string val, disp;
						split_select_option(sf.select_options[i], &val, &disp);
						fw.combo->addItem(QString::fromUtf8(disp.c_str()),
								  QString::fromUtf8(val.c_str()));
						if (val == cur)
							sel_idx = static_cast<int>(i);
					}
					fw.combo->setCurrentIndex(sel_idx);
					form->addRow(lbl, fw.combo);
				} else if (sf.type == sm_template_field_type_t::Color) {
					auto *row = new QHBoxLayout();
					row->setContentsMargins(0, 0, 0, 0);
					row->setSpacing(6);
					fw.line = new QLineEdit(QString::fromUtf8(cur.empty() ? "#2563eb" : cur.c_str()),
								fields_group);
					fw.line->setFixedWidth(150);
					auto *swatch = new QPushButton(fields_group);
					swatch->setFixedSize(28, 26);
					swatch->setCursor(Qt::PointingHandCursor);
					swatch->setFocusPolicy(Qt::NoFocus);
					style_color_swatch(swatch, fw.line->text());
					QObject::connect(fw.line, &QLineEdit::textChanged,
							 [swatch](const QString &t) { style_color_swatch(swatch, t); });
					QObject::connect(swatch, &QPushButton::clicked, [this, le = fw.line, swatch]() {
						const QColor c = QColorDialog::getColor(QColor(le->text()), this);
						if (c.isValid()) {
							le->setText(c.name());
							style_color_swatch(swatch, c.name());
						}
					});
					row->addWidget(fw.line);
					row->addWidget(swatch);
					row->addStretch(1);
					form->addRow(lbl, row);
				} else if (sf.type == sm_template_field_type_t::ImageUrl) {
					auto *row = new QHBoxLayout();
					fw.line = new QLineEdit(QString::fromUtf8(cur.c_str()), fields_group);
					fw.line->setPlaceholderText(QString::fromUtf8(sf.placeholder.c_str()));
					auto *browse = new QPushButton(sm_tr("ItemBrowseBtn"), fields_group);
					configure_compact_text_btn(browse, sm_theme_from_widget(fields_group), 26, 11, 10,
								   false);
					QObject::connect(browse, &QPushButton::clicked, [this, le = fw.line]() {
						const QString f = QFileDialog::getOpenFileName(
							this, sm_tr("OverlayBrowseImageTitle"), le->text(),
							"Images (*.png *.jpg *.jpeg *.webp *.svg *.gif);;All (*.*)");
						if (!f.isEmpty())
							le->setText(f);
					});
					row->addWidget(fw.line, 1);
					row->addWidget(browse);
					form->addRow(lbl, row);
				} else {
					fw.line = new QLineEdit(QString::fromUtf8(cur.c_str()), fields_group);
					fw.line->setPlaceholderText(QString::fromUtf8(sf.placeholder.c_str()));
					form->addRow(lbl, fw.line);
				}
				field_widgets_.push_back(fw);
			}
		} else {
			field_widget_t fw;
			fw.key = "text";
			fw.type = sm_template_field_type_t::Text;
			fw.line = new QLineEdit(QString::fromUtf8(sm_template_entry_get_value(entry_, "text").c_str()),
						fields_group);
			form->addRow(sm_tr("OverlayEntryValueLabel"), fw.line);
			field_widgets_.push_back(fw);
		}

		label_override_edit_ = new QLineEdit(QString::fromUtf8(entry_.label_override.c_str()), fields_group);
		label_override_edit_->setPlaceholderText(sm_tr("OverlayEntryLabelOverridePlaceholder"));
		form->addRow(sm_tr("OverlayEntryLabelOverride"), label_override_edit_);
		root->addWidget(fields_group);

		// Optional bidirectional Links section (one dropdown per other slot that has entries)
		const auto existing_links = sm_template_collect_bidirectional_links(all_data, slot_key_, entry_.id);
		auto *links_group = new QGroupBox(sm_tr("OverlayEntryLinksGroup"), this);
		auto *links_form = new QFormLayout(links_group);
		links_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
		bool any_other_slot_has_entries = false;
		for (const auto &other_slot : all_data.slot_list) {
			if (other_slot.slot_key == slot_key_ || other_slot.entries.empty())
				continue;
			any_other_slot_has_entries = true;
			const sm_template_slot_def_t *other_def = find_slot_def(tpl_def_, other_slot.slot_key);
			auto *combo = new QComboBox(links_group);
			combo->addItem(sm_tr("OverlayLinkNoneOption"), QString());

			std::string prelinked_id;
			for (const auto &lk : existing_links) {
				if (lk.target_slot_key == other_slot.slot_key) {
					prelinked_id = lk.target_entry_id;
					break;
				}
			}

			int sel = 0;
			for (size_t i = 0; i < other_slot.entries.size(); ++i) {
				const auto &oe = other_slot.entries[i];
				const std::string disp = sm_template_format_entry_label(other_def, oe);
				combo->addItem(QString::fromUtf8(disp.c_str()), QString::fromUtf8(oe.id.c_str()));
				if (!prelinked_id.empty() && oe.id == prelinked_id)
					sel = static_cast<int>(i + 1);
			}
			combo->setCurrentIndex(sel);
			const QString slbl = other_def ? QString::fromUtf8(other_def->label.c_str())
						       : QString::fromUtf8(other_slot.slot_key.c_str());
			links_form->addRow(slbl, combo);
			link_combos_.push_back({other_slot.slot_key, combo});
		}
		if (!any_other_slot_has_entries) {
			auto *hint = new QLabel(sm_tr("OverlayEntryLinksEmptyHint"), links_group);
			hint->setWordWrap(true);
			hint->setStyleSheet("color: #94a3b8; font-size: 11px;");
			links_form->addRow(hint);
		}
		root->addWidget(links_group);

		auto *btns = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
		QObject::connect(btns, &QDialogButtonBox::accepted, [this]() {
			if (collect_and_validate())
				accept();
		});
		QObject::connect(btns, &QDialogButtonBox::rejected, this, &QDialog::reject);
		root->addWidget(btns);
	}

	sm_template_entry_t result_entry() const { return entry_; }
	std::vector<std::pair<std::string, std::string>> selected_links() const { return selected_links_; }

private:
	bool collect_and_validate()
	{
		bool any_non_empty = false;
		for (const auto &fw : field_widgets_) {
			std::string val;
			if (fw.type == sm_template_field_type_t::Bool && fw.check)
				val = fw.check->isChecked() ? "true" : "false";
			else if (fw.type == sm_template_field_type_t::Select && fw.combo)
				val = fw.combo->currentData().toString().toUtf8().toStdString();
			else if (fw.line)
				val = fw.line->text().trimmed().toUtf8().toStdString();
			sm_template_entry_set_value(&entry_, fw.key, val);
			if (!val.empty() && val != "false")
				any_non_empty = true;
		}
		entry_.label_override = label_override_edit_ ? label_override_edit_->text().trimmed().toUtf8().toStdString()
							     : std::string();
		if (!any_non_empty && entry_.label_override.empty()) {
			sm_silent_notice(this, sm_tr("OverlayEntryEditorTitle"), sm_tr("OverlayEntryEmptyWarning"));
			return false;
		}
		entry_.links.clear();
		selected_links_.clear();
		for (const auto &lc : link_combos_) {
			const std::string target_id = lc.second->currentData().toString().toUtf8().toStdString();
			selected_links_.emplace_back(lc.first, target_id);
			if (!target_id.empty())
				entry_.links.push_back({lc.first, target_id});
		}
		return true;
	}

	struct field_widget_t {
		std::string key;
		sm_template_field_type_t type = sm_template_field_type_t::Text;
		QLineEdit *line = nullptr;
		QComboBox *combo = nullptr;
		QCheckBox *check = nullptr;
	};

	sm_overlay_template_def_t tpl_def_;
	std::string slot_key_;
	sm_template_entry_t entry_;
	std::vector<field_widget_t> field_widgets_;
	QLineEdit *label_override_edit_ = nullptr;
	std::vector<std::pair<std::string, QComboBox *>> link_combos_;
	std::vector<std::pair<std::string, std::string>> selected_links_;
};

class sm_slot_schema_editor_dialog_t : public QDialog {
public:
	explicit sm_slot_schema_editor_dialog_t(const sm_template_slot_def_t &initial, QWidget *parent = nullptr)
		: QDialog(parent), slot_(initial)
	{
		setWindowTitle(sm_tr("OverlaySlotSchemaTitle"));
		setMinimumWidth(440);
		auto *root = new QVBoxLayout(this);
		auto *form = new QFormLayout();
		key_edit_ = new QLineEdit(QString::fromUtf8(slot_.key.c_str()), this);
		key_edit_->setPlaceholderText(sm_tr("OverlaySlotKeyPlaceholder"));
		label_edit_ = new QLineEdit(QString::fromUtf8(slot_.label.c_str()), this);
		label_edit_->setPlaceholderText(sm_tr("OverlaySlotLabelPlaceholder"));
		fmt_edit_ = new QLineEdit(QString::fromUtf8(slot_.display_format.c_str()), this);
		fmt_edit_->setPlaceholderText(sm_tr("OverlaySlotFormatPlaceholder"));
		subfields_edit_ = new QLineEdit(this);
		subfields_edit_->setPlaceholderText(sm_tr("OverlaySlotSubfieldsPlaceholder"));

		QStringList sf_parts;
		for (const auto &sf : slot_.subfields) {
			sf_parts << QString("%1:%2").arg(QString::fromUtf8(sf.key.c_str()),
							 QString::fromUtf8(sf.label.c_str()));
		}
		subfields_edit_->setText(sf_parts.join(", "));

		form->addRow(sm_tr("OverlaySlotKeyLabel"), key_edit_);
		form->addRow(sm_tr("OverlaySlotLabelLabel"), label_edit_);
		form->addRow(sm_tr("OverlaySlotFormatLabel"), fmt_edit_);
		form->addRow(sm_tr("OverlaySlotSubfieldsLabel"), subfields_edit_);
		root->addLayout(form);

		auto *hint = new QLabel(sm_tr("OverlaySlotSubfieldsHint"), this);
		hint->setWordWrap(true);
		hint->setStyleSheet("color: #94a3b8; font-size: 11px;");
		root->addWidget(hint);

		auto *btns = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
		QObject::connect(btns, &QDialogButtonBox::accepted, [this]() {
			const QString k = key_edit_->text().trimmed();
			if (k.isEmpty())
				return;
			slot_.key = k.toUtf8().toStdString();
			slot_.label = label_edit_->text().trimmed().isEmpty()
					      ? slot_.key
					      : label_edit_->text().trimmed().toUtf8().toStdString();
			slot_.display_format = fmt_edit_->text().trimmed().toUtf8().toStdString();
			slot_.subfields.clear();
			const QStringList parts = subfields_edit_->text().split(',', Qt::SkipEmptyParts);
			for (const QString &raw : parts) {
				const QString t = raw.trimmed();
				if (t.isEmpty())
					continue;
				sm_template_subfield_def_t sf;
				const int colon = t.indexOf(':');
				if (colon > 0) {
					sf.key = t.left(colon).trimmed().toUtf8().toStdString();
					sf.label = t.mid(colon + 1).trimmed().toUtf8().toStdString();
				} else {
					sf.key = t.toUtf8().toStdString();
					sf.label = sf.key;
				}
				if (!sf.key.empty())
					slot_.subfields.push_back(std::move(sf));
			}
			if (slot_.subfields.empty()) {
				sm_template_subfield_def_t sf;
				sf.key = "text";
				sf.label = slot_.label;
				slot_.subfields.push_back(std::move(sf));
			}
			accept();
		});
		QObject::connect(btns, &QDialogButtonBox::rejected, this, &QDialog::reject);
		root->addWidget(btns);
	}

	sm_template_slot_def_t result_slot() const { return slot_; }

private:
	sm_template_slot_def_t slot_;
	QLineEdit *key_edit_ = nullptr;
	QLineEdit *label_edit_ = nullptr;
	QLineEdit *fmt_edit_ = nullptr;
	QLineEdit *subfields_edit_ = nullptr;
};

class sm_template_pairs_dialog_t : public QDialog {
public:
	sm_template_pairs_dialog_t(const sm_overlay_template_def_t &tpl_def,
				   const std::string &slot_a,
				   const std::string &slot_b,
				   const sm_template_data_t &initial_data,
				   QWidget *parent = nullptr)
		: QDialog(parent), tpl_def_(tpl_def), slot_a_(slot_a), slot_b_(slot_b), data_(initial_data)
	{
		setWindowTitle(sm_tr("OverlayPairsDialogTitle"));
		setMinimumWidth(540);
		setMinimumHeight(400);

		auto *root = new QVBoxLayout(this);
		root->setSpacing(8);

		auto *hdr_row = new QHBoxLayout();
		hdr_row->setSpacing(6);

		if (tpl_def_.slot_list.size() > 2) {
			hdr_row->addWidget(new QLabel(sm_tr("OverlayPairsSlotALabel"), this));
			slot_a_combo_ = new QComboBox(this);
			for (const auto &s : tpl_def_.slot_list)
				slot_a_combo_->addItem(QString::fromUtf8(s.label.c_str()), QString::fromUtf8(s.key.c_str()));
			const int idx_a = slot_a_combo_->findData(QString::fromUtf8(slot_a_.c_str()));
			if (idx_a >= 0)
				slot_a_combo_->setCurrentIndex(idx_a);
			hdr_row->addWidget(slot_a_combo_, 1);

			hdr_row->addWidget(new QLabel(QString::fromUtf8("⇄"), this));

			hdr_row->addWidget(new QLabel(sm_tr("OverlayPairsSlotBLabel"), this));
			slot_b_combo_ = new QComboBox(this);
			for (const auto &s : tpl_def_.slot_list)
				slot_b_combo_->addItem(QString::fromUtf8(s.label.c_str()), QString::fromUtf8(s.key.c_str()));
			const int idx_b = slot_b_combo_->findData(QString::fromUtf8(slot_b_.c_str()));
			if (idx_b >= 0)
				slot_b_combo_->setCurrentIndex(idx_b);
			hdr_row->addWidget(slot_b_combo_, 1);

			QObject::connect(slot_a_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int) {
				save_current_pairs();
				slot_a_ = slot_a_combo_->currentData().toString().toUtf8().toStdString();
				rebuild_rows();
			});
			QObject::connect(slot_b_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int) {
				save_current_pairs();
				slot_b_ = slot_b_combo_->currentData().toString().toUtf8().toStdString();
				rebuild_rows();
			});
		} else {
			const sm_template_slot_def_t *sdef_a = find_slot_def(tpl_def_, slot_a_);
			const sm_template_slot_def_t *sdef_b = find_slot_def(tpl_def_, slot_b_);
			const QString la = sdef_a ? QString::fromUtf8(sdef_a->label.c_str()) : QString::fromUtf8(slot_a_.c_str());
			const QString lb = sdef_b ? QString::fromUtf8(sdef_b->label.c_str()) : QString::fromUtf8(slot_b_.c_str());
			auto *title_lbl = new QLabel(QString("%1   ⇄   %2").arg(la, lb), this);
			title_lbl->setStyleSheet("font-weight: bold; font-size: 12px;");
			hdr_row->addWidget(title_lbl);
			hdr_row->addStretch(1);
		}
		root->addLayout(hdr_row);

		const sm_theme_tokens_t pairs_th = sm_theme_from_widget(this);
		auto *tb_row = new QHBoxLayout();
		tb_row->setSpacing(6);
		auto *add_btn = new QPushButton(sm_tr("OverlayPairsAddBtn"), this);
		configure_compact_text_btn(add_btn, pairs_th, 26, 11, 10, true);
		auto *order_btn = new QPushButton(sm_tr("OverlayLinkByOrderBtn"), this);
		configure_compact_text_btn(order_btn, pairs_th, 26, 11, 10, false);
		auto *clr_btn = new QPushButton(sm_tr("OverlayClearLinksBtn"), this);
		configure_compact_text_btn(clr_btn, pairs_th, 26, 11, 10, false);
		tb_row->addWidget(add_btn);
		tb_row->addWidget(order_btn);
		tb_row->addWidget(clr_btn);
		tb_row->addStretch(1);
		root->addLayout(tb_row);

		scroll_ = new QScrollArea(this);
		scroll_->setWidgetResizable(true);
		scroll_->setFrameShape(QFrame::StyledPanel);
		rows_container_ = new QWidget(scroll_);
		rows_layout_ = new QVBoxLayout(rows_container_);
		rows_layout_->setContentsMargins(6, 6, 6, 6);
		rows_layout_->setSpacing(4);
		rows_layout_->addStretch(1);
		scroll_->setWidget(rows_container_);
		root->addWidget(scroll_, 1);

		auto *btns = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
		QObject::connect(btns, &QDialogButtonBox::accepted, [this]() {
			save_current_pairs();
			accept();
		});
		QObject::connect(btns, &QDialogButtonBox::rejected, this, &QDialog::reject);
		root->addWidget(btns);

		QObject::connect(add_btn, &QPushButton::clicked, [this]() {
			add_row_widget("", "");
		});
		QObject::connect(order_btn, &QPushButton::clicked, [this]() {
			sm_template_link_by_order(&data_, slot_a_, slot_b_);
			rebuild_rows();
		});
		QObject::connect(clr_btn, &QPushButton::clicked, [this]() {
			sm_template_apply_pairs(&data_, slot_a_, slot_b_, {});
			rebuild_rows();
		});

		rebuild_rows();
	}

	sm_template_data_t result_data() const { return data_; }

private:
	struct pair_row_ui_t {
		QWidget *row_widget = nullptr;
		QComboBox *combo_a = nullptr;
		QComboBox *combo_b = nullptr;
	};

	void rebuild_rows()
	{
		for (auto &r : rows_ui_) {
			if (r.row_widget)
				r.row_widget->deleteLater();
		}
		rows_ui_.clear();

		const auto pairs = sm_template_collect_pairs(data_, slot_a_, slot_b_);
		for (const auto &p : pairs) {
			add_row_widget(p.slot_a_entry_id, p.slot_b_entry_id);
		}
		if (pairs.empty()) {
			add_row_widget("", "");
		}
	}

	void add_row_widget(const std::string &id_a, const std::string &id_b)
	{
		const sm_template_slot_def_t *sdef_a = find_slot_def(tpl_def_, slot_a_);
		const sm_template_slot_def_t *sdef_b = find_slot_def(tpl_def_, slot_b_);

		const sm_template_slot_data_t *sd_a = nullptr;
		const sm_template_slot_data_t *sd_b = nullptr;
		for (const auto &s : data_.slot_list) {
			if (s.slot_key == slot_a_) sd_a = &s;
			if (s.slot_key == slot_b_) sd_b = &s;
		}

		auto *row = new QWidget(rows_container_);
		auto *rl = new QHBoxLayout(row);
		rl->setContentsMargins(0, 0, 0, 0);
		rl->setSpacing(6);

		auto *ca = new QComboBox(row);
		ca->addItem(sm_tr("OverlayPairsNoneOption"), QString());
		if (sd_a) {
			int sel_a = 0;
			for (size_t i = 0; i < sd_a->entries.size(); ++i) {
				const auto &e = sd_a->entries[i];
				ca->addItem(QString::fromUtf8(sm_template_format_entry_label(sdef_a, e).c_str()),
					    QString::fromUtf8(e.id.c_str()));
				if (!id_a.empty() && e.id == id_a)
					sel_a = static_cast<int>(i + 1);
			}
			ca->setCurrentIndex(sel_a);
		}

		auto *arrow = new QLabel(QString::fromUtf8("⇄"), row);
		arrow->setFixedWidth(20);
		arrow->setAlignment(Qt::AlignCenter);

		auto *cb = new QComboBox(row);
		cb->addItem(sm_tr("OverlayPairsNoneOption"), QString());
		if (sd_b) {
			int sel_b = 0;
			for (size_t i = 0; i < sd_b->entries.size(); ++i) {
				const auto &e = sd_b->entries[i];
				cb->addItem(QString::fromUtf8(sm_template_format_entry_label(sdef_b, e).c_str()),
					    QString::fromUtf8(e.id.c_str()));
				if (!id_b.empty() && e.id == id_b)
					sel_b = static_cast<int>(i + 1);
			}
			cb->setCurrentIndex(sel_b);
		}

		const sm_theme_tokens_t row_th = sm_theme_from_widget(row);
		auto *del_btn = new QPushButton(row);
		del_btn->setFixedSize(24, 24);
		del_btn->setIcon(make_dock_icon(sm_dock_icon_t::Close, QColor(sm_qs(row_th.text_secondary)), 12));
		del_btn->setIconSize(QSize(12, 12));
		del_btn->setFocusPolicy(Qt::NoFocus);
		del_btn->setCursor(Qt::PointingHandCursor);
		del_btn->setStyleSheet(make_compact_icon_btn_style(row_th));
		QObject::connect(del_btn, &QPushButton::clicked, [this, row]() {
			auto it = std::find_if(rows_ui_.begin(), rows_ui_.end(),
					       [row](const pair_row_ui_t &r) { return r.row_widget == row; });
			if (it != rows_ui_.end())
				rows_ui_.erase(it);
			row->deleteLater();
		});

		rl->addWidget(ca, 1);
		rl->addWidget(arrow);
		rl->addWidget(cb, 1);
		rl->addWidget(del_btn);

		rows_layout_->insertWidget(rows_layout_->count() - 1, row);
		rows_ui_.push_back({row, ca, cb});
	}

	void save_current_pairs()
	{
		std::vector<sm_template_pair_t> pairs;
		for (const auto &r : rows_ui_) {
			if (!r.combo_a || !r.combo_b) continue;
			const std::string a = r.combo_a->currentData().toString().toUtf8().toStdString();
			const std::string b = r.combo_b->currentData().toString().toUtf8().toStdString();
			if (!a.empty() && !b.empty())
				pairs.push_back({a, b});
		}
		sm_template_apply_pairs(&data_, slot_a_, slot_b_, pairs);
	}

	sm_overlay_template_def_t tpl_def_;
	std::string slot_a_;
	std::string slot_b_;
	sm_template_data_t data_;

	QComboBox *slot_a_combo_ = nullptr;
	QComboBox *slot_b_combo_ = nullptr;
	QScrollArea *scroll_ = nullptr;
	QWidget *rows_container_ = nullptr;
	QVBoxLayout *rows_layout_ = nullptr;
	std::vector<pair_row_ui_t> rows_ui_;
};

} // namespace

bool sm_open_template_entry_editor_dialog(const sm_overlay_template_def_t &tpl_def,
					  const std::string &slot_key,
					  const sm_template_entry_t &initial_entry,
					  const sm_template_data_t &all_data,
					  sm_template_entry_t *out_entry,
					  std::vector<std::pair<std::string, std::string>> *out_links,
					  QWidget *parent)
{
	if (!out_entry)
		return false;
	sm_template_entry_editor_dialog_t dlg(tpl_def, slot_key, initial_entry, all_data, parent);
	if (dlg.exec() != QDialog::Accepted)
		return false;
	*out_entry = dlg.result_entry();
	if (out_links)
		*out_links = dlg.selected_links();
	return true;
}

sm_template_data_editor_widget_t::sm_template_data_editor_widget_t(bool is_source_level, QWidget *parent)
	: QWidget(parent), is_source_level_(is_source_level)
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);

	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(0, 0, 0, 0);
	root->setSpacing(8);

	// 1. Linking & CSV 2-row toolbar above slots (prevents Yami horizontal clipping)
	links_bar_ = new QWidget(this);
	auto *tb_col = new QVBoxLayout(links_bar_);
	tb_col->setContentsMargins(0, 0, 0, 0);
	tb_col->setSpacing(6);

	links_row_ = new QWidget(links_bar_);
	auto *lb_layout = new QHBoxLayout(links_row_);
	lb_layout->setContentsMargins(0, 0, 0, 0);
	lb_layout->setSpacing(6);

	link_by_order_btn_ = new QPushButton(sm_tr("OverlayLinkByOrderBtn"), links_row_);
	configure_compact_text_btn(link_by_order_btn_, th, 26, 11, 10, false);
	edit_pairs_btn_ = new QPushButton(sm_tr("OverlayEditPairsBtn"), links_row_);
	configure_compact_text_btn(edit_pairs_btn_, th, 26, 11, 10, false);
	clear_links_btn_ = new QPushButton(sm_tr("OverlayClearLinksBtn"), links_row_);
	configure_compact_text_btn(clear_links_btn_, th, 26, 11, 10, false);

	auto_link_check_ = new QCheckBox(sm_tr("OverlayAutoLinkCheck"), links_row_);
	auto_link_check_->setChecked(sm_global_config_get().overlay_auto_link_on_create);
	QObject::connect(auto_link_check_, &QCheckBox::toggled, [](bool checked) {
		sm_global_config_t cfg = sm_global_config_get();
		cfg.overlay_auto_link_on_create = checked;
		sm_global_config_set(cfg);
		sm_global_config_save_default();
	});

	QObject::connect(link_by_order_btn_, &QPushButton::clicked, [this]() {
		if (tpl_def_.slot_list.size() >= 2) {
			sm_template_link_by_order(&data_, tpl_def_.slot_list[0].key, tpl_def_.slot_list[1].key);
			for (const auto &u : slot_uis_)
				refresh_slot_list(u.slot_key);
		}
	});
	QObject::connect(edit_pairs_btn_, &QPushButton::clicked, [this]() {
		if (tpl_def_.slot_list.size() >= 2) {
			sm_template_pairs_dialog_t dlg(tpl_def_, tpl_def_.slot_list[0].key, tpl_def_.slot_list[1].key,
						       data_, this);
			if (dlg.exec() == QDialog::Accepted) {
				data_ = dlg.result_data();
				for (const auto &u : slot_uis_)
					refresh_slot_list(u.slot_key);
			}
		}
	});
	QObject::connect(clear_links_btn_, &QPushButton::clicked, [this]() {
		sm_template_clear_all_links(&data_);
		for (const auto &u : slot_uis_)
			refresh_slot_list(u.slot_key);
	});

	lb_layout->addWidget(link_by_order_btn_);
	lb_layout->addWidget(edit_pairs_btn_);
	lb_layout->addWidget(clear_links_btn_);
	lb_layout->addSpacing(8);
	lb_layout->addWidget(auto_link_check_);
	lb_layout->addStretch(1);
	tb_col->addWidget(links_row_);

	csv_row_ = new QWidget(links_bar_);
	auto *csv_layout = new QHBoxLayout(csv_row_);
	csv_layout->setContentsMargins(0, 0, 0, 0);
	csv_layout->setSpacing(6);

	auto *import_csv_btn = new QPushButton(sm_tr("OverlayImportCsvBtn"), csv_row_);
	configure_compact_text_btn(import_csv_btn, th, 26, 11, 10, false);
	import_csv_btn->setToolTip(sm_tr("OverlayImportCsvTooltip"));
	QObject::connect(import_csv_btn, &QPushButton::clicked, [this]() {
		if (!has_tpl_def_)
			return;
		const QString path = QFileDialog::getOpenFileName(this, sm_tr("OverlayImportCsvTitle"), QString(),
								  "CSV / TSV (*.csv *.tsv *.txt);;All Files (*.*)");
		if (path.isEmpty())
			return;
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
			return;
		const std::string csv_text = f.readAll().toStdString();
		const bool auto_link = auto_link_check_ && auto_link_check_->isChecked();
		const int count = sm_template_import_csv(tpl_def_, csv_text, &data_, auto_link);
		if (count > 0) {
			for (const auto &u : slot_uis_)
				refresh_slot_list(u.slot_key);
		}
	});
	auto *export_csv_btn = new QPushButton(sm_tr("OverlayExportCsvBtn"), csv_row_);
	configure_compact_text_btn(export_csv_btn, th, 26, 11, 10, false);
	export_csv_btn->setToolTip(sm_tr("OverlayExportCsvTooltip"));
	QObject::connect(export_csv_btn, &QPushButton::clicked, [this]() {
		if (!has_tpl_def_)
			return;
		const QString path = QFileDialog::getSaveFileName(this, sm_tr("OverlayExportCsvTitle"), "overlay-gc.csv",
								  "CSV (*.csv)");
		if (path.isEmpty())
			return;
		const std::string csv_text = sm_template_export_csv(tpl_def_, data_);
		QFile f(path);
		if (f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
			f.write(csv_text.data(), static_cast<qint64>(csv_text.size()));
		}
	});
	csv_layout->addWidget(import_csv_btn);
	csv_layout->addWidget(export_csv_btn);
	csv_layout->addStretch(1);
	tb_col->addWidget(csv_row_);

	root->addWidget(links_bar_);
	links_bar_->setVisible(false);

	// 2. Dynamic Slots Container (Data on top!)
	slots_container_ = new QWidget(this);
	slots_layout_ = new QVBoxLayout(slots_container_);
	slots_layout_->setContentsMargins(0, 0, 0, 0);
	slots_layout_->setSpacing(8);
	root->addWidget(slots_container_);

	// 3. Collapsible Advanced Settings (Behavior + Options)
	adv_toggle_btn_ = new QPushButton(QString::fromUtf8("▸ ") + sm_tr("OverlayTemplateAdvancedSettings"), this);
	configure_collapsible_section_btn(adv_toggle_btn_, th);
	root->addWidget(adv_toggle_btn_);
	adv_toggle_btn_->setVisible(false);

	adv_container_ = new QWidget(this);
	auto *adv_layout = new QVBoxLayout(adv_container_);
	adv_layout->setContentsMargins(0, 0, 0, 0);
	adv_layout->setSpacing(8);

	beh_group_ = new QGroupBox(
		sm_tr(is_source_level_ ? "OverlaySourceBehaviorGroup" : "OverlayItemBehaviorGroup"), adv_container_);
	beh_group_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
	auto *beh_form = new QFormLayout(beh_group_);
	beh_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
	beh_form->setVerticalSpacing(7);

	start_behavior_combo_ = new QComboBox(beh_group_);
	if (!is_source_level_) {
		start_behavior_combo_->addItem(sm_tr("OverlayStartInherit"),
					       static_cast<int>(sm_template_start_behavior_t::SM_TPL_START_INHERIT));
	}
	start_behavior_combo_->addItem(sm_tr("OverlayStartManual"),
				       static_cast<int>(sm_template_start_behavior_t::SM_TPL_START_MANUAL));
	start_behavior_combo_->addItem(sm_tr("OverlayStartAutoShow"),
				       static_cast<int>(sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW));
	start_behavior_combo_->addItem(sm_tr("OverlayStartOnCue"),
				       static_cast<int>(sm_template_start_behavior_t::SM_TPL_START_ON_CUE));
	beh_form->addRow(sm_tr("OverlayStartBehaviorLabel"), start_behavior_combo_);

	start_delay_label_ = new QLabel(sm_tr("OverlayStartDelayLabel"), beh_group_);
	start_delay_row_ = new QWidget(beh_group_);
	auto *delay_row = new QHBoxLayout(start_delay_row_);
	delay_row->setContentsMargins(0, 0, 0, 0);
	delay_row->setSpacing(6);
	if (!is_source_level_) {
		delay_inherit_check_ = new QCheckBox(sm_tr("OverlayInheritFromSource"), start_delay_row_);
		QObject::connect(delay_inherit_check_, &QCheckBox::toggled,
				 [this](bool) { update_behavior_controls_enabled(); });
		delay_row->addWidget(delay_inherit_check_);
	}
	start_delay_spin_ = new QDoubleSpinBox(start_delay_row_);
	start_delay_spin_->setRange(0.0, 60.0);
	start_delay_spin_->setSingleStep(0.5);
	start_delay_spin_->setDecimals(1);
	start_delay_spin_->setSuffix(" s");
	start_delay_spin_->setSpecialValueText(sm_tr("OverlayStartDelayImmediate"));
	start_delay_spin_->setToolTip(sm_tr("OverlayStartDelayTooltip"));
	start_delay_spin_->setValue(static_cast<double>(SM_TPL_DEFAULT_START_DELAY_MS) / 1000.0);
	delay_row->addWidget(start_delay_spin_);
	delay_row->addStretch(1);
	beh_form->addRow(start_delay_label_, start_delay_row_);

	auto *hide_row = new QHBoxLayout();
	if (!is_source_level_) {
		auto_hide_inherit_check_ = new QCheckBox(sm_tr("OverlayInheritFromSource"), beh_group_);
		QObject::connect(auto_hide_inherit_check_, &QCheckBox::toggled,
				 [this](bool) { update_behavior_controls_enabled(); });
		hide_row->addWidget(auto_hide_inherit_check_);
	}
	auto_hide_spin_ = new QSpinBox(beh_group_);
	auto_hide_spin_->setRange(0, 3600);
	auto_hide_spin_->setSuffix(" s");
	auto_hide_spin_->setSpecialValueText(sm_tr("OverlayAutoHideOff"));
	hide_row->addWidget(auto_hide_spin_);
	hide_row->addStretch(1);
	beh_form->addRow(sm_tr("OverlayAutoHideLabel"), hide_row);

	auto *stop_row = new QHBoxLayout();
	if (!is_source_level_) {
		hide_on_stop_inherit_check_ = new QCheckBox(sm_tr("OverlayInheritFromSource"), beh_group_);
		QObject::connect(hide_on_stop_inherit_check_, &QCheckBox::toggled,
				 [this](bool) { update_behavior_controls_enabled(); });
		stop_row->addWidget(hide_on_stop_inherit_check_);
	}
	hide_on_stop_check_ = new QCheckBox(sm_tr("OverlayHideOnStopCheck"), beh_group_);
	stop_row->addWidget(hide_on_stop_check_);
	stop_row->addStretch(1);
	beh_form->addRow(QString(), stop_row);

	links_enabled_check_ = new QCheckBox(sm_tr("OverlayLinksEnabledDefaultCheck"), beh_group_);
	beh_form->addRow(QString(), links_enabled_check_);

	adv_layout->addWidget(beh_group_);

	options_group_ = new QGroupBox(
		sm_tr(is_source_level_ ? "OverlaySourceVisualOptionsGroup" : "OverlayItemVisualOptionsGroup"), adv_container_);
	options_group_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
	options_layout_ = new QVBoxLayout(options_group_);
	options_layout_->setSpacing(6);
	adv_layout->addWidget(options_group_);

	root->addWidget(adv_container_);
	adv_container_->setVisible(false);

	QObject::connect(adv_toggle_btn_, &QPushButton::clicked, [this]() {
		const bool exp = !adv_container_->isVisible();
		adv_container_->setVisible(exp);
		adv_toggle_btn_->setText((exp ? QString::fromUtf8("▾ ") : QString::fromUtf8("▸ ")) +
					 sm_tr("OverlayTemplateAdvancedSettings"));
		if (exp)
			scroll_reveal_expanded_section(adv_toggle_btn_, adv_container_);
	});
}

void sm_template_data_editor_widget_t::set_advanced_collapsed(bool collapsed)
{
	if (adv_container_)
		adv_container_->setVisible(!collapsed);
	if (adv_toggle_btn_)
		adv_toggle_btn_->setText((!collapsed ? QString::fromUtf8("▾ ") : QString::fromUtf8("▸ ")) +
					 sm_tr("OverlayTemplateAdvancedSettings"));
}

void sm_template_data_editor_widget_t::set_video_start_delay_visible(bool visible)
{
	if (start_delay_label_)
		start_delay_label_->setVisible(visible);
	if (start_delay_row_)
		start_delay_row_->setVisible(visible);
}

void sm_template_data_editor_widget_t::update_behavior_controls_enabled()
{
	if (start_delay_spin_)
		start_delay_spin_->setEnabled(!delay_inherit_check_ || !delay_inherit_check_->isChecked());
	if (auto_hide_spin_ && auto_hide_inherit_check_)
		auto_hide_spin_->setEnabled(!auto_hide_inherit_check_->isChecked());
	if (hide_on_stop_check_ && hide_on_stop_inherit_check_)
		hide_on_stop_check_->setEnabled(!hide_on_stop_inherit_check_->isChecked());
}

void sm_template_data_editor_widget_t::set_template_and_data(const sm_overlay_template_def_t *tpl_def,
							     const sm_template_data_t &data)
{
	has_tpl_def_ = (tpl_def != nullptr);
	tpl_def_ = tpl_def ? *tpl_def : sm_overlay_template_def_t{};
	data_ = data;

	// Sync behavior widgets
	int target_sb = static_cast<int>(data_.start_behavior);
	if (is_source_level_ && target_sb < 0)
		target_sb = static_cast<int>(sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW);
	const int sb_idx = start_behavior_combo_->findData(target_sb);
	if (sb_idx >= 0)
		start_behavior_combo_->setCurrentIndex(sb_idx);

	if (is_source_level_) {
		const int eff_delay_ms = (data_.start_delay_ms < 0) ? SM_TPL_DEFAULT_START_DELAY_MS
								    : std::clamp(data_.start_delay_ms, 0, 60000);
		if (start_delay_spin_)
			start_delay_spin_->setValue(static_cast<double>(eff_delay_ms) / 1000.0);
		auto_hide_spin_->setValue(std::max(0, data_.auto_hide_sec));
		hide_on_stop_check_->setChecked(data_.override_hide_on_stop ? data_.hide_on_stop
									    : tpl_def_.default_hide_on_stop);
	} else {
		if (delay_inherit_check_)
			delay_inherit_check_->setChecked(data_.start_delay_ms < 0);
		if (start_delay_spin_) {
			const int shown_delay_ms = (data_.start_delay_ms < 0)
							   ? SM_TPL_DEFAULT_START_DELAY_MS
							   : std::clamp(data_.start_delay_ms, 0, 60000);
			start_delay_spin_->setValue(static_cast<double>(shown_delay_ms) / 1000.0);
		}
		auto_hide_inherit_check_->setChecked(data_.auto_hide_sec < 0);
		auto_hide_spin_->setValue(std::max(0, data_.auto_hide_sec));
		hide_on_stop_inherit_check_->setChecked(!data_.override_hide_on_stop);
		hide_on_stop_check_->setChecked(data_.hide_on_stop);
	}
	links_enabled_check_->setChecked(data_.links_enabled);
	update_behavior_controls_enabled();

	if (links_bar_)
		links_bar_->setVisible(has_tpl_def_);
	if (links_row_)
		links_row_->setVisible(has_tpl_def_ && tpl_def_.slot_list.size() >= 2);
	if (csv_row_)
		csv_row_->setVisible(has_tpl_def_);
	if (auto_link_check_)
		auto_link_check_->setChecked(sm_global_config_get().overlay_auto_link_on_create);
	if (adv_toggle_btn_)
		adv_toggle_btn_->setVisible(has_tpl_def_);

	rebuild_slots_ui();
	rebuild_options_ui();
}

void sm_template_data_editor_widget_t::rebuild_slots_ui()
{
	slot_uis_.clear();
	while (QLayoutItem *it = slots_layout_->takeAt(0)) {
		if (QWidget *w = it->widget())
			w->deleteLater();
		delete it;
	}

	if (!has_tpl_def_ || tpl_def_.slot_list.empty()) {
		auto *empty = new QLabel(sm_tr("OverlayNoSlotsHint"), slots_container_);
		empty->setWordWrap(true);
		empty->setStyleSheet("color: #94a3b8; font-size: 11px;");
		slots_layout_->addWidget(empty);
		return;
	}

	const sm_theme_tokens_t th = sm_theme_from_widget(this);

	for (const auto &slot_def : tpl_def_.slot_list) {
		auto *grp = new QGroupBox(QString::fromUtf8(slot_def.label.c_str()).replace("&", "&&"),
					  slots_container_);
		grp->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
		auto *v = new QVBoxLayout(grp);
		v->setSpacing(6);

		auto *list = new QListWidget(grp);
		list->setMinimumHeight(92);
		list->setMaximumHeight(150);
		list->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		list->setWordWrap(true);
		list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		list->setSpacing(2);
		v->addWidget(list);

		auto *btn_row = new QHBoxLayout();
		btn_row->setSpacing(5);

		auto *add_btn = new QPushButton(sm_tr("OverlayEntryAddBtn"), grp);
		auto *edit_btn = new QPushButton(sm_tr("OverlayEntryEditBtn"), grp);
		auto *arm_btn = new QPushButton(sm_tr("OverlayEntryDefaultBtn"), grp);
		arm_btn->setToolTip(sm_tr("OverlayEntryDefaultTooltip"));
		auto *up_btn = new QPushButton(grp);
		up_btn->setFixedSize(26, 26);
		up_btn->setIcon(make_dock_icon(sm_dock_icon_t::Up, QColor(sm_qs(th.text_secondary)), 12));
		up_btn->setIconSize(QSize(12, 12));
		up_btn->setToolTip(sm_tr("OverlayMoveUpTooltip"));
		up_btn->setFocusPolicy(Qt::NoFocus);
		up_btn->setCursor(Qt::PointingHandCursor);
		up_btn->setStyleSheet(make_compact_icon_btn_style(th));

		auto *down_btn = new QPushButton(grp);
		down_btn->setFixedSize(26, 26);
		down_btn->setIcon(make_dock_icon(sm_dock_icon_t::Down, QColor(sm_qs(th.text_secondary)), 12));
		down_btn->setIconSize(QSize(12, 12));
		down_btn->setToolTip(sm_tr("OverlayMoveDownTooltip"));
		down_btn->setFocusPolicy(Qt::NoFocus);
		down_btn->setCursor(Qt::PointingHandCursor);
		down_btn->setStyleSheet(make_compact_icon_btn_style(th));

		auto *del_btn = new QPushButton(sm_tr("DockBtnRemove"), grp);

		configure_compact_text_btn(add_btn, th, 26, 11, 10, true);
		configure_compact_text_btn(edit_btn, th, 26, 11, 10, false);
		configure_compact_text_btn(arm_btn, th, 26, 11, 10, false);
		configure_compact_text_btn(del_btn, th, 26, 11, 10, false);

		btn_row->addWidget(add_btn);
		btn_row->addWidget(edit_btn);
		btn_row->addWidget(arm_btn);
		btn_row->addWidget(up_btn);
		btn_row->addWidget(down_btn);
		btn_row->addStretch(1);
		btn_row->addWidget(del_btn);
		v->addLayout(btn_row);

		slots_layout_->addWidget(grp);

		slot_ui_t ui;
		ui.slot_key = slot_def.key;
		ui.list = list;
		ui.edit_btn = edit_btn;
		ui.arm_btn = arm_btn;
		ui.up_btn = up_btn;
		ui.down_btn = down_btn;
		ui.del_btn = del_btn;
		slot_uis_.push_back(ui);

		const std::string skey = slot_def.key;
		QObject::connect(add_btn, &QPushButton::clicked, [this, skey]() { open_entry_editor(skey, -1); });
		QObject::connect(edit_btn, &QPushButton::clicked, [this, skey, list]() {
			const int row = list->currentRow();
			if (row >= 0)
				open_entry_editor(skey, row);
		});
		QObject::connect(list, &QListWidget::itemDoubleClicked, [this, skey, list](QListWidgetItem *) {
			const int row = list->currentRow();
			if (row >= 0)
				open_entry_editor(skey, row);
		});
		QObject::connect(arm_btn, &QPushButton::clicked, [this, skey, list]() {
			const int row = list->currentRow();
			auto &sd = ensure_slot_data(&data_, skey);
			if (row < 0 || row >= static_cast<int>(sd.entries.size()))
				return;
			const std::string id = sd.entries[static_cast<size_t>(row)].id;
			sd.active_entry_id = (sd.active_entry_id == id) ? std::string() : id;
			refresh_slot_list(skey, row);
		});
		QObject::connect(up_btn, &QPushButton::clicked, [this, skey, list]() {
			const int row = list->currentRow();
			auto &sd = ensure_slot_data(&data_, skey);
			if (row <= 0 || row >= static_cast<int>(sd.entries.size()))
				return;
			std::swap(sd.entries[static_cast<size_t>(row)], sd.entries[static_cast<size_t>(row - 1)]);
			refresh_slot_list(skey, row - 1);
		});
		QObject::connect(down_btn, &QPushButton::clicked, [this, skey, list]() {
			const int row = list->currentRow();
			auto &sd = ensure_slot_data(&data_, skey);
			if (row < 0 || row + 1 >= static_cast<int>(sd.entries.size()))
				return;
			std::swap(sd.entries[static_cast<size_t>(row)], sd.entries[static_cast<size_t>(row + 1)]);
			refresh_slot_list(skey, row + 1);
		});
		QObject::connect(del_btn, &QPushButton::clicked, [this, skey, list]() {
			const int row = list->currentRow();
			auto &sd = ensure_slot_data(&data_, skey);
			if (row < 0 || row >= static_cast<int>(sd.entries.size()))
				return;
			sd.entries.erase(sd.entries.begin() + row);
			sm_template_cleanup_dangling_links(&data_);
			for (const auto &u : slot_uis_)
				refresh_slot_list(u.slot_key, u.slot_key == skey ? std::min(row, static_cast<int>(sd.entries.size()) - 1) : -1);
		});
		QObject::connect(list, &QListWidget::currentRowChanged, [edit_btn, arm_btn, up_btn, down_btn, del_btn, list](int row) {
			const bool has = (row >= 0);
			edit_btn->setEnabled(has);
			arm_btn->setEnabled(has);
			up_btn->setEnabled(row > 0);
			down_btn->setEnabled(has && row + 1 < list->count());
			del_btn->setEnabled(has);
		});

		refresh_slot_list(skey, 0);
	}
}

void sm_template_data_editor_widget_t::refresh_slot_list(const std::string &slot_key, int select_row)
{
	slot_ui_t *ui = nullptr;
	for (auto &u : slot_uis_) {
		if (u.slot_key == slot_key) {
			ui = &u;
			break;
		}
	}
	if (!ui || !ui->list)
		return;

	const sm_template_slot_def_t *sdef = find_slot_def(tpl_def_, slot_key);
	const sm_template_slot_data_t *sd = nullptr;
	for (const auto &s : data_.slot_list) {
		if (s.slot_key == slot_key) {
			sd = &s;
			break;
		}
	}

	ui->list->clear();
	if (sd) {
		for (const auto &e : sd->entries) {
			QString text = QString::fromUtf8(sm_template_format_entry_label(sdef, e).c_str());
			if (!sd->active_entry_id.empty() && sd->active_entry_id == e.id)
				text = QString::fromUtf8("★ ") + text;
			const auto links = sm_template_collect_bidirectional_links(data_, slot_key, e.id);
			if (!links.empty()) {
				QStringList lparts;
				for (const auto &lk : links) {
					const sm_template_slot_def_t *tdef = find_slot_def(tpl_def_, lk.target_slot_key);
					for (const auto &ts : data_.slot_list) {
						if (ts.slot_key != lk.target_slot_key)
							continue;
						for (const auto &te : ts.entries) {
							if (te.id == lk.target_entry_id) {
								lparts << QString::fromUtf8(
									sm_template_format_entry_label(tdef, te).c_str());
								break;
							}
						}
					}
				}
				if (!lparts.isEmpty())
					text += QString::fromUtf8("   [🔗 ") + lparts.join(", ") + "]";
			}
			ui->list->addItem(text);
		}
	}

	if (ui->list->count() > 0) {
		const int row = (select_row >= 0 && select_row < ui->list->count()) ? select_row : 0;
		ui->list->setCurrentRow(row);
	} else {
		ui->edit_btn->setEnabled(false);
		ui->arm_btn->setEnabled(false);
		ui->up_btn->setEnabled(false);
		ui->down_btn->setEnabled(false);
		ui->del_btn->setEnabled(false);
	}
}

void sm_template_data_editor_widget_t::open_entry_editor(const std::string &slot_key, int edit_index)
{
	auto &sd = ensure_slot_data(&data_, slot_key);
	sm_template_entry_t initial;
	const bool is_edit = (edit_index >= 0 && edit_index < static_cast<int>(sd.entries.size()));
	if (is_edit)
		initial = sd.entries[static_cast<size_t>(edit_index)];

	sm_template_entry_editor_dialog_t dlg(tpl_def_, slot_key, initial, data_, this);
	if (dlg.exec() != QDialog::Accepted)
		return;

	sm_template_entry_t saved = dlg.result_entry();
	int next_row = edit_index;
	if (is_edit) {
		sd.entries[static_cast<size_t>(edit_index)] = saved;
	} else {
		sd.entries.push_back(saved);
		next_row = static_cast<int>(sd.entries.size()) - 1;
		if (sm_global_config_get().overlay_auto_link_on_create && tpl_def_.slot_list.size() >= 2) {
			sm_template_auto_link_new_entry(&data_, slot_key, saved.id);
		}
	}

	// Keep reverse links consistent when user explicitly cleared or changed a link to another slot
	for (const auto &[other_slot_key, chosen_target_id] : dlg.selected_links()) {
		for (auto &other_sd : data_.slot_list) {
			if (other_sd.slot_key != other_slot_key)
				continue;
			for (auto &oe : other_sd.entries) {
				if (oe.id != chosen_target_id) {
					oe.links.erase(std::remove_if(oe.links.begin(), oe.links.end(),
								      [&](const sm_template_entry_link_t &lk) {
									      return lk.target_slot_key == slot_key &&
										     lk.target_entry_id == saved.id;
								      }),
						       oe.links.end());
				}
			}
		}
	}

	sm_template_cleanup_dangling_links(&data_);
	for (const auto &u : slot_uis_)
		refresh_slot_list(u.slot_key, u.slot_key == slot_key ? next_row : -1);
}

void sm_template_data_editor_widget_t::rebuild_options_ui()
{
	option_uis_.clear();
	while (QLayoutItem *it = options_layout_->takeAt(0)) {
		if (QWidget *w = it->widget())
			w->deleteLater();
		delete it;
	}

	if (!has_tpl_def_ || tpl_def_.options.empty()) {
		options_group_->setVisible(false);
		return;
	}
	options_group_->setVisible(true);

	auto *form_holder = new QWidget(options_group_);
	auto *form = new QFormLayout(form_holder);
	form->setContentsMargins(0, 0, 0, 0);
	form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
	form->setVerticalSpacing(6);
	form->setHorizontalSpacing(10);

	auto find_saved = [&](const std::string &key) -> std::string {
		for (const auto &kv : data_.option_values) {
			if (kv.first == key)
				return kv.second;
		}
		return {};
	};

	for (const auto &opt : tpl_def_.options) {
		option_ui_t ui;
		ui.key = opt.key;
		ui.type = opt.type;
		const std::string saved = find_saved(opt.key);
		const std::string shown = (!saved.empty() || !is_source_level_) ? saved : opt.default_value;
		const QString lbl = QString::fromUtf8(opt.label.c_str());

		if (opt.type == sm_template_field_type_t::Select) {
			ui.combo = new QComboBox(form_holder);
			if (!is_source_level_)
				ui.combo->addItem(sm_tr("OverlayInheritFromSource"), QString());
			int sel = 0;
			for (size_t i = 0; i < opt.select_options.size(); ++i) {
				std::string val, disp;
				split_select_option(opt.select_options[i], &val, &disp);
				ui.combo->addItem(QString::fromUtf8(disp.c_str()), QString::fromUtf8(val.c_str()));
				if (!shown.empty() && val == shown)
					sel = ui.combo->count() - 1;
			}
			ui.combo->setCurrentIndex(sel);
			form->addRow(lbl, ui.combo);
		} else if (opt.type == sm_template_field_type_t::Color) {
			auto *row = new QHBoxLayout();
			row->setContentsMargins(0, 0, 0, 0);
			row->setSpacing(6);
			ui.line_edit = new QLineEdit(QString::fromUtf8(shown.c_str()), form_holder);
			ui.line_edit->setFixedWidth(150);
			ui.line_edit->setPlaceholderText(
				is_source_level_ ? QString::fromUtf8(opt.default_value.c_str())
						 : sm_tr("OverlayInheritFromSource"));
			ui.color_btn = new QPushButton(form_holder);
			ui.color_btn->setFixedSize(28, 26);
			ui.color_btn->setCursor(Qt::PointingHandCursor);
			ui.color_btn->setFocusPolicy(Qt::NoFocus);
			const QString init_col = shown.empty() ? QString::fromUtf8(opt.default_value.c_str())
							       : QString::fromUtf8(shown.c_str());
			style_color_swatch(ui.color_btn, init_col);
			QObject::connect(ui.line_edit, &QLineEdit::textChanged,
					 [btn = ui.color_btn, def = QString::fromUtf8(opt.default_value.c_str())](
						 const QString &t) {
						 style_color_swatch(btn, t.trimmed().isEmpty() ? def : t.trimmed());
					 });
			QObject::connect(ui.color_btn, &QPushButton::clicked,
					 [this, le = ui.line_edit, btn = ui.color_btn,
					  def = QString::fromUtf8(opt.default_value.c_str())]() {
						 const QColor start(le->text().trimmed().isEmpty() ? def : le->text());
						 const QColor c = QColorDialog::getColor(start, this);
						 if (c.isValid()) {
							 le->setText(c.name());
							 style_color_swatch(btn, c.name());
						 }
					 });
			row->addWidget(ui.line_edit);
			row->addWidget(ui.color_btn);
			row->addStretch(1);
			form->addRow(lbl, row);
		} else if (opt.type == sm_template_field_type_t::Bool) {
			ui.check = new QCheckBox(lbl, form_holder);
			const std::string eff = saved.empty() ? opt.default_value : saved;
			ui.check->setChecked(eff == "true" || eff == "1");
			form->addRow(QString(), ui.check);
		} else {
			ui.line_edit = new QLineEdit(QString::fromUtf8(shown.c_str()), form_holder);
			ui.line_edit->setCursorPosition(0);
			ui.line_edit->setToolTip(QString::fromUtf8(shown.c_str()));
			ui.line_edit->setPlaceholderText(
				is_source_level_ ? QString::fromUtf8(opt.default_value.c_str())
						 : sm_tr("OverlayInheritFromSource"));
			form->addRow(lbl, ui.line_edit);
		}

		option_uis_.push_back(ui);
	}
	options_layout_->addWidget(form_holder);
}

sm_template_data_t sm_template_data_editor_widget_t::collect_data() const
{
	sm_template_data_t out = data_;
	out.start_behavior = sm_template_start_behavior_from_int(start_behavior_combo_->currentData().toInt());
	const int delay_ms_val =
		start_delay_spin_ ? std::clamp(static_cast<int>(std::llround(start_delay_spin_->value() * 1000.0)), 0, 60000)
				  : SM_TPL_DEFAULT_START_DELAY_MS;
	if (is_source_level_) {
		out.start_delay_ms = delay_ms_val;
		out.auto_hide_sec = auto_hide_spin_->value();
		out.override_hide_on_stop = true;
		out.hide_on_stop = hide_on_stop_check_->isChecked();
	} else {
		out.start_delay_ms = (delay_inherit_check_ && delay_inherit_check_->isChecked()) ? -1 : delay_ms_val;
		out.auto_hide_sec = auto_hide_inherit_check_->isChecked() ? -1 : auto_hide_spin_->value();
		out.override_hide_on_stop = !hide_on_stop_inherit_check_->isChecked();
		out.hide_on_stop = hide_on_stop_check_->isChecked();
	}
	out.links_enabled = links_enabled_check_->isChecked();

	out.option_values.clear();
	for (const auto &ui : option_uis_) {
		std::string val;
		if (ui.type == sm_template_field_type_t::Select && ui.combo)
			val = ui.combo->currentData().toString().toUtf8().toStdString();
		else if (ui.type == sm_template_field_type_t::Bool && ui.check)
			val = ui.check->isChecked() ? "true" : "false";
		else if (ui.line_edit)
			val = ui.line_edit->text().trimmed().toUtf8().toStdString();
		if (!val.empty())
			out.option_values.emplace_back(ui.key, val);
	}
	sm_template_cleanup_dangling_links(&out);
	return out;
}

// ============================================================================
// Global Overlay Template Manager Dialog
// ============================================================================

bool sm_open_template_studio(QWidget *parent, const std::string &template_id, bool create_new)
{
	char *resolved = obs_module_file("studio/index.html");
	if (resolved) {
		const QString path = QString::fromUtf8(resolved);
		bfree(resolved);
		if (QFileInfo::exists(path)) {
			QUrl url = QUrl::fromLocalFile(path);
			QUrlQuery query;
			if (!template_id.empty())
				query.addQueryItem("template", QString::fromUtf8(template_id.c_str()));
			else if (create_new)
				query.addQueryItem("mode", "new");
			if (!query.isEmpty())
				url.setQuery(query);
			QDesktopServices::openUrl(url);
			return true;
		}
	}
	sm_silent_notice(parent, sm_tr("DockMenuOpenTemplateStudio"), sm_tr("TemplateStudioNotFoundMsg"));
	return false;
}

sm_overlay_templates_dialog_t::sm_overlay_templates_dialog_t(QWidget *parent) : QDialog(parent)
{
	setWindowTitle(sm_tr("OverlayTemplatesMgrTitle"));
	setMinimumSize(900, 560);
	resize(940, 620);

	const sm_theme_tokens_t th = sm_theme_from_widget(this);

	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(12, 12, 12, 12);
	root->setSpacing(10);

	auto *hint = new QLabel(sm_tr("OverlayTemplatesMgrHint"), this);
	hint->setWordWrap(true);
	hint->setStyleSheet(QString("color: %1; font-size: 11px;").arg(sm_qs(th.text_muted)));
	root->addWidget(hint);

	auto *split = new QSplitter(Qt::Horizontal, this);
	split->setChildrenCollapsible(false);

	// Left pane: template library + clean paired action grid
	auto *left = new QWidget(split);
	left->setMinimumWidth(316);
	auto *left_v = new QVBoxLayout(left);
	left_v->setContentsMargins(0, 0, 6, 0);
	left_v->setSpacing(6);

	tpl_list_ = new QListWidget(left);
	tpl_list_->setSpacing(2);
	left_v->addWidget(tpl_list_, 1);

	auto *left_btns_1 = new QHBoxLayout();
	left_btns_1->setSpacing(6);
	create_studio_btn_ = new QPushButton(sm_tr("OverlayTemplatesCreateStudioBtn"), left);
	configure_compact_text_btn(create_studio_btn_, th, 26, 11, 10, true);
	edit_studio_btn_ = new QPushButton(sm_tr("OverlayTemplatesEditStudioBtn"), left);
	configure_compact_text_btn(edit_studio_btn_, th, 26, 11, 10, false);
	left_btns_1->addWidget(create_studio_btn_, 1);
	left_btns_1->addWidget(edit_studio_btn_, 1);
	left_v->addLayout(left_btns_1);

	auto *left_btns_2 = new QHBoxLayout();
	left_btns_2->setSpacing(6);
	register_btn_ = new QPushButton(sm_tr("OverlayTemplatesRegisterBtn"), left);
	configure_compact_text_btn(register_btn_, th, 26, 11, 10, false);
	clone_btn_ = new QPushButton(sm_tr("OverlayTemplatesCloneBtn"), left);
	configure_compact_text_btn(clone_btn_, th, 26, 11, 10, false);
	left_btns_2->addWidget(register_btn_, 1);
	left_btns_2->addWidget(clone_btn_, 1);
	left_v->addLayout(left_btns_2);

	auto *left_btns_3 = new QHBoxLayout();
	left_btns_3->setSpacing(6);
	reload_manifest_btn_ = new QPushButton(sm_tr("OverlayTemplatesReloadManifestBtn"), left);
	configure_compact_text_btn(reload_manifest_btn_, th, 26, 11, 10, false);
	preview_btn_ = new QPushButton(sm_tr("OverlayTemplatesPreviewBtn"), left);
	configure_compact_text_btn(preview_btn_, th, 26, 11, 10, false);
	left_btns_3->addWidget(reload_manifest_btn_, 1);
	left_btns_3->addWidget(preview_btn_, 1);
	left_v->addLayout(left_btns_3);

	auto *left_btns_4 = new QHBoxLayout();
	left_btns_4->setSpacing(6);
	remove_btn_ = new QPushButton(sm_tr("DockBtnRemove"), left);
	configure_compact_text_btn(remove_btn_, th, 26, 11, 12, false);
	left_btns_4->addStretch(1);
	left_btns_4->addWidget(remove_btn_);
	left_v->addLayout(left_btns_4);

	// Right pane: details & slot schema editor
	auto *right = new QWidget(split);
	auto *right_v = new QVBoxLayout(right);
	right_v->setContentsMargins(8, 0, 0, 0);
	right_v->setSpacing(8);

	badge_lbl_ = new QLabel(right);
	badge_lbl_->setWordWrap(true);
	badge_lbl_->setStyleSheet("font-weight: 700; font-size: 12px;");
	right_v->addWidget(badge_lbl_);

	auto *meta_form = new QFormLayout();
	meta_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
	meta_form->setVerticalSpacing(7);
	meta_form->setHorizontalSpacing(10);
	name_edit_ = new QLineEdit(right);
	auto *path_row = new QHBoxLayout();
	path_row->setSpacing(6);
	path_edit_ = new QLineEdit(right);
	browse_path_btn_ = new QPushButton(sm_tr("ItemBrowseBtn"), right);
	configure_compact_text_btn(browse_path_btn_, th, 26, 11, 10, false);
	path_row->addWidget(path_edit_, 1);
	path_row->addWidget(browse_path_btn_);
	desc_edit_ = new QPlainTextEdit(right);
	desc_edit_->setFixedHeight(54);
	desc_edit_->setWordWrapMode(QTextOption::WordWrap);
	desc_edit_->setTabChangesFocus(true);
	desc_edit_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

	meta_form->addRow(sm_tr("OverlayTemplateNameLabel"), name_edit_);
	meta_form->addRow(sm_tr("OverlayTemplateHtmlPathLabel"), path_row);
	meta_form->addRow(sm_tr("OverlayTemplateDescLabel"), desc_edit_);
	right_v->addLayout(meta_form);

	auto *slots_grp = new QGroupBox(sm_tr("OverlayTemplateSlotsGroup"), right);
	auto *slots_v = new QVBoxLayout(slots_grp);
	slots_v->setSpacing(6);
	slots_list_ = new QListWidget(slots_grp);
	slots_list_->setMinimumHeight(130);
	slots_list_->setWordWrap(true);
	slots_list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	slots_list_->setSpacing(2);
	slots_v->addWidget(slots_list_, 1);
	auto *slot_btns = new QHBoxLayout();
	slot_btns->setSpacing(6);
	add_slot_btn_ = new QPushButton(sm_tr("OverlaySlotAddBtn"), slots_grp);
	configure_compact_text_btn(add_slot_btn_, th, 26, 11, 10, false);
	edit_slot_btn_ = new QPushButton(sm_tr("OverlayEntryEditBtn"), slots_grp);
	configure_compact_text_btn(edit_slot_btn_, th, 26, 11, 10, false);
	del_slot_btn_ = new QPushButton(sm_tr("DockBtnRemove"), slots_grp);
	configure_compact_text_btn(del_slot_btn_, th, 26, 11, 10, false);
	slot_btns->addWidget(add_slot_btn_);
	slot_btns->addWidget(edit_slot_btn_);
	slot_btns->addWidget(del_slot_btn_);
	slot_btns->addStretch(1);
	slots_v->addLayout(slot_btns);
	right_v->addWidget(slots_grp, 1);

	split->addWidget(left);
	split->addWidget(right);
	split->setStretchFactor(0, 2);
	split->setStretchFactor(1, 3);
	root->addWidget(split, 1);

	auto *footer_row = new QHBoxLayout();
	footer_row->setSpacing(8);
	footer_row->addStretch(1);
	save_tpl_btn_ = new QPushButton(sm_tr("OverlayTemplateSaveChangesBtn"), this);
	configure_compact_text_btn(save_tpl_btn_, th, 28, 11, 14, true);
	footer_row->addWidget(save_tpl_btn_);
	auto *close_btn = new QPushButton(sm_tr("SettingsCloseBtn"), this);
	configure_compact_text_btn(close_btn, th, 28, 11, 14, false);
	QObject::connect(close_btn, &QPushButton::clicked, this, &QDialog::accept);
	footer_row->addWidget(close_btn);
	root->addLayout(footer_row);

	QObject::connect(tpl_list_, &QListWidget::currentRowChanged, [this](int row) {
		current_row_ = row;
		load_selected_into_editor();
	});
	QObject::connect(register_btn_, &QPushButton::clicked, [this]() { register_html_template(); });
	QObject::connect(clone_btn_, &QPushButton::clicked, [this]() { clone_selected_template(); });
	QObject::connect(reload_manifest_btn_, &QPushButton::clicked, [this]() { reload_selected_manifest(); });
	QObject::connect(preview_btn_, &QPushButton::clicked, [this]() { open_selected_preview(); });
	QObject::connect(remove_btn_, &QPushButton::clicked, [this]() { remove_selected_template(); });
	QObject::connect(create_studio_btn_, &QPushButton::clicked,
			 [this]() { sm_open_template_studio(this, "", true); });
	QObject::connect(edit_studio_btn_, &QPushButton::clicked, [this]() {
		if (!editing_def_.id.empty())
			sm_open_template_studio(this, editing_def_.id, false);
	});
	QObject::connect(browse_path_btn_, &QPushButton::clicked, [this]() {
		const QString chosen = QFileDialog::getOpenFileName(this, sm_tr("BrowserLocalFile"), path_edit_->text(),
								    sm_tr("BrowserLocalFileFilter"));
		if (!chosen.isEmpty())
			path_edit_->setText(chosen);
	});
	QObject::connect(add_slot_btn_, &QPushButton::clicked, [this]() { add_or_edit_slot(-1); });
	QObject::connect(edit_slot_btn_, &QPushButton::clicked, [this]() {
		const int r = slots_list_->currentRow();
		if (r >= 0)
			add_or_edit_slot(r);
	});
	QObject::connect(del_slot_btn_, &QPushButton::clicked, [this]() {
		const int r = slots_list_->currentRow();
		if (r >= 0 && r < static_cast<int>(editing_def_.slot_list.size())) {
			editing_def_.slot_list.erase(editing_def_.slot_list.begin() + r);
			delete slots_list_->takeItem(r);
		}
	});
	QObject::connect(save_tpl_btn_, &QPushButton::clicked, [this]() { save_current_custom_template(); });

	reload_registry();
}

void sm_overlay_templates_dialog_t::reload_registry(const std::string &select_id)
{
	registry_ = sm_get_all_overlay_templates();
	tpl_list_->clear();
	int sel_row = 0;
	for (size_t i = 0; i < registry_.size(); ++i) {
		const auto &t = registry_[i];
		const QString tag = t.is_builtin ? sm_tr("OverlayTemplateBadgeBuiltin")
						 : sm_tr("OverlayTemplateBadgeCustom");
		tpl_list_->addItem(QString("[%1] %2").arg(tag, QString::fromUtf8(t.name.c_str())));
		if (!select_id.empty() && t.id == select_id)
			sel_row = static_cast<int>(i);
	}
	if (!registry_.empty()) {
		tpl_list_->setCurrentRow(sel_row);
	} else {
		current_row_ = -1;
		load_selected_into_editor();
	}
}

void sm_overlay_templates_dialog_t::load_selected_into_editor()
{
	const bool valid = (current_row_ >= 0 && current_row_ < static_cast<int>(registry_.size()));
	clone_btn_->setEnabled(valid);
	reload_manifest_btn_->setEnabled(valid);
	preview_btn_->setEnabled(valid);
	edit_studio_btn_->setEnabled(valid);

	if (!valid) {
		selected_id_.clear();
		editing_def_ = sm_overlay_template_def_t{};
		editing_is_custom_ = false;
		badge_lbl_->setText("");
		name_edit_->clear();
		path_edit_->clear();
		desc_edit_->clear();
		slots_list_->clear();
		remove_btn_->setEnabled(false);
		save_tpl_btn_->setEnabled(false);
		return;
	}

	editing_def_ = registry_[static_cast<size_t>(current_row_)];
	selected_id_ = editing_def_.id;
	editing_is_custom_ = !editing_def_.is_builtin;

	badge_lbl_->setText(editing_def_.is_builtin ? sm_tr("OverlayTemplateBuiltinReadonlyHint")
						    : sm_tr("OverlayTemplateCustomEditableHint"));
	const QString tpl_name = QString::fromUtf8(editing_def_.name.c_str());
	const QString tpl_path = QString::fromUtf8(editing_def_.html_path.c_str());
	const QString tpl_desc = QString::fromUtf8(editing_def_.description.c_str());
	name_edit_->setText(tpl_name);
	name_edit_->setCursorPosition(0);
	name_edit_->setToolTip(tpl_name);
	path_edit_->setText(tpl_path);
	path_edit_->setCursorPosition(0);
	path_edit_->setToolTip(tpl_path);
	desc_edit_->setPlainText(tpl_desc);
	desc_edit_->moveCursor(QTextCursor::Start);
	desc_edit_->setToolTip(tpl_desc);

	name_edit_->setReadOnly(!editing_is_custom_);
	path_edit_->setReadOnly(!editing_is_custom_);
	browse_path_btn_->setEnabled(editing_is_custom_);
	desc_edit_->setReadOnly(!editing_is_custom_);
	add_slot_btn_->setEnabled(editing_is_custom_);
	edit_slot_btn_->setEnabled(editing_is_custom_);
	del_slot_btn_->setEnabled(editing_is_custom_);
	save_tpl_btn_->setEnabled(editing_is_custom_);
	remove_btn_->setEnabled(editing_is_custom_);

	slots_list_->clear();
	for (const auto &sl : editing_def_.slot_list) {
		QStringList sfs;
		for (const auto &sf : sl.subfields)
			sfs << QString::fromUtf8(sf.label.c_str());
		slots_list_->addItem(QString("%1 (%2) — [%3]")
					     .arg(QString::fromUtf8(sl.label.c_str()),
						  QString::fromUtf8(sl.key.c_str()), sfs.join(", ")));
	}
}

void sm_overlay_templates_dialog_t::register_html_template()
{
	const QString chosen = QFileDialog::getOpenFileName(this, sm_tr("OverlayTemplatesRegisterBtn"), QString(),
							    sm_tr("BrowserLocalFileFilter"));
	if (chosen.isEmpty())
		return;

	const std::string utf8_path = chosen.toUtf8().toStdString();
	sm_overlay_template_def_t def;
	std::string err;
	if (!sm_template_load_from_file(utf8_path, &def, &err)) {
		// No manifest found: create a friendly starter custom template the user can customize in the UI
		def.id = "custom_" + sm_generate_uuid().substr(0, 8);
		def.name = QFileInfo(chosen).completeBaseName().toUtf8().toStdString();
		def.html_path = utf8_path;
		sm_template_slot_def_t s;
		s.key = "texto";
		s.label = obs_module_text("OverlayFallbackSlotLabel");
		s.display_format = "{titulo}";
		s.subfields.push_back({"titulo", obs_module_text("OverlayFallbackFieldLabel"),
				       sm_template_field_type_t::Text, "", "", {}, true});
		def.slot_list.push_back(std::move(s));
		sm_silent_notice(this, sm_tr("OverlayTemplatesMgrTitle"), sm_tr("OverlayTemplateNoManifestInfo"));
	} else {
		// Ensure custom registration does not collide with an existing builtin ID
		for (const auto &existing : registry_) {
			if (existing.id == def.id) {
				def.id = def.id + "_" + sm_generate_uuid().substr(0, 6);
				break;
			}
		}
	}
	def.is_builtin = false;

	sm_global_config_t cfg = sm_global_config_get();
	cfg.overlay_templates.push_back(def);
	sm_global_config_set(cfg);
	sm_global_config_save_default();
	reload_registry(def.id);
}

void sm_overlay_templates_dialog_t::clone_selected_template()
{
	if (current_row_ < 0 || current_row_ >= static_cast<int>(registry_.size()))
		return;
	const sm_overlay_template_def_t src = registry_[static_cast<size_t>(current_row_)];
	const QString default_name = QFileInfo(QString::fromUtf8(src.html_path.c_str())).completeBaseName() + "-custom.html";
	const QString dest = QFileDialog::getSaveFileName(this, sm_tr("OverlayTemplatesCloneBtn"), default_name,
							  sm_tr("BrowserLocalFileFilter"));
	if (dest.isEmpty())
		return;

	std::error_code ec;
	std::filesystem::copy_file(sm_path_from_utf8(src.html_path), sm_path_from_utf8(dest.toUtf8().toStdString()),
				   std::filesystem::copy_options::overwrite_existing, ec);
	if (ec) {
		sm_silent_notice(this, sm_tr("OverlayTemplatesMgrTitle"), sm_tr("OverlayTemplateCloneError"));
		return;
	}

	sm_overlay_template_def_t cloned = src;
	cloned.id = "custom_" + sm_generate_uuid().substr(0, 8);
	cloned.name = QFileInfo(dest).completeBaseName().toUtf8().toStdString();
	cloned.html_path = dest.toUtf8().toStdString();
	cloned.is_builtin = false;

	sm_global_config_t cfg = sm_global_config_get();
	cfg.overlay_templates.push_back(cloned);
	sm_global_config_set(cfg);
	sm_global_config_save_default();
	reload_registry(cloned.id);
}

void sm_overlay_templates_dialog_t::reload_selected_manifest()
{
	if (current_row_ < 0 || current_row_ >= static_cast<int>(registry_.size()))
		return;
	const std::string cur_id = editing_def_.id;
	const std::string html_path = path_edit_->text().trimmed().toUtf8().toStdString();
	sm_overlay_template_def_t parsed;
	std::string err;
	if (!sm_template_load_from_file(html_path, &parsed, &err)) {
		sm_silent_notice(this, sm_tr("OverlayTemplatesMgrTitle"),
				 sm_tr("OverlayTemplateManifestError") + "\n" + QString::fromUtf8(err.c_str()));
		return;
	}
	if (editing_is_custom_) {
		parsed.id = cur_id;
		parsed.is_builtin = false;
		sm_global_config_t cfg = sm_global_config_get();
		for (auto &t : cfg.overlay_templates) {
			if (t.id == cur_id) {
				t = parsed;
				break;
			}
		}
		sm_global_config_set(cfg);
		sm_global_config_save_default();
	}
	reload_registry(cur_id);
}

void sm_overlay_templates_dialog_t::open_selected_preview()
{
	if (current_row_ < 0 || current_row_ >= static_cast<int>(registry_.size()))
		return;
	const QString path = QString::fromUtf8(editing_def_.html_path.c_str());
	if (!path.isEmpty())
		QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

void sm_overlay_templates_dialog_t::remove_selected_template()
{
	if (!editing_is_custom_ || editing_def_.id.empty())
		return;
	if (!sm_silent_confirm(this, sm_tr("OverlayTemplatesMgrTitle"), sm_tr("OverlayTemplateRemoveConfirm"))) {
		return;
	}
	sm_global_config_t cfg = sm_global_config_get();
	cfg.overlay_templates.erase(std::remove_if(cfg.overlay_templates.begin(), cfg.overlay_templates.end(),
						   [&](const sm_overlay_template_def_t &t) {
							   return t.id == editing_def_.id;
						   }),
				    cfg.overlay_templates.end());
	sm_global_config_set(cfg);
	sm_global_config_save_default();
	reload_registry();
}

void sm_overlay_templates_dialog_t::add_or_edit_slot(int edit_index)
{
	if (!editing_is_custom_)
		return;
	sm_template_slot_def_t initial;
	const bool is_edit = (edit_index >= 0 && edit_index < static_cast<int>(editing_def_.slot_list.size()));
	if (is_edit)
		initial = editing_def_.slot_list[static_cast<size_t>(edit_index)];
	sm_slot_schema_editor_dialog_t dlg(initial, this);
	if (dlg.exec() != QDialog::Accepted)
		return;
	if (is_edit)
		editing_def_.slot_list[static_cast<size_t>(edit_index)] = dlg.result_slot();
	else
		editing_def_.slot_list.push_back(dlg.result_slot());

	slots_list_->clear();
	for (const auto &sl : editing_def_.slot_list) {
		QStringList sfs;
		for (const auto &sf : sl.subfields)
			sfs << QString::fromUtf8(sf.label.c_str());
		slots_list_->addItem(QString("%1 (%2) — [%3]")
					     .arg(QString::fromUtf8(sl.label.c_str()),
						  QString::fromUtf8(sl.key.c_str()), sfs.join(", ")));
	}
}

void sm_overlay_templates_dialog_t::save_current_custom_template()
{
	if (!editing_is_custom_ || editing_def_.id.empty())
		return;
	editing_def_.name = name_edit_->text().trimmed().toUtf8().toStdString();
	editing_def_.html_path = path_edit_->text().trimmed().toUtf8().toStdString();
	editing_def_.description = desc_edit_->toPlainText().trimmed().toUtf8().toStdString();

	sm_global_config_t cfg = sm_global_config_get();
	for (auto &t : cfg.overlay_templates) {
		if (t.id == editing_def_.id) {
			t = editing_def_;
			break;
		}
	}
	sm_global_config_set(cfg);
	sm_global_config_save_default();
	reload_registry(editing_def_.id);
}

} // namespace sm

#endif // SM_HAS_OBS && SM_HAS_FRONTEND && SM_HAS_QT && !SM_STANDALONE_TESTS
