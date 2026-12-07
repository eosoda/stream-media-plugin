/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "ui/dock-widget.h"

#if defined(SM_HAS_OBS) && defined(SM_HAS_FRONTEND) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

#include "automation/stream-automation.h"
#include "dragdrop/drop-handler.h"
#include "media/media-probe-cache.h"
#include "media/watch-folder.h"
#include "overlay/overlay-source.h"
#include "ui/dialogs.h"
#include "ui/overlay-dock-widget.h"
#include "ui/overlay-template-dialogs.h"
#include "ui/rundown-rows.h"
#include "ui/theme.h"

#if defined(SM_ENABLE_CUE_PREVIEW)
#include "preview/cue-preview-widget.h"
#endif

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEnterEvent>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QTime>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace sm {

namespace {

inline constexpr const char *SM_MIME_DOCK_TAB_ID = "application/x-sm-dock-tab";

std::vector<std::string> extract_dock_local_paths(const QMimeData *mime)
{
	std::vector<std::string> out;
	if (!mime || !mime->hasUrls())
		return out;
	const QList<QUrl> urls = mime->urls();
	out.reserve(static_cast<size_t>(urls.size()));
	for (const QUrl &url : urls) {
		if (!url.isLocalFile())
			continue;
		const QString local = url.toLocalFile();
		if (!local.isEmpty())
			out.push_back(local.toUtf8().constData());
	}
	return out;
}

} // namespace

class sm_dock_tab_chip_t : public QFrame {
public:
	sm_dock_tab_chip_t(const std::string &tab_id, const QString &title, bool active, const QString &tooltip,
			   const sm_theme_tokens_t &th, QWidget *parent = nullptr)
		: QFrame(parent), tab_id_(tab_id), title_(title), active_(active), theme_(th)
	{
		setObjectName("smDockTabChip");
		setFixedHeight(32);
		setFocusPolicy(Qt::NoFocus);
		setCursor(Qt::PointingHandCursor);
		setAcceptDrops(true);
		setAttribute(Qt::WA_Hover, true);
		setToolTip(tooltip);
		setContextMenuPolicy(Qt::CustomContextMenu);

		auto *lay = new QHBoxLayout(this);
		lay->setContentsMargins(10, 0, 6, 0);
		lay->setSpacing(6);

		dot_lbl_ = new QLabel(this);
		dot_lbl_->setFixedSize(10, 10);
		dot_lbl_->setStyleSheet("border: none; background: transparent;");
		dot_lbl_->setPixmap(make_tally_dot_icon(QColor(sm_qs(th.text_dim)), 10).pixmap(10, 10));
		lay->addWidget(dot_lbl_);

		title_lbl_ = new QLabel(title_, this);
		title_lbl_->setStyleSheet("border: none; background: transparent;");
		lay->addWidget(title_lbl_);

		count_lbl_ = new QLabel(this);
		count_lbl_->setStyleSheet("border: none; background: transparent;");
		count_lbl_->setVisible(false);
		lay->addWidget(count_lbl_);

		close_btn_ = new QPushButton(this);
		close_btn_->setFixedSize(18, 18);
		close_btn_->setIconSize(QSize(10, 10));
		close_btn_->setFocusPolicy(Qt::NoFocus);
		close_btn_->setCursor(Qt::PointingHandCursor);
		close_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockTabCloseTooltip")));
		close_btn_->setVisible(active_);
		QObject::connect(close_btn_, &QPushButton::clicked, [this]() {
			if (on_close_)
				on_close_();
		});
		lay->addWidget(close_btn_);

		QObject::connect(this, &QWidget::customContextMenuRequested, [this](const QPoint &pos) {
			if (on_context_menu_)
				on_context_menu_(mapToGlobal(pos));
		});

		apply_theme(th);
	}

	void set_callbacks(std::function<void()> on_select, std::function<void()> on_rename,
			   std::function<void()> on_close, std::function<void(const QPoint &)> on_ctx,
			   std::function<void(const std::string &, const std::string &, bool)> on_drop)
	{
		on_select_ = std::move(on_select);
		on_rename_ = std::move(on_rename);
		on_close_ = std::move(on_close);
		on_context_menu_ = std::move(on_ctx);
		on_drop_ = std::move(on_drop);
	}

	void set_tally_color(const QColor &dot)
	{
		if (dot_lbl_)
			dot_lbl_->setPixmap(make_tally_dot_icon(dot, 10).pixmap(10, 10));
	}

	void set_item_count(int count)
	{
		if (count_ == count)
			return;
		count_ = count;
		if (!count_lbl_)
			return;
		if (count >= 0) {
			count_lbl_->setText(QString("(%1)").arg(count));
			count_lbl_->setVisible(true);
		} else {
			count_lbl_->setVisible(false);
		}
	}

	void set_effective_color(sm_item_color_t color)
	{
		if (effective_color_ == color)
			return;
		effective_color_ = color;
		apply_theme(theme_);
	}

	void apply_theme(const sm_theme_tokens_t &th)
	{
		theme_ = th;
		const char *hex = sm_item_color_hex(effective_color_);
		const bool has_col = (hex && hex[0] != '\0');
		const QString left_strip = has_col ? QString("border-left: 3px solid %1; ").arg(QString::fromUtf8(hex))
						   : QString();

		if (active_) {
			setStyleSheet(QString("QFrame#smDockTabChip { background-color: %1; border: 1px solid %2; %3"
					      "border-radius: 5px; }"
					      "QFrame#smDockTabChip:hover { background-color: %1; }")
					      .arg(sm_qs(th.accent_bg), sm_qs(th.accent), left_strip));
			if (title_lbl_) {
				title_lbl_->setStyleSheet(
					QString("border: none; background: transparent; color: %1; "
						"font-size: 12px; font-weight: 700;")
						.arg(sm_qs(th.text_primary)));
			}
			if (count_lbl_) {
				count_lbl_->setStyleSheet(
					QString("border: none; background: transparent; color: %1; font-size: 11px;")
						.arg(sm_qs(th.text_secondary)));
			}
		} else {
			setStyleSheet(QString("QFrame#smDockTabChip { background-color: %1; border: 1px solid %2; %3"
					      "border-radius: 5px; }"
					      "QFrame#smDockTabChip:hover { background-color: %4; border-color: %5; %3 }")
					      .arg(sm_qs(th.surface_pill), sm_qs(th.border_subtle), left_strip,
						   sm_qs(th.surface_pill_hover), sm_qs(th.border_hover)));
			if (title_lbl_) {
				title_lbl_->setStyleSheet(
					QString("border: none; background: transparent; color: %1; "
						"font-size: 12px; font-weight: 600;")
						.arg(sm_qs(th.text_secondary)));
			}
			if (count_lbl_) {
				count_lbl_->setStyleSheet(
					QString("border: none; background: transparent; color: %1; font-size: 11px;")
						.arg(sm_qs(th.text_muted)));
			}
		}

		if (close_btn_) {
			close_btn_->setIcon(
				make_dock_icon(sm_dock_icon_t::Close,
					       QColor(sm_qs(active_ ? th.text_secondary : th.text_muted)), 10));
			close_btn_->setStyleSheet(
				QString("QPushButton { background: transparent; border: none; border-radius: 3px; "
					"padding: 0px; min-width: 0px; min-height: 0px; }"
					"QPushButton:hover { background-color: %1; }")
					.arg(sm_qs(th.danger_bg)));
			close_btn_->setVisible(active_ || hovered_);
		}
	}

protected:
	void enterEvent(QEnterEvent *event) override
	{
		hovered_ = true;
		if (close_btn_)
			close_btn_->setVisible(true);
		QFrame::enterEvent(event);
	}

	void leaveEvent(QEvent *event) override
	{
		hovered_ = false;
		if (close_btn_)
			close_btn_->setVisible(active_);
		QFrame::leaveEvent(event);
	}

	void mousePressEvent(QMouseEvent *event) override
	{
		if (event && event->button() == Qt::MiddleButton) {
			if (on_close_)
				on_close_();
			event->accept();
			return;
		}
		if (event && event->button() == Qt::LeftButton) {
			drag_start_pos_ = event->position().toPoint();
			drag_armed_ = true;
			did_drag_ = false;
		}
		QFrame::mousePressEvent(event);
	}

	void mouseMoveEvent(QMouseEvent *event) override
	{
		if (drag_armed_ && event && (event->buttons() & Qt::LeftButton)) {
			const QPoint cur = event->position().toPoint();
			if ((cur - drag_start_pos_).manhattanLength() >= QApplication::startDragDistance()) {
				drag_armed_ = false;
				did_drag_ = true;
				auto *drag = new QDrag(this);
				auto *mime = new QMimeData();
				mime->setData(SM_MIME_DOCK_TAB_ID, QByteArray::fromStdString(tab_id_));
				drag->setMimeData(mime);
				drag->setPixmap(grab());
				drag->setHotSpot(cur);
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
		if (click && on_select_) {
			on_select_();
			event->accept();
			return;
		}
		QFrame::mouseReleaseEvent(event);
	}

	void mouseDoubleClickEvent(QMouseEvent *event) override
	{
		if (event && event->button() == Qt::LeftButton && on_rename_) {
			drag_armed_ = false;
			did_drag_ = true;
			on_rename_();
			event->accept();
			return;
		}
		QFrame::mouseDoubleClickEvent(event);
	}

	void dragEnterEvent(QDragEnterEvent *event) override
	{
		if (event && event->mimeData() && event->mimeData()->hasFormat(SM_MIME_DOCK_TAB_ID)) {
			const std::string dragged = event->mimeData()->data(SM_MIME_DOCK_TAB_ID).toStdString();
			if (!dragged.empty() && dragged != tab_id_) {
				drop_side_ = (event->position().x() >= width() * 0.5) ? 1 : -1;
				update();
				event->acceptProposedAction();
				return;
			}
		}
		if (event)
			event->ignore();
	}

	void dragMoveEvent(QDragMoveEvent *event) override
	{
		if (event && event->mimeData() && event->mimeData()->hasFormat(SM_MIME_DOCK_TAB_ID)) {
			const std::string dragged = event->mimeData()->data(SM_MIME_DOCK_TAB_ID).toStdString();
			if (!dragged.empty() && dragged != tab_id_) {
				const int side = (event->position().x() >= width() * 0.5) ? 1 : -1;
				if (side != drop_side_) {
					drop_side_ = side;
					update();
				}
				event->acceptProposedAction();
				return;
			}
		}
		if (event)
			event->ignore();
	}

	void dragLeaveEvent(QDragLeaveEvent *event) override
	{
		if (drop_side_ != 0) {
			drop_side_ = 0;
			update();
		}
		QFrame::dragLeaveEvent(event);
	}

	void dropEvent(QDropEvent *event) override
	{
		const int side = (event && event->position().x() >= width() * 0.5) ? 1 : -1;
		drop_side_ = 0;
		update();
		if (event && event->mimeData() && event->mimeData()->hasFormat(SM_MIME_DOCK_TAB_ID)) {
			const std::string dragged = event->mimeData()->data(SM_MIME_DOCK_TAB_ID).toStdString();
			if (!dragged.empty() && dragged != tab_id_ && on_drop_) {
				on_drop_(dragged, tab_id_, side > 0);
				event->acceptProposedAction();
				return;
			}
		}
		if (event)
			event->ignore();
	}

	void paintEvent(QPaintEvent *event) override
	{
		QFrame::paintEvent(event);
		if (drop_side_ != 0) {
			QPainter p(this);
			const int x = (drop_side_ < 0) ? 1 : (width() - 3);
			p.fillRect(x, 3, 2, height() - 6, QColor(sm_qs(theme_.accent)));
		}
	}

private:
	std::string tab_id_;
	QString title_;
	bool active_ = false;
	bool hovered_ = false;
	sm_item_color_t effective_color_ = sm_item_color_t::SM_COLOR_NONE;
	int count_ = -1;
	int drop_side_ = 0;
	QPoint drag_start_pos_;
	bool drag_armed_ = false;
	bool did_drag_ = false;
	sm_theme_tokens_t theme_;

	QLabel *dot_lbl_ = nullptr;
	QLabel *title_lbl_ = nullptr;
	QLabel *count_lbl_ = nullptr;
	QPushButton *close_btn_ = nullptr;

	std::function<void()> on_select_;
	std::function<void()> on_rename_;
	std::function<void()> on_close_;
	std::function<void(const QPoint &)> on_context_menu_;
	std::function<void(const std::string &, const std::string &, bool)> on_drop_;
};

sm_drop_dock_widget_t::sm_drop_dock_widget_t(bool preview_hook_active, QWidget *parent)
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

	// 0. Tab Bar (visible in SM_DOCK_MODE_AUTO and SM_DOCK_MODE_TABS)
	tab_bar_widget_ = new QWidget(this);
	auto *tab_bar_row = new QHBoxLayout(tab_bar_widget_);
	tab_bar_row->setContentsMargins(0, 0, 0, 0);
	tab_bar_row->setSpacing(4);

	tab_scroll_left_btn_ = new QPushButton(QString::fromUtf8("‹"), tab_bar_widget_);
	tab_scroll_left_btn_->setFixedSize(20, 32);
	tab_scroll_left_btn_->setFocusPolicy(Qt::NoFocus);
	tab_scroll_left_btn_->setCursor(Qt::PointingHandCursor);
	tab_scroll_left_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockTabScrollLeftTooltip")));
	tab_scroll_left_btn_->setVisible(false);
	tab_bar_row->addWidget(tab_scroll_left_btn_);

	tab_scroll_ = new sm_tab_scroll_area_t(tab_bar_widget_);
	tab_scroll_->setWidgetResizable(true);
	tab_scroll_->setFrameShape(QFrame::NoFrame);
	tab_scroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	tab_scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	tab_scroll_->setFixedHeight(36);
	tab_scroll_->setStyleSheet("QScrollArea { background: transparent; border: none; }");

	tab_strip_container_ = new QWidget(tab_scroll_);
	tab_strip_container_->setStyleSheet("background: transparent;");
	tab_strip_layout_ = new QHBoxLayout(tab_strip_container_);
	tab_strip_layout_->setContentsMargins(0, 2, 0, 2);
	tab_strip_layout_->setSpacing(5);
	tab_scroll_->setWidget(tab_strip_container_);
	tab_bar_row->addWidget(tab_scroll_, 1);

	tab_scroll_right_btn_ = new QPushButton(QString::fromUtf8("›"), tab_bar_widget_);
	tab_scroll_right_btn_->setFixedSize(20, 32);
	tab_scroll_right_btn_->setFocusPolicy(Qt::NoFocus);
	tab_scroll_right_btn_->setCursor(Qt::PointingHandCursor);
	tab_scroll_right_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockTabScrollRightTooltip")));
	tab_scroll_right_btn_->setVisible(false);
	tab_bar_row->addWidget(tab_scroll_right_btn_);

	if (QScrollBar *hsb = tab_scroll_->horizontalScrollBar()) {
		QObject::connect(hsb, &QScrollBar::rangeChanged, [this](int, int) { update_tab_scroll_buttons(); });
		QObject::connect(hsb, &QScrollBar::valueChanged, [this](int) { update_tab_scroll_buttons(); });
	}
	QObject::connect(tab_scroll_left_btn_, &QPushButton::clicked, [this]() {
		if (tab_scroll_ && tab_scroll_->horizontalScrollBar()) {
			QScrollBar *hsb = tab_scroll_->horizontalScrollBar();
			hsb->setValue(std::max(0, hsb->value() - 140));
		}
	});
	QObject::connect(tab_scroll_right_btn_, &QPushButton::clicked, [this]() {
		if (tab_scroll_ && tab_scroll_->horizontalScrollBar()) {
			QScrollBar *hsb = tab_scroll_->horizontalScrollBar();
			hsb->setValue(std::min(hsb->maximum(), hsb->value() + 140));
		}
	});

	add_tab_btn_ = new QPushButton("+", tab_bar_widget_);
	add_tab_btn_->setFixedHeight(32);
	add_tab_btn_->setFocusPolicy(Qt::NoFocus);
	add_tab_btn_->setCursor(Qt::PointingHandCursor);
	add_tab_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockTabAddTooltip")));
	QObject::connect(add_tab_btn_, &QPushButton::clicked, [this]() { open_add_tab_menu(add_tab_btn_); });
	tab_bar_row->addWidget(add_tab_btn_);

	tab_source_cfg_btn_ = new QPushButton(tab_bar_widget_);
	tab_source_cfg_btn_->setFixedSize(28, 28);
	tab_source_cfg_btn_->setFocusPolicy(Qt::NoFocus);
	tab_source_cfg_btn_->setIconSize(QSize(14, 14));
	tab_source_cfg_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockSourceConfigTooltip")));
	QObject::connect(tab_source_cfg_btn_, &QPushButton::clicked, [this]() { open_source_profile_dialog(); });
	tab_bar_row->addWidget(tab_source_cfg_btn_);

	tab_mode_btn_ = new QPushButton(tab_bar_widget_);
	tab_mode_btn_->setFixedSize(28, 28);
	tab_mode_btn_->setFocusPolicy(Qt::NoFocus);
	tab_mode_btn_->setIconSize(QSize(15, 15));
	tab_mode_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockModeQuickTooltip")));
	QObject::connect(tab_mode_btn_, &QPushButton::clicked,
			 [this]() { open_quick_dock_mode_menu(tab_mode_btn_); });
	tab_bar_row->addWidget(tab_mode_btn_);

	tab_settings_btn_ = new QPushButton(tab_bar_widget_);
	tab_settings_btn_->setFixedSize(28, 28);
	tab_settings_btn_->setFocusPolicy(Qt::NoFocus);
	tab_settings_btn_->setIconSize(QSize(16, 16));
	tab_settings_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnGlobalSettings")));
	QObject::connect(tab_settings_btn_, &QPushButton::clicked, [this]() { open_global_settings(); });
	tab_bar_row->addWidget(tab_settings_btn_);
	tab_bar_widget_->setVisible(false);
	root_layout_->addWidget(tab_bar_widget_);

	// 1. Unified single-row Target Scene & Source header + Source Settings + Global Settings
	scene_row_widget_ = new QWidget(this);
	auto *scene_row = new QHBoxLayout(scene_row_widget_);
	scene_row->setContentsMargins(0, 0, 0, 0);
	scene_row->setSpacing(4);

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
		selected_item_ids_.clear();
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
		selected_item_ids_.clear();
#if defined(SM_ENABLE_CUE_PREVIEW)
		if (cue_preview_)
			cue_preview_->clear_and_hide();
#endif
		persist_target_selection();
		refresh_scene_playlist();
	});
	source_combo_->setVisible(false);
	scene_row->addWidget(source_combo_, 1);

	src_cfg_btn_ = new QPushButton(scene_row_widget_);
	src_cfg_btn_->setFixedSize(26, 26);
	src_cfg_btn_->setFocusPolicy(Qt::NoFocus);
	src_cfg_btn_->setIconSize(QSize(14, 14));
	src_cfg_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockSourceConfigTooltip")));
	QObject::connect(src_cfg_btn_, &QPushButton::clicked, [this]() { open_source_profile_dialog(); });
	scene_row->addWidget(src_cfg_btn_);

	scene_mode_btn_ = new QPushButton(scene_row_widget_);
	scene_mode_btn_->setFixedSize(26, 26);
	scene_mode_btn_->setFocusPolicy(Qt::NoFocus);
	scene_mode_btn_->setIconSize(QSize(13, 13));
	scene_mode_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockModeQuickTooltip")));
	QObject::connect(scene_mode_btn_, &QPushButton::clicked,
			 [this]() { open_quick_dock_mode_menu(scene_mode_btn_); });
	scene_row->addWidget(scene_mode_btn_);

	scene_settings_btn_ = new QPushButton(scene_row_widget_);
	scene_settings_btn_->setFixedSize(26, 26);
	scene_settings_btn_->setFocusPolicy(Qt::NoFocus);
	scene_settings_btn_->setIconSize(QSize(14, 14));
	scene_settings_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnGlobalSettings")));
	QObject::connect(scene_settings_btn_, &QPushButton::clicked, [this]() { open_global_settings(); });
	scene_row->addWidget(scene_settings_btn_);
	root_layout_->addWidget(scene_row_widget_);

	// Container for Player + List Controls (hidden when target scene has no StreamMedia source)
	deck_controls_widget_ = new QWidget(this);
	controls_root_ = new QVBoxLayout(deck_controls_widget_);
	controls_root_->setContentsMargins(0, 0, 0, 0);
	controls_root_->setSpacing(8);

	// 2. Dynamic Player "No Ar" (1 line when Idle, expands to 2 lines + VU when Active/Paused)
	player_card_ = new QFrame(deck_controls_widget_);
	player_card_->setFrameShape(QFrame::StyledPanel);
	player_layout_ = new QVBoxLayout(player_card_);
	player_layout_->setContentsMargins(8, 7, 8, 7);
	player_layout_->setSpacing(5);

	auto *now_row = new QHBoxLayout();
	now_row->setContentsMargins(0, 0, 0, 0);
	now_row->setSpacing(5);

	idle_play_btn_ = new QPushButton(player_card_);
	idle_play_btn_->setFixedSize(24, 22);
	idle_play_btn_->setFocusPolicy(Qt::NoFocus);
	idle_play_btn_->setIconSize(QSize(12, 12));
	idle_play_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnPlay")));
	QObject::connect(idle_play_btn_, &QPushButton::clicked,
			 [this]() { sm_target_play_pause_toggle(current_target()); });
	now_row->addWidget(idle_play_btn_);

	now_playing_label_ =
		new sm_elided_label_t(QString::fromUtf8(obs_module_text("DockNoVideoActive")), player_card_);
	now_row->addWidget(now_playing_label_, 1);

	countdown_label_ = new sm_clickable_label_t("-00:00", player_card_);
	countdown_label_->setToolTip(QString::fromUtf8(obs_module_text("DockTimerClickTooltip")));
	countdown_label_->set_on_click([this]() { toggle_compact_timer_mode(); });
	countdown_label_->setVisible(false);
	now_row->addWidget(countdown_label_);

	muted_badge_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("DockMutedBadge")), player_card_);
	muted_badge_btn_->setFixedHeight(20);
	muted_badge_btn_->setFocusPolicy(Qt::NoFocus);
	muted_badge_btn_->setCursor(Qt::PointingHandCursor);
	muted_badge_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockMutedBadgeTooltip")));
	muted_badge_btn_->setVisible(false);
	QObject::connect(muted_badge_btn_, &QPushButton::clicked, [this]() {
		sm_target_set_muted(current_target(), false);
		request_refresh();
	});
	now_row->addWidget(muted_badge_btn_);

	send_program_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("DockBtnSendProgram")), player_card_);
	send_program_btn_->setFixedHeight(22);
	send_program_btn_->setFocusPolicy(Qt::NoFocus);
	send_program_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnSendProgramTooltip")));
	QObject::connect(send_program_btn_, &QPushButton::clicked, [this]() {
		sm_target_send_to_program(current_target());
		request_refresh();
	});
	now_row->addWidget(send_program_btn_);
	player_layout_->addLayout(now_row);

	player_active_row_widget_ = new QWidget(player_card_);
	player_active_row_widget_->setStyleSheet("background: transparent;");
	auto *active_row = new QHBoxLayout(player_active_row_widget_);
	active_row->setContentsMargins(0, 0, 0, 0);
	active_row->setSpacing(4);

	prev_btn_ = new QPushButton(player_active_row_widget_);
	play_pause_btn_ = new QPushButton(player_active_row_widget_);
	stop_btn_ = new QPushButton(player_active_row_widget_);
	restart_btn_ = new QPushButton(player_active_row_widget_);
	next_btn_ = new QPushButton(player_active_row_widget_);
	for (QPushButton *b : {prev_btn_, play_pause_btn_, stop_btn_, restart_btn_, next_btn_}) {
		b->setFixedSize(b == play_pause_btn_ ? 28 : 24, 24);
		b->setFocusPolicy(Qt::NoFocus);
		b->setIconSize(QSize(b == play_pause_btn_ ? 14 : 13, b == play_pause_btn_ ? 14 : 13));
	}

	QObject::connect(prev_btn_, &QPushButton::clicked, [this]() { sm_target_previous_item(current_target()); });
	QObject::connect(play_pause_btn_, &QPushButton::clicked,
			 [this]() { sm_target_play_pause_toggle(current_target()); });
	QObject::connect(stop_btn_, &QPushButton::clicked, [this]() { sm_target_stop(current_target()); });
	QObject::connect(restart_btn_, &QPushButton::clicked, [this]() { sm_target_restart(current_target()); });
	QObject::connect(next_btn_, &QPushButton::clicked, [this]() { sm_target_next_item(current_target()); });

	active_row->addWidget(prev_btn_);
	active_row->addWidget(play_pause_btn_);
	active_row->addWidget(stop_btn_);
	active_row->addWidget(restart_btn_);
	active_row->addWidget(next_btn_);

	progress_slider_ = new sm_click_slider_t(Qt::Horizontal, player_active_row_widget_);
	progress_slider_->setRange(0, 1000);
	progress_slider_->setMinimumWidth(44);
	progress_slider_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	QObject::connect(progress_slider_, &QSlider::sliderPressed, [this]() { seeking_ = true; });
	QObject::connect(progress_slider_, &QSlider::sliderReleased, [this]() {
		seeking_ = false;
		if (cached_duration_ms_ > 0) {
			const int64_t target_ms =
				(static_cast<int64_t>(progress_slider_->value()) * cached_duration_ms_) / 1000;
			sm_target_seek(current_target(), target_ms);
		}
	});
	active_row->addWidget(progress_slider_, 1);

	time_label_ = new sm_clickable_label_t("00:00 / 00:00", player_active_row_widget_);
	time_label_->setToolTip(QString::fromUtf8(obs_module_text("DockTimerClickTooltip")));
	time_label_->set_on_click([this]() { toggle_compact_timer_mode(); });
	active_row->addWidget(time_label_);

	// Compact inline Overlay toggle + Reload inside active row (visible only when active & overlay configured)
	overlay_row_widget_ = new QWidget(player_active_row_widget_);
	overlay_row_widget_->setStyleSheet("background: transparent;");
	auto *overlay_row = new QHBoxLayout(overlay_row_widget_);
	overlay_row->setContentsMargins(2, 0, 0, 0);
	overlay_row->setSpacing(3);
	auto *ovl_split = new QHBoxLayout();
	ovl_split->setContentsMargins(0, 0, 0, 0);
	ovl_split->setSpacing(0);
	overlay_vis_btn_ =
		new QPushButton(QString::fromUtf8(obs_module_text("DockBtnOverlayShort")), overlay_row_widget_);
	overlay_vis_btn_->setCheckable(true);
	overlay_vis_btn_->setChecked(true);
	overlay_vis_btn_->setFixedHeight(24);
	overlay_vis_btn_->setFocusPolicy(Qt::NoFocus);
	overlay_vis_btn_->setCursor(Qt::PointingHandCursor);
	overlay_vis_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockOverlayToggle")));
	QObject::connect(overlay_vis_btn_, &QPushButton::clicked,
			 [this]() { sm_target_toggle_overlay_smart(current_target()); });
	ovl_split->addWidget(overlay_vis_btn_);

	overlay_menu_btn_ = new QPushButton(overlay_row_widget_);
	overlay_menu_btn_->setFixedSize(18, 24);
	overlay_menu_btn_->setIconSize(QSize(10, 10));
	overlay_menu_btn_->setFocusPolicy(Qt::NoFocus);
	overlay_menu_btn_->setCursor(Qt::PointingHandCursor);
	overlay_menu_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnOverlayGcTooltip")));
	QObject::connect(overlay_menu_btn_, &QPushButton::clicked,
			 [this]() { open_quick_source_overlay_menu(overlay_menu_btn_); });
	ovl_split->addWidget(overlay_menu_btn_);
	overlay_row->addLayout(ovl_split);

	overlay_reload_btn_ = new QPushButton(overlay_row_widget_);
	overlay_reload_btn_->setFixedSize(24, 24);
	overlay_reload_btn_->setFocusPolicy(Qt::NoFocus);
	overlay_reload_btn_->setIconSize(QSize(13, 13));
	overlay_reload_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockOverlayReload")));
	QObject::connect(overlay_reload_btn_, &QPushButton::clicked,
			 [this]() { sm_target_reload_overlay(current_target()); });
	overlay_row->addWidget(overlay_reload_btn_);
	overlay_row_widget_->setVisible(false);
	active_row->addWidget(overlay_row_widget_);

	player_active_row_widget_->setVisible(false);
	player_layout_->addWidget(player_active_row_widget_);

	// Compact "Up Next" + Active Block Remaining row
	next_up_row_widget_ = new QWidget(player_card_);
	next_up_row_widget_->setStyleSheet("background: transparent;");
	auto *next_up_row = new QHBoxLayout(next_up_row_widget_);
	next_up_row->setContentsMargins(0, 0, 0, 0);
	next_up_row->setSpacing(4);
	next_prefix_lbl_ = new QLabel(QString::fromUtf8(obs_module_text("DockNextUpPrefix")), next_up_row_widget_);
	next_up_row->addWidget(next_prefix_lbl_);

	next_up_label_ = new sm_elided_label_t("", next_up_row_widget_);
	next_up_row->addWidget(next_up_label_, 1);

	block_rem_label_ = new QLabel(next_up_row_widget_);
	block_rem_label_->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
	block_rem_label_->setVisible(false);
	next_up_row->addWidget(block_rem_label_);

	next_clear_btn_ = new QPushButton(next_up_row_widget_);
	next_clear_btn_->setFixedSize(16, 16);
	next_clear_btn_->setFocusPolicy(Qt::NoFocus);
	next_clear_btn_->setIconSize(QSize(10, 10));
	next_clear_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockNextClearTooltip")));
	next_clear_btn_->setVisible(false);
	QObject::connect(next_clear_btn_, &QPushButton::clicked,
			 [this]() { sm_target_set_queued_next_item(current_target(), ""); });
	next_up_row->addWidget(next_clear_btn_);
	next_up_row_widget_->setVisible(false);
	player_layout_->addWidget(next_up_row_widget_);

	// Sleek 3px integrated VU meter bar at the base of the Player Card (shown only when active)
	vu_meter_ = new QProgressBar(player_card_);
	vu_meter_->setRange(0, 100);
	vu_meter_->setValue(0);
	vu_meter_->setTextVisible(false);
	vu_meter_->setFixedHeight(3);
	vu_meter_->setVisible(false);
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
	cue_preview_->set_on_take_at_callback([this](const std::string &item_id, int64_t pos_ms) {
		selected_item_id_ = item_id;
		const bool to_program = obs_frontend_preview_program_mode_active();
		sm_target_play_item_at(current_target(), item_id, pos_ms, to_program);
	});
	if (QWidget *cue_w = cue_preview_->widget())
		controls_root_->addWidget(cue_w);
