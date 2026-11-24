/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "settings/settings.h"

#include <string>
#include <vector>

namespace sm {

enum class sm_drop_action_t : int {
	SM_DROP_ACTION_PASS_THROUGH = 0,
	SM_DROP_ACTION_CREATE_STREAM_MEDIA = 1,
	SM_DROP_ACTION_ASK_USER = 2,
};

enum class sm_row_play_action_t : int {
	SM_ROW_ACTION_PLAY_ITEM = 0,
	SM_ROW_ACTION_TOGGLE_PLAY_PAUSE = 1,
};

enum class sm_row_tally_state_t : int {
	SM_ROW_TALLY_IDLE = 0,
	SM_ROW_TALLY_PREVIEW = 1,
	SM_ROW_TALLY_PROGRAM = 2,
};

// Decides whether clicking the row Play/Pause button should toggle play/pause on the
// currently active item (playing, opening, or paused) or start playing the item fresh.
sm_row_play_action_t sm_decide_row_play_action(bool is_active_item, bool is_playing_or_opening, bool is_paused);

// Computes the live broadcast tally state of a playlist row.
// Only active items whose playback is live (playing, opening, or paused — never stopped/ended/none)
// show a live tally: SM_ROW_TALLY_PROGRAM ("ON AIR") when in Program, SM_ROW_TALLY_PREVIEW ("PRV") otherwise.
sm_row_tally_state_t sm_compute_row_tally_state(bool is_active_item, bool is_playing_or_opening, bool is_paused,
						bool in_program);

// Priority video extensions supported for Drag & Drop interception (MP4, MOV, MKV, AVI, MPEG, etc.)
bool sm_drop_is_compatible_video_file(const std::string &file_path);

// Image/still extensions supported for Dock Add / Dock Drop / Watch Folder (NEVER OBS Preview hook!)
bool sm_drop_is_compatible_image_file(const std::string &file_path);
bool sm_drop_is_compatible_media_file(const std::string &file_path);

// Filters a list of dropped paths, keeping only compatible video files (OBS Preview hook).
std::vector<std::string> sm_drop_filter_compatible_videos(const std::vector<std::string> &paths);

// Filters a list of paths, keeping compatible video or image files (Dock / Watch Folder).
std::vector<std::string> sm_drop_filter_compatible_media(const std::vector<std::string> &paths);

// Matches OBS preview widget class/object names for Qt event filtering.
bool sm_drop_is_preview_widget_descriptor(const std::string &class_name, const std::string &object_name);

// Pure decision function evaluating Drop Handler rules.
sm_drop_action_t sm_drop_decide_action(sm_drop_mode_t mode, bool prefer_stream_media, bool has_compatible_video);

// Adds dropped videos to the single StreamMedia source of the active OBS scene (creating it if needed).
bool sm_drop_create_source_in_current_scene(const std::string &file_path, bool use_fallback_ffmpeg = false);

class sm_drop_handler_t {
public:
	sm_drop_handler_t() = default;
	~sm_drop_handler_t();

	sm_drop_handler_t(const sm_drop_handler_t &) = delete;
	sm_drop_handler_t &operator=(const sm_drop_handler_t &) = delete;

	void initialize_ui();
	void shutdown_ui(bool frontend_shutting_down = false);

	bool is_preview_hook_installed() const;
	void refresh_mode_from_config();
	void refresh_scene_playlist();
	void refresh_theme();

private:
	struct impl_t;
	impl_t *impl_ = nullptr;
};

} // namespace sm
