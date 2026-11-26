/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "dragdrop/drop-handler.h"
#include "stream-media.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>

#if defined(SM_HAS_OBS) && !defined(SM_STANDALONE_TESTS)
#include <obs-frontend-api.h>
#include <obs-module.h>
#endif

#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include "overlay/overlay-source.h"
#include "ui/dialogs.h"
#include "ui/dock-widget.h"
#include "ui/overlay-dock-widget.h"

#include <QChildEvent>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QList>
#include <QMainWindow>
#include <QMessageBox>
#include <QMimeData>
#include <QObject>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QUrl>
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

} // namespace

struct sm_drop_handler_t::impl_t {
	QPointer<sm_preview_event_filter_t> filter;
	QPointer<sm_drop_dock_widget_t> dock;
	QPointer<sm_overlay_dock_widget_t> overlay_dock;
	bool dock_registered = false;
	bool overlay_dock_registered = false;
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

	if (!impl_->overlay_dock) {
		impl_->overlay_dock = new sm_overlay_dock_widget_t(main_win);
		if (obs_frontend_add_dock_by_id(SM_OVERLAY_DOCK_ID, SM_OVERLAY_DOCK_TITLE, impl_->overlay_dock)) {
			impl_->overlay_dock_registered = true;
		} else {
			blog(LOG_WARNING, "[StreamMedia] Could not register StreamMedia Overlays dock");
			delete impl_->overlay_dock;
			impl_->overlay_dock = nullptr;
		}
	} else {
		impl_->overlay_dock->request_refresh();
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

	if (impl_->overlay_dock)
		impl_->overlay_dock->shutdown_ui();

	if (impl_->dock_registered) {
		if (!frontend_shutting_down)
			obs_frontend_remove_dock(SM_DOCK_ID);
		impl_->dock = nullptr;
		impl_->dock_registered = false;
	}

	if (impl_->overlay_dock_registered) {
		if (!frontend_shutting_down)
			obs_frontend_remove_dock(SM_OVERLAY_DOCK_ID);
		impl_->overlay_dock = nullptr;
		impl_->overlay_dock_registered = false;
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
	if (impl_ && impl_->overlay_dock)
		impl_->overlay_dock->request_refresh();
}

void sm_drop_handler_t::refresh_scene_playlist()
{
	if (impl_ && impl_->dock)
		impl_->dock->request_refresh();
	if (impl_ && impl_->overlay_dock)
		impl_->overlay_dock->request_refresh();
}

void sm_drop_handler_t::refresh_theme()
{
	if (impl_ && impl_->dock)
		impl_->dock->refresh_theme();
	if (impl_ && impl_->overlay_dock)
		impl_->overlay_dock->refresh_theme();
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
void sm_drop_handler_t::refresh_theme() {}

#endif

} // namespace sm