#endif

	// 3. Unified 1-row Action, Filter & Playback Mode Toolbar
	auto *toolbar_row = new QHBoxLayout();
	toolbar_row->setContentsMargins(0, 0, 0, 0);
	toolbar_row->setSpacing(3);

	auto *add_split = new QHBoxLayout();
	add_split->setContentsMargins(0, 0, 0, 0);
	add_split->setSpacing(0);

	add_btn_ = new QPushButton(deck_controls_widget_);
	add_btn_->setFixedSize(26, 26);
	add_btn_->setFocusPolicy(Qt::NoFocus);
	add_btn_->setIconSize(QSize(14, 14));
	add_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnAdd")));
	QObject::connect(add_btn_, &QPushButton::clicked, [this]() { prompt_and_add_videos(); });
	add_split->addWidget(add_btn_);

	add_menu_btn_ = new QPushButton(deck_controls_widget_);
	add_menu_btn_->setFixedSize(18, 26);
	add_menu_btn_->setFocusPolicy(Qt::NoFocus);
	add_menu_btn_->setIconSize(QSize(10, 10));
	QObject::connect(add_menu_btn_, &QPushButton::clicked,
			 [this]() { open_add_dropdown_menu(add_menu_btn_); });
	add_split->addWidget(add_menu_btn_);

	toolbar_row->addLayout(add_split);

	search_edit_ = new QLineEdit(deck_controls_widget_);
	search_edit_->setFixedHeight(26);
	search_edit_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
	search_edit_->setMinimumWidth(48);
	search_edit_->setPlaceholderText(QString::fromUtf8(obs_module_text("DockSearchPlaceholder")));
	search_edit_->setClearButtonEnabled(true);
	search_edit_->installEventFilter(this);
	QObject::connect(search_edit_, &QLineEdit::textChanged, [this]() { refresh_scene_playlist(); });
	toolbar_row->addWidget(search_edit_, 1);

	toolbar_spacer_ = new QWidget(deck_controls_widget_);
	toolbar_spacer_->setStyleSheet("background: transparent;");
	toolbar_spacer_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	toolbar_spacer_->setFixedHeight(1);
	toolbar_spacer_->setVisible(false);
	toolbar_row->addWidget(toolbar_spacer_, 1);

	filter_count_lbl_ = new QLabel(deck_controls_widget_);
	filter_count_lbl_->setVisible(false);
	toolbar_row->addWidget(filter_count_lbl_);

	unplayed_filter_btn_ = new QPushButton(deck_controls_widget_);
	unplayed_filter_btn_->setCheckable(true);
	unplayed_filter_btn_->setFixedSize(26, 26);
	unplayed_filter_btn_->setFocusPolicy(Qt::NoFocus);
	unplayed_filter_btn_->setIconSize(QSize(14, 14));
	unplayed_filter_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockFilterUnplayedTooltip")));
	QObject::connect(unplayed_filter_btn_, &QPushButton::toggled, [this](bool checked) {
		filter_unplayed_only_ = checked;
		refresh_scene_playlist();
	});
	toolbar_row->addWidget(unplayed_filter_btn_);

	color_filter_btn_ = new QPushButton(deck_controls_widget_);
	color_filter_btn_->setFixedSize(26, 26);
	color_filter_btn_->setFocusPolicy(Qt::NoFocus);
	color_filter_btn_->setIconSize(QSize(12, 12));
	color_filter_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockFilterColorTooltip")));
	QObject::connect(color_filter_btn_, &QPushButton::clicked, [this]() { open_color_filter_menu(); });
	toolbar_row->addWidget(color_filter_btn_);

	sequential_btn_ = new QPushButton(deck_controls_widget_);
	sequential_btn_->setCheckable(true);
	sequential_btn_->setFixedSize(26, 26);
	sequential_btn_->setFocusPolicy(Qt::NoFocus);
	sequential_btn_->setIconSize(QSize(14, 14));
	sequential_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockSequentialPlayback")));
	QObject::connect(sequential_btn_, &QPushButton::toggled, [this](bool checked) {
		if (!syncing_ui_)
			sm_target_set_playlist_modes(current_target(), true, checked, false, false);
	});
	toolbar_row->addWidget(sequential_btn_);

	playlist_loop_btn_ = new QPushButton(deck_controls_widget_);
	playlist_loop_btn_->setCheckable(true);
	playlist_loop_btn_->setFixedSize(26, 26);
	playlist_loop_btn_->setFocusPolicy(Qt::NoFocus);
	playlist_loop_btn_->setIconSize(QSize(14, 14));
	playlist_loop_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockPlaylistLoop")));
	QObject::connect(playlist_loop_btn_, &QPushButton::toggled, [this](bool checked) {
		if (!syncing_ui_)
			sm_target_set_playlist_modes(current_target(), false, false, true, checked);
	});
	toolbar_row->addWidget(playlist_loop_btn_);

	stop_stream_end_btn_ = new QPushButton(deck_controls_widget_);
	stop_stream_end_btn_->setCheckable(true);
	stop_stream_end_btn_->setFixedSize(26, 26);
	stop_stream_end_btn_->setFocusPolicy(Qt::NoFocus);
	stop_stream_end_btn_->setIconSize(QSize(14, 14));
	stop_stream_end_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockStopPlaylistEndArm")));
	QObject::connect(stop_stream_end_btn_, &QPushButton::toggled, [this](bool checked) {
		if (!syncing_ui_)
			sm_target_set_stop_stream_on_playlist_end(current_target(), checked);
	});
	toolbar_row->addWidget(stop_stream_end_btn_);

	more_btn_ = new QPushButton(deck_controls_widget_);
	more_btn_->setFixedSize(26, 26);
	more_btn_->setFocusPolicy(Qt::NoFocus);
	more_btn_->setIconSize(QSize(14, 14));
	more_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockMenuMoreTooltip")));
	QObject::connect(more_btn_, &QPushButton::clicked, [this]() { open_list_overflow_menu(more_btn_); });
	toolbar_row->addWidget(more_btn_);
	controls_root_->addLayout(toolbar_row);

	// Contextual Batch Action Bar (visible only when 2+ items are selected via Ctrl/Shift)
	batch_bar_widget_ = new QFrame(deck_controls_widget_);
	batch_bar_widget_->setFrameShape(QFrame::StyledPanel);
	auto *batch_row = new QHBoxLayout(batch_bar_widget_);
	batch_row->setContentsMargins(6, 4, 6, 4);
	batch_row->setSpacing(4);

	batch_count_label_ = new QLabel("", batch_bar_widget_);
	batch_row->addWidget(batch_count_label_, 1);

	batch_edit_btn_ =
		new QPushButton(QString::fromUtf8(obs_module_text("DockBatchEditBtn")), batch_bar_widget_);
	batch_edit_btn_->setFixedHeight(22);
	batch_edit_btn_->setFocusPolicy(Qt::NoFocus);
	QObject::connect(batch_edit_btn_, &QPushButton::clicked, [this]() { open_batch_editor(); });
	batch_row->addWidget(batch_edit_btn_);

	batch_del_btn_ =
		new QPushButton(QString::fromUtf8(obs_module_text("DockBatchRemoveBtn")), batch_bar_widget_);
	batch_del_btn_->setFixedHeight(22);
	batch_del_btn_->setFocusPolicy(Qt::NoFocus);
	QObject::connect(batch_del_btn_, &QPushButton::clicked, [this]() { confirm_and_remove_selected_items(); });
	batch_row->addWidget(batch_del_btn_);

	batch_clr_btn_ = new QPushButton(batch_bar_widget_);
	batch_clr_btn_->setFixedSize(22, 22);
	batch_clr_btn_->setFocusPolicy(Qt::NoFocus);
	batch_clr_btn_->setIconSize(QSize(11, 11));
	batch_clr_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBatchClearSelTooltip")));
	QObject::connect(batch_clr_btn_, &QPushButton::clicked, [this]() {
		selected_item_ids_.clear();
		selected_item_id_.clear();
		update_row_selection_visuals();
	});
	batch_row->addWidget(batch_clr_btn_);
	batch_bar_widget_->setVisible(false);
	controls_root_->addWidget(batch_bar_widget_);

	root_layout_->addWidget(deck_controls_widget_);

	// 4. Scrollable Playlist Area + External Drop Overlay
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

	drop_overlay_lbl_ = new QLabel(list_scroll_->viewport());
	drop_overlay_lbl_->setAlignment(Qt::AlignCenter);
	drop_overlay_lbl_->setWordWrap(true);
	drop_overlay_lbl_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
	drop_overlay_lbl_->setVisible(false);

	root_layout_->addWidget(list_scroll_, 1);

	// 4b. Non-blocking Undo Toast Bar
	toast_bar_ = new QFrame(this);
	toast_bar_->setFrameShape(QFrame::StyledPanel);
	auto *toast_row = new QHBoxLayout(toast_bar_);
	toast_row->setContentsMargins(8, 5, 6, 5);
	toast_row->setSpacing(6);

	toast_msg_lbl_ = new sm_elided_label_t(QString(), toast_bar_);
	toast_row->addWidget(toast_msg_lbl_, 1);

	toast_undo_btn_ = new QPushButton(QString::fromUtf8(obs_module_text("DockToastUndoBtn")), toast_bar_);
	toast_undo_btn_->setFixedHeight(22);
	toast_undo_btn_->setFocusPolicy(Qt::NoFocus);
	toast_undo_btn_->setCursor(Qt::PointingHandCursor);
	QObject::connect(toast_undo_btn_, &QPushButton::clicked, [this]() { perform_undo(); });
	toast_row->addWidget(toast_undo_btn_);

	toast_close_btn_ = new QPushButton(toast_bar_);
	toast_close_btn_->setFixedSize(20, 20);
	toast_close_btn_->setFocusPolicy(Qt::NoFocus);
	toast_close_btn_->setIconSize(QSize(11, 11));
	QObject::connect(toast_close_btn_, &QPushButton::clicked, [this]() { hide_toast(); });
	toast_row->addWidget(toast_close_btn_);

	toast_bar_->setVisible(false);
	root_layout_->addWidget(toast_bar_);

	toast_timer_ = new QTimer(this);
	toast_timer_->setSingleShot(true);
	QObject::connect(toast_timer_, &QTimer::timeout, [this]() { hide_toast(); });

	// 5. Rundown Footer (Total · Remaining) + clickable Watch Folder status badge
	auto *footer_row = new QHBoxLayout();
	footer_row->setContentsMargins(0, 0, 0, 0);
	footer_row->setSpacing(4);

	rundown_footer_label_ = new QLabel(this);
	rundown_footer_label_->setAlignment(Qt::AlignCenter);
	rundown_footer_label_->setVisible(false);
	footer_row->addWidget(rundown_footer_label_, 1);

	watch_badge_btn_ = new QPushButton(this);
	watch_badge_btn_->setFixedHeight(24);
	watch_badge_btn_->setFocusPolicy(Qt::NoFocus);
	watch_badge_btn_->setCursor(Qt::PointingHandCursor);
	watch_badge_btn_->setVisible(false);
	QObject::connect(watch_badge_btn_, &QPushButton::clicked, [this]() { open_watch_folder_dialog(); });
	footer_row->addWidget(watch_badge_btn_);
	root_layout_->addLayout(footer_row);

	setFocusPolicy(Qt::ClickFocus);
	apply_static_theme_styles();
	apply_appearance_from_config();
	refresh_scene_playlist();

	QPointer<sm_drop_dock_widget_t> self_ptr(this);
	sm_automation_set_stream_stopped_callback(
		[self_ptr](const std::vector<std::string> &stopped_names, const std::string &) {
			if (!self_ptr || stopped_names.empty())
				return;
			QStringList qnames;
			for (const auto &n : stopped_names)
				qnames.append(QString::fromUtf8(n.c_str()));
			const QString joined = qnames.join(", ");
			QMetaObject::invokeMethod(
				self_ptr.data(),
				[self_ptr, joined]() {
					if (!self_ptr || self_ptr->shutting_down_)
						return;
					self_ptr->show_toast(
						QString::fromUtf8(obs_module_text("DockToastStreamStoppedFmt"))
							.arg(joined),
						false, 8000);
					self_ptr->update_stop_stream_end_btn_visual();
				},
				Qt::QueuedConnection);
		});

	poll_timer_ = new QTimer(this);
	poll_timer_->setInterval(100);
	QObject::connect(poll_timer_, &QTimer::timeout, [this]() { poll_playback_ui(); });
	poll_timer_->start();
}

sm_drop_dock_widget_t::~sm_drop_dock_widget_t()
{
	shutdown_preview();
}

void sm_drop_dock_widget_t::shutdown_preview()
{
	shutting_down_ = true;
	sm_automation_set_stream_stopped_callback(nullptr);
	if (poll_timer_)
		poll_timer_->stop();
	if (toast_timer_)
		toast_timer_->stop();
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

void sm_drop_dock_widget_t::sync_mode_from_config()
{
	apply_appearance_from_config();
}

void sm_drop_dock_widget_t::apply_appearance_from_config()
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
	if (player_active_row_widget_)
		player_active_row_widget_->setVisible(last_player_active_state_);
	if (overlay_row_widget_)
		overlay_row_widget_->setVisible(last_player_active_state_ && a.show_overlay_row &&
						last_has_configured_overlay_);
	if (vu_meter_)
		vu_meter_->setVisible(last_player_active_state_ && a.show_vu_meter);
	if (countdown_label_)
		countdown_label_->setVisible(last_player_active_state_ && a.show_countdown);
	if (sequential_btn_)
		sequential_btn_->setVisible(a.show_list_modes);
	if (playlist_loop_btn_)
		playlist_loop_btn_->setVisible(a.show_list_modes);
	if (stop_stream_end_btn_)
		stop_stream_end_btn_->setVisible(a.show_list_modes);
	if (search_edit_)
		search_edit_->setVisible(a.show_search_bar);
	if (toolbar_spacer_)
		toolbar_spacer_->setVisible(!a.show_search_bar);
	if (unplayed_filter_btn_)
		unplayed_filter_btn_->setVisible(a.show_search_bar);
	if (color_filter_btn_)
		color_filter_btn_->setVisible(a.show_search_bar);
	if (!a.show_search_bar) {
		if (search_edit_ && !search_edit_->text().isEmpty())
			search_edit_->clear();
		if (unplayed_filter_btn_ && unplayed_filter_btn_->isChecked())
			unplayed_filter_btn_->setChecked(false);
		filter_unplayed_only_ = false;
		filter_color_active_ = false;
		if (filter_count_lbl_)
			filter_count_lbl_->setVisible(false);
		update_color_filter_btn_visual();
	}
	last_structure_key_.clear();
#if defined(SM_ENABLE_CUE_PREVIEW)
	if (cue_preview_ && !a.show_cue_preview)
		cue_preview_->clear_and_hide();
#endif
}

void sm_drop_dock_widget_t::update_hook_status(bool active)
{
	preview_hook_active_ = active;
}

void sm_drop_dock_widget_t::request_refresh()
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

void sm_drop_dock_widget_t::refresh_theme()
{
	last_tally_key_ = -1;
	last_countdown_tier_ = -1;
	last_tab_bar_key_.clear();
	last_structure_key_.clear();

	apply_static_theme_styles();
	for (const QPointer<sm_rundown_entry_widget_t> &entry : row_widgets_) {
		if (entry)
			entry->refresh_theme();
	}
#if defined(SM_ENABLE_CUE_PREVIEW)
	if (cue_preview_)
		cue_preview_->refresh_theme();
#endif
	sync_tab_bar_and_mode_visibility();
	const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
	update_player_from_snapshot(snap);
}

void sm_drop_dock_widget_t::changeEvent(QEvent *event)
{
	QWidget::changeEvent(event);
	if (!event)
		return;
	if (event->type() == QEvent::PaletteChange || event->type() == QEvent::StyleChange)
		refresh_theme();
}

bool sm_drop_dock_widget_t::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == search_edit_ && event && event->type() == QEvent::KeyPress) {
		auto *ke = static_cast<QKeyEvent *>(event);
		if (ke->key() == Qt::Key_Escape) {
			if (any_filter_active_now())
				clear_all_filters();
			setFocus();
			ke->accept();
			return true;
		}
		if ((ke->modifiers() & Qt::ControlModifier) && ke->key() == Qt::Key_F) {
			search_edit_->selectAll();
			ke->accept();
			return true;
		}
	}
	return QWidget::eventFilter(watched, event);
}

bool sm_drop_dock_widget_t::any_filter_active_now() const
{
	const sm_dock_appearance_t appear = sm_global_config_get().dock_appearance;
	if (!appear.show_search_bar)
		return false;
	const bool has_text = (search_edit_ && !search_edit_->text().trimmed().isEmpty());
	return has_text || filter_unplayed_only_ || filter_color_active_;
}

