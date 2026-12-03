/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "overlay/overlay-template.h"

#include <string>
#include <vector>

#if defined(SM_HAS_OBS) && defined(SM_HAS_FRONTEND) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include <QWidget>

class QLabel;
class QPushButton;
class QScrollArea;
class QTimer;
class QVBoxLayout;

namespace sm {

// Dedicated standalone dialog to edit a StreamMedia Overlay source (template, GC entries, links, options, audio)
// completely independently of any media playlist item.
bool sm_open_overlay_source_editor_dialog(const std::string &overlay_uuid, QWidget *parent = nullptr);

// Prompt to create a new StreamMedia Overlay source in the active editable scene.
std::string sm_prompt_create_overlay_source_dialog(QWidget *parent = nullptr);

// Dedicated optional OBS Dock ("StreamMedia Overlays") for live operation & editing of standalone
// StreamMedia Overlay sources side-by-side with the main Rundown Dock.
class sm_overlay_dock_widget_t : public QWidget {
public:
	explicit sm_overlay_dock_widget_t(QWidget *parent = nullptr);
	~sm_overlay_dock_widget_t() override;

	void request_refresh();
	void refresh_theme();
	void shutdown_ui();

private:
	struct sm_live_timer_label_t {
		QLabel *label = nullptr;
		sm_timer_state_t state;
	};

	void rebuild_cards();
	void poll_tick();

	bool scope_scene_only_ = false;
	bool shutting_down_ = false;
	int modal_depth_ = 0;
	std::string last_render_sig_;
	std::vector<sm_live_timer_label_t> live_timers_;

	QPushButton *scope_scene_btn_ = nullptr;
	QPushButton *scope_all_btn_ = nullptr;
	QPushButton *new_overlay_btn_ = nullptr;
	QPushButton *templates_btn_ = nullptr;
	QPushButton *studio_btn_ = nullptr;
	QScrollArea *scroll_area_ = nullptr;
	QWidget *cards_host_ = nullptr;
	QVBoxLayout *cards_layout_ = nullptr;
	QLabel *empty_lbl_ = nullptr;
	QTimer *poll_timer_ = nullptr;
};

} // namespace sm

#endif