void sm_drop_dock_widget_t::clear_all_filters()
{
	bool changed = false;
	if (search_edit_ && !search_edit_->text().isEmpty()) {
		search_edit_->clear();
		changed = true;
	}
	if (filter_unplayed_only_ || (unplayed_filter_btn_ && unplayed_filter_btn_->isChecked())) {
		filter_unplayed_only_ = false;
		if (unplayed_filter_btn_)
			unplayed_filter_btn_->setChecked(false);
		changed = true;
	}
	if (filter_color_active_) {
		filter_color_active_ = false;
		filter_color_ = sm_item_color_t::SM_COLOR_NONE;
		update_color_filter_btn_visual();
		changed = true;
	}
	if (changed)
		refresh_scene_playlist();
}

void sm_drop_dock_widget_t::push_undo_snapshot(const sm_scene_dock_snapshot_t &before, const QString &toast_msg)
{
	if (!before.has_source || before.source_uuid.empty())
		return;
	undo_stack_.push(before.source_uuid, toast_msg.toUtf8().constData(), before.playlist,
			 before.queued_next_item_id);
	show_toast(toast_msg, true, 6000);
}

void sm_drop_dock_widget_t::show_toast(const QString &msg, bool show_undo, int timeout_ms)
{
	if (!toast_bar_ || !toast_msg_lbl_)
		return;
	toast_msg_lbl_->setText(msg);
	toast_msg_lbl_->setToolTip(msg);
	if (toast_undo_btn_)
		toast_undo_btn_->setVisible(show_undo);
	toast_bar_->setVisible(true);
	if (toast_timer_) {
		toast_timer_->stop();
		if (timeout_ms > 0)
			toast_timer_->start(timeout_ms);
	}
}

void sm_drop_dock_widget_t::hide_toast()
{
	if (toast_timer_)
		toast_timer_->stop();
	if (toast_bar_)
		toast_bar_->setVisible(false);
}

void sm_drop_dock_widget_t::perform_undo()
{
	const sm_scene_dock_snapshot_t cur = sm_target_get_snapshot(current_target());
	const std::string target_uuid = !cur.source_uuid.empty() ? cur.source_uuid : selected_source_uuid_;
	sm_undo_entry_t entry;
	if (target_uuid.empty() || !undo_stack_.pop(target_uuid, &entry))
		return;
	if (sm_target_restore_playlist(current_target(), entry.playlist, entry.queued_next_item_id)) {
		selected_item_ids_.clear();
		selected_item_id_.clear();
		last_structure_key_.clear();
		request_refresh();
		show_toast(QString::fromUtf8(obs_module_text("DockUndoRestored"))
				   .arg(QString::fromUtf8(entry.description.c_str())),
			   false, 3500);
	}
}

void sm_drop_dock_widget_t::apply_countdown_style(int tier)
{
	if (!countdown_label_)
		return;
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	QString fg = sm_qs(th.text_primary);
	QString bg = sm_qs(th.surface_pill);
	QString brd = sm_qs(th.border_subtle);
	if (tier == 2) {
		fg = sm_qs(th.danger_text);
		bg = sm_qs(th.danger_bg);
		brd = sm_qs(th.danger_border);
	} else if (tier == 1) {
		fg = sm_qs(th.amber_text);
		bg = sm_qs(th.amber_bg);
		brd = sm_qs(th.amber_border);
	}
	countdown_label_->setStyleSheet(
		QString("QLabel { border: 1px solid %1; background-color: %2; border-radius: 4px; "
			"padding: 1px 6px; font-size: 12px; font-weight: 700; color: %3; "
			"font-family: \"Cascadia Mono\", \"Consolas\", monospace; }")
			.arg(brd, bg, fg));
}

void sm_drop_dock_widget_t::apply_static_theme_styles()
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const QColor icon_fg(sm_qs(th.icon_primary));
	const QColor icon_muted(sm_qs(th.icon_muted));

	const QString compact_icon_btn_style = "QPushButton { padding: 0px; margin: 0px; min-width: 0px; min-height: 0px; }";
	const QString icon_pill_btn_style =
		QString("QPushButton { padding: 0px; margin: 0px; min-width: 0px; min-height: 0px; border-radius: 4px; "
			"border: 1px solid %1; background-color: %2; }"
			"QPushButton:hover { background-color: %3; border-color: %4; }"
			"QPushButton:disabled { background-color: transparent; border-color: %1; }")
			.arg(sm_qs(th.border_subtle), sm_qs(th.surface_pill), sm_qs(th.surface_pill_hover),
			     sm_qs(th.border_hover));
	const QString primary_play_btn_style =
		QString("QPushButton { padding: 0px; margin: 0px; min-width: 0px; min-height: 0px; border-radius: 4px; "
			"border: 1px solid %1; background-color: %2; }"
			"QPushButton:hover { background-color: %3; }"
			"QPushButton:disabled { background-color: %4; border-color: %5; }")
			.arg(sm_qs(th.accent_border), sm_qs(th.accent_bg), sm_qs(th.accent_hover),
			     sm_qs(th.surface_pill), sm_qs(th.border_subtle));

	if (add_tab_btn_) {
		const bool show_pill = sm_global_config_get().dock_tabs.empty();
		add_tab_btn_->setStyleSheet(
			QString("QPushButton { padding: 0px %1px; margin: 0px; min-width: 0px; min-height: 0px; "
				"font-size: %2px; font-weight: 700; border-radius: 5px; "
				"border: 1px solid %3; background-color: %4; color: %5; }"
				"QPushButton:hover { background-color: %6; border-color: %7; }")
				.arg(show_pill ? 10 : 0)
				.arg(show_pill ? 12 : 16)
				.arg(sm_qs(th.border), sm_qs(th.surface_pill), sm_qs(th.text_primary),
				     sm_qs(th.accent_bg), sm_qs(th.accent)));
		if (show_pill)
			fit_text_button_width(add_tab_btn_, 12, true, 10, 6);
	}
	for (QPushButton *sb : {tab_scroll_left_btn_, tab_scroll_right_btn_}) {
		if (!sb)
			continue;
		sb->setStyleSheet(
			QString("QPushButton { padding: 0px; margin: 0px; min-width: 0px; min-height: 0px; border-radius: 4px; "
				"font-size: 15px; font-weight: 700; border: 1px solid %1; "
				"background-color: %2; color: %3; }"
				"QPushButton:hover:enabled { background-color: %4; border-color: %5; }"
				"QPushButton:disabled { color: %6; background-color: transparent; border-color: %7; }")
				.arg(sm_qs(th.border_subtle), sm_qs(th.surface_pill), sm_qs(th.text_primary),
				     sm_qs(th.surface_pill_hover), sm_qs(th.border_hover), sm_qs(th.text_muted),
				     sm_qs(th.border_subtle)));
	}
	if (tab_source_cfg_btn_) {
		tab_source_cfg_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Sliders, icon_fg, 14));
		tab_source_cfg_btn_->setStyleSheet(icon_pill_btn_style);
	}
	if (tab_mode_btn_)
		tab_mode_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Pin, QColor(sm_qs(th.accent)), 15));
	if (tab_settings_btn_) {
		tab_settings_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Gear, icon_fg, 16));
		tab_settings_btn_->setStyleSheet(compact_icon_btn_style);
	}

	if (src_cfg_btn_) {
		src_cfg_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Sliders, icon_fg, 14));
		src_cfg_btn_->setStyleSheet(icon_pill_btn_style);
	}
	if (scene_mode_btn_)
		scene_mode_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Pin, icon_fg, 15));
	if (scene_settings_btn_) {
		scene_settings_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Gear, icon_fg, 16));
		scene_settings_btn_->setStyleSheet(compact_icon_btn_style);
	}

	if (idle_play_btn_) {
		idle_play_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Play, icon_fg, 12));
		idle_play_btn_->setStyleSheet(primary_play_btn_style);
	}

	if (now_playing_label_) {
		now_playing_label_->setStyleSheet(
			QString("border: none; background: transparent; font-weight: 600; color: %1;")
				.arg(sm_qs(th.text_primary)));
	}
	if (muted_badge_btn_) {
		muted_badge_btn_->setStyleSheet(
			QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 4px; "
				"color: %3; font-size: 10px; font-weight: 700; padding: 1px 6px; margin: 0px; min-width: 0px; min-height: 0px; }"
				"QPushButton:hover { background-color: %4; color: #ffffff; }")
				.arg(sm_qs(th.danger_bg), sm_qs(th.danger_border), sm_qs(th.danger_text),
				     sm_qs(th.pgm)));
		fit_text_button_width(muted_badge_btn_, 10, true, 6, 4);
	}
	if (send_program_btn_) {
		send_program_btn_->setStyleSheet(
			QString("QPushButton { background-color: %1; color: %2; font-weight: 700; "
				"font-size: 11px; padding: 2px 8px; margin: 0px; min-width: 0px; min-height: 0px; border-radius: 4px; }"
				"QPushButton:hover { background-color: %3; }"
				"QPushButton:disabled { background-color: %4; color: %5; border: 1px solid %6; }")
				.arg(sm_qs(th.pgm), sm_qs(th.text_on_accent), sm_qs(th.pgm_hover),
				     sm_qs(th.surface_pill), sm_qs(th.text_dim), sm_qs(th.border_subtle)));
		fit_text_button_width(send_program_btn_, 11, true, 8, 6);
	}

	if (time_label_) {
		time_label_->setStyleSheet(
			QString("border: none; background: transparent; font-size: 11px; color: %1; "
				"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
				.arg(sm_qs(th.text_secondary)));
	}

	if (prev_btn_)
		prev_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Prev, icon_fg, 13));
	if (play_pause_btn_)
		play_pause_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Play, icon_fg, 14));
	if (stop_btn_)
		stop_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Stop, icon_fg, 13));
	if (restart_btn_)
		restart_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Restart, icon_fg, 13));
	if (next_btn_)
		next_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Next, icon_fg, 13));
	for (QPushButton *b : {prev_btn_, stop_btn_, restart_btn_, next_btn_}) {
		if (b)
			b->setStyleSheet(icon_pill_btn_style);
	}
	if (play_pause_btn_)
		play_pause_btn_->setStyleSheet(primary_play_btn_style);
	last_tally_key_ = -1;
	last_countdown_tier_ = -1;

	if (overlay_vis_btn_) {
		overlay_vis_btn_->setStyleSheet(
			QString("QPushButton { font-size: 10px; font-weight: 700; padding: 0px 6px; margin: 0px; min-width: 0px; min-height: 0px; "
				"border-top-left-radius: 4px; border-bottom-left-radius: 4px; "
				"border-top-right-radius: 0px; border-bottom-right-radius: 0px; "
				"border: 1px solid %1; margin-right: 0px; "
				"background-color: %2; color: %3; }"
				"QPushButton:checked { background-color: %4; border-color: %5; color: %6; }")
				.arg(sm_qs(th.border), sm_qs(th.surface_pill), sm_qs(th.text_secondary),
				     sm_qs(th.accent_bg), sm_qs(th.accent), sm_qs(th.text_primary)));
		fit_text_button_width(overlay_vis_btn_, 10, true, 6, 4);
	}
	if (overlay_menu_btn_) {
		overlay_menu_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Down, QColor(sm_qs(th.text_secondary)), 10));
		overlay_menu_btn_->setStyleSheet(
			QString("QPushButton { padding: 0px; min-width: 0px; min-height: 0px; "
				"border-top-right-radius: 4px; border-bottom-right-radius: 4px; "
				"border-top-left-radius: 0px; border-bottom-left-radius: 0px; "
				"border: 1px solid %1; border-left: none; margin-left: 0px; "
				"background-color: %2; color: %3; }"
				"QPushButton:hover { border-color: %4; background-color: %5; }")
				.arg(sm_qs(th.border), sm_qs(th.surface_pill), sm_qs(th.text_secondary),
				     sm_qs(th.accent), sm_qs(th.surface_pill_hover)));
	}
	if (overlay_reload_btn_) {
		overlay_reload_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Restart, QColor(sm_qs(th.accent)), 15));
		overlay_reload_btn_->setStyleSheet(compact_icon_btn_style);
	}

	if (next_prefix_lbl_) {
		next_prefix_lbl_->setStyleSheet(
			QString("border: none; background: transparent; font-size: 10px; font-weight: 700; color: %1;")
				.arg(sm_qs(th.teal_text)));
	}
	if (next_up_label_) {
		next_up_label_->setStyleSheet(
			QString("border: none; background: transparent; font-size: 10px; color: %1;")
				.arg(sm_qs(th.text_secondary)));
	}
	if (block_rem_label_) {
		block_rem_label_->setStyleSheet(
			QString("border: none; background: transparent; font-size: 10px; font-weight: 700; color: %1; "
				"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
				.arg(sm_qs(th.amber_text)));
	}
	if (next_clear_btn_) {
		next_clear_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Close, QColor(sm_qs(th.teal_text)), 12));
		next_clear_btn_->setStyleSheet(
			QString("QPushButton { background: transparent; border: none; border-radius: 3px; "
				"padding: 0px; min-width: 0px; min-height: 0px; }"
				"QPushButton:hover { background-color: %1; }")
				.arg(sm_qs(th.surface_pill_hover)));
	}

	if (vu_meter_) {
		vu_meter_->setStyleSheet(
			QString("QProgressBar { border: none; border-radius: 1px; background-color: %1; }"
				"QProgressBar::chunk { border-radius: 1px; "
				"background: qlineargradient(x1:0, y1:0, x2:1, y2:0, "
				"stop:0 #2f9e5a, stop:0.75 #e5a93c, stop:1 #d9534f); }")
				.arg(sm_qs(th.groove_bg)));
	}

	const QString add_btn_style =
		QString("QPushButton { background-color: %1; border: 1px solid %2; "
			"border-top-left-radius: 4px; border-bottom-left-radius: 4px; "
			"border-top-right-radius: 0px; border-bottom-right-radius: 0px; "
			"color: %3; font-weight: 600; padding: 0px; min-width: 0px; min-height: 0px; }"
			"QPushButton:hover { background-color: %4; }")
			.arg(sm_qs(th.accent_bg), sm_qs(th.accent_border), sm_qs(th.text_primary),
			     sm_qs(th.accent_hover));
	if (add_btn_) {
		add_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Plus, icon_fg, 14));
		add_btn_->setStyleSheet(add_btn_style);
	}
	if (add_menu_btn_) {
		add_menu_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Down, icon_fg, 10));
		add_menu_btn_->setStyleSheet(
			QString("QPushButton { background-color: %1; border: 1px solid %2; border-left: none; "
				"border-top-left-radius: 0px; border-bottom-left-radius: 0px; "
				"border-top-right-radius: 4px; border-bottom-right-radius: 4px; "
				"color: %3; padding: 0px; min-width: 0px; min-height: 0px; }"
				"QPushButton:hover { background-color: %4; }")
				.arg(sm_qs(th.accent_bg), sm_qs(th.accent_border), sm_qs(th.text_primary),
				     sm_qs(th.accent_hover)));
	}

	const QString mode_pill_style =
		QString("QPushButton { padding: 0px; min-width: 0px; min-height: 0px; "
			"border-radius: 4px; border: 1px solid %1; background-color: %2; color: %3; }"
			"QPushButton:hover { background-color: %4; }"
			"QPushButton:checked { background-color: %5; border-color: %6; color: %7; }")
			.arg(sm_qs(th.border), sm_qs(th.surface_pill), sm_qs(th.text_secondary),
			     sm_qs(th.surface_pill_hover), sm_qs(th.accent_bg), sm_qs(th.accent),
			     sm_qs(th.text_primary));
	if (sequential_btn_) {
		sequential_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Sequential, icon_fg, 14));
		sequential_btn_->setStyleSheet(mode_pill_style);
	}
	if (playlist_loop_btn_) {
		playlist_loop_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Loop, icon_fg, 14));
		playlist_loop_btn_->setStyleSheet(mode_pill_style);
	}
	update_stop_stream_end_btn_visual();

	if (more_btn_) {
		more_btn_->setIcon(make_dock_icon(sm_dock_icon_t::More, icon_fg, 16));
		more_btn_->setStyleSheet(compact_icon_btn_style);
	}

	if (filter_count_lbl_) {
		filter_count_lbl_->setStyleSheet(
			QString("QLabel { padding: 2px 6px; border-radius: 4px; border: 1px solid %1; "
				"background-color: %2; color: %3; font-size: 10px; font-weight: 700; "
				"font-family: \"Cascadia Mono\", \"Consolas\", monospace; }")
				.arg(sm_qs(th.border_subtle), sm_qs(th.surface_pill), sm_qs(th.text_secondary)));
	}
	if (unplayed_filter_btn_) {
		unplayed_filter_btn_->setIcon(make_dock_icon(sm_dock_icon_t::FilterUnplayed, icon_fg, 14));
		unplayed_filter_btn_->setStyleSheet(
			QString("QPushButton { padding: 0px; min-width: 0px; min-height: 0px; "
				"border-radius: 4px; border: 1px solid %1; background-color: %2; color: %3; }"
				"QPushButton:hover { background-color: %4; }"
				"QPushButton:checked { background-color: %5; border-color: %6; color: %7; }")
				.arg(sm_qs(th.border), sm_qs(th.surface_pill), sm_qs(th.text_secondary),
				     sm_qs(th.surface_pill_hover), sm_qs(th.teal_bg), sm_qs(th.teal_border),
				     sm_qs(th.teal_text)));
	}
	update_color_filter_btn_visual();

	if (batch_bar_widget_) {
		batch_bar_widget_->setStyleSheet(
			QString("QFrame { border: 1px solid %1; border-radius: 5px; background-color: %2; }")
				.arg(sm_qs(th.accent_border), sm_qs(th.accent_bg)));
	}
	if (batch_count_label_) {
		batch_count_label_->setStyleSheet(
			QString("border: none; background: transparent; font-size: 11px; font-weight: 700; color: %1;")
				.arg(sm_qs(th.accent_text)));
	}
	if (batch_edit_btn_) {
		batch_edit_btn_->setStyleSheet(
			QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 4px; "
				"color: %3; font-size: 10px; font-weight: 600; padding: 0px 8px; margin: 0px; min-width: 0px; min-height: 0px; }"
				"QPushButton:hover { background-color: %4; }")
				.arg(sm_qs(th.accent_bg), sm_qs(th.accent_border), sm_qs(th.text_on_accent),
				     sm_qs(th.accent_hover)));
		fit_text_button_width(batch_edit_btn_, 10, true, 8, 4);
	}
	if (batch_del_btn_) {
		batch_del_btn_->setStyleSheet(
			QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 4px; "
				"color: %3; font-size: 10px; font-weight: 600; padding: 0px 8px; margin: 0px; min-width: 0px; min-height: 0px; }"
				"QPushButton:hover { background-color: %4; color: #ffffff; }")
				.arg(sm_qs(th.danger_bg), sm_qs(th.danger_border), sm_qs(th.danger_text),
				     sm_qs(th.pgm)));
		fit_text_button_width(batch_del_btn_, 10, true, 8, 4);
	}
	if (batch_clr_btn_) {
		batch_clr_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Close, QColor(sm_qs(th.accent_text)), 14));
		batch_clr_btn_->setStyleSheet(compact_icon_btn_style);
	}

	if (drop_overlay_lbl_) {
		drop_overlay_lbl_->setStyleSheet(
			QString("QLabel { background-color: %1; border: 2px dashed %2; border-radius: 8px; "
				"color: %3; font-size: 13px; font-weight: 700; padding: 16px; }")
				.arg(sm_qs(th.drop_overlay_bg), sm_qs(th.accent), sm_qs(th.text_primary)));
	}

	if (toast_bar_) {
		toast_bar_->setStyleSheet(
			QString("QFrame { background-color: %1; border: 1px solid %2; border-radius: 5px; }")
				.arg(sm_qs(th.surface_toast), sm_qs(th.accent_border)));
	}
	if (toast_msg_lbl_) {
		toast_msg_lbl_->setStyleSheet(
			QString("border: none; background: transparent; color: %1; font-size: 11px; font-weight: 600;")
				.arg(sm_qs(th.text_primary)));
	}
	if (toast_undo_btn_) {
		toast_undo_btn_->setStyleSheet(
			QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 4px; "
				"color: %3; font-size: 10px; font-weight: 700; padding: 0px 8px; margin: 0px; min-width: 0px; min-height: 0px; }"
				"QPushButton:hover { background-color: %4; }")
				.arg(sm_qs(th.accent_bg), sm_qs(th.accent_border), sm_qs(th.text_on_accent),
				     sm_qs(th.accent_hover)));
		fit_text_button_width(toast_undo_btn_, 10, true, 8, 4);
	}
	if (toast_close_btn_) {
		toast_close_btn_->setIcon(make_dock_icon(sm_dock_icon_t::Close, icon_muted, 12));
		toast_close_btn_->setStyleSheet(compact_icon_btn_style);
	}

	if (rundown_footer_label_) {
		rundown_footer_label_->setStyleSheet(
			QString("padding: 4px 6px; border: 1px solid %1; border-radius: 4px; "
				"background-color: %2; color: %3; font-size: 11px; "
				"font-family: \"Cascadia Mono\", \"Consolas\", monospace;")
				.arg(sm_qs(th.border), sm_qs(th.surface_card_alt), sm_qs(th.text_muted)));
	}
	if (watch_badge_btn_) {
		watch_badge_btn_->setStyleSheet(
			QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 4px; "
				"color: %3; font-size: 10px; font-weight: 700; padding: 0px 7px; margin: 0px; min-width: 0px; min-height: 0px; }"
				"QPushButton:hover { opacity: 0.9; }")
				.arg(sm_qs(th.teal_bg), sm_qs(th.teal_border), sm_qs(th.teal_text)));
		fit_text_button_width(watch_badge_btn_, 10, true, 7, 4);
	}
}

void sm_drop_dock_widget_t::refresh_scene_playlist()
{
	if (shutting_down_)
		return;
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
	last_playlist_revision_ = snap.playlist_revision;
	cached_playlist_size_ = snap.playlist.size();
	cached_in_active_block_ = false;
	cached_block_following_ms_ = 0;
	if (!snap.active_block_id.empty() && !snap.active_item_id.empty()) {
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
				cached_in_active_block_ = true;
				auto &pc = sm_media_probe_cache_t::instance();
				for (int i = act_idx + 1; i < br.end_index; ++i) {
					const auto &it = snap.playlist[static_cast<size_t>(i)];
					if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
						break;
					const int64_t src_dur = (it.item_type == sm_item_type_t::SM_ITEM_VIDEO)
									? pc.cached_duration_ms(it.file_path)
									: 0;
					const int64_t eff = sm_compute_item_effective_duration_ms(
						src_dur, it.trim_in_ms, it.trim_out_ms, it.speed_percent, it.item_type,
						it.still_duration_ms);
					if (eff > 0)
						cached_block_following_ms_ += eff;
				}
			}
		}
	}

	const sm_global_config_t gcfg = sm_global_config_get();
	const bool is_fixed_mode = (gcfg.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_FIXED);
	if (src_cfg_btn_) {
		src_cfg_btn_->setVisible(is_fixed_mode && snap.has_source);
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
	if (stop_stream_end_btn_)
		stop_stream_end_btn_->setChecked(snap.stop_stream_on_playlist_end);
	syncing_ui_ = false;
	last_stop_stream_on_playlist_end_ = snap.stop_stream_on_playlist_end;
	last_playlist_loop_ = snap.playlist_loop;
	last_playlist_stop_target_ = snap.playlist_stop_stream_target;
	update_stop_stream_end_btn_visual();

	sync_watch_folder_monitor(snap);
	update_player_from_snapshot(snap);

	const sm_theme_tokens_t th = sm_theme_from_widget(this);

	if (snap.has_source && !snap.playlist.empty()) {
		const sm_dock_appearance_t appear = gcfg.dock_appearance;
		const bool narrow_dock = (width() > 0 && width() < 300);
		last_narrow_dock_ = narrow_dock;
		const bool want_thumbs = appear.expand_show_thumbnail;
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

		// Precompute occurrence counts in O(N) instead of O(N^2) per row
		std::unordered_map<std::string, int> occ_total;
		std::unordered_map<std::string, int> occ_seen;
		std::vector<sm_occurrence_info_t> occ_table(snap.playlist.size());
		for (const auto &it : snap.playlist) {
			if (it.item_type == sm_item_type_t::SM_ITEM_HEADER || it.file_path.empty())
				continue;
			const std::string key = sm_playlist_normalize_path_key(it.file_path);
			if (!key.empty())
				++occ_total[key];
		}
		for (size_t idx = 0; idx < snap.playlist.size(); ++idx) {
			const auto &it = snap.playlist[idx];
			if (it.item_type == sm_item_type_t::SM_ITEM_HEADER || it.file_path.empty())
				continue;
			const std::string key = sm_playlist_normalize_path_key(it.file_path);
			if (!key.empty()) {
				occ_table[idx].total_occurrences = occ_total[key];
				occ_table[idx].occurrence_index = ++occ_seen[key];
			}
		}

		int playable_num = 0;
		int total_playable_in_scope = 0;
		int matched_playable_in_scope = 0;
		bool inside_collapsed_block = false;
		bool cur_inside_block = false;
		sm_item_color_t cur_block_color = sm_item_color_t::SM_COLOR_NONE;
		for (size_t i = iter_start; i < iter_end; ++i) {
			const auto &item = snap.playlist[i];
			if (item.item_type == sm_item_type_t::SM_ITEM_HEADER) {
				cur_inside_block = true;
				cur_block_color = item.color_tag;
				inside_collapsed_block =
					(!any_filter_active && !block_tab_focused && item.header_collapsed);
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
					if (!snap.active_item_id.empty() && snap.playlist[j].id == snap.active_item_id) {
						ve.block_active_pos = ve.block_item_count;
					}
				}
				ve.block_has_playable = (sm_playlist_find_first_playable_in_block(
								 snap.playlist, static_cast<int>(i), nullptr) >= 0);
				visible.push_back(std::move(ve));
				continue;
			}

			++playable_num;
			++total_playable_in_scope;
			const sm_media_probe_result_t probe =
				probe_cache.request_or_get(item.file_path, item.trim_in_ms, want_thumbs);
			if (inside_collapsed_block)
				continue;
			if (any_filter_active && !item_matches_filter(item))
				continue;

			++matched_playable_in_scope;
			visible_entry_t ve;
			ve.playlist_index = i;
			ve.playable_number = playable_num;
			ve.occ_info = occ_table[i];
			ve.probe = probe;
			ve.inside_block = cur_inside_block;
			ve.block_color = cur_block_color;
			visible.push_back(std::move(ve));
		}

		if (filter_count_lbl_) {
			if (any_filter_active) {
				filter_count_lbl_->setText(
					QString::fromUtf8(obs_module_text("DockFilterCountFormat"))
						.arg(matched_playable_in_scope)
						.arg(total_playable_in_scope));
				filter_count_lbl_->setVisible(true);
			} else {
				filter_count_lbl_->setVisible(false);
			}
		}

		// Empty-filter state card with clear-filters button
		if (any_filter_active && visible.empty()) {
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

			auto *empty_card = new QFrame(list_container_);
			empty_card->setFrameShape(QFrame::StyledPanel);
			empty_card->setStyleSheet(
				QString("QFrame { border: 1px dashed %1; border-radius: 6px; background-color: %2; }")
					.arg(sm_qs(th.border_dashed), sm_qs(th.surface_card)));
			auto *empty_layout = new QVBoxLayout(empty_card);
			empty_layout->setContentsMargins(12, 16, 12, 16);
			empty_layout->setSpacing(10);

			auto *msg_lbl =
				new QLabel(QString::fromUtf8(obs_module_text("DockFilterEmptyMessage")), empty_card);
			msg_lbl->setAlignment(Qt::AlignCenter);
			msg_lbl->setWordWrap(true);
			msg_lbl->setStyleSheet(
				QString("border: none; background: transparent; color: %1; font-size: 12px;")
					.arg(sm_qs(th.text_secondary)));
			empty_layout->addWidget(msg_lbl);

			auto *clear_btn =
				new QPushButton(QString::fromUtf8(obs_module_text("DockFilterClearBtn")), empty_card);
			clear_btn->setFixedHeight(28);
			clear_btn->setFocusPolicy(Qt::NoFocus);
			clear_btn->setCursor(Qt::PointingHandCursor);
			clear_btn->setStyleSheet(make_dialog_primary_btn_style(th));
			QObject::connect(clear_btn, &QPushButton::clicked, [this]() { clear_all_filters(); });
			empty_layout->addWidget(clear_btn, 0, Qt::AlignCenter);

			list_layout_->addWidget(empty_card);
			list_layout_->addStretch(1);
			update_batch_bar();
			update_rundown_footer(snap);
			return;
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
		structure_key += appear.expand_show_thumbnail ? '1' : '0';
		structure_key += appear.expand_full_title ? '1' : '0';
		structure_key += appear.expand_show_tech_info ? '1' : '0';
		structure_key += appear.expand_show_timing_audio ? '1' : '0';
		structure_key += appear.expand_show_automations ? '1' : '0';
		structure_key += appear.expand_show_note ? '1' : '0';
		structure_key += appear.expand_show_filename ? '1' : '0';
		structure_key += appear.expand_show_queue_status ? '1' : '0';
		structure_key += appear.expand_hide_compact_meta ? '1' : '0';
		structure_key += appear.expand_show_overlay_controls ? '1' : '0';
		structure_key += "|OV:" + std::to_string(static_cast<int>(snap.base_browser.overlay_mode)) + ":" +
				 snap.base_browser.template_id;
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
			structure_key += std::to_string(static_cast<int>(it.overlay_mode));
			structure_key += ":" + it.overlay_template_id + ":";
			structure_key += sm_template_data_signature(it.overlay_template_data);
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
				std::clamp<int64_t>((snap.media.position_ms * 1000) / snap.media.duration_ms, 0, 1000));
		}
		const QString active_accent = resolve_tally_accent(snap);

		if (!expanded_item_id_.empty()) {
			bool found = false;
			for (const auto &it : snap.playlist) {
				if (it.id == expanded_item_id_) {
					found = true;
					break;
				}
			}
			if (!found)
				expanded_item_id_.clear();
		}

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
					const bool is_exp = (!expanded_item_id_.empty() && item.id == expanded_item_id_);
					if (row_widgets_[k]->is_header()) {
						auto *hdr =
							static_cast<sm_header_row_widget_t *>(row_widgets_[k].data());
						const bool is_act_blk = (!snap.active_block_id.empty() &&
									 item.id == snap.active_block_id &&
									 (active_is_playing || active_is_paused));
						hdr->apply_incremental_update(item, ve.block_duration_ms,
									      ve.block_item_count, ve.block_active_pos,
									      is_sel, is_exp, is_act_blk, ve.block_has_playable);
					} else {
						auto *row =
							static_cast<sm_playlist_row_widget_t *>(row_widgets_[k].data());
						const bool is_active = (!snap.active_item_id.empty() &&
									item.id == snap.active_item_id);
						const sm_row_tally_state_t row_tally = sm_compute_row_tally_state(
							is_active, active_is_playing, active_is_paused,
							snap.in_program);
						const bool is_next = (!snap.resolved_next_item_id.empty() &&
								      item.id == snap.resolved_next_item_id);
						const bool is_queued = (!snap.queued_next_item_id.empty() &&
									item.id == snap.queued_next_item_id);
						row->apply_incremental_update(item, ve.playable_number, ve.occ_info,
									      row_tally, is_active,
									      is_active && active_is_playing,
									      is_next, is_queued, is_sel, is_exp, ve.probe);
						if (row_tally != sm_row_tally_state_t::SM_ROW_TALLY_IDLE)
							row->set_progress_permille(active_permille, active_accent);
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
		const auto overlay_reg = sm_get_all_overlay_templates();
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
			const bool is_expanded = (!expanded_item_id_.empty() && item.id == expanded_item_id_);

			if (item.item_type == sm_item_type_t::SM_ITEM_HEADER) {
				const bool is_act_blk = (!snap.active_block_id.empty() &&
							 item.id == snap.active_block_id &&
							 (active_is_playing || active_is_paused));
				auto *hdr = new sm_header_row_widget_t(
					item, ve.block_duration_ms, ve.block_item_count, ve.block_active_pos,
					is_selected, is_expanded, is_act_blk, ve.block_has_playable, appear,
					[this, id = item.id]() {
						sm_target_toggle_header_collapsed(current_target(), id);
					},
					[this, id = item.id]() { toggle_expanded_item(id); },
					[this, id = item.id]() {
						collapse_expanded_item();
						sm_target_play_block(current_target(), id);
					},
					[this, id = item.id]() {
						collapse_expanded_item();
						sm_target_play_block_to_program(current_target(), id);
					},
					[this, id = item.id]() { prompt_and_add_videos(id); },
					[this, id = item.id]() { edit_header_by_id(id); },
					[this, id = item.id]() {
						if (expanded_item_id_ == id)
							collapse_expanded_item();
						confirm_and_remove_block_by_id(id);
					},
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
			const bool is_next =
				(!snap.resolved_next_item_id.empty() && item.id == snap.resolved_next_item_id);
			const bool is_queued =
				(!snap.queued_next_item_id.empty() && item.id == snap.queued_next_item_id);
			std::function<void()> on_cue_cb;
#if defined(SM_ENABLE_CUE_PREVIEW)
			if (appear.show_cue_preview && cue_preview_ &&
			    (item.item_type == sm_item_type_t::SM_ITEM_VIDEO ||
			     item.item_type == sm_item_type_t::SM_ITEM_IMAGE)) {
				on_cue_cb = [this, id = item.id]() {
					select_single_item(id);
					cue_preview_item_by_id(id);
				};
			}
#endif
			sm_row_overlay_callbacks_t ov_cbs;
			{
				const std::string eff_tpl_id =
					(item.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE &&
					 !item.overlay_template_id.empty())
						? item.overlay_template_id
						: snap.base_browser.template_id;
				if (!eff_tpl_id.empty())
					ov_cbs.resolved_template = sm_template_find_by_id(overlay_reg, eff_tpl_id);
				ov_cbs.is_active_item = is_active;
				ov_cbs.on_edit_gc = [this, id = item.id]() {
					select_single_item(id);
					open_item_editor_by_id(id, 3);
				};
				ov_cbs.on_click_entry = [this, id = item.id](const std::string &slot_key,
									     const std::string &entry_id) {
					sm_target_click_template_entry(current_target(), id, slot_key, entry_id, true,
								       true);
				};
				ov_cbs.on_toggle_links = [this, id = item.id](bool enabled) {
					sm_target_set_template_links_enabled(current_target(), id, enabled);
				};
				ov_cbs.on_clear_overlay = [this, id = item.id]() {
					sm_target_clear_template_overlay(current_target(), id, "");
				};
				ov_cbs.on_toggle_overlay_visible = [this, id = item.id](bool show) {
					if (show)
						sm_target_show_template_overlay(current_target(), id);
					else
						sm_target_clear_template_overlay(current_target(), id, "");
				};
			}

			auto *row = new sm_playlist_row_widget_t(
				item, ve.playable_number, ve.occ_info, ve.inside_block, ve.block_color, want_thumbs,
				row_tally, is_active && active_is_playing, is_next, is_queued, is_selected,
				is_expanded, appear, ve.probe,
				[this, id = item.id](Qt::KeyboardModifiers mods) { handle_row_click(id, mods); },
				[this, id = item.id]() {
					collapse_expanded_item();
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
					open_item_editor_by_id(id, 0);
				},
				[this, id = item.id]() {
					select_single_item(id);
					relocate_item_by_id(id);
				},
				[this, id = item.id]() {
					if (expanded_item_id_ == id)
						collapse_expanded_item();
					confirm_and_remove_item_by_id(id);
				},
				[this, id = item.id](const QPoint &global_pos) {
					open_row_context_menu_by_id(id, global_pos);
				},
				ov_cbs, list_container_);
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
		} else if (prev_scroll > 0 && prev_scene == snap.scene_name && prev_source == snap.source_uuid &&
			   list_scroll_) {
			QPointer<QScrollArea> scroll_ptr(list_scroll_);
			QTimer::singleShot(0, this, [scroll_ptr, prev_scroll]() {
				if (scroll_ptr && scroll_ptr->verticalScrollBar())
					scroll_ptr->verticalScrollBar()->setValue(prev_scroll);
			});
		}
		return;
	}

	// Empty / no-source state rebuild
	if (filter_count_lbl_)
		filter_count_lbl_->setVisible(false);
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

	if (!snap.has_source && is_on_pinned_tab()) {
		auto *disc_card = new QFrame(list_container_);
		disc_card->setFrameShape(QFrame::StyledPanel);
		disc_card->setStyleSheet(
			QString("QFrame { border: 1px dashed %1; border-radius: 6px; background-color: %2; }")
				.arg(sm_qs(th.danger_border), sm_qs(th.danger_bg)));
		auto *disc_layout = new QVBoxLayout(disc_card);
		disc_layout->setContentsMargins(10, 12, 10, 12);
		disc_layout->setSpacing(8);

		auto *disc_title =
			new QLabel(QString::fromUtf8(obs_module_text("DockTabDisconnectedTitle")), disc_card);
		disc_title->setAlignment(Qt::AlignCenter);
		disc_title->setWordWrap(true);
		disc_title->setStyleSheet(
			QString("border: none; background: transparent; font-weight: 700; font-size: 12px; color: %1;")
				.arg(sm_qs(th.danger_text)));
		disc_layout->addWidget(disc_title);

		QString tab_label_disp = QString::fromUtf8(selected_scene_name_.c_str());
		for (const auto &t : gcfg.dock_tabs) {
			if (t.id == active_tab_id_) {
				tab_label_disp = QString::fromUtf8(t.title.c_str());
				break;
			}
		}
		auto *disc_desc = new QLabel(
			QString::fromUtf8(obs_module_text("DockTabDisconnectedDesc")).arg(tab_label_disp), disc_card);
		disc_desc->setAlignment(Qt::AlignCenter);
		disc_desc->setWordWrap(true);
		disc_desc->setStyleSheet(
			QString("border: none; background: transparent; color: %1; font-size: 11px;")
				.arg(sm_qs(th.text_secondary)));
		disc_layout->addWidget(disc_desc);

		auto *reconn_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("DockTabReconnectBtn")), disc_card);
		reconn_btn->setFixedHeight(28);
		reconn_btn->setFocusPolicy(Qt::NoFocus);
		reconn_btn->setStyleSheet(make_dialog_primary_btn_style(th));
		QObject::connect(reconn_btn, &QPushButton::clicked, [this]() { reconnect_pinned_tab(active_tab_id_); });
		disc_layout->addWidget(reconn_btn);

		auto *close_tab_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("DockTabCloseBtn")), disc_card);
		configure_compact_text_btn(close_tab_btn, th, 26, 11, 12, false);
		QObject::connect(close_tab_btn, &QPushButton::clicked, [this]() { close_pinned_tab(active_tab_id_); });
		disc_layout->addWidget(close_tab_btn);

		list_layout_->addWidget(disc_card);
	} else if (!snap.has_source) {
		auto *cta_card = new QFrame(list_container_);
		cta_card->setFrameShape(QFrame::StyledPanel);
		cta_card->setStyleSheet(
			QString("QFrame { border: 1px dashed %1; border-radius: 6px; background-color: %2; }")
				.arg(sm_qs(th.border_dashed), sm_qs(th.surface_card)));
		auto *cta_layout = new QVBoxLayout(cta_card);
		cta_layout->setContentsMargins(10, 12, 10, 12);
		cta_layout->setSpacing(8);

		auto *cta_title = new QLabel(QString::fromUtf8(obs_module_text("DockNoSourceTitle")), cta_card);
		cta_title->setAlignment(Qt::AlignCenter);
		cta_title->setWordWrap(true);
		cta_title->setStyleSheet(
			QString("border: none; background: transparent; font-weight: 700; font-size: 12px; color: %1;")
				.arg(sm_qs(th.text_primary)));
		cta_layout->addWidget(cta_title);

		const QString scene_display =
			snap.scene_name.empty() ? QString("-") : QString::fromUtf8(snap.scene_name.c_str());
		auto *cta_desc = new QLabel(
			QString::fromUtf8(obs_module_text("DockNoSourceDescription")).arg(scene_display), cta_card);
		cta_desc->setAlignment(Qt::AlignCenter);
		cta_desc->setWordWrap(true);
		cta_desc->setStyleSheet(
			QString("border: none; background: transparent; color: %1; font-size: 11px;")
				.arg(sm_qs(th.text_muted)));
		cta_layout->addWidget(cta_desc);

		auto *create_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("DockBtnCreateSource")), cta_card);
		create_btn->setFixedHeight(30);
		create_btn->setFocusPolicy(Qt::NoFocus);
		create_btn->setStyleSheet(make_dialog_primary_btn_style(th));
		QObject::connect(create_btn, &QPushButton::clicked, [this]() {
			if (sm_target_ensure_source(current_target()))
				request_refresh();
		});
		cta_layout->addWidget(create_btn);

		auto *create_add_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("DockBtnCreateAndAddVideos")), cta_card);
		configure_compact_text_btn(create_add_btn, th, 28, 11, 12, false);
		QObject::connect(create_add_btn, &QPushButton::clicked, [this]() { prompt_and_add_videos(); });
		cta_layout->addWidget(create_add_btn);

		list_layout_->addWidget(cta_card);
	} else {
		auto *empty_lbl = new QLabel(QString::fromUtf8(obs_module_text("DockDropHint")), list_container_);
		empty_lbl->setWordWrap(true);
		empty_lbl->setAlignment(Qt::AlignCenter);
		empty_lbl->setStyleSheet(QString("color: %1; padding: 18px;").arg(sm_qs(th.text_muted)));
		list_layout_->addWidget(empty_lbl);
	}
	list_layout_->addStretch(1);
	update_batch_bar();
	update_rundown_footer(snap);
}

void sm_drop_dock_widget_t::resizeEvent(QResizeEvent *event)
{
	QWidget::resizeEvent(event);
	update_time_label_visibility();
	update_tab_scroll_buttons();
	if (drop_overlay_lbl_ && list_scroll_ && list_scroll_->viewport() && drop_overlay_lbl_->isVisible()) {
		drop_overlay_lbl_->setGeometry(list_scroll_->viewport()->rect().adjusted(6, 6, -6, -6));
		drop_overlay_lbl_->raise();
	}
	const bool narrow = (width() > 0 && width() < 300);
	if (narrow != last_narrow_dock_) {
		last_narrow_dock_ = narrow;
		request_refresh();
	}
}

void sm_drop_dock_widget_t::dragEnterEvent(QDragEnterEvent *event)
{
	if (event->mimeData() && event->mimeData()->hasFormat(SM_MIME_DOCK_TAB_ID)) {
		event->ignore();
		return;
	}
	if (event->mimeData() && event->mimeData()->hasFormat(SM_MIME_ITEM_ID)) {
		event->acceptProposedAction();
		return;
	}
	const auto media = sm_drop_filter_compatible_media(extract_dock_local_paths(event->mimeData()));
	if (!media.empty())
		event->acceptProposedAction();
	else
		event->ignore();
}

void sm_drop_dock_widget_t::dragMoveEvent(QDragMoveEvent *event)
{
	if (event->mimeData() && event->mimeData()->hasFormat(SM_MIME_DOCK_TAB_ID)) {
		event->ignore();
		return;
	}
	if (event->mimeData() && event->mimeData()->hasFormat(SM_MIME_ITEM_ID)) {
		update_external_drop_overlay(false);
		update_drop_highlight(event->position().toPoint());
		event->acceptProposedAction();
		return;
	}
	const auto media = sm_drop_filter_compatible_media(extract_dock_local_paths(event->mimeData()));
	if (!media.empty()) {
		std::string hl_header_id;
		std::string hl_block_title;
		resolve_drop_target_block_id(event->position().toPoint(), &hl_header_id, &hl_block_title);
		highlight_block_header(hl_header_id);
		const QString overlay_msg =
			!hl_block_title.empty()
				? QString::fromUtf8(obs_module_text("DockDropOverlayBlock"))
					  .arg(QString::fromUtf8(hl_block_title.c_str()))
				: QString::fromUtf8(obs_module_text("DockDropOverlayList"));
		update_external_drop_overlay(true, overlay_msg);
		event->acceptProposedAction();
	} else {
		clear_drop_highlights();
		event->ignore();
	}
}

void sm_drop_dock_widget_t::dragLeaveEvent(QDragLeaveEvent *event)
{
	clear_drop_highlights();
	QWidget::dragLeaveEvent(event);
}

void sm_drop_dock_widget_t::dropEvent(QDropEvent *event)
{
	clear_drop_highlights();
	if (event->mimeData() && event->mimeData()->hasFormat(SM_MIME_DOCK_TAB_ID)) {
		event->ignore();
		return;
	}
	if (event->mimeData() && event->mimeData()->hasFormat(SM_MIME_ITEM_ID)) {
		const std::string dragged_id = event->mimeData()->data(SM_MIME_ITEM_ID).toStdString();
		if (!dragged_id.empty() && list_container_ && !row_widgets_.empty()) {
			const QPoint container_pos = list_container_->mapFrom(this, event->position().toPoint());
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
							full_target_idx = (dragged_full_idx > anchor_full_idx)
										  ? (anchor_full_idx + 1)
										  : anchor_full_idx;
						}
					}
				}
				reorder_item_with_undo(dragged_id, full_target_idx);
			}
			event->acceptProposedAction();
			return;
		}
	}

	const auto media = sm_drop_filter_compatible_media(extract_dock_local_paths(event->mimeData()));
	if (media.empty()) {
		event->ignore();
		return;
	}
	event->acceptProposedAction();
	const std::string drop_block_id = resolve_drop_target_block_id(event->position().toPoint());
	add_media_files_with_policy(media, drop_block_id);
}

void sm_drop_dock_widget_t::keyPressEvent(QKeyEvent *event)
{
	if (!event) {
		QWidget::keyPressEvent(event);
		return;
	}
	if (search_edit_ && search_edit_->hasFocus()) {
		QWidget::keyPressEvent(event);
		return;
	}

	// Global UI navigation/undo/filter shortcuts (always enabled safely)
	if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_F) {
		if (sm_global_config_get().dock_appearance.show_search_bar && search_edit_ &&
		    search_edit_->isVisible()) {
			search_edit_->setFocus();
			search_edit_->selectAll();
			event->accept();
			return;
		}
	} else if ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_Z) {
		perform_undo();
		event->accept();
		return;
	} else if (event->key() == Qt::Key_Escape) {
		if (any_filter_active_now()) {
			clear_all_filters();
			setFocus();
			event->accept();
			return;
		}
#if defined(SM_ENABLE_CUE_PREVIEW)
		if (cue_preview_ && cue_preview_->is_open()) {
			cue_preview_->clear_and_hide();
			event->accept();
			return;
		}
#endif
		if (!selected_item_ids_.empty() || !selected_item_id_.empty() || !expanded_item_id_.empty()) {
			selected_item_ids_.clear();
			selected_item_id_.clear();
			collapse_expanded_item();
			update_row_selection_visuals();
			event->accept();
			return;
		}
	}

	if (!sm_global_config_get().dock_keyboard_shortcuts) {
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
				move_item_with_undo(selected_item_id_, dir);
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
	} else if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && !selected_item_id_.empty()) {
		play_or_toggle_item(selected_item_id_);
		event->accept();
		return;
	} else if (event->key() == Qt::Key_Space) {
		sm_target_play_pause_toggle(current_target());
		event->accept();
		return;
	}

	QWidget::keyPressEvent(event);
}

void sm_drop_dock_widget_t::play_or_toggle_item(std::string id)
{
	if (id.empty())
		return;
	collapse_expanded_item();
	const sm_scene_dock_snapshot_t cur = sm_target_get_snapshot(current_target());
	const bool is_active = (!cur.active_item_id.empty() && cur.active_item_id == id);
	const bool is_playing_or_opening = (cur.media.state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING ||
					    cur.media.state == sm_playback_state_t::SM_MEDIA_STATE_OPENING);
	const bool is_paused = (cur.media.state == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
	if (sm_decide_row_play_action(is_active, is_playing_or_opening, is_paused) ==
	    sm_row_play_action_t::SM_ROW_ACTION_TOGGLE_PLAY_PAUSE) {
		sm_target_play_pause_toggle(current_target());
		return;
	}
	sm_target_play_item(current_target(), id);
}

bool sm_drop_dock_widget_t::find_playlist_item(const std::string &id, sm_playlist_item_t &out) const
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

void sm_drop_dock_widget_t::open_item_editor_by_id(std::string id, int initial_tab)
{
	sm_playlist_item_t item;
	if (find_playlist_item(id, item) && item.item_type != sm_item_type_t::SM_ITEM_HEADER)
		open_item_editor(item, initial_tab);
}

#if defined(SM_ENABLE_CUE_PREVIEW)
void sm_drop_dock_widget_t::cue_preview_item_by_id(std::string id)
{
	const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
	for (const auto &it : snap.playlist) {
		if (it.id == id && it.item_type != sm_item_type_t::SM_ITEM_HEADER) {
			if (cue_preview_)
				cue_preview_->load_item(it, &snap.base_browser);
			break;
		}
	}
}
#endif

void sm_drop_dock_widget_t::relocate_item_by_id(std::string id)
{
	sm_playlist_item_t item;
	if (find_playlist_item(id, item))
		relocate_item(item.id, item.file_path);
}

void sm_drop_dock_widget_t::confirm_and_remove_item_by_id(std::string id)
{
	sm_playlist_item_t item;
	if (find_playlist_item(id, item))
		confirm_and_remove_item(item.id, item.title);
}

void sm_drop_dock_widget_t::open_row_context_menu_by_id(std::string id, const QPoint &global_pos)
{
	sm_playlist_item_t item;
	if (find_playlist_item(id, item))
		open_row_context_menu(item, global_pos);
}

void sm_drop_dock_widget_t::switch_active_block_tab_if_scoped(const std::string &new_block_id,
								const std::string &new_block_title)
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

QString sm_drop_dock_widget_t::format_source_profile_tooltip(const sm_scene_dock_snapshot_t &snap) const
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
		.arg(QString::fromUtf8(snap.source_name.c_str()), QString::fromUtf8(obs_module_text(role_key)),
		     snap.sequential_playback ? yes_str : no_str, snap.playlist_loop ? yes_str : no_str,
		     snap.isolate_blocks ? yes_str : no_str, QString::fromUtf8(obs_module_text(leave_key)));
}

void sm_drop_dock_widget_t::prompt_and_insert_header(int insert_index, const std::vector<std::string> &move_ids_after)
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
			for (auto it = after.playlist.rbegin(); it != after.playlist.rend(); ++it) {
				if (it->item_type == sm_item_type_t::SM_ITEM_HEADER && it->title == res.title) {
					res.id = it->id;
					sm_target_upsert_item(current_target(), res, false);
					if (!move_ids_after.empty())
						sm_target_move_items_to_block(current_target(), move_ids_after, res.id);
					switch_active_block_tab_if_scoped(res.id, res.title);
					break;
				}
			}
		}
		deferred_refresh_pending_ = true;
	}
}

void sm_drop_dock_widget_t::edit_header_by_id(std::string id)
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

void sm_drop_dock_widget_t::open_header_context_menu(std::string id, const QPoint &global_pos)
{
	sm_playlist_item_t item;
	if (!find_playlist_item(id, item))
		return;
	sm_modal_guard_t guard(this);
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const QColor fg(sm_qs(th.icon_primary));
	const QColor muted_col(sm_qs(th.icon_muted));

	QMenu menu(this);
	QAction *play_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Play, fg, 14),
					   QString::fromUtf8(obs_module_text("DockBlockCtxPlay")));
	QObject::connect(play_act, &QAction::triggered, [this, id]() { sm_target_play_block(current_target(), id); });

	QAction *pgm_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Play, QColor(sm_qs(th.pgm)), 14),
					  QString::fromUtf8(obs_module_text("DockBlockCtxPlayPgm")));
	QObject::connect(pgm_act, &QAction::triggered,
			 [this, id]() { sm_target_play_block_to_program(current_target(), id); });

	menu.addSeparator();

	QAction *edit_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Gear, muted_col, 14),
					   QString::fromUtf8(obs_module_text("DockBlockRenameAction")));
	QObject::connect(edit_act, &QAction::triggered, [this, id]() { edit_header_by_id(id); });

	const sm_scene_dock_snapshot_t blk_snap = sm_target_get_snapshot(current_target());
	const int blk_idx = sm_playlist_find_block_index_by_id(blk_snap.playlist, id);
	const sm_block_range_t blk_rng = sm_playlist_find_block_range(blk_snap.playlist, blk_idx);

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

	// Submenu: Mais ▸
	QMenu *more_menu = menu.addMenu(QString::fromUtf8(obs_module_text("DockBlockCtxMore")));
	QAction *dup_act = more_menu->addAction(QString::fromUtf8(obs_module_text("DockBlockCtxDuplicate")));
	QObject::connect(dup_act, &QAction::triggered, [this, id]() {
		sm_target_duplicate_block(current_target(), id);
		deferred_refresh_pending_ = true;
	});

	QAction *tpl_act = more_menu->addAction(QString::fromUtf8(obs_module_text("DockBlockCtxSaveTemplate")));
	QObject::connect(tpl_act, &QAction::triggered, [this, id]() { save_block_as_template(id); });

	QAction *pin_act = more_menu->addAction(QString::fromUtf8(obs_module_text("DockBlockCtxPinTab")));
	QObject::connect(pin_act, &QAction::triggered, [this, id, title = item.title]() {
		const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
		if (snap.has_source)
			pin_tab_for_target(title, snap.scene_name, snap.source_uuid, id, true);
	});

	const bool can_move_up = (blk_idx > 0);
	const bool can_move_down = (blk_idx >= 0 && blk_rng.end_index < static_cast<int>(blk_snap.playlist.size()));
	more_menu->addSeparator();

	QAction *move_up_act = more_menu->addAction(make_dock_icon(sm_dock_icon_t::Up, muted_col, 14),
						    QString::fromUtf8(obs_module_text("DockBlockCtxMoveUp")));
	move_up_act->setEnabled(can_move_up);
	QObject::connect(move_up_act, &QAction::triggered, [this, id]() { move_item_with_undo(id, -1); });

	QAction *move_down_act = more_menu->addAction(make_dock_icon(sm_dock_icon_t::Down, muted_col, 14),
						      QString::fromUtf8(obs_module_text("DockBlockCtxMoveDown")));
	move_down_act->setEnabled(can_move_down);
	QObject::connect(move_down_act, &QAction::triggered, [this, id]() { move_item_with_undo(id, 1); });

	menu.addSeparator();

	QAction *del_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Close, QColor(sm_qs(th.danger_text)), 14),
					  QString::fromUtf8(obs_module_text("DockBlockRemoveAction")));
	QObject::connect(del_act, &QAction::triggered, [this, id]() { confirm_and_remove_block_by_id(id); });
	menu.exec(global_pos);
}

void sm_drop_dock_widget_t::update_color_filter_btn_visual()
{
	if (!color_filter_btn_)
		return;
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	color_filter_btn_->setIcon(make_color_swatch_icon(
		filter_color_active_ ? filter_color_ : sm_item_color_t::SM_COLOR_NONE, th.is_dark));
	if (filter_color_active_) {
		const char *hex = sm_item_color_hex(filter_color_);
		const QString bcol = (hex && hex[0] != '\0') ? QString::fromLatin1(hex) : sm_qs(th.accent);
		color_filter_btn_->setStyleSheet(
			QString("QPushButton { padding: 0px; min-width: 0px; min-height: 0px; border-radius: 4px; "
				"border: 1px solid %1; background-color: %2; }")
				.arg(bcol, sm_qs(th.surface_pill_hover)));
	} else {
		color_filter_btn_->setStyleSheet(
			QString("QPushButton { padding: 0px; min-width: 0px; min-height: 0px; border-radius: 4px; "
				"border: 1px solid %1; background-color: %2; }"
				"QPushButton:hover { background-color: %3; }")
				.arg(sm_qs(th.border), sm_qs(th.surface_pill), sm_qs(th.surface_pill_hover)));
	}
}

void sm_drop_dock_widget_t::open_color_filter_menu()
{
	if (!color_filter_btn_)
		return;
	sm_modal_guard_t guard(this);
	const bool is_dark = sm_theme_from_widget(this).is_dark;
	QMenu menu(this);
	QAction *all_act = menu.addAction(make_color_swatch_icon(sm_item_color_t::SM_COLOR_NONE, is_dark),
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
		QAction *a = menu.addAction(make_color_swatch_icon(c.color, is_dark),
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

void sm_drop_dock_widget_t::relocate_item(std::string id, std::string cur_path)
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
			preview_names << "• " + QFileInfo(QString::fromUtf8(siblings[i].new_file_path.c_str())).fileName();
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
			new QPushButton(QString::fromUtf8(obs_module_text("DockRelocateBatchConfirmBtn")), &dlg);
		ok_btn->setDefault(true);
		QObject::connect(cancel_btn, &QPushButton::clicked, &dlg, &QDialog::reject);
		QObject::connect(ok_btn, &QPushButton::clicked, &dlg, &QDialog::accept);
		btn_row->addWidget(cancel_btn);
		btn_row->addWidget(ok_btn);
		root->addLayout(btn_row);

		if (dlg.exec() == QDialog::Accepted)
			sm_target_relocate_items_batch(current_target(), siblings);
	}
}

void sm_drop_dock_widget_t::add_media_files_with_policy(const std::vector<std::string> &paths,
							const std::string &override_block_id)
{
	if (paths.empty())
		return;
	const std::string target_block = !override_block_id.empty() ? override_block_id : active_tab_block_id_;
	const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
	std::vector<std::string> filtered;
	bool allow_dups = false;
	if (snap.has_source) {
		sm_modal_guard_t guard(this);
		if (!confirm_duplicate_media_add(this, paths, snap.playlist, target_block, snap.duplicate_policy,
						 filtered, allow_dups)) {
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

void sm_drop_dock_widget_t::prompt_and_add_videos(const std::string &target_block_id)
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

void sm_drop_dock_widget_t::persist_target_selection()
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

void sm_drop_dock_widget_t::sync_target_selectors()
{
	syncing_ui_ = true;

	if (is_on_pinned_tab()) {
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

	const std::vector<sm_scene_source_entry_t> sources = sm_scene_list_stream_media_sources(selected_scene_name_);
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
	source_combo_->setVisible(sources.size() > 1);

	syncing_ui_ = false;
}

bool sm_drop_dock_widget_t::is_item_selected(const std::string &id) const
{
	if (id.empty())
		return false;
	if (!selected_item_ids_.empty())
		return selected_item_ids_.find(id) != selected_item_ids_.end();
	return id == selected_item_id_;
}

void sm_drop_dock_widget_t::select_single_item(const std::string &id)
{
	selected_item_id_ = id;
	selected_item_ids_.clear();
	if (!id.empty())
		selected_item_ids_.insert(id);
	last_clicked_item_id_ = id;
	update_row_selection_visuals();
}

void sm_drop_dock_widget_t::toggle_expanded_item(const std::string &id)
{
	expanded_item_id_ = sm_accordion_next_expanded_id(expanded_item_id_, id, false);
	for (const QPointer<sm_rundown_entry_widget_t> &entry : row_widgets_) {
		if (entry)
			entry->set_expanded(!expanded_item_id_.empty() && entry->item_id() == expanded_item_id_);
	}
}

void sm_drop_dock_widget_t::collapse_expanded_item()
{
	if (expanded_item_id_.empty())
		return;
	expanded_item_id_.clear();
	for (const QPointer<sm_rundown_entry_widget_t> &entry : row_widgets_) {
		if (entry)
			entry->set_expanded(false);
	}
}

void sm_drop_dock_widget_t::handle_row_click(const std::string &id, Qt::KeyboardModifiers mods)
{
	setFocus();
	if (mods & Qt::ControlModifier) {
		collapse_expanded_item();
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
		collapse_expanded_item();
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
					selected_item_ids_.insert(row_widgets_[static_cast<size_t>(i)]->item_id());
				}
			}
			selected_item_id_ = id;
		} else {
			select_single_item(id);
			toggle_expanded_item(id);
			return;
		}
	} else {
		select_single_item(id);
		toggle_expanded_item(id);
		return;
	}
	update_row_selection_visuals();
}

void sm_drop_dock_widget_t::select_all_visible_playable()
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

void sm_drop_dock_widget_t::navigate_selection_vertical(int dir, bool extend_shift)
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

void sm_drop_dock_widget_t::update_row_selection_visuals()
{
	for (const QPointer<sm_rundown_entry_widget_t> &row : row_widgets_) {
		if (row)
			row->set_selected(is_item_selected(row->item_id()));
	}
	update_batch_bar();
}

void sm_drop_dock_widget_t::update_batch_bar()
{
	if (!batch_bar_widget_ || !batch_count_label_)
		return;
	const size_t n = selected_item_ids_.size();
	batch_bar_widget_->setVisible(n >= 2);
	if (n >= 2) {
		batch_count_label_->setText(
			QString::fromUtf8(obs_module_text("DockBatchSelectedCount")).arg(static_cast<qulonglong>(n)));
	}
}

void sm_drop_dock_widget_t::update_rundown_footer(const sm_scene_dock_snapshot_t &snap)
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
	const sm_preflight_summary_t pf = sm_playlist_compute_preflight_summary(
		snap.playlist, snap.active_item_id, 0,
		[&](const std::string &path) { return !path.empty() && !QFileInfo::exists(QString::fromUtf8(path.c_str())); },
		[&](const std::string &path) { return probe_cache.cached_duration_ms(path); });
	QString text = QString::fromUtf8(obs_module_text("DockRundownFooterFormat"))
			       .arg(format_ms(sum.total_effective_ms), format_ms(sum.remaining_effective_ms));

	if (pf.remaining_duration_ms > 0) {
		const QTime eta = QTime::currentTime().addMSecs(static_cast<int>(
			std::min<int64_t>(pf.remaining_duration_ms, 24LL * 3600LL * 1000LL)));
		text += QString::fromUtf8("  ·  ~%1").arg(eta.toString("HH:mm:ss"));
	}
	if (pf.offline_count > 0) {
		text += QString::fromUtf8("  ·  ⚠ %1 offline").arg(pf.offline_count);
	}
	if (pf.stop_stream_count > 0) {
		text += QString::fromUtf8("  ·  ⏹ Stop");
	}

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

void sm_drop_dock_widget_t::open_batch_editor()
{
	if (selected_item_ids_.size() < 2)
		return;
	sm_modal_guard_t guard(this);
	std::vector<std::string> ids(selected_item_ids_.begin(), selected_item_ids_.end());
	sm_batch_edit_dialog_t dlg(static_cast<int>(ids.size()), this);
	if (dlg.exec() == QDialog::Accepted) {
		const sm_scene_dock_snapshot_t before = sm_target_get_snapshot(current_target());
		if (sm_target_batch_update_items(current_target(), ids, dlg.patch())) {
			push_undo_snapshot(before,
					   QString::fromUtf8(obs_module_text("DockUndoBatchEdit"))
						   .arg(static_cast<qulonglong>(ids.size())));
		}
		deferred_refresh_pending_ = true;
	}
}

void sm_drop_dock_widget_t::confirm_and_remove_selected_items()
{
	if (selected_item_ids_.empty())
		return;
	std::vector<std::string> ids(selected_item_ids_.begin(), selected_item_ids_.end());
	const QString title = QString::fromUtf8(obs_module_text("DockConfirmRemoveManyTitle"));
	const QString msg =
		QString::fromUtf8(obs_module_text("DockConfirmRemoveManyMessage")).arg(static_cast<qulonglong>(ids.size()));
	if (confirm_destructive_action(title, msg)) {
		const sm_scene_dock_snapshot_t before = sm_target_get_snapshot(current_target());
		selected_item_ids_.clear();
		selected_item_id_.clear();
		collapse_expanded_item();
		if (sm_target_remove_items(current_target(), ids)) {
			push_undo_snapshot(before,
					   QString::fromUtf8(obs_module_text("DockUndoRemoveMany"))
						   .arg(static_cast<qulonglong>(ids.size())));
		}
	}
}

void sm_drop_dock_widget_t::confirm_and_clear_playlist()
{
	if (cached_playlist_size_ == 0)
		return;
	const QString title = QString::fromUtf8(obs_module_text("DockConfirmClearTitle"));
	const QString msg = QString::fromUtf8(obs_module_text("DockConfirmClearMessage"))
				    .arg(static_cast<qulonglong>(cached_playlist_size_));
	if (confirm_destructive_action(title, msg)) {
		const sm_scene_dock_snapshot_t before = sm_target_get_snapshot(current_target());
		collapse_expanded_item();
		if (sm_target_clear_playlist(current_target())) {
			push_undo_snapshot(before,
					   QString::fromUtf8(obs_module_text("DockUndoClearList"))
						   .arg(static_cast<qulonglong>(before.playlist.size())));
		}
	}
}

void sm_drop_dock_widget_t::move_item_with_undo(const std::string &item_id, int direction)
{
	if (item_id.empty())
		return;
	const sm_scene_dock_snapshot_t before = sm_target_get_snapshot(current_target());
	if (sm_target_move_item(current_target(), item_id, direction))
		push_undo_snapshot(before, QString::fromUtf8(obs_module_text("DockUndoReorder")));
}

void sm_drop_dock_widget_t::reorder_item_with_undo(const std::string &item_id, int target_index)
{
	if (item_id.empty())
		return;
	const sm_scene_dock_snapshot_t before = sm_target_get_snapshot(current_target());
	if (sm_target_reorder_item(current_target(), item_id, target_index))
		push_undo_snapshot(before, QString::fromUtf8(obs_module_text("DockUndoReorder")));
}

void sm_drop_dock_widget_t::move_items_to_block_with_undo(const std::vector<std::string> &item_ids,
							  const std::string &target_block_id)
{
	if (item_ids.empty())
		return;
	const sm_scene_dock_snapshot_t before = sm_target_get_snapshot(current_target());
	if (sm_target_move_items_to_block(current_target(), item_ids, target_block_id)) {
		push_undo_snapshot(before,
				   QString::fromUtf8(obs_module_text("DockUndoMoveToBlock"))
					   .arg(static_cast<qulonglong>(item_ids.size())));
	}
}

void sm_drop_dock_widget_t::open_list_empty_context_menu(const QPoint &global_pos)
{
	sm_modal_guard_t guard(this);
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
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

	QAction *clear_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Close, QColor(sm_qs(th.danger_text)), 14),
					    QString::fromUtf8(obs_module_text("DockBtnClear")));
	clear_act->setEnabled(cached_playlist_size_ > 0);
	QObject::connect(clear_act, &QAction::triggered, [this]() { confirm_and_clear_playlist(); });

	menu.exec(global_pos);
}

void sm_drop_dock_widget_t::open_row_context_menu(sm_playlist_item_t item, const QPoint &global_pos)
{
	sm_modal_guard_t guard(this);
	if (!is_item_selected(item.id))
		select_single_item(item.id);

	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const QColor fg(sm_qs(th.icon_primary));
	const QColor muted_col(sm_qs(th.icon_muted));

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
	if (selected_item_ids_.size() >= 2) {
		QAction *batch_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Gear, QColor(sm_qs(th.accent)), 14),
						    QString::fromUtf8(obs_module_text("DockBatchEditBtn")));
		QObject::connect(batch_act, &QAction::triggered, [this]() { open_batch_editor(); });
		menu.addSeparator();
	}

	QAction *play_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Play, fg, 14),
					   QString::fromUtf8(obs_module_text("DockCtxPlayPreview")));
	QObject::connect(play_act, &QAction::triggered, [this, id = item.id]() { play_or_toggle_item(id); });

	QAction *pgm_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Play, QColor(sm_qs(th.pgm)), 14),
					  QString::fromUtf8(obs_module_text("DockCtxPlayProgram")));
	QObject::connect(pgm_act, &QAction::triggered,
			 [this, id = item.id]() { sm_target_play_item_to_program(current_target(), id); });

	const bool is_queued_next = (!snap.queued_next_item_id.empty() && snap.queued_next_item_id == item.id);
	QAction *next_act = menu.addAction(
		make_dock_icon(sm_dock_icon_t::Next, QColor(sm_qs(th.teal_text)), 14),
		QString::fromUtf8(obs_module_text(is_queued_next ? "DockCtxClearPlayNext" : "DockCtxPlayNext")));
	QObject::connect(next_act, &QAction::triggered, [this, id = item.id, is_queued_next]() {
		sm_target_set_queued_next_item(current_target(), is_queued_next ? std::string() : id);
	});

	menu.addSeparator();

	QAction *edit_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Gear, muted_col, 14),
					   QString::fromUtf8(obs_module_text("DockBtnConfigure")));
	QObject::connect(edit_act, &QAction::triggered, [this, item]() { open_item_editor(item, 0); });

	QAction *rename_act = menu.addAction(QString::fromUtf8(obs_module_text("DockCtxRenameOccurrence")));
	QObject::connect(rename_act, &QAction::triggered, [this, id = item.id]() { rename_occurrence_by_id(id); });

	QAction *dup_occ_act = menu.addAction(QString::fromUtf8(obs_module_text("DockCtxDuplicateOccurrence")));
	QObject::connect(dup_occ_act, &QAction::triggered, [this, id = item.id]() {
		sm_target_duplicate_item(current_target(), id);
		deferred_refresh_pending_ = true;
	});

	menu.addSeparator();

	// Submenu: Mover ▸
	QMenu *move_menu = menu.addMenu(QString::fromUtf8(obs_module_text("DockCtxMenuMove")));
	QAction *top_act = move_menu->addAction(make_dock_icon(sm_dock_icon_t::Up, muted_col, 14),
						QString::fromUtf8(obs_module_text("DockCtxMoveTop")));
	top_act->setEnabled(item_idx > 0);
	QObject::connect(top_act, &QAction::triggered, [this, id = item.id]() { reorder_item_with_undo(id, 0); });

	QAction *bot_act = move_menu->addAction(make_dock_icon(sm_dock_icon_t::Down, muted_col, 14),
						QString::fromUtf8(obs_module_text("DockCtxMoveBottom")));
	bot_act->setEnabled(item_idx >= 0 && item_idx + 1 < total_items);
	QObject::connect(bot_act, &QAction::triggered, [this, id = item.id, last = total_items - 1]() {
		if (last >= 0)
			reorder_item_with_undo(id, last);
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
		move_menu->addSeparator();
		QMenu *move_blk_menu = move_menu->addMenu(QString::fromUtf8(obs_module_text("DockCtxMoveToBlock")));
		QAction *out_act =
			move_blk_menu->addAction(QString::fromUtf8(obs_module_text("DockCtxMoveOutsideBlocks")));
		QObject::connect(out_act, &QAction::triggered, [this, move_targets]() {
			move_items_to_block_with_undo(move_targets, "");
		});
		bool has_blocks = false;
		for (const auto &pl_it : snap.playlist) {
			if (pl_it.item_type != sm_item_type_t::SM_ITEM_HEADER)
				continue;
			if (!has_blocks) {
				move_blk_menu->addSeparator();
				has_blocks = true;
			}
			QAction *ba = move_blk_menu->addAction(make_color_swatch_icon(pl_it.color_tag, th.is_dark),
							       QString::fromUtf8(pl_it.title.c_str()));
			QObject::connect(ba, &QAction::triggered, [this, move_targets, blk_id = pl_it.id]() {
				move_items_to_block_with_undo(move_targets, blk_id);
			});
		}
		move_blk_menu->addSeparator();
		QAction *new_blk_act =
			move_blk_menu->addAction(QString::fromUtf8(obs_module_text("DockCtxMoveToNewBlock")));
		QObject::connect(new_blk_act, &QAction::triggered,
				 [this, move_targets]() { prompt_and_insert_header(-1, move_targets); });
	}

	// Submenu: Marcar ▸
	QMenu *mark_menu = menu.addMenu(QString::fromUtf8(obs_module_text("DockCtxMenuMark")));
	QAction *played_act = mark_menu->addAction(
		QString::fromUtf8(obs_module_text(item.played ? "DockCtxUnmarkPlayed" : "DockCtxMarkPlayed")));
	QObject::connect(played_act, &QAction::triggered, [this, id = item.id, next = !item.played]() {
		sm_target_set_item_played(current_target(), id, next);
	});
	mark_menu->addSeparator();

	QMenu *color_menu = mark_menu->addMenu(make_color_swatch_icon(item.color_tag, th.is_dark),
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
		QAction *ca = color_menu->addAction(make_color_swatch_icon(c.color, th.is_dark),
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

	// Submenu: GC ▸
	QMenu *gc_menu = menu.addMenu(QString::fromUtf8(obs_module_text("DockCtxMenuGC")));
	QAction *copy_gc_act = gc_menu->addAction(QString::fromUtf8(obs_module_text("DockCtxCopyGC")));
	copy_gc_act->setEnabled(sm_template_data_total_entries(item.overlay_template_data) > 0 ||
				item.overlay_mode != sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT);
	QObject::connect(copy_gc_act, &QAction::triggered, [this, item]() {
		has_copied_gc_ = true;
		copied_gc_mode_ = item.overlay_mode;
		copied_gc_template_id_ = item.overlay_template_id;
		copied_gc_data_ = item.overlay_template_data;
		sm_template_clear_slots(&copied_gc_data_);
	});

	QAction *paste_gc_act = gc_menu->addAction(QString::fromUtf8(obs_module_text("DockCtxPasteGC")));
	paste_gc_act->setEnabled(has_copied_gc_);
	QObject::connect(paste_gc_act, &QAction::triggered, [this, item]() {
		if (!has_copied_gc_)
			return;
		sm_playlist_item_t updated = item;
		updated.overlay_mode = copied_gc_mode_;
		updated.overlay_template_id = copied_gc_template_id_;
		updated.overlay_template_data = copied_gc_data_;
		sm_target_upsert_item(current_target(), updated, false);
		deferred_refresh_pending_ = true;
	});

	// Submenu: Arquivo ▸
	QMenu *file_menu = menu.addMenu(QString::fromUtf8(obs_module_text("DockCtxMenuFile")));
	QAction *folder_act = file_menu->addAction(QString::fromUtf8(obs_module_text("DockCtxOpenFolder")));
	const QFileInfo fi(QString::fromUtf8(item.file_path.c_str()));
	folder_act->setEnabled(!item.file_path.empty() && QFileInfo::exists(fi.absolutePath()));
	QObject::connect(folder_act, &QAction::triggered, [dir = fi.absolutePath()]() {
		if (!dir.isEmpty() && QFileInfo::exists(dir))
			QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
	});

	QAction *reloc_act = file_menu->addAction(QString::fromUtf8(obs_module_text("DockCtxRelocate")));
	QObject::connect(reloc_act, &QAction::triggered,
			 [this, id = item.id, cur_path = item.file_path]() { relocate_item(id, cur_path); });

	menu.addSeparator();

	QAction *del_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Close, QColor(sm_qs(th.danger_text)), 14),
					  QString::fromUtf8(obs_module_text("DockBtnRemove")));
	QObject::connect(del_act, &QAction::triggered, [this, id = item.id, title = item.title]() {
		if (selected_item_ids_.size() >= 2 && is_item_selected(id))
			confirm_and_remove_selected_items();
		else
			confirm_and_remove_item(id, title);
	});

	menu.exec(global_pos);
}

void sm_drop_dock_widget_t::clear_drop_highlights()
{
	update_external_drop_overlay(false);
	for (const QPointer<sm_rundown_entry_widget_t> &row : row_widgets_) {
		if (row)
			row->set_drop_insert_pos(sm_drop_insert_pos_t::None);
	}
}

void sm_drop_dock_widget_t::update_drop_highlight(const QPoint &dock_pos)
{
	if (!list_container_ || row_widgets_.empty())
		return;
	const QPoint container_pos = list_container_->mapFrom(this, dock_pos);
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
	if (first_valid < 0)
		return;
	for (size_t i = 0; i < row_widgets_.size(); ++i) {
		if (!row_widgets_[i])
			continue;
		sm_drop_insert_pos_t pos = sm_drop_insert_pos_t::None;
		if (hovered_row < 0) {
			if (static_cast<int>(i) == first_valid)
				pos = sm_drop_insert_pos_t::Above;
		} else if (static_cast<int>(i) == hovered_row) {
			pos = sm_drop_insert_pos_t::Below;
		}
		row_widgets_[i]->set_drop_insert_pos(pos);
	}
}

void sm_drop_dock_widget_t::highlight_block_header(const std::string &header_id)
{
	for (const QPointer<sm_rundown_entry_widget_t> &row : row_widgets_) {
		if (!row)
			continue;
		const bool match = (!header_id.empty() && row->is_header() && row->item_id() == header_id);
		row->set_drop_insert_pos(match ? sm_drop_insert_pos_t::Above : sm_drop_insert_pos_t::None);
	}
}

void sm_drop_dock_widget_t::update_external_drop_overlay(bool show, const QString &text)
{
	if (!drop_overlay_lbl_)
		return;
	if (!show || !list_scroll_ || !list_scroll_->viewport()) {
		drop_overlay_lbl_->setVisible(false);
		return;
	}
	drop_overlay_lbl_->setText(text);
	drop_overlay_lbl_->setGeometry(list_scroll_->viewport()->rect().adjusted(6, 6, -6, -6));
	drop_overlay_lbl_->raise();
	drop_overlay_lbl_->setVisible(true);
}

std::string sm_drop_dock_widget_t::resolve_drop_target_block_id(const QPoint &dock_pos,
								std::string *out_highlight_header_id,
								std::string *out_highlight_block_title) const
{
	if (out_highlight_header_id)
		out_highlight_header_id->clear();
	if (out_highlight_block_title)
		out_highlight_block_title->clear();
	const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
	auto find_title = [&](const std::string &blk_id) -> std::string {
		for (const auto &it : snap.playlist) {
			if (it.id == blk_id && it.item_type == sm_item_type_t::SM_ITEM_HEADER)
				return it.title;
		}
		return {};
	};

	if (!active_tab_block_id_.empty()) {
		if (out_highlight_header_id)
			*out_highlight_header_id = active_tab_block_id_;
		if (out_highlight_block_title)
			*out_highlight_block_title = find_title(active_tab_block_id_);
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
			if (out_highlight_block_title)
				*out_highlight_block_title = snap.playlist[static_cast<size_t>(k)].title;
			return blk_id;
		}
	}
	return "";
}

void sm_drop_dock_widget_t::maybe_auto_scroll_to_active_item(const std::string &active_id)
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
	if (list_container_->underMouse() || list_scroll_->underMouse() || QApplication::mouseButtons() != Qt::NoButton)
		return;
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

void sm_drop_dock_widget_t::toggle_compact_timer_mode()
{
	compact_timer_mode_ = !compact_timer_mode_;
	update_time_label_visibility();
}

void sm_drop_dock_widget_t::update_time_label_visibility()
{
	const bool auto_compact = (width() > 0 && width() < 290);
	const bool compact = compact_timer_mode_ || auto_compact;
	if (time_label_)
		time_label_->setVisible(!compact);
	if (countdown_label_) {
		const QString hint = QString::fromUtf8(obs_module_text("DockTimerClickTooltip"));
		if (!last_elapsed_total_text_.isEmpty())
			countdown_label_->setToolTip(last_elapsed_total_text_ + "\n" + hint);
		else
			countdown_label_->setToolTip(hint);
	}
}

void sm_drop_dock_widget_t::open_quick_dock_mode_menu(QPushButton *anchor)
{
	if (!anchor)
		return;
	sm_modal_guard_t guard(this);
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const sm_global_config_t cfg = sm_global_config_get();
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
				next_cfg.dock_active_tab_id.clear();
				next_cfg.dock_scene_name.clear();
				next_cfg.dock_source_uuid.clear();
			} else if (mode == sm_dock_mode_t::SM_DOCK_MODE_FIXED) {
				if (selected_scene_name_.empty() && snap.has_source) {
					selected_scene_name_ = snap.scene_name;
					selected_source_uuid_ = snap.source_uuid;
				}
				active_tab_id_.clear();
				active_tab_block_id_.clear();
				next_cfg.dock_active_tab_id.clear();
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
		QAction *pin_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Pin, QColor(sm_qs(th.accent)), 14),
						  QString::fromUtf8(obs_module_text("DockModeQuickPinCurrent"))
							  .arg(QString::fromUtf8(snap.source_name.c_str())));
		QObject::connect(pin_act, &QAction::triggered, [this, snap]() {
			pin_tab_for_target(snap.source_name, snap.scene_name, snap.source_uuid, "", true);
		});
	}

	menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
}

QString sm_drop_dock_widget_t::resolve_tally_accent_from_flags(bool in_program, bool in_preview,
							       sm_playback_state_t state) const
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	if (in_program)
		return sm_qs(th.pgm);
	if (in_preview)
		return (state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING) ? sm_qs(th.amber) : sm_qs(th.prv);
	if (state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING)
		return sm_qs(th.amber);
	return sm_qs(th.accent);
}

QString sm_drop_dock_widget_t::resolve_tally_accent(const sm_scene_dock_snapshot_t &snap) const
{
	return resolve_tally_accent_from_flags(snap.in_program, snap.in_preview, snap.media.state);
}

void sm_drop_dock_widget_t::open_list_overflow_menu(QPushButton *anchor)
{
	if (!anchor)
		return;
	sm_modal_guard_t guard(this);
	QMenu menu(this);
	const sm_dock_appearance_t appear = sm_global_config_get().dock_appearance;

	QAction *add_block_act = menu.addAction(QString::fromUtf8(obs_module_text("DockMenuAddBlock")));
	QObject::connect(add_block_act, &QAction::triggered, [this]() { prompt_and_insert_header(-1); });
	menu.addSeparator();

	QMenu *tools_sub = menu.addMenu(QString::fromUtf8(obs_module_text("DockMenuTools")));

	QAction *ov_tpl_mgr_act = tools_sub->addAction(QString::fromUtf8(obs_module_text("DockMenuOverlayTemplates")));
	QObject::connect(ov_tpl_mgr_act, &QAction::triggered, [this]() { open_overlay_templates_dialog(); });

	QAction *tpl_studio_act =
		tools_sub->addAction(QString::fromUtf8(obs_module_text("DockMenuOpenTemplateStudio")));
	QObject::connect(tpl_studio_act, &QAction::triggered, [this]() { sm_open_template_studio(this); });

	QAction *src_ov_act = tools_sub->addAction(QString::fromUtf8(obs_module_text("DockMenuSourceOverlaySettings")));
	QObject::connect(src_ov_act, &QAction::triggered, [this]() { open_source_profile_dialog(3); });

	QAction *watch_act = tools_sub->addAction(QString::fromUtf8(obs_module_text("DockMenuWatchFolder")));
	QObject::connect(watch_act, &QAction::triggered, [this]() { open_watch_folder_dialog(); });

	QAction *remote_act = tools_sub->addAction(QString::fromUtf8(obs_module_text("DockMenuOpenWebRemote")));
	QObject::connect(remote_act, &QAction::triggered, [this]() { open_web_remote_panel(); });

	QMenu *list_sub = menu.addMenu(QString::fromUtf8(obs_module_text("DockMenuList")));

	if (appear.show_import_export) {
		QAction *export_act = list_sub->addAction(QString::fromUtf8(obs_module_text("DockBtnExport")));
		QObject::connect(export_act, &QAction::triggered, [this]() {
			sm_modal_guard_t dlg_guard(this);
			const QString chosen = QFileDialog::getSaveFileName(
				this, QString::fromUtf8(obs_module_text("DockBtnExport")),
				"streammedia-playlist.json", "JSON (*.json);;All files (*.*)");
			if (!chosen.isEmpty())
				sm_target_export_playlist(current_target(), chosen.toUtf8().constData());
		});

		QAction *export_pkg_act =
			list_sub->addAction(QString::fromUtf8(obs_module_text("DockBtnExportPortable")));
		export_pkg_act->setEnabled(cached_playlist_size_ > 0);
		QObject::connect(export_pkg_act, &QAction::triggered, [this]() {
			sm_modal_guard_t dlg_guard(this);
			const QString chosen_dir = QFileDialog::getExistingDirectory(
				this, QString::fromUtf8(obs_module_text("DockExportPortableTitle")));
			if (chosen_dir.isEmpty())
				return;
			const sm_portable_package_result_t res =
				sm_target_export_portable_package(current_target(), chosen_dir.toUtf8().constData());
			QMessageBox box(this);
			box.setWindowTitle(QString::fromUtf8(obs_module_text("DockExportPortableTitle")));
			box.setIcon(QMessageBox::NoIcon);
			if (res.ok) {
				const QString msg = QString::fromUtf8(obs_module_text("DockExportPortableSuccess"))
							    .arg(res.media_copied)
							    .arg(res.templates_copied)
							    .arg(res.media_missing + res.templates_missing)
							    .arg(chosen_dir);
				box.setText(msg);
				auto *open_btn =
					box.addButton(QString::fromUtf8(obs_module_text("DockExportPortableOpenFolder")),
						      QMessageBox::ActionRole);
				box.addButton(QString::fromUtf8(obs_module_text("DockNoticeOkBtn")),
					      QMessageBox::AcceptRole);
				box.exec();
				if (box.clickedButton() == open_btn)
					QDesktopServices::openUrl(QUrl::fromLocalFile(chosen_dir));
			} else {
				const QString err = QString::fromUtf8(obs_module_text("DockExportPortableError"))
							    .arg(QString::fromUtf8(res.error_message.c_str()));
				box.setText(err);
				box.addButton(QString::fromUtf8(obs_module_text("DockNoticeOkBtn")),
					      QMessageBox::AcceptRole);
				box.exec();
			}
		});

		QAction *import_act = list_sub->addAction(QString::fromUtf8(obs_module_text("DockBtnImport")));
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
			auto *replace_btn = box.addButton(QString::fromUtf8(obs_module_text("DockImportReplaceBtn")),
							  QMessageBox::DestructiveRole);
			auto *append_btn = box.addButton(QString::fromUtf8(obs_module_text("DockImportAppendBtn")),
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

		list_sub->addSeparator();
	}

	QAction *reset_played_act = list_sub->addAction(QString::fromUtf8(obs_module_text("DockMenuResetPlayed")));
	reset_played_act->setEnabled(cached_playlist_size_ > 0);
	QObject::connect(reset_played_act, &QAction::triggered,
			 [this]() { sm_target_reset_played_items(current_target()); });

	QAction *reverify_act = list_sub->addAction(QString::fromUtf8(obs_module_text("DockMenuReverifyFiles")));
	reverify_act->setEnabled(cached_playlist_size_ > 0);
	QObject::connect(reverify_act, &QAction::triggered, [this]() {
		sm_media_probe_cache_t::instance().invalidate_all();
		deferred_refresh_pending_ = true;
	});

	menu.addSeparator();

	QAction *clear_act = menu.addAction(QString::fromUtf8(obs_module_text("DockBtnClear")));
	clear_act->setEnabled(cached_playlist_size_ > 0);
	QObject::connect(clear_act, &QAction::triggered, [this]() { confirm_and_clear_playlist(); });

	menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
}

bool sm_drop_dock_widget_t::confirm_destructive_action(const QString &title, const QString &message)
{
	if (!sm_global_config_get().confirm_destructive_actions)
		return true;

	sm_modal_guard_t guard(this);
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

void sm_drop_dock_widget_t::confirm_and_remove_item(std::string id, std::string item_title)
{
	if (expanded_item_id_ == id)
		collapse_expanded_item();
	const QString title = QString::fromUtf8(obs_module_text("DockConfirmRemoveTitle"));
	const QString msg = QString::fromUtf8(obs_module_text("DockConfirmRemoveMessage"))
				    .arg(QString::fromUtf8(item_title.c_str()));
	if (confirm_destructive_action(title, msg)) {
		const sm_scene_dock_snapshot_t before = sm_target_get_snapshot(current_target());
		if (sm_target_remove_item(current_target(), id)) {
			push_undo_snapshot(before, QString::fromUtf8(obs_module_text("DockUndoRemoveItem"))
							   .arg(QString::fromUtf8(item_title.c_str())));
		}
	}
}

void sm_drop_dock_widget_t::confirm_and_remove_block_by_id(const std::string &block_id)
{
	if (block_id.empty())
		return;
	if (expanded_item_id_ == block_id)
		collapse_expanded_item();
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
	const std::string blk_title = snap.playlist[static_cast<size_t>(blk_idx)].title;
	if (child_ids.empty()) {
		if (sm_target_remove_item(current_target(), block_id)) {
			push_undo_snapshot(snap, QString::fromUtf8(obs_module_text("DockUndoRemoveBlock"))
							 .arg(QString::fromUtf8(blk_title.c_str())));
		}
		return;
	}

	sm_modal_guard_t guard(this);
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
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
		new QPushButton(QString::fromUtf8(obs_module_text("DockConfirmRemoveBlockHeaderOnlyBtn")), &dlg);
	auto *with_items_btn =
		new QPushButton(QString::fromUtf8(obs_module_text("DockConfirmRemoveBlockWithItemsBtn"))
					.arg(static_cast<qulonglong>(child_ids.size())),
				&dlg);
	with_items_btn->setStyleSheet(
		QString("QPushButton { background-color: %1; color: %2; font-weight: 700; "
			"padding: 4px 12px; margin: 0px; min-width: 0px; min-height: 0px; border-radius: 4px; }"
			"QPushButton:hover { background-color: %3; }")
			.arg(sm_qs(th.pgm), sm_qs(th.text_on_accent), sm_qs(th.pgm_hover)));
	fit_text_button_width(with_items_btn, 11, true, 12, 8);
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
		const sm_scene_dock_snapshot_t before = sm_target_get_snapshot(current_target());
		bool removed = false;
		if (choice == 1) {
			removed = sm_target_remove_item(current_target(), block_id);
		} else if (choice == 2) {
			std::vector<std::string> all_ids;
			all_ids.reserve(1 + child_ids.size());
			all_ids.push_back(block_id);
			all_ids.insert(all_ids.end(), child_ids.begin(), child_ids.end());
			removed = sm_target_remove_items(current_target(), all_ids);
		}
		if (removed) {
			push_undo_snapshot(before, QString::fromUtf8(obs_module_text("DockUndoRemoveBlock"))
							   .arg(QString::fromUtf8(blk_title.c_str())));
		}
	}
}

void sm_drop_dock_widget_t::open_web_remote_panel()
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

void sm_drop_dock_widget_t::open_watch_folder_dialog()
{
	open_source_profile_dialog(2);
}

void sm_drop_dock_widget_t::configure_watch_monitor_for_snapshot(const std::string &scene_name,
								 const sm_scene_dock_snapshot_t &snap)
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
				if (!cur.active_item_id.empty() && it.id == cur.active_item_id)
					continue;
				if (missing_keys.find(sm_playlist_normalize_path_key(it.file_path)) != missing_keys.end())
					remove_ids.push_back(it.id);
			}
			if (!remove_ids.empty())
				sm_target_remove_items(tgt, remove_ids);
		};
	}

	monitor->configure(cfg, existing_paths, std::move(on_ready), std::move(on_missing));
}

void sm_drop_dock_widget_t::sync_all_background_watch_folders()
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

void sm_drop_dock_widget_t::sync_watch_folder_monitor(const sm_scene_dock_snapshot_t &snap)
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

void sm_drop_dock_widget_t::open_global_settings()
{
	sm_modal_guard_t guard(this);
	sm_global_settings_dialog_t dlg(preview_hook_active_, this);
	if (dlg.exec() == QDialog::Accepted) {
		last_tab_bar_key_.clear();
		apply_appearance_from_config();
		deferred_refresh_pending_ = true;
	}
}

bool sm_drop_dock_widget_t::find_adjacent_playable_info(const std::vector<sm_playlist_item_t> &playlist,
							const std::string &current_id, int delta,
							sm_playlist_item_t *out_target, bool *out_has_prev,
							bool *out_has_next)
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

void sm_drop_dock_widget_t::open_item_editor(sm_playlist_item_t item, int initial_tab)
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
		},
		initial_tab, init_snap.base_browser);
	if (dlg.exec() == QDialog::Accepted) {
		sm_target_upsert_item(current_target(), dlg.result_item(), false);
		deferred_refresh_pending_ = true;
	}
}

void sm_drop_dock_widget_t::open_overlay_templates_dialog()
{
	sm_modal_guard_t guard(this);
	sm_overlay_templates_dialog_t dlg(this);
	dlg.exec();
	last_structure_key_.clear();
	deferred_refresh_pending_ = true;
}

void sm_drop_dock_widget_t::open_quick_source_overlay_menu(QPushButton *anchor)
{
	if (!anchor)
		return;
	sm_modal_guard_t guard(this);
	const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
	if (!snap.has_source)
		return;
	const auto reg = sm_get_all_overlay_templates();

	QMenu menu(this);
	QMenu *tpl_sub = menu.addMenu(QString::fromUtf8(obs_module_text("DockQuickSourceTemplateMenu")));
	QAction *none_act = tpl_sub->addAction(QString::fromUtf8(obs_module_text("OverlayTemplateNone")));
	none_act->setCheckable(true);
	none_act->setChecked(snap.base_browser.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE &&
			     snap.base_browser.template_id.empty());
	QObject::connect(none_act, &QAction::triggered, [this]() {
		sm_target_set_source_overlay_template(current_target(),
						      sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE, "");
		deferred_refresh_pending_ = true;
	});
	tpl_sub->addSeparator();
	for (const auto &tpl : reg) {
		QAction *a = tpl_sub->addAction(QString::fromUtf8(tpl.name.c_str()));
		a->setCheckable(true);
		a->setChecked(snap.base_browser.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE &&
			      snap.base_browser.template_id == tpl.id);
		QObject::connect(a, &QAction::triggered, [this, tid = tpl.id]() {
			sm_target_set_source_overlay_template(current_target(),
							      sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE, tid);
			deferred_refresh_pending_ = true;
		});
	}
	tpl_sub->addSeparator();
	QAction *br_mode_act = tpl_sub->addAction(QString::fromUtf8(obs_module_text("OverlayModeBrowser")));
	br_mode_act->setCheckable(true);
	br_mode_act->setChecked(snap.base_browser.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER);
	QObject::connect(br_mode_act, &QAction::triggered, [this]() {
		sm_target_set_source_overlay_template(current_target(), sm_overlay_mode_t::SM_OVERLAY_MODE_BROWSER, "");
		deferred_refresh_pending_ = true;
	});

	// If the Source/Scene has scene-level default GC entries, let the operator trigger/hide them in 1 click
	const size_t scene_entries = sm_template_data_total_entries(snap.base_browser.template_data);
	if (snap.base_browser.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE && scene_entries > 0) {
		menu.addSeparator();
		const auto *tpl_def = sm_template_find_by_id(reg, snap.base_browser.template_id);
		for (const auto &sd : snap.base_browser.template_data.slot_list) {
			if (sd.entries.empty())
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
			const QString slbl = QString::fromUtf8((sdef ? sdef->label : sd.slot_key).c_str());
			QMenu *slot_sub = menu.addMenu(slbl);
			for (const auto &e : sd.entries) {
				const QString elbl =
					QString::fromUtf8(sm_template_format_entry_label(sdef, e).c_str());
				QAction *ea = slot_sub->addAction(elbl);
				ea->setCheckable(true);
				ea->setChecked(sd.visible && sd.active_entry_id == e.id);
				QObject::connect(ea, &QAction::triggered, [this, sk = sd.slot_key, eid = e.id]() {
					sm_target_click_template_entry(current_target(), "", sk, eid, true, true);
					deferred_refresh_pending_ = true;
				});
			}
		}
		QAction *clr_scene_gc = menu.addAction(QString::fromUtf8(obs_module_text("DockGcHideAllBtn")));
		QObject::connect(clr_scene_gc, &QAction::triggered, [this]() {
			sm_target_clear_template_overlay(current_target(), "", "");
			deferred_refresh_pending_ = true;
		});
	}

	const auto standalone_overlays = sm_overlay_list_sources(false);
	if (!standalone_overlays.empty()) {
		menu.addSeparator();
		QMenu *ovl_sub = menu.addMenu(QString::fromUtf8(obs_module_text("DockMenuEditSceneOverlays")));
		for (const auto &ov : standalone_overlays) {
			QString lbl = QString::fromUtf8(ov.source_name.c_str());
			if (ov.in_program)
				lbl += " [PGM]";
			else if (ov.in_preview)
				lbl += " [PRV]";
			QAction *ed_act = ovl_sub->addAction(lbl);
			QObject::connect(ed_act, &QAction::triggered, [this, u = ov.uuid]() {
				sm_modal_guard_t guard(this);
				sm_open_overlay_source_editor_dialog(u, this);
			});
		}
	}

	menu.addSeparator();
	QAction *new_ovl_src = menu.addAction(QString::fromUtf8(obs_module_text("DockMenuCreateOverlaySource")));
	QObject::connect(new_ovl_src, &QAction::triggered, [this]() {
		sm_modal_guard_t guard(this);
		const std::string created = sm_prompt_create_overlay_source_dialog(this);
		if (!created.empty())
			sm_open_overlay_source_editor_dialog(created, this);
	});

	QAction *cfg_src_ov = menu.addAction(QString::fromUtf8(obs_module_text("DockMenuSourceOverlaySettings")));
	QObject::connect(cfg_src_ov, &QAction::triggered, [this]() { open_source_profile_dialog(3); });

	QAction *mgr_tpl = menu.addAction(QString::fromUtf8(obs_module_text("DockMenuOverlayTemplates")));
	QObject::connect(mgr_tpl, &QAction::triggered, [this]() { open_overlay_templates_dialog(); });

	menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
}

void sm_drop_dock_widget_t::update_player_from_snapshot(const sm_scene_dock_snapshot_t &snap)
{
	sm_playback_poll_t poll;
	poll.has_source = snap.has_source;
	poll.in_program = snap.in_program;
	poll.in_preview = snap.in_preview;
	poll.studio_mode_active = snap.studio_mode_active;
	poll.has_configured_overlay = snap.has_configured_overlay;
	poll.source_muted = snap.source_muted;
	poll.audio_peak_level = snap.audio_peak_level;
	poll.playlist_revision = snap.playlist_revision;
	poll.playlist_size = snap.playlist.size();
	poll.scene_name = snap.scene_name;
	poll.source_uuid = snap.source_uuid;
	poll.active_item_id = snap.active_item_id;
	poll.active_block_id = snap.active_block_id;
	poll.queued_next_item_id = snap.queued_next_item_id;
	poll.resolved_next_item_id = snap.resolved_next_item_id;
	poll.resolved_next_title = snap.resolved_next_title;
	poll.media = snap.media;
	poll.overlay = snap.overlay;
	poll.overlay_is_lit = snap.overlay.visible;
	if (!snap.active_item_id.empty()) {
		for (const auto &it : snap.playlist) {
			if (it.id != snap.active_item_id)
				continue;
			poll.active_item_title = it.title;
			poll.active_cue_remaining_ms = it.cue_remaining_ms;
			const bool is_tpl =
				(it.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_TEMPLATE ||
				 (it.overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT &&
				  snap.base_browser.overlay_mode == sm_overlay_mode_t::SM_OVERLAY_MODE_TEMPLATE));
			if (is_tpl)
				poll.overlay_is_lit = sm_template_data_has_visible_slot(it.overlay_template_data);
			break;
		}
	}
	update_player_from_poll(poll);
}

void sm_drop_dock_widget_t::update_player_from_poll(const sm_playback_poll_t &snap)
{
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const sm_dock_appearance_t appear = sm_global_config_get().dock_appearance;
	QString active_title = QString::fromUtf8(obs_module_text("DockNoVideoActive"));
	const int64_t active_cue_remaining_ms = snap.active_cue_remaining_ms;
	if (!snap.active_item_title.empty()) {
		active_title = QString::fromUtf8(snap.active_item_title.c_str());
	} else if (!snap.media.file_path.empty()) {
		active_title = QFileInfo(QString::fromUtf8(snap.media.file_path.c_str())).completeBaseName();
	}
	now_playing_label_->setText(active_title);
	now_playing_label_->setToolTip(active_title);

	const bool is_playing = (snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);
	const bool is_paused = (snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
	const bool is_opening = (snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_OPENING);
	const bool is_error = (snap.media.state == sm_playback_state_t::SM_MEDIA_STATE_ERROR);
	const bool player_active = (is_playing || is_paused || is_opening);
	last_player_active_state_ = player_active;

	if (idle_play_btn_) {
		idle_play_btn_->setVisible(!player_active);
		idle_play_btn_->setEnabled(snap.has_source && snap.playlist_size > 0);
	}
	if (player_active_row_widget_)
		player_active_row_widget_->setVisible(player_active);

	last_has_configured_overlay_ = snap.has_configured_overlay;
	if (overlay_row_widget_)
		overlay_row_widget_->setVisible(player_active && appear.show_overlay_row &&
						snap.has_configured_overlay);

	if (muted_badge_btn_)
		muted_badge_btn_->setVisible(snap.has_source && snap.source_muted);

	if (send_program_btn_) {
		const bool can_send_pgm = sm_compute_send_program_enabled(snap.in_program, snap.studio_mode_active);
		send_program_btn_->setEnabled(can_send_pgm);
		if (snap.in_program)
			send_program_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockSendProgramAlreadyLiveTooltip")));
		else if (!snap.studio_mode_active)
			send_program_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockSendProgramNoStudioTooltip")));
		else
			send_program_btn_->setToolTip(QString::fromUtf8(obs_module_text("DockBtnSendProgramTooltip")));
	}

	const bool is_manual_still =
		(snap.media.item_type == sm_item_type_t::SM_ITEM_IMAGE && snap.media.duration_ms <= 0);

	int64_t active_rem_ms = 0;
	if (!is_manual_still) {
		const sm_trim_eval_t trim =
			sm_video_evaluate_trim(snap.media.position_ms, snap.media.duration_ms, snap.media.trim_in_ms,
					       snap.media.trim_out_ms, snap.media.looping);
		active_rem_ms = std::max<int64_t>(0, trim.effective_remaining_ms);
		if (snap.media.item_type == sm_item_type_t::SM_ITEM_VIDEO && snap.media.speed_percent > 0 &&
		    snap.media.speed_percent != 100) {
			active_rem_ms = (active_rem_ms * 100) / sm_clamp_speed_percent(snap.media.speed_percent);
		}
	}

	const bool has_block_rem =
		(cached_in_active_block_ && !snap.active_block_id.empty() && !snap.active_item_id.empty() &&
		 !is_manual_still && (is_playing || is_paused));
	const int64_t block_rem_ms = has_block_rem ? (active_rem_ms + cached_block_following_ms_) : 0;

	if (next_up_row_widget_ && next_up_label_) {
		const bool show_next =
			(appear.show_next_indicator && !snap.resolved_next_item_id.empty() &&
			 (player_active || !snap.queued_next_item_id.empty()));
		next_up_row_widget_->setVisible(show_next || (player_active && has_block_rem));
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
			block_rem_label_->setVisible(player_active && has_block_rem);
			if (player_active && has_block_rem) {
				block_rem_label_->setText(QString::fromUtf8(obs_module_text("DockBlockRemainingFormat"))
								  .arg(format_ms(block_rem_ms)));
			}
		}
		if (next_clear_btn_)
			next_clear_btn_->setVisible(show_next && !snap.queued_next_item_id.empty());
	}

	const QString tally_accent = resolve_tally_accent_from_flags(snap.in_program, snap.in_preview, snap.media.state);
	const int tally_key =
		(snap.in_program ? 100 : (snap.in_preview ? 50 : 0)) + static_cast<int>(snap.media.state);
	if (tally_key != last_tally_key_) {
		last_tally_key_ = tally_key;

		QString card_top_border = sm_qs(th.border);
		QString card_bg = sm_qs(th.surface_card);
		if (is_error) {
			card_top_border = sm_qs(th.danger);
			card_bg = sm_qs(th.danger_bg);
		} else if (snap.in_program) {
			card_top_border = sm_qs(th.pgm);
			card_bg = sm_qs(th.pgm_bg);
		} else if (snap.in_preview) {
			card_top_border = is_playing ? sm_qs(th.amber) : sm_qs(th.prv);
			card_bg = is_playing ? sm_qs(th.amber_bg) : sm_qs(th.prv_bg);
		}
		player_card_->setStyleSheet(
			QString("QFrame { border: 1px solid %1; border-top: 3px solid %2; "
				"border-radius: 6px; background-color: %3; }")
				.arg(sm_qs(th.border), card_top_border, card_bg));

		if (progress_slider_)
			progress_slider_->setStyleSheet(make_slim_slider_style(tally_accent, th));

		if (play_pause_btn_) {
			play_pause_btn_->setIcon(
				make_dock_icon(is_playing ? sm_dock_icon_t::Pause : sm_dock_icon_t::Play,
					       QColor(sm_qs(th.icon_primary)), 14));
		}
	}

	cached_duration_ms_ = snap.media.duration_ms;
	if (is_manual_still) {
		last_elapsed_total_text_ =
			QString("%1 / %2").arg(format_ms(snap.media.position_ms), QString::fromUtf8("∞"));
	} else {
		last_elapsed_total_text_ =
			QString("%1 / %2").arg(format_ms(snap.media.position_ms), format_ms(snap.media.duration_ms));
	}
	time_label_->setText(last_elapsed_total_text_);
	update_time_label_visibility();

	if (countdown_label_) {
		countdown_label_->setVisible(player_active && appear.show_countdown);
		if (player_active) {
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
					static_cast<int64_t>(sm_clamp_countdown_sec(gcfg.countdown_critical_sec)) * 1000;

				if (is_playing && snap.media.duration_ms > 0 && crit_ms > 0 && rem_ms <= crit_ms)
					tier = 2;
				else if (is_playing && snap.media.duration_ms > 0 && warn_ms > 0 && rem_ms <= warn_ms)
					tier = 1;
			}

			if (tier != last_countdown_tier_) {
				last_countdown_tier_ = tier;
				apply_countdown_style(tier);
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

	const bool active_is_playing = (is_playing || is_opening);
	for (const QPointer<sm_rundown_entry_widget_t> &entry : row_widgets_) {
		if (!entry || entry->is_header())
			continue;
		auto *row = static_cast<sm_playlist_row_widget_t *>(entry.data());
		const bool is_active = (!snap.active_item_id.empty() && row->item_id() == snap.active_item_id);
		const bool is_next =
			(!snap.resolved_next_item_id.empty() && row->item_id() == snap.resolved_next_item_id);
		const sm_row_tally_state_t row_tally = sm_compute_row_tally_state(
			is_active, active_is_playing, is_paused, snap.in_program);
		row->set_live_state(row_tally, is_active && active_is_playing, is_next, slider_pos, tally_accent);
	}

	if (overlay_vis_btn_) {
		overlay_vis_btn_->setChecked(snap.overlay_is_lit);
	}

	if (vu_meter_) {
		const bool show_vu = player_active && appear.show_vu_meter;
		vu_meter_->setVisible(show_vu);
		if (show_vu) {
			const int vu_pct =
				std::clamp(static_cast<int>(std::lround(snap.audio_peak_level * 100.0f)), 0, 100);
			if (vu_pct >= displayed_vu_)
				displayed_vu_ = vu_pct;
			else
				displayed_vu_ = std::max(vu_pct, displayed_vu_ - 12);
			vu_meter_->setValue(displayed_vu_);
		} else {
			displayed_vu_ = 0;
			vu_meter_->setValue(0);
		}
	}
}

void sm_drop_dock_widget_t::poll_playback_ui()
{
	if (shutting_down_)
		return;
	if (++watch_bg_poll_counter_ >= 20) {
		watch_bg_poll_counter_ = 0;
		sync_all_background_watch_folders();
	}
	if (!isVisible())
		return;
	const sm_playback_poll_t poll = sm_target_get_playback_poll(current_target());
	const uint64_t probe_rev = sm_media_probe_cache_t::instance().revision();
	const bool needs_rebuild =
		deferred_refresh_pending_ || poll.playlist_revision != last_playlist_revision_ ||
		poll.active_item_id != last_active_item_id_ ||
		poll.queued_next_item_id != last_queued_next_item_id_ ||
		poll.resolved_next_item_id != last_resolved_next_item_id_ ||
		poll.has_configured_overlay != last_has_configured_overlay_ || poll.source_uuid != last_source_uuid_ ||
		poll.scene_name != last_scene_name_ || poll.playlist_size != cached_playlist_size_ ||
		probe_rev != last_probe_revision_;
	if (needs_rebuild) {
		if (modal_depth_ > 0 || QApplication::mouseButtons() != Qt::NoButton) {
			deferred_refresh_pending_ = true;
		} else {
			refresh_scene_playlist();
			return;
		}
	}
	update_player_from_poll(poll);
	if (++tab_tally_poll_counter_ >= 5) {
		tab_tally_poll_counter_ = 0;
		refresh_tab_tallies();
	}
	if (++stream_status_poll_counter_ >= 10) {
		stream_status_poll_counter_ = 0;
		update_stop_stream_end_btn_visual();
	}
}

void sm_drop_dock_widget_t::update_stop_stream_end_btn_visual()
{
	if (!stop_stream_end_btn_)
		return;
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const bool armed = last_stop_stream_on_playlist_end_;
	const bool loop_conflict = armed && last_playlist_loop_;

	QColor fg_col(sm_qs(th.icon_primary));
	if (loop_conflict)
		fg_col = QColor(sm_qs(th.amber_text));
	else if (armed)
		fg_col = QColor(sm_qs(th.pgm));
	stop_stream_end_btn_->setIcon(make_dock_icon(sm_dock_icon_t::StopStream, fg_col, 14));

	const QString checked_bg = loop_conflict ? sm_qs(th.amber_bg) : sm_qs(th.pgm_bg);
	const QString checked_brd = loop_conflict ? sm_qs(th.amber_border) : sm_qs(th.pgm_border);
	const QString checked_fg = loop_conflict ? sm_qs(th.amber_text) : sm_qs(th.pgm);
	stop_stream_end_btn_->setStyleSheet(
		QString("QPushButton { padding: 0px; margin: 0px; min-width: 0px; min-height: 0px; "
			"border-radius: 4px; border: 1px solid %1; background-color: %2; color: %3; }"
			"QPushButton:hover { background-color: %4; }"
			"QPushButton:checked { background-color: %5; border-color: %6; color: %7; }")
			.arg(sm_qs(th.border), sm_qs(th.surface_pill), sm_qs(th.text_secondary),
			     sm_qs(th.surface_pill_hover), checked_bg, checked_brd, checked_fg));

	const sm_stop_stream_target_t resolved = sm_stream_resolve_target_policy(
		last_playlist_stop_target_, sm_global_config_get().stop_stream_default_target);
	QString target_str;
	switch (resolved.scope) {
	case sm_stop_stream_scope_t::SM_STOP_STREAM_OBS_MAIN_ONLY:
		target_str = QString::fromUtf8(obs_module_text("StopStreamScopeObsMainOnly"));
		break;
	case sm_stop_stream_scope_t::SM_STOP_STREAM_MULTISTREAM_ONLY:
		target_str = QString::fromUtf8(obs_module_text("StopStreamScopeMultistreamOnly"));
		break;
	case sm_stop_stream_scope_t::SM_STOP_STREAM_SPECIFIC_TARGETS: {
		QStringList tnames;
		for (const auto &t : resolved.targets)
			tnames.append(t == SM_STREAM_TARGET_OBS_MAIN
					      ? QString::fromUtf8(obs_module_text("StopStreamObsMainName"))
					      : QString::fromUtf8(t.c_str()));
		target_str = tnames.isEmpty() ? QString::fromUtf8(obs_module_text("StopStreamScopeSpecific"))
					      : tnames.join(", ");
		break;
	}
	case sm_stop_stream_scope_t::SM_STOP_STREAM_ALL_ACTIVE:
	case sm_stop_stream_scope_t::SM_STOP_STREAM_INHERIT_GLOBAL:
	default:
		target_str = QString::fromUtf8(obs_module_text("StopStreamScopeAllActive"));
		break;
	}

	QStringList active_list;
	for (const auto &o : sm_automation_list_stream_outputs(false)) {
		if (!o.is_active && !o.is_reconnecting)
			continue;
		const QString dn = QString::fromUtf8(o.display_name.c_str());
		if (o.is_obs_main)
			active_list.append(dn);
		else
			active_list.append(QString("%1 (%2)").arg(
				dn, QString::fromUtf8(o.provider == "aitum-multistream"
							      ? obs_module_text("StopStreamProviderAitum")
							      : obs_module_text("StopStreamProviderMulti"))));
	}
	const QString active_str = active_list.isEmpty()
					   ? QString::fromUtf8(obs_module_text("DockStopStreamArmedOff"))
					   : active_list.join(", ");
	QString tip = QString::fromUtf8(obs_module_text("DockStopPlaylistEndTooltipFmt"))
			      .arg(QString::fromUtf8(
					   obs_module_text(armed ? "DockStopStreamArmedOn" : "DockStopStreamArmedOff")),
				   target_str, active_str);
	if (loop_conflict)
		tip += QString::fromUtf8(obs_module_text("DockStopPlaylistEndLoopNote"));
	stop_stream_end_btn_->setToolTip(tip);
}

bool sm_drop_dock_widget_t::is_on_pinned_tab() const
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

void sm_drop_dock_widget_t::update_tab_scroll_buttons()
{
	if (!tab_scroll_ || !tab_scroll_left_btn_ || !tab_scroll_right_btn_)
		return;
	QScrollBar *hsb = tab_scroll_->horizontalScrollBar();
	const int max_val = hsb ? hsb->maximum() : 0;
	const bool has_overflow = (max_val > 2);
	tab_scroll_left_btn_->setVisible(has_overflow);
	tab_scroll_right_btn_->setVisible(has_overflow);
	if (has_overflow && hsb) {
		tab_scroll_left_btn_->setEnabled(hsb->value() > 0);
		tab_scroll_right_btn_->setEnabled(hsb->value() < max_val);
	}
}

void sm_drop_dock_widget_t::sync_tab_bar_and_mode_visibility()
{
	const sm_global_config_t cfg = sm_global_config_get();
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const bool is_tabs = (cfg.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_TABS);
	const bool is_auto = (cfg.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_AUTO);
	const bool show_tab_bar = (is_tabs || is_auto);

	auto update_mode_btn_style = [&](QPushButton *btn, bool highlighted) {
		if (!btn)
			return;
		btn->setStyleSheet(
			highlighted
				? QString("QPushButton { padding: 0px; min-width: 0px; min-height: 0px; border-radius: 4px; "
					  "border: 1px solid %1; background-color: %2; }")
					  .arg(sm_qs(th.accent), sm_qs(th.accent_bg))
				: QString("QPushButton { padding: 0px; min-width: 0px; min-height: 0px; }"));
	};
	update_mode_btn_style(tab_mode_btn_, is_tabs);
	update_mode_btn_style(scene_mode_btn_, cfg.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_FIXED);

	if (tab_bar_widget_)
		tab_bar_widget_->setVisible(show_tab_bar);

	if (!show_tab_bar) {
		active_tab_block_id_.clear();
		if (scene_row_widget_)
			scene_row_widget_->setVisible(true);
		if (scene_mode_btn_)
			scene_mode_btn_->setVisible(true);
		if (scene_settings_btn_)
			scene_settings_btn_->setVisible(true);
		return;
	}

	if (is_auto) {
		active_tab_id_.clear();
		active_tab_block_id_.clear();
	} else {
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
	}

	const bool on_pinned = (is_tabs && !active_tab_id_.empty());
	if (scene_row_widget_)
		scene_row_widget_->setVisible(!on_pinned);
	// Deduplicate header controls when tab_bar_widget_ is shown (Auto & Tabs modes)
	if (src_cfg_btn_)
		src_cfg_btn_->setVisible(false);
	if (scene_mode_btn_)
		scene_mode_btn_->setVisible(false);
	if (scene_settings_btn_)
		scene_settings_btn_->setVisible(false);

	if (add_tab_btn_) {
		const bool show_pill = cfg.dock_tabs.empty();
		if (show_pill) {
			add_tab_btn_->setMinimumSize(0, 32);
			add_tab_btn_->setMaximumSize(16777215, 32);
			add_tab_btn_->setText(QString::fromUtf8(obs_module_text("DockTabAddPillLabel")));
		} else {
			add_tab_btn_->setFixedSize(32, 32);
			add_tab_btn_->setText("+");
		}
		add_tab_btn_->setStyleSheet(
			QString("QPushButton { padding: 0px %1px; margin: 0px; min-width: 0px; min-height: 0px; "
				"font-size: %2px; font-weight: 700; border-radius: 5px; "
				"border: 1px solid %3; background-color: %4; color: %5; }"
				"QPushButton:hover { background-color: %6; border-color: %7; }")
				.arg(show_pill ? 10 : 0)
				.arg(show_pill ? 12 : 16)
				.arg(sm_qs(th.border), sm_qs(th.surface_pill), sm_qs(th.text_primary),
				     sm_qs(th.accent_bg), sm_qs(th.accent)));
		if (show_pill)
			fit_text_button_width(add_tab_btn_, 12, true, 10, 6);
	}

	std::string tab_key = std::to_string(static_cast<int>(cfg.dock_mode)) + "|" + active_tab_id_ + "|" +
			      (cfg.dock_tabs_include_auto ? "A1" : "A0");
	for (const auto &t : cfg.dock_tabs) {
		tab_key += ";" + t.id + ":" + t.title + ":" + t.source_uuid + ":" + t.block_id + ":" +
			   std::to_string(static_cast<int>(t.color_tag));
	}
	if (tab_key == last_tab_bar_key_) {
		refresh_tab_tallies();
		return;
	}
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

	auto make_auto_tab_style = [&](bool active) {
		if (active) {
			return QString("QPushButton { background-color: %1; border: 1px solid %2; "
				       "border-radius: 5px; color: %3; font-size: 12px; font-weight: 700; "
				       "padding: 0px 12px; margin: 0px; min-width: 0px; min-height: 0px; }")
				.arg(sm_qs(th.accent_bg), sm_qs(th.accent), sm_qs(th.text_primary));
		}
		return QString("QPushButton { background-color: %1; border: 1px solid %2; border-radius: 5px; "
			       "color: %3; font-size: 12px; font-weight: 600; padding: 0px 12px; margin: 0px; min-width: 0px; min-height: 0px; }"
			       "QPushButton:hover { background-color: %4; border-color: %5; }")
			.arg(sm_qs(th.surface_pill), sm_qs(th.border_subtle), sm_qs(th.text_secondary),
			     sm_qs(th.surface_pill_hover), sm_qs(th.border_hover));
	};

	const bool show_auto_tab = (is_auto || cfg.dock_tabs_include_auto || cfg.dock_tabs.empty());
	const bool auto_is_active = (is_auto || active_tab_id_.empty());
	if (show_auto_tab) {
		auto *auto_btn =
			new QPushButton(QString::fromUtf8(obs_module_text("DockTabAutoLabel")), tab_strip_container_);
		auto_btn->setFixedHeight(32);
		auto_btn->setFocusPolicy(Qt::NoFocus);
		auto_btn->setCursor(Qt::PointingHandCursor);
		auto_btn->setStyleSheet(make_auto_tab_style(auto_is_active));
		fit_text_button_width(auto_btn, 12, auto_is_active, 12, 8);
		QObject::connect(auto_btn, &QPushButton::clicked, [this]() { select_dock_tab(""); });
		tab_strip_layout_->addWidget(auto_btn);
		auto_tab_btn_ = auto_btn;
	}

	QPointer<QWidget> active_tab_widget = auto_is_active ? QPointer<QWidget>(auto_tab_btn_) : QPointer<QWidget>();
	for (const auto &t : cfg.dock_tabs) {
		const bool chip_active = (is_tabs && t.id == active_tab_id_);
		const QString tip = QString("%1 — %2").arg(QString::fromUtf8(t.title.c_str()),
							   QString::fromUtf8(t.scene_name.c_str()));
		auto *chip = new sm_dock_tab_chip_t(t.id, QString::fromUtf8(t.title.c_str()), chip_active, tip, th,
						    tab_strip_container_);
		chip->set_effective_color(t.color_tag);
		chip->set_callbacks(
			[this, tid = t.id]() { select_dock_tab(tid); },
			[this, tid = t.id]() { rename_pinned_tab(tid); },
			[this, tid = t.id]() { close_pinned_tab(tid); },
			[this, tid = t.id](const QPoint &gpos) { open_tab_context_menu(tid, gpos); },
			[this](const std::string &dragged, const std::string &target, bool after) {
				reorder_pinned_tab(dragged, target, after);
			});
		tab_strip_layout_->addWidget(chip);
		tab_buttons_.emplace_back(t.id, chip);
		if (chip_active)
			active_tab_widget = chip;
	}
	tab_strip_layout_->addStretch(1);
	refresh_tab_tallies();
	QTimer::singleShot(0, this, [this, scroll_ptr = QPointer<sm_tab_scroll_area_t>(tab_scroll_), active_tab_widget]() {
		update_tab_scroll_buttons();
		if (scroll_ptr && active_tab_widget)
			scroll_ptr->ensureWidgetVisible(active_tab_widget, 20, 0);
	});
}

void sm_drop_dock_widget_t::refresh_tab_tallies()
{
	if (tab_buttons_.empty())
		return;
	const sm_global_config_t cfg = sm_global_config_get();
	if (cfg.dock_mode == sm_dock_mode_t::SM_DOCK_MODE_FIXED)
		return;
	const sm_theme_tokens_t th = sm_theme_from_widget(this);

	// Cache source snapshots briefly within this refresh pass to avoid redundant lookups
	struct src_cache_entry_t {
		sm_source_tally_info_t tally;
		sm_scene_dock_snapshot_t snap;
		bool snap_loaded = false;
	};
	std::unordered_map<std::string, src_cache_entry_t> cache;

	for (const auto &entry : tab_buttons_) {
		if (!entry.second)
			continue;
		const sm_dock_tab_t *tab_def = nullptr;
		for (const auto &t : cfg.dock_tabs) {
			if (t.id == entry.first) {
				tab_def = &t;
				break;
			}
		}
		if (!tab_def)
			continue;

		auto &ce = cache[tab_def->source_uuid];
		if (!ce.snap_loaded) {
			ce.tally = sm_query_source_tally(tab_def->source_uuid);
			if (ce.tally.exists && !tab_def->source_uuid.empty())
				ce.snap = sm_target_get_snapshot(sm_dock_target_t{tab_def->scene_name, tab_def->source_uuid});
			ce.snap_loaded = true;
		}

		QColor dot(sm_qs(th.text_dim));
		if (!ce.tally.exists) {
			dot = QColor(sm_qs(th.text_muted));
		} else if (ce.tally.in_program && ce.tally.is_playing) {
			dot = QColor(sm_qs(th.pgm));
		} else if (ce.tally.in_program) {
			dot = QColor(sm_qs(th.danger));
		} else if (ce.tally.is_playing) {
			dot = QColor(sm_qs(th.amber));
		} else if (ce.tally.in_preview) {
			dot = QColor(sm_qs(th.prv));
		}
		entry.second->set_tally_color(dot);

		int count = -1;
		sm_item_color_t eff_color = tab_def->color_tag;
		if (ce.tally.exists && ce.snap.has_source) {
			if (!tab_def->block_id.empty()) {
				const int bidx = sm_playlist_find_block_index_by_id(ce.snap.playlist, tab_def->block_id);
				if (bidx >= 0) {
					if (eff_color == sm_item_color_t::SM_COLOR_NONE)
						eff_color = ce.snap.playlist[static_cast<size_t>(bidx)].color_tag;
					const sm_block_range_t br = sm_playlist_find_block_range(ce.snap.playlist, bidx);
					int cnt = 0;
					for (int i = br.start_index; i < br.end_index; ++i) {
						if (ce.snap.playlist[static_cast<size_t>(i)].item_type !=
						    sm_item_type_t::SM_ITEM_HEADER) {
							++cnt;
						}
					}
					count = cnt;
				}
			} else {
				int cnt = 0;
				for (const auto &it : ce.snap.playlist) {
					if (it.item_type != sm_item_type_t::SM_ITEM_HEADER)
						++cnt;
				}
				count = cnt;
			}
		}
		entry.second->set_item_count(count);
		entry.second->set_effective_color(eff_color);
	}
}

void sm_drop_dock_widget_t::select_dock_tab(const std::string &tab_id)
{
	active_tab_id_ = tab_id;
	selected_item_id_.clear();
	selected_item_ids_.clear();
	collapse_expanded_item();
	sm_global_config_t cfg = sm_global_config_get();
	if (!tab_id.empty())
		cfg.dock_mode = sm_dock_mode_t::SM_DOCK_MODE_TABS;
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

void sm_drop_dock_widget_t::pin_tab_for_target(const std::string &label, const std::string &scene_name,
						const std::string &source_uuid, const std::string &block_id,
						bool switch_to_tabs_mode, sm_item_color_t color_tag)
{
	sm_global_config_t cfg = sm_global_config_get();
	if (switch_to_tabs_mode)
		cfg.dock_mode = sm_dock_mode_t::SM_DOCK_MODE_TABS;
	for (auto &t : cfg.dock_tabs) {
		if (t.source_uuid == source_uuid && t.block_id == block_id) {
			if (color_tag != sm_item_color_t::SM_COLOR_NONE)
				t.color_tag = color_tag;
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
	tab.color_tag = color_tag;
	cfg.dock_tabs.push_back(tab);
	cfg.dock_active_tab_id = tab.id;
	sm_global_config_set(cfg);
	sm_global_config_save_default();
	select_dock_tab(tab.id);
}

void sm_drop_dock_widget_t::prompt_and_create_playlist_tab()
{
	sm_modal_guard_t guard(this);
	const sm_theme_tokens_t th = sm_theme_from_widget(this);

	QDialog dlg(this);
	dlg.setWindowTitle(QString::fromUtf8(obs_module_text("DockTabNewPlaylistTitle")));
	dlg.setMinimumWidth(360);

	auto *root = new QVBoxLayout(&dlg);
	root->setContentsMargins(12, 12, 12, 12);
	root->setSpacing(10);

	auto *form = new QFormLayout();
	form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
	form->setSpacing(8);

	auto *name_edit = new QLineEdit(&dlg);
	name_edit->setMaxLength(64);
	name_edit->setPlaceholderText(QString::fromUtf8(obs_module_text("DockTabNewPlaylistNamePlaceholder")));
	form->addRow(QString::fromUtf8(obs_module_text("DockTabNewPlaylistNameLabel")), name_edit);

	auto *color_group = new QButtonGroup(&dlg);
	color_group->setExclusive(true);
	QHBoxLayout *color_row = create_color_pills_row(&dlg, color_group, sm_item_color_t::SM_COLOR_BLUE, th, 24);
	form->addRow(QString::fromUtf8(obs_module_text("DockTabNewPlaylistColorLabel")), color_row);

	auto *seq_check = new QCheckBox(QString::fromUtf8(obs_module_text("DockTabNewPlaylistSeqCheck")), &dlg);
	seq_check->setChecked(true);
	form->addRow(QString(), seq_check);
	root->addLayout(form);

	auto *btns = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	btns->button(QDialogButtonBox::Ok)->setText(QString::fromUtf8(obs_module_text("ItemSaveBtn")));
	btns->button(QDialogButtonBox::Ok)->setStyleSheet(make_dialog_primary_btn_style(th));
	btns->button(QDialogButtonBox::Cancel)->setText(QString::fromUtf8(obs_module_text("ItemCancelBtn")));
	QObject::connect(btns, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	QObject::connect(btns, &QDialogButtonBox::accepted, [&]() {
		if (name_edit->text().trimmed().isEmpty()) {
			show_silent_notice(&dlg, dlg.windowTitle(),
					   QString::fromUtf8(obs_module_text("DockTabNewPlaylistErrorEmpty")));
			name_edit->setFocus();
			return;
		}
		dlg.accept();
	});
	root->addWidget(btns);

	name_edit->setFocus();
	if (dlg.exec() != QDialog::Accepted)
		return;

	const std::string tab_title = name_edit->text().trimmed().toUtf8().constData();
	const sm_item_color_t chosen_color = sm_item_color_from_int(color_group->checkedId());
	const bool seq_enabled = seq_check->isChecked();

	sm_dock_target_t tgt = current_target();
	sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(tgt);
	if (!snap.has_source) {
		const std::string sc = !last_scene_name_.empty() ? last_scene_name_ : sm_get_active_scene_name();
		if (sc.empty())
			return;
		const std::string new_uuid =
			sm_create_named_source_in_scene(sc, "StreamMedia", sm_source_role_t::SM_ROLE_SEQUENCES);
		if (new_uuid.empty())
			return;
		tgt = sm_dock_target_t{sc, new_uuid};
		snap = sm_target_get_snapshot(tgt);
	}

	std::unordered_set<std::string> before_header_ids;
	for (const auto &it : snap.playlist) {
		if (it.item_type == sm_item_type_t::SM_ITEM_HEADER)
			before_header_ids.insert(it.id);
	}

	if (!sm_target_insert_header_item(tgt, tab_title, chosen_color, -1))
		return;

	const sm_scene_dock_snapshot_t after = sm_target_get_snapshot(tgt);
	std::string new_block_id;
	for (auto it = after.playlist.rbegin(); it != after.playlist.rend(); ++it) {
		if (it->item_type == sm_item_type_t::SM_ITEM_HEADER && !before_header_ids.count(it->id)) {
			new_block_id = it->id;
			if (it->block_sequential != seq_enabled) {
				sm_playlist_item_t updated_hdr = *it;
				updated_hdr.block_sequential = seq_enabled;
				sm_target_upsert_item(tgt, updated_hdr, false);
			}
			break;
		}
	}

	pin_tab_for_target(tab_title, after.scene_name.empty() ? tgt.scene_name : after.scene_name,
			   after.source_uuid.empty() ? tgt.source_uuid : after.source_uuid, new_block_id, true,
			   chosen_color);
}

void sm_drop_dock_widget_t::pin_all_existing_sources_as_tabs()
{
	sm_global_config_t cfg = sm_global_config_get();
	cfg.dock_mode = sm_dock_mode_t::SM_DOCK_MODE_TABS;
	std::string last_id = cfg.dock_active_tab_id;
	for (const std::string &sc : sm_list_scenes_with_stream_media()) {
		for (const auto &src : sm_scene_list_stream_media_sources(sc)) {
			const auto it = std::find_if(cfg.dock_tabs.begin(), cfg.dock_tabs.end(),
						     [&](const sm_dock_tab_t &t) {
							     return t.source_uuid == src.source_uuid &&
								    t.block_id.empty();
						     });
			if (it != cfg.dock_tabs.end())
				continue;
			sm_dock_tab_t tab;
			tab.id = sm_generate_uuid();
			tab.title = src.source_name.empty() ? sc : src.source_name;
			tab.scene_name = sc;
			tab.source_uuid = src.source_uuid;
			last_id = tab.id;
			cfg.dock_tabs.push_back(std::move(tab));
		}
	}
	if (!last_id.empty())
		cfg.dock_active_tab_id = last_id;
	sm_global_config_set(cfg);
	sm_global_config_save_default();
	last_tab_bar_key_.clear();
	select_dock_tab(last_id);
}

void sm_drop_dock_widget_t::open_add_tab_menu(QPushButton *anchor)
{
	if (!anchor)
		return;
	sm_modal_guard_t guard(this);
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
	const sm_global_config_t cfg = sm_global_config_get();
	const sm_scene_dock_snapshot_t cur_snap = sm_target_get_snapshot(current_target());

	auto is_target_pinned = [&](const std::string &src_uuid, const std::string &block_id) {
		for (const auto &t : cfg.dock_tabs) {
			if (t.source_uuid == src_uuid && t.block_id == block_id)
				return true;
		}
		return false;
	};

	QMenu menu(this);

	QAction *new_pl_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Plus, QColor(sm_qs(th.accent)), 14),
					     QString::fromUtf8(obs_module_text("DockTabMenuNewPlaylistTab")));
	QObject::connect(new_pl_act, &QAction::triggered, [this]() { prompt_and_create_playlist_tab(); });

	if (cur_snap.has_source && !is_target_pinned(cur_snap.source_uuid, "")) {
		QAction *pin_cur_act = menu.addAction(
			make_dock_icon(sm_dock_icon_t::Pin, QColor(sm_qs(th.accent)), 14),
			QString::fromUtf8(obs_module_text("DockModeQuickPinCurrent"))
				.arg(QString::fromUtf8(cur_snap.source_name.c_str())));
		QObject::connect(pin_cur_act, &QAction::triggered, [this, cur_snap]() {
			pin_tab_for_target(cur_snap.source_name, cur_snap.scene_name, cur_snap.source_uuid, "", true);
		});
	}

	const std::vector<std::string> sm_scenes = sm_list_scenes_with_stream_media();
	if (!sm_scenes.empty())
		menu.addSeparator();

	int unpinned_sources = 0;
	const QString pinned_sfx = QString::fromUtf8(obs_module_text("DockTabAlreadyPinnedSuffix"));
	for (const std::string &sc : sm_scenes) {
		const auto sources = sm_scene_list_stream_media_sources(sc);
		for (const auto &src : sources) {
			const bool src_pinned = is_target_pinned(src.source_uuid, "");
			if (!src_pinned)
				++unpinned_sources;
			const QString src_label =
				QString("%1 — %2%3")
					.arg(QString::fromUtf8(src.source_name.c_str()), QString::fromUtf8(sc.c_str()),
					     src_pinned ? pinned_sfx : QString());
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
					QString::fromUtf8(obs_module_text("DockTabMenuPinSource")) +
					(src_pinned ? pinned_sfx : QString()));
				QObject::connect(full_act, &QAction::triggered,
						 [this, lbl = src.source_name, sc, uuid = src.source_uuid]() {
							 pin_tab_for_target(lbl, sc, uuid, "", true);
						 });
				sub->addSeparator();
				for (const auto &b : blocks) {
					const bool blk_pinned = is_target_pinned(src.source_uuid, b.id);
					QAction *ba = sub->addAction(
						QString("[%1]%2").arg(QString::fromUtf8(b.title.c_str()),
								      blk_pinned ? pinned_sfx : QString()));
					QObject::connect(ba, &QAction::triggered,
							 [this, lbl = b.title, sc, uuid = src.source_uuid, bid = b.id]() {
								 pin_tab_for_target(lbl, sc, uuid, bid, true);
							 });
				}
			}
		}
	}

	if (unpinned_sources >= 2) {
		QAction *pin_all_act = menu.addAction(QString::fromUtf8(obs_module_text("DockTabMenuPinAllSources")));
		QObject::connect(pin_all_act, &QAction::triggered, [this]() { pin_all_existing_sources_as_tabs(); });
	}

	menu.addSeparator();

	QAction *create_act = menu.addAction(QString::fromUtf8(obs_module_text("DockTabMenuCreateSource")));
	QObject::connect(create_act, &QAction::triggered, [this]() { open_create_source_dialog(); });

	menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
}

void sm_drop_dock_widget_t::rename_pinned_tab(const std::string &tab_id)
{
	sm_modal_guard_t guard(this);
	const sm_global_config_t cfg = sm_global_config_get();
	std::string cur_lbl;
	bool found = false;
	for (const auto &t : cfg.dock_tabs) {
		if (t.id == tab_id) {
			cur_lbl = t.title;
			found = true;
			break;
		}
	}
	if (!found)
		return;
	bool ok = false;
	const QString next = QInputDialog::getText(this, QString::fromUtf8(obs_module_text("DockTabRenameTitle")),
						   QString::fromUtf8(obs_module_text("DockTabRenamePrompt")),
						   QLineEdit::Normal, QString::fromUtf8(cur_lbl.c_str()), &ok);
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
		sync_tab_bar_and_mode_visibility();
	}
}

void sm_drop_dock_widget_t::set_pinned_tab_color(const std::string &tab_id, sm_item_color_t color)
{
	sm_global_config_t updated = sm_global_config_get();
	bool changed = false;
	for (auto &t : updated.dock_tabs) {
		if (t.id == tab_id) {
			t.color_tag = color;
			changed = true;
			break;
		}
	}
	if (!changed)
		return;
	sm_global_config_set(updated);
	sm_global_config_save_default();
	last_tab_bar_key_.clear();
	sync_tab_bar_and_mode_visibility();
}

void sm_drop_dock_widget_t::reorder_pinned_tab(const std::string &dragged_id, const std::string &target_id,
						 bool insert_after)
{
	sm_global_config_t updated = sm_global_config_get();
	if (!sm_dock_tabs_reorder(&updated.dock_tabs, dragged_id, target_id, insert_after))
		return;
	sm_global_config_set(updated);
	sm_global_config_save_default();
	last_tab_bar_key_.clear();
	sync_tab_bar_and_mode_visibility();
}

void sm_drop_dock_widget_t::open_tab_context_menu(const std::string &tab_id, const QPoint &global_pos)
{
	sm_modal_guard_t guard(this);
	const sm_theme_tokens_t th = sm_theme_from_widget(this);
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
	QObject::connect(ren_act, &QAction::triggered, [this, tab_id]() { rename_pinned_tab(tab_id); });

	QMenu *color_menu = menu.addMenu(QString::fromUtf8(obs_module_text("DockTabMenuColor")));
	auto add_col = [&](const char *lbl_key, sm_item_color_t col) {
		QAction *ca = color_menu->addAction(make_color_swatch_icon(col, th.is_dark, 14),
						    QString::fromUtf8(obs_module_text(lbl_key)));
		ca->setCheckable(true);
		ca->setChecked(tab.color_tag == col);
		QObject::connect(ca, &QAction::triggered, [this, tab_id, col]() { set_pinned_tab_color(tab_id, col); });
	};
	add_col("DockTabMenuColorInherit", sm_item_color_t::SM_COLOR_NONE);
	add_col("ItemColorBlue", sm_item_color_t::SM_COLOR_BLUE);
	add_col("ItemColorPurple", sm_item_color_t::SM_COLOR_PURPLE);
	add_col("ItemColorRed", sm_item_color_t::SM_COLOR_RED);
	add_col("ItemColorGreen", sm_item_color_t::SM_COLOR_GREEN);
	add_col("ItemColorAmber", sm_item_color_t::SM_COLOR_AMBER);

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

	QAction *close_act = menu.addAction(make_dock_icon(sm_dock_icon_t::Close, QColor(sm_qs(th.danger_text)), 14),
					    QString::fromUtf8(obs_module_text("DockTabMenuClose")));
	QObject::connect(close_act, &QAction::triggered, [this, tab_id]() { close_pinned_tab(tab_id); });

	menu.exec(global_pos);
}

void sm_drop_dock_widget_t::close_pinned_tab(const std::string &tab_id)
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

void sm_drop_dock_widget_t::reconnect_pinned_tab(const std::string &tab_id)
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
			opts.push_back({QString("%1 (%2)").arg(QString::fromUtf8(s.source_name.c_str()),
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

void sm_drop_dock_widget_t::open_create_source_dialog()
{
	sm_modal_guard_t guard(this);
	const std::string cur_sc = !last_scene_name_.empty() ? last_scene_name_ : sm_get_active_scene_name();
	sm_create_source_dialog_t dlg(QString::fromUtf8(cur_sc.c_str()), true, this);
	if (dlg.exec() != QDialog::Accepted)
		return;
	const std::string new_uuid = sm_create_named_source_in_scene(dlg.scene_name(), dlg.source_name(), dlg.role());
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

void sm_drop_dock_widget_t::open_source_profile_dialog(int initial_tab)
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
	init.stop_stream_on_playlist_end = snap.stop_stream_on_playlist_end;
	init.playlist_stop_stream_target = snap.playlist_stop_stream_target;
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

void sm_drop_dock_widget_t::open_add_dropdown_menu(QPushButton *anchor)
{
	if (!anchor)
		return;
	sm_modal_guard_t guard(this);
	const sm_scene_dock_snapshot_t snap = sm_target_get_snapshot(current_target());
	QMenu menu(this);

	QAction *from_pc = menu.addAction(QString::fromUtf8(obs_module_text("DockAddMenuFromComputer")));
	QObject::connect(from_pc, &QAction::triggered, [this]() { prompt_and_add_videos(); });

	QMenu *reuse_menu = menu.addMenu(QString::fromUtf8(obs_module_text("DockAddMenuReuseMedia")));
	const auto unique_media = sm_playlist_collect_unique_media(snap.playlist);
	if (unique_media.empty()) {
		QAction *empty_act = reuse_menu->addAction(QString::fromUtf8(obs_module_text("DockAddMenuReuseEmpty")));
		empty_act->setEnabled(false);
	} else {
		for (const auto &u : unique_media) {
			const QString label = QString("%1  (×%2)")
						      .arg(QString::fromUtf8(u.title.c_str()))
						      .arg(u.occurrence_count);
			QAction *ua = reuse_menu->addAction(label);
			QObject::connect(ua, &QAction::triggered,
					 [this, fp = u.file_path]() { add_media_files_with_policy({fp}); });
		}
	}

	menu.addSeparator();

	QAction *new_blk = menu.addAction(QString::fromUtf8(obs_module_text("DockAddMenuNewBlock")));
	QObject::connect(new_blk, &QAction::triggered, [this]() { prompt_and_insert_header(-1); });

	QMenu *tpl_menu = menu.addMenu(QString::fromUtf8(obs_module_text("DockAddMenuFromTemplate")));
	const sm_global_config_t cfg = sm_global_config_get();
	if (cfg.block_templates.empty()) {
		QAction *no_tpl = tpl_menu->addAction(QString::fromUtf8(obs_module_text("DockAddMenuNoTemplates")));
		no_tpl->setEnabled(false);
	} else {
		for (const auto &tpl : cfg.block_templates) {
			QAction *ta = tpl_menu->addAction(QString::fromUtf8(tpl.name.c_str()));
			QObject::connect(ta, &QAction::triggered, [this, tpl]() {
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
			});
		}
	}

	QAction *mgr_tpl = menu.addAction(QString::fromUtf8(obs_module_text("DockAddMenuManageTemplates")));
	QObject::connect(mgr_tpl, &QAction::triggered, [this]() { open_block_templates_dialog(); });

	menu.exec(anchor->mapToGlobal(QPoint(0, anchor->height())));
}

void sm_drop_dock_widget_t::rename_occurrence_by_id(const std::string &id)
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

void sm_drop_dock_widget_t::save_block_as_template(const std::string &block_id)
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

	const sm_block_template_t tpl =
		sm_block_extract_template(snap.playlist, static_cast<size_t>(bidx), chosen.trimmed().toUtf8().constData());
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

void sm_drop_dock_widget_t::open_block_templates_dialog()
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

} // namespace sm

#endif // SM_HAS_OBS && SM_HAS_FRONTEND && SM_HAS_QT && !SM_STANDALONE_TESTS
