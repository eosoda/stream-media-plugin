/*
StreamMedia Engine - WebSocket API Unit Tests
*/

#include "automation/stream-automation.h"
#include "browser/browser-layer.h"
#include "canvas/canvas-manager.h"
#include "video/video-engine.h"
#include "websocket/websocket-api.h"

#include <iostream>
#include <string>
#include <vector>

using namespace sm;

#define SM_CHECK(expr)                                                                                               \
	do {                                                                                                         \
		if (!(expr)) {                                                                                       \
			std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> " << #expr << "\n";           \
			return 1;                                                                                    \
		}                                                                                                    \
	} while (false)

namespace {

sm_ws_request_t make_request(const char *command)
{
	sm_ws_request_t request{};
	request.command = command;
	return request;
}

class mock_ws_instance_t final : public sm_ws_target_t {
public:
	mock_ws_instance_t(std::string uuid, std::string name) : uuid_(std::move(uuid)), name_(std::move(name))
	{
		video_.set_check_disk_exists(false);
		video_.set_media_dimensions_for_test(1920, 1080, 120000);
	}

	std::string uuid() const override { return uuid_; }
	std::string obs_uuid() const override { return obs_uuid_; }
	void set_obs_uuid(const std::string &u) { obs_uuid_ = u; }
	std::string source_name() const override { return name_; }

	void seed_playlist(std::vector<sm_playlist_item_t> items) { playlist_ = std::move(items); }

	bool ws_play() override { return video_.play(); }
	bool ws_pause() override { return video_.pause(); }
	bool ws_stop() override
	{
		automation_.on_manual_stop();
		return video_.stop();
	}
	bool ws_restart() override
	{
		automation_.on_restarting();
		return video_.restart();
	}
	bool ws_seek(int64_t position_ms) override { return video_.seek(position_ms); }
	bool ws_set_video(const std::string &file_path, bool has_autoplay, bool autoplay) override
	{
		if (has_autoplay) {
			sm_video_settings_t s;
			s.file_path = file_path;
			s.autoplay = autoplay;
			video_.apply_settings(s);
			return video_.get_status().state != sm_playback_state_t::SM_MEDIA_STATE_ERROR;
		}
		return video_.set_file(file_path);
	}
	bool ws_set_volume(double volume_percent) override
	{
		video_.set_volume(volume_percent);
		return true;
	}
	bool ws_set_looping(bool looping) override
	{
		automation_.set_looping(looping);
		video_.set_loop(looping);
		return true;
	}
	sm_video_status_t ws_get_media_status() const override { return video_.get_status(); }

	bool ws_set_overlay_visible(bool visible) override
	{
		browser_.set_visible(visible);
		return true;
	}
	bool ws_set_overlay_url(const std::string &url, bool has_is_local, bool is_local_file) override
	{
		browser_.set_url(url, has_is_local && is_local_file);
		return true;
	}
	bool ws_reload_overlay() override { return browser_.reload(); }
	sm_browser_status_t ws_get_overlay_status() const override { return browser_.get_status(); }

	bool ws_set_stop_stream_on_video_end(bool enabled) override
	{
		automation_.set_stop_stream_on_video_end(enabled);
		return true;
	}
	bool ws_set_stop_stream_on_playlist_end(bool enabled) override
	{
		stop_stream_on_playlist_end_ = enabled;
		return true;
	}
	sm_stream_media_state_t ws_get_full_state() const override
	{
		sm_stream_media_state_t st;
		st.instance_uuid = uuid_;
		st.source_name = name_;
		st.canvas_width = canvas_.width();
		st.canvas_height = canvas_.height();
		st.stop_stream_on_video_end = automation_.stop_stream_on_video_end();
		st.stop_stream_on_playlist_end = stop_stream_on_playlist_end_;
		st.media = video_.get_status();
		st.overlay = browser_.get_status();
		st.playlist = playlist_;
		st.active_item_id = active_item_id_;
		st.queued_next_item_id = queued_next_item_id_;
		st.in_program = in_program_;
		st.in_preview = in_preview_;
		st.sequential_playback = sequential_playback_;
		st.playlist_loop = playlist_loop_;
		return st;
	}

	std::vector<sm_playlist_item_t> ws_get_playlist() const override { return playlist_; }
	std::string ws_get_active_item_id() const override { return active_item_id_; }
	std::string ws_get_queued_next_item_id() const override { return queued_next_item_id_; }
	bool ws_get_sequential_playback() const override { return sequential_playback_; }
	bool ws_get_playlist_loop() const override { return playlist_loop_; }

	bool ws_play_playlist_item(const std::string &item_id, int index) override
	{
		if (!item_id.empty()) {
			for (const auto &it : playlist_) {
				if (it.id == item_id) {
					active_item_id_ = it.id;
					return video_.set_file(it.file_path);
				}
			}
			return false;
		}
		if (index >= 0 && index < static_cast<int>(playlist_.size())) {
			active_item_id_ = playlist_[static_cast<size_t>(index)].id;
			return video_.set_file(playlist_[static_cast<size_t>(index)].file_path);
		}
		return false;
	}

	bool ws_play_playlist_item_to_program(const std::string &item_id, int index) override
	{
		const bool ok = ws_play_playlist_item(item_id, index);
		if (ok)
			++program_transitions_;
		return ok;
	}

	bool ws_send_to_program() override
	{
		++program_transitions_;
		return true;
	}

	int program_transitions() const { return program_transitions_; }

	bool ws_next_playlist_item() override
	{
		if (playlist_.empty())
			return false;
		int cur = -1;
		for (int i = 0; i < static_cast<int>(playlist_.size()); ++i) {
			if (playlist_[static_cast<size_t>(i)].id == active_item_id_) {
				cur = i;
				break;
			}
		}
		const int next = (cur + 1 < static_cast<int>(playlist_.size())) ? (cur + 1) : 0;
		return ws_play_playlist_item("", next);
	}

	bool ws_previous_playlist_item() override
	{
		if (playlist_.empty())
			return false;
		int cur = 0;
		for (int i = 0; i < static_cast<int>(playlist_.size()); ++i) {
			if (playlist_[static_cast<size_t>(i)].id == active_item_id_) {
				cur = i;
				break;
			}
		}
		const int prev = (cur > 0) ? (cur - 1) : static_cast<int>(playlist_.size()) - 1;
		return ws_play_playlist_item("", prev);
	}

	bool ws_set_playlist_modes(bool has_sequential, bool sequential, bool has_loop, bool playlist_loop) override
	{
		if (has_sequential)
			sequential_playback_ = sequential;
		if (has_loop)
			playlist_loop_ = playlist_loop;
		return true;
	}

	bool ws_set_item_played(const std::string &item_id, bool played) override
	{
		for (auto &it : playlist_) {
			if (it.id == item_id) {
				it.played = played;
				return true;
			}
		}
		return false;
	}

	bool ws_reset_played() override
	{
		for (auto &it : playlist_)
			it.played = false;
		return true;
	}

	bool ws_set_item_color(const std::string &item_id, sm_item_color_t color_tag) override
	{
		for (auto &it : playlist_) {
			if (it.id == item_id) {
				it.color_tag = color_tag;
				return true;
			}
		}
		return false;
	}

	bool ws_set_item_note(const std::string &item_id, const std::string &note) override
	{
		for (auto &it : playlist_) {
			if (it.id == item_id) {
				it.note = note;
				return true;
			}
		}
		return false;
	}

	bool ws_reorder_item(const std::string &item_id, int target_index) override
	{
		int cur = -1;
		for (int i = 0; i < static_cast<int>(playlist_.size()); ++i) {
			if (playlist_[static_cast<size_t>(i)].id == item_id) {
				cur = i;
				break;
			}
		}
		if (cur < 0 || target_index < 0 || target_index >= static_cast<int>(playlist_.size()))
			return false;
		if (cur == target_index)
			return true;
		sm_playlist_item_t moved = std::move(playlist_[static_cast<size_t>(cur)]);
		playlist_.erase(playlist_.begin() + cur);
		playlist_.insert(playlist_.begin() + target_index, std::move(moved));
		return true;
	}

	bool ws_set_next_item(const std::string &item_id) override
	{
		if (item_id.empty()) {
			queued_next_item_id_.clear();
			return true;
		}
		for (const auto &it : playlist_) {
			if (it.id == item_id) {
				queued_next_item_id_ = item_id;
				return true;
			}
		}
		return false;
	}

	bool ws_set_item_speed(const std::string &item_id, int speed_percent) override
	{
		for (auto &it : playlist_) {
			if (it.id == item_id) {
				it.speed_percent = sm_clamp_speed_percent(speed_percent);
				return true;
			}
		}
		return false;
	}

	bool ws_set_item_transition(const std::string &item_id, bool has_type, sm_transition_type_t transition_type,
				    bool has_duration_ms, int duration_ms) override
	{
		for (auto &it : playlist_) {
			if (it.id == item_id) {
				if (has_type)
					it.transition_type = transition_type;
				if (has_duration_ms)
					it.crossfade_ms = sm_clamp_crossfade_ms(duration_ms);
				return true;
			}
		}
		return false;
	}

	bool ws_play_block(const std::string &block_id) override
	{
		const int bidx = sm_playlist_find_block_index_by_id(playlist_, block_id);
		if (bidx < 0)
			return false;
		const int first = sm_playlist_find_first_playable_in_block(playlist_, bidx, nullptr);
		if (first < 0)
			return false;
		return ws_play_playlist_item("", first);
	}

	bool ws_play_block_to_program(const std::string &block_id) override
	{
		if (!ws_play_block(block_id))
			return false;
		++program_transitions_;
		return true;
	}

	bool ws_duplicate_item(const std::string &item_id) override
	{
		for (size_t i = 0; i < playlist_.size(); ++i) {
			if (playlist_[i].id == item_id && playlist_[i].item_type != sm_item_type_t::SM_ITEM_HEADER) {
				sm_playlist_item_t copy = playlist_[i];
				copy.id = sm_generate_uuid();
				copy.played = false;
				playlist_.insert(playlist_.begin() + static_cast<ptrdiff_t>(i + 1), std::move(copy));
				return true;
			}
		}
		return false;
	}

	std::vector<sm_overlay_template_def_t> ws_get_overlay_templates() const override
	{
		sm_overlay_template_def_t tpl;
		tpl.id = SM_BUILTIN_NEWS_GC_TEMPLATE_ID;
		tpl.name = "GC Notícias";
		tpl.is_builtin = true;
		return {tpl};
	}

	std::string ws_get_item_template_state_json(const std::string &item_id) const override
	{
		const std::string tid = item_id.empty() ? active_item_id_ : item_id;
		for (const auto &it : playlist_) {
			if (it.id == tid)
				return sm_template_data_to_json(it.overlay_template_data);
		}
		return "{}";
	}

	bool ws_activate_template_entry(const std::string &item_id, const std::string &slot_key,
					const std::string &entry_id, bool respect_links,
					bool allow_toggle_off) override
	{
		const std::string tid = item_id.empty() ? active_item_id_ : item_id;
		for (auto &it : playlist_) {
			if (it.id == tid)
				return sm_template_activate_entry(&it.overlay_template_data, slot_key, entry_id,
								  respect_links, allow_toggle_off);
		}
		return false;
	}

	bool ws_set_template_links_enabled(const std::string &item_id, bool enabled) override
	{
		const std::string tid = item_id.empty() ? active_item_id_ : item_id;
		for (auto &it : playlist_) {
			if (it.id == tid) {
				it.overlay_template_data.links_enabled = enabled;
				return true;
			}
		}
		return false;
	}

	bool ws_clear_template_overlay(const std::string &item_id, const std::string &optional_slot_key) override
	{
		const std::string tid = item_id.empty() ? active_item_id_ : item_id;
		for (auto &it : playlist_) {
			if (it.id == tid) {
				sm_template_clear_slots(&it.overlay_template_data, optional_slot_key);
				return true;
			}
		}
		return false;
	}

	bool ws_upsert_template_entry(const std::string &item_id, const std::string &slot_key,
				      const std::string &entry_id, const std::string &label_override,
				      const std::vector<std::pair<std::string, std::string>> &values, bool activate,
				      std::string *out_entry_id, bool *out_created) override
	{
		if (slot_key.empty())
			return false;
		const std::string tid = item_id.empty() ? active_item_id_ : item_id;
		for (auto &it : playlist_) {
			if (it.id != tid)
				continue;
			sm_template_slot_data_t *slot = nullptr;
			for (auto &s : it.overlay_template_data.slot_list) {
				if (s.slot_key == slot_key) {
					slot = &s;
					break;
				}
			}
			if (!slot) {
				sm_template_slot_data_t ns;
				ns.slot_key = slot_key;
				it.overlay_template_data.slot_list.push_back(std::move(ns));
				slot = &it.overlay_template_data.slot_list.back();
			}
			sm_template_entry_t *ent = nullptr;
			std::string resolved_id = entry_id;
			bool created = false;
			if (!resolved_id.empty()) {
				for (auto &e : slot->entries) {
					if (e.id == resolved_id) {
						ent = &e;
						break;
					}
				}
			}
			if (!ent) {
				sm_template_entry_t ne;
				ne.id = resolved_id.empty() ? sm_generate_uuid() : resolved_id;
				resolved_id = ne.id;
				slot->entries.push_back(std::move(ne));
				ent = &slot->entries.back();
				created = true;
			}
			ent->label_override = label_override;
			ent->values = values;
			if (out_entry_id)
				*out_entry_id = resolved_id;
			if (out_created)
				*out_created = created;
			if (activate)
				sm_template_activate_entry(&it.overlay_template_data, slot_key, resolved_id,
							   it.overlay_template_data.links_enabled, false);
			return true;
		}
		return false;
	}

	bool ws_delete_template_entry(const std::string &item_id, const std::string &slot_key,
				      const std::string &entry_id) override
	{
		if (slot_key.empty() || entry_id.empty())
			return false;
		const std::string tid = item_id.empty() ? active_item_id_ : item_id;
		for (auto &it : playlist_) {
			if (it.id != tid)
				continue;
			for (auto &s : it.overlay_template_data.slot_list) {
				if (s.slot_key != slot_key)
					continue;
				const auto before = s.entries.size();
				s.entries.erase(
					std::remove_if(s.entries.begin(), s.entries.end(),
						       [&](const sm_template_entry_t &e) { return e.id == entry_id; }),
					s.entries.end());
				if (s.entries.size() != before) {
					if (s.active_entry_id == entry_id) {
						s.active_entry_id.clear();
						s.visible = false;
					}
					sm_template_cleanup_dangling_links(&it.overlay_template_data);
					return true;
				}
			}
		}
		return false;
	}

	bool ws_adjust_overlay_counter(const std::string &item_id, const std::string &slot_key,
				       const std::string &entry_id, const std::string &field_key, int delta,
				       int *out_new_value) override
	{
		const std::string tid = item_id.empty() ? active_item_id_ : item_id;
		for (auto &it : playlist_) {
			if (it.id != tid)
				continue;
			return sm_template_adjust_counter(&it.overlay_template_data, slot_key, entry_id, field_key,
							    delta, 0, 9999, out_new_value);
		}
		return false;
	}

	bool ws_control_overlay_timer(const std::string &item_id, const std::string &slot_key,
				      const std::string &entry_id, const std::string &field_key,
				      const std::string &action, int seconds_arg, const std::string &direction_arg,
				      std::string *out_new_raw) override
	{
		const std::string tid = item_id.empty() ? active_item_id_ : item_id;
		for (auto &it : playlist_) {
			if (it.id != tid)
				continue;
			return sm_template_control_timer(&it.overlay_template_data, slot_key, entry_id, field_key,
							   action, 1000000, seconds_arg, direction_arg, out_new_raw);
		}
		return false;
	}

	bool ws_preview_overlay_html(const std::string &html_content, const std::string &event_payload_json,
				     std::string *out_error) override
	{
		if (html_content.empty()) {
			if (out_error)
				*out_error = "empty html";
			return false;
		}
		(void)event_payload_json;
		preview_active_ = true;
		return true;
	}

	bool ws_clear_overlay_preview() override
	{
		preview_active_ = false;
		return true;
	}

private:
	std::string uuid_;
	std::string obs_uuid_;
	std::string name_;
	sm_canvas_manager_t canvas_;
	sm_video_engine_t video_;
	sm_browser_layer_t browser_;
	sm_stream_automation_t automation_;
	std::vector<sm_playlist_item_t> playlist_;
	std::string active_item_id_;
	std::string queued_next_item_id_;
	bool in_program_ = true;
	bool in_preview_ = false;
	bool sequential_playback_ = false;
	bool playlist_loop_ = false;
	bool stop_stream_on_playlist_end_ = false;
	int program_transitions_ = 0;
	bool preview_active_ = false;
};

} // namespace

int main()
{
	auto &router = sm_websocket_router_t::instance();
	SM_CHECK(sm_websocket_router_t::supported_commands().size() == 57);

	std::vector<sm_ws_event_t> emitted;
	router.set_event_sink([&](const sm_ws_event_t &evt) { emitted.push_back(evt); });

	mock_ws_instance_t inst_a("11111111-1111-4111-8111-111111111111", "PlayerA");
	inst_a.set_obs_uuid("obs-native-uuid-aaaa");
	mock_ws_instance_t inst_b("22222222-2222-4222-8222-222222222222", "PlayerB");
	inst_b.set_obs_uuid("obs-native-uuid-bbbb");

	sm_playlist_item_t item1 = sm_playlist_make_item_from_path("C:\\videos\\clip1.mp4");
	item1.id = "item-1";
	item1.trim_in_ms = 1000;
	item1.trim_out_ms = 15000;
	item1.crossfade_ms = 500;
	item1.target_scene_on_end = "CenaFinal";
	item1.cue_remaining_ms = 3000;
	item1.cue_show_overlay = true;
	sm_playlist_item_t item2 = sm_playlist_make_item_from_path("C:\\videos\\clip2.mp4");
	item2.id = "item-2";
	inst_a.seed_playlist({item1, item2});

	router.register_instance(inst_a.uuid(), &inst_a);
	router.register_instance(inst_b.uuid(), &inst_b);

	// 1. Ambiguous request without UUID when multiple instances exist must fail safely
	{
		sm_ws_request_t req;
		req.command = "Play";
		const auto res = router.dispatch(req);
		SM_CHECK(!res.ok);
	}

	// 2. Unknown UUID must fail safely
	{
		sm_ws_request_t req;
		req.command = "GetMediaStatus";
		req.uuid = "99999999-9999-4999-8999-999999999999";
		const auto res = router.dispatch(req);
		SM_CHECK(!res.ok);
	}

	// 3. Exercise all commands on Instance A and verify Instance B remains untouched
	auto send = [&](sm_ws_request_t req) {
		req.uuid = inst_a.uuid();
		return router.dispatch(req);
	};

	{
		sm_ws_request_t r;
		r.command = "SetVideo";
		r.string_arg = "C:\\videos\\main_show.mp4";
		SM_CHECK(send(r).ok);
	}
	SM_CHECK(send(make_request("Pause")).ok);
	SM_CHECK(send(make_request("GetMediaStatus")).media_status.state == sm_playback_state_t::SM_MEDIA_STATE_PAUSED);
	SM_CHECK(send(make_request("Play")).ok);
	SM_CHECK(send(make_request("GetMediaStatus")).media_status.state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);

	{
		sm_ws_request_t r;
		r.command = "Seek";
		r.position_ms = 45000;
		SM_CHECK(send(r).ok);
		SM_CHECK(send(make_request("GetMediaStatus")).media_status.position_ms == 45000);
	}
	{
		sm_ws_request_t r;
		r.command = "SetVolume";
		r.volume_percent = 60.0;
		SM_CHECK(send(r).ok);
		SM_CHECK(send(make_request("GetMediaStatus")).media_status.volume_percent == 60.0);
	}
	{
		sm_ws_request_t r;
		r.command = "SetLooping";
		r.bool_arg = true;
		SM_CHECK(send(r).ok);
		SM_CHECK(send(make_request("GetMediaStatus")).media_status.looping);
	}
	SM_CHECK(send(make_request("Stop")).ok);
	SM_CHECK(send(make_request("GetMediaStatus")).media_status.state == sm_playback_state_t::SM_MEDIA_STATE_STOPPED);
	SM_CHECK(send(make_request("Restart")).ok);
	SM_CHECK(send(make_request("GetMediaStatus")).media_status.state == sm_playback_state_t::SM_MEDIA_STATE_PLAYING);

	// Browser commands
	{
		sm_ws_request_t r;
		r.command = "SetOverlayUrl";
		r.string_arg = "https://stream.local/lower-third";
		SM_CHECK(send(r).ok);
	}
	{
		sm_ws_request_t r;
		r.command = "SetOverlayVisible";
		r.bool_arg = false;
		SM_CHECK(send(r).ok);
	}
	SM_CHECK(send(make_request("ReloadOverlay")).ok);
	{
		const auto ov = send(make_request("GetOverlayStatus"));
		SM_CHECK(ov.ok && ov.has_overlay_status);
		SM_CHECK(!ov.overlay_status.visible);
		SM_CHECK(ov.overlay_status.url == "https://stream.local/lower-third");
		SM_CHECK(ov.overlay_status.reload_count == 1);
	}

	// Playlist WebSocket commands
	{
		sm_ws_request_t r;
		r.command = "PlayPlaylistItem";
		r.string_arg = "item-1";
		SM_CHECK(send(r).ok);

		SM_CHECK(send(make_request("NextPlaylistItem")).ok);
		auto pl = send(make_request("GetPlaylist"));
		SM_CHECK(pl.ok && pl.has_playlist);
		SM_CHECK(pl.playlist_items.size() == 2);
		SM_CHECK(pl.playlist_items[0].trim_in_ms == 1000);
		SM_CHECK(pl.playlist_items[0].trim_out_ms == 15000);
		SM_CHECK(pl.playlist_items[0].crossfade_ms == 500);
		SM_CHECK(pl.playlist_items[0].target_scene_on_end == "CenaFinal");
		SM_CHECK(pl.playlist_items[0].cue_remaining_ms == 3000);
		SM_CHECK(pl.playlist_items[0].cue_show_overlay);
		SM_CHECK(pl.active_item_id == "item-2");
		SM_CHECK(!pl.sequential_playback);
		SM_CHECK(!pl.playlist_loop);

		SM_CHECK(send(make_request("PreviousPlaylistItem")).ok);
		pl = send(make_request("GetPlaylist"));
		SM_CHECK(pl.active_item_id == "item-1");

		sm_ws_request_t modes;
		modes.command = "SetPlaylistModes";
		modes.has_bool_arg = true;
		modes.bool_arg = true;
		modes.has_extra_bool = true;
		modes.extra_bool = true;
		SM_CHECK(send(modes).ok);

		pl = send(make_request("GetPlaylist"));
		SM_CHECK(pl.sequential_playback);
		SM_CHECK(pl.playlist_loop);
	}

	// Automation & full state commands
	{
		sm_ws_request_t r;
		r.command = "SetStopStreamOnVideoEnd";
		r.bool_arg = true;
		SM_CHECK(send(r).ok);
	}
	{
		const auto st = send(make_request("GetStreamMediaState"));
		SM_CHECK(st.ok && st.has_full_state);
		SM_CHECK(st.full_state.instance_uuid == inst_a.uuid());
		SM_CHECK(st.full_state.stop_stream_on_video_end);
		SM_CHECK(st.full_state.playlist.size() == 2);
		SM_CHECK(st.full_state.active_item_id == "item-1");
	}

	// Verify Instance B was completely isolated
	{
		sm_ws_request_t req;
		req.command = "GetStreamMediaState";
		req.uuid = inst_b.uuid();
		const auto st_b = router.dispatch(req);
		SM_CHECK(st_b.ok);
		SM_CHECK(st_b.full_state.media.file_path.empty());
		SM_CHECK(st_b.full_state.playlist.empty());
		SM_CHECK(!st_b.full_state.stop_stream_on_video_end);
		SM_CHECK(st_b.full_state.overlay.visible);
		SM_CHECK(st_b.full_state.overlay.reload_count == 0);
	}

	// Verify PlayItemToProgram & SendToProgram commands
	{
		const int before = inst_a.program_transitions();
		sm_ws_request_t req;
		req.command = "PlayItemToProgram";
		req.uuid = inst_a.uuid();
		req.string_arg = "item-2";
		const auto res = router.dispatch(req);
		SM_CHECK(res.ok);
		SM_CHECK(inst_a.ws_get_active_item_id() == "item-2");
		SM_CHECK(inst_a.program_transitions() == before + 1);

		sm_ws_request_t send_req;
		send_req.command = "SendToProgram";
		send_req.uuid = inst_a.uuid();
		const auto send_res = router.dispatch(send_req);
		SM_CHECK(send_res.ok);
		SM_CHECK(inst_a.program_transitions() == before + 2);
	}

	// Verify v1.3.0 Phase 3 WebSocket Pro commands (SetItemPlayed, ResetPlayed, SetItemColor,
	// SetItemNote, ReorderItem, SetNextItem, SetItemSpeed, SetItemTransition)
	{
		sm_ws_request_t r;
		r.command = "SetItemPlayed";
		r.string_arg = "item-1";
		r.has_bool_arg = true;
		r.bool_arg = true;
		SM_CHECK(send(r).ok);
		SM_CHECK(send(make_request("GetPlaylist")).playlist_items[0].played);

		SM_CHECK(send(make_request("ResetPlayed")).ok);
		SM_CHECK(!send(make_request("GetPlaylist")).playlist_items[0].played);

		sm_ws_request_t col;
		col.command = "SetItemColor";
		col.string_arg = "item-1";
		col.has_secondary_string_arg = true;
		col.secondary_string_arg = "purple";
		SM_CHECK(send(col).ok);
		SM_CHECK(send(make_request("GetPlaylist")).playlist_items[0].color_tag == sm_item_color_t::SM_COLOR_PURPLE);

		sm_ws_request_t col_int;
		col_int.command = "SetItemColor";
		col_int.string_arg = "item-2";
		col_int.has_secondary_int_arg = true;
		col_int.secondary_int_arg = static_cast<int>(sm_item_color_t::SM_COLOR_GREEN);
		SM_CHECK(send(col_int).ok);
		SM_CHECK(send(make_request("GetPlaylist")).playlist_items[1].color_tag == sm_item_color_t::SM_COLOR_GREEN);

		sm_ws_request_t note;
		note.command = "SetItemNote";
		note.string_arg = "item-1";
		note.has_secondary_string_arg = true;
		note.secondary_string_arg = "Bloco 2";
		SM_CHECK(send(note).ok);
		SM_CHECK(send(make_request("GetPlaylist")).playlist_items[0].note == "Bloco 2");

		sm_ws_request_t nxt;
		nxt.command = "SetNextItem";
		nxt.string_arg = "item-2";
		SM_CHECK(send(nxt).ok);
		SM_CHECK(send(make_request("GetPlaylist")).queued_next_item_id == "item-2");
		SM_CHECK(send(make_request("GetStreamMediaState")).full_state.queued_next_item_id == "item-2");
		SM_CHECK(send(make_request("GetStreamMediaState")).full_state.in_program);

		nxt.string_arg.clear();
		SM_CHECK(send(nxt).ok);
		SM_CHECK(send(make_request("GetPlaylist")).queued_next_item_id.empty());

		sm_ws_request_t spd;
		spd.command = "SetItemSpeed";
		spd.string_arg = "item-1";
		spd.has_secondary_int_arg = true;
		spd.secondary_int_arg = 150;
		SM_CHECK(send(spd).ok);
		SM_CHECK(send(make_request("GetPlaylist")).playlist_items[0].speed_percent == 150);

		sm_ws_request_t tr;
		tr.command = "SetItemTransition";
		tr.string_arg = "item-1";
		tr.has_secondary_string_arg = true;
		tr.secondary_string_arg = "SlideLeft";
		tr.has_secondary_int_arg = true;
		tr.secondary_int_arg = 750;
		SM_CHECK(send(tr).ok);
		auto pl_after = send(make_request("GetPlaylist"));
		SM_CHECK(pl_after.playlist_items[0].transition_type == sm_transition_type_t::SM_TRANSITION_SLIDE_LEFT);
		SM_CHECK(pl_after.playlist_items[0].crossfade_ms == 750);

		sm_ws_request_t reord;
		reord.command = "ReorderItem";
		reord.string_arg = "item-2";
		reord.index_arg = 0;
		SM_CHECK(send(reord).ok);
		SM_CHECK(send(make_request("GetPlaylist")).playlist_items[0].id == "item-2");

		// Invalid itemId must fail cleanly
		sm_ws_request_t bad;
		bad.command = "SetItemPlayed";
		bad.string_arg = "nonexistent";
		bad.has_bool_arg = true;
		bad.bool_arg = true;
		SM_CHECK(!send(bad).ok);
	}

	// Verify v1.4.0 WebSocket commands: PlayBlock, PlayBlockToProgram, DuplicateItem
	{
		sm_playlist_item_t blk = sm_playlist_make_header_item("INTERVALO 1", sm_item_color_t::SM_COLOR_AMBER);
		blk.id = "blk-1";
		sm_playlist_item_t v1 = sm_playlist_make_item_from_path("C:\\breaks\\open.mp4");
		v1.id = "brk-open";
		inst_a.seed_playlist({blk, v1});

		sm_ws_request_t pb;
		pb.command = "PlayBlock";
		pb.string_arg = "blk-1";
		SM_CHECK(send(pb).ok);
		SM_CHECK(inst_a.ws_get_active_item_id() == "brk-open");

		const int before_pgm = inst_a.program_transitions();
		sm_ws_request_t pbp;
		pbp.command = "PlayBlockToProgram";
		pbp.string_arg = "blk-1";
		SM_CHECK(send(pbp).ok);
		SM_CHECK(inst_a.program_transitions() == before_pgm + 1);

		sm_ws_request_t dup;
		dup.command = "DuplicateItem";
		dup.string_arg = "brk-open";
		SM_CHECK(send(dup).ok);
		SM_CHECK(send(make_request("GetPlaylist")).playlist_items.size() == 3);
		SM_CHECK(send(make_request("GetPlaylist")).playlist_items[1].id != send(make_request("GetPlaylist")).playlist_items[2].id);
	}

	// Verify v1.6.0 Overlay Template WebSocket commands & event
	{
		sm_playlist_item_t gc_item = sm_playlist_make_item_from_path("C:\\news\\obra.mp4");
		gc_item.id = "news-1";
		sm_template_entry_t p1{"p1", "", {{"nome", "José"}, {"profissao", "Pedreiro"}}, {{"materia", "m1"}}};
		sm_template_entry_t m1{"m1", "", {{"titulo", "Como é o trabalho de um pedreiro"}}, {}};
		gc_item.overlay_template_data.slot_list = {
			{"entrevistado", {p1}, "", false},
			{"materia", {m1}, "", false},
		};
		inst_a.seed_playlist({gc_item});

		const auto tpls_res = send(make_request("GetOverlayTemplates"));
		SM_CHECK(tpls_res.ok);
		SM_CHECK(tpls_res.has_overlay_templates);
		SM_CHECK(tpls_res.overlay_templates.size() == 1);
		SM_CHECK(tpls_res.overlay_templates[0].id == SM_BUILTIN_NEWS_GC_TEMPLATE_ID);

		sm_ws_request_t act;
		act.command = "ActivateTemplateEntry";
		act.string_arg = "news-1";
		act.has_secondary_string_arg = true;
		act.secondary_string_arg = "entrevistado";
		act.has_tertiary_string_arg = true;
		act.tertiary_string_arg = "p1";
		act.has_bool_arg = true;
		act.bool_arg = true;
		act.has_extra_bool = true;
		act.extra_bool = true;
		SM_CHECK(send(act).ok);

		sm_ws_request_t st_req;
		st_req.command = "GetItemTemplateState";
		st_req.string_arg = "news-1";
		const auto st_res = send(st_req);
		SM_CHECK(st_res.ok && st_res.has_raw_json);
		SM_CHECK(st_res.raw_json.find("\"active_entry_id\":\"p1\"") != std::string::npos);
		SM_CHECK(st_res.raw_json.find("\"active_entry_id\":\"m1\"") != std::string::npos);

		sm_ws_request_t lnk;
		lnk.command = "SetTemplateLinksEnabled";
		lnk.string_arg = "news-1";
		lnk.has_bool_arg = true;
		lnk.bool_arg = false;
		SM_CHECK(send(lnk).ok);

		sm_ws_request_t clr;
		clr.command = "ClearTemplateOverlay";
		clr.string_arg = "news-1";
		SM_CHECK(send(clr).ok);

		sm_websocket_emit_template_state(inst_a.uuid(), inst_a.source_name(), "news-1",
						 SM_BUILTIN_NEWS_GC_TEMPLATE_ID, 42);
		SM_CHECK(emitted.back().event_name == "TemplateStateChanged");
		SM_CHECK(emitted.back().state == "news-1");
		SM_CHECK(emitted.back().message == std::string(SM_BUILTIN_NEWS_GC_TEMPLATE_ID) + "|42");
	}

	// Verify event emission
	sm_websocket_emit_error(inst_a.uuid(), inst_a.source_name(), "Erro simulado");
	SM_CHECK(!emitted.empty());
	SM_CHECK(emitted.back().event_name == "MediaError");
	SM_CHECK(emitted.back().uuid == inst_a.uuid());

	sm_websocket_emit_cue_point(inst_a.uuid(), inst_a.source_name(), "item-1", 3000);
	SM_CHECK(emitted.back().event_name == "MediaCuePointReached");
	SM_CHECK(emitted.back().uuid == inst_a.uuid());
	SM_CHECK(emitted.back().state == "item-1");
	SM_CHECK(emitted.back().message == "3000");

	// v1.4.8: ListInstances, obs_uuid resolution, PlaylistChanged event & live GC Upsert/Delete
	{
		sm_ws_request_t list_req;
		list_req.command = "ListInstances";
		const auto list_res = router.dispatch(list_req);
		SM_CHECK(list_res.ok && list_res.has_instances);
		SM_CHECK(list_res.instances.size() == 2);
		SM_CHECK(list_res.instances[0].source_name == "PlayerA");
		SM_CHECK(list_res.instances[0].obs_uuid == "obs-native-uuid-aaaa");

		// Resolve directly using OBS native inputUuid (simulating Web Remote GetInputList)
		sm_ws_request_t obs_req;
		obs_req.command = "GetStreamMediaState";
		obs_req.uuid = "obs-native-uuid-aaaa";
		const auto obs_res = router.dispatch(obs_req);
		SM_CHECK(obs_res.ok && obs_res.has_full_state);
		SM_CHECK(obs_res.uuid == inst_a.uuid());

		// UpsertTemplateEntry (create + activate) -> edit -> DeleteTemplateEntry
		sm_ws_request_t up_new;
		up_new.command = "UpsertTemplateEntry";
		up_new.string_arg = "news-1";
		up_new.has_secondary_string_arg = true;
		up_new.secondary_string_arg = "entrevistado";
		up_new.key_values = {{"nome", "Maria Silva"}, {"profissao", "Engenheira"}};
		up_new.has_bool_arg = true;
		up_new.bool_arg = true;
		const auto up_res = send(up_new);
		SM_CHECK(up_res.ok && up_res.entry_created && !up_res.entry_id.empty());

		sm_ws_request_t up_edit = up_new;
		up_edit.has_tertiary_string_arg = true;
		up_edit.tertiary_string_arg = up_res.entry_id;
		up_edit.key_values = {{"nome", "Maria Silva (Ao Vivo)"}, {"profissao", "Diretora"}};
		up_edit.bool_arg = false;
		const auto edit_res = send(up_edit);
		SM_CHECK(edit_res.ok && !edit_res.entry_created && edit_res.entry_id == up_res.entry_id);

		sm_ws_request_t del_req;
		del_req.command = "DeleteTemplateEntry";
		del_req.string_arg = "news-1";
		del_req.has_secondary_string_arg = true;
		del_req.secondary_string_arg = "entrevistado";
		del_req.has_tertiary_string_arg = true;
		del_req.tertiary_string_arg = up_res.entry_id;
		SM_CHECK(send(del_req).ok);
		SM_CHECK(!send(del_req).ok); // second delete must fail cleanly

		sm_websocket_emit_playlist_changed(inst_a.uuid(), inst_a.source_name(), 3, 7);
		SM_CHECK(emitted.back().event_name == "PlaylistChanged");
		SM_CHECK(emitted.back().state == "3");
		SM_CHECK(emitted.back().message == "7");
	}

	router.unregister_instance(inst_a.uuid());
	router.unregister_instance(inst_b.uuid());

	// Global Template Store WebSocket commands work even with 0 registered StreamMedia instances
	{
		std::vector<sm_overlay_template_def_t> mock_store;
		sm_overlay_template_def_t builtin_def;
		builtin_def.id = "builtin_test";
		builtin_def.name = "Builtin Test";
		builtin_def.is_builtin = true;
		mock_store.push_back(builtin_def);

		sm_ws_template_store_hooks_t hooks;
		hooks.list_all = [&]() { return mock_store; };
		hooks.read_source = [&](const std::string &id, std::string *out_html,
					sm_overlay_template_def_t *out_def, std::string *out_err) {
			for (const auto &t : mock_store) {
				if (t.id == id) {
					*out_html = "<html>" + id + "</html>";
					if (out_def)
						*out_def = t;
					return true;
				}
			}
			if (out_err)
				*out_err = "Not found";
			return false;
		};
		hooks.save_custom = [&](const std::string &target_id, const std::string &html, bool overwrite,
					int *out_reloaded) {
			(void)overwrite;
			sm_template_save_result_t r;
			if (html.empty()) {
				r.error = "Empty HTML";
				return r;
			}
			r.ok = true;
			r.created = true;
			r.cloned_from_builtin = (target_id == "builtin_test");
			r.def.id = r.cloned_from_builtin ? "custom_builtin_test" : (target_id.empty() ? "custom_new" : target_id);
			r.def.name = "Saved";
			mock_store.push_back(r.def);
			if (out_reloaded)
				*out_reloaded = 2;
			return r;
		};
		hooks.duplicate_custom = [&](const std::string &src_id, const std::string &new_id,
					     const std::string &new_name) {
			sm_template_save_result_t r;
			if (src_id != "builtin_test") {
				r.error = "Missing source";
				return r;
			}
			r.ok = true;
			r.created = true;
			r.cloned_from_builtin = true;
			r.def.id = new_id.empty() ? "custom_dup" : new_id;
			r.def.name = new_name.empty() ? "Dup" : new_name;
			mock_store.push_back(r.def);
			return r;
		};
		hooks.delete_custom = [&](const std::string &id, bool delete_file, bool *out_deleted_file,
					  std::string *out_err) {
			(void)delete_file;
			for (auto it = mock_store.begin(); it != mock_store.end(); ++it) {
				if (it->id == id) {
					if (it->is_builtin) {
						if (out_err)
							*out_err = "Protected";
						return false;
					}
					mock_store.erase(it);
					if (out_deleted_file)
						*out_deleted_file = true;
					return true;
				}
			}
			return false;
		};
		router.set_template_store_hooks(std::move(hooks));

		sm_ws_request_t list_tpl;
		list_tpl.command = "GetOverlayTemplates";
		const auto lr = router.dispatch(list_tpl);
		SM_CHECK(lr.ok && lr.has_overlay_templates && lr.overlay_templates.size() == 1);

		sm_ws_request_t get_src;
		get_src.command = "GetOverlayTemplateSource";
		get_src.string_arg = "builtin_test";
		const auto gr = router.dispatch(get_src);
		SM_CHECK(gr.ok && gr.template_is_builtin && gr.template_html == "<html>builtin_test</html>");

		sm_ws_request_t save_req;
		save_req.command = "SaveOverlayTemplate";
		save_req.string_arg = "builtin_test";
		save_req.has_secondary_string_arg = true;
		save_req.secondary_string_arg = "<html>edited</html>";
		const auto sr = router.dispatch(save_req);
		SM_CHECK(sr.ok && sr.template_cloned_from_builtin && sr.template_id == "custom_builtin_test");
		SM_CHECK(sr.reloaded_sources == 2);
		SM_CHECK(emitted.back().event_name == "OverlayTemplatesChanged" && emitted.back().state == "saved");

		sm_ws_request_t dup_req;
		dup_req.command = "DuplicateOverlayTemplate";
		dup_req.string_arg = "builtin_test";
		dup_req.has_secondary_string_arg = true;
		dup_req.secondary_string_arg = "custom_clone_2";
		const auto dr = router.dispatch(dup_req);
		SM_CHECK(dr.ok && dr.template_id == "custom_clone_2" && dr.has_template_html);
		SM_CHECK(emitted.back().event_name == "OverlayTemplatesChanged" && emitted.back().state == "duplicated");

		sm_ws_request_t del_builtin;
		del_builtin.command = "DeleteOverlayTemplate";
		del_builtin.string_arg = "builtin_test";
		SM_CHECK(!router.dispatch(del_builtin).ok);

		sm_ws_request_t del_custom;
		del_custom.command = "DeleteOverlayTemplate";
		del_custom.string_arg = "custom_clone_2";
		const auto del_res = router.dispatch(del_custom);
		SM_CHECK(del_res.ok && del_res.template_deleted_file);
		SM_CHECK(emitted.back().event_name == "OverlayTemplatesChanged" && emitted.back().state == "deleted");

		router.set_template_store_hooks({});
	}

	// Standalone Overlay Sources, Interactive Widgets (Counter/Timer), and Live Preview (10 new commands)
	{
		sm_template_data_t ov_data;
		sm_template_slot_data_t ov_slot;
		ov_slot.slot_key = "placar";
		sm_template_entry_t ov_entry;
		ov_entry.id = "match_1";
		ov_entry.values = {{"timeA", "BRA"}, {"ptsA", "0"}, {"cronometro", "0|0|up|0"}};
		ov_slot.entries.push_back(ov_entry);
		ov_slot.active_entry_id = "match_1";
		ov_slot.visible = true;
		ov_data.slot_list.push_back(ov_slot);
		bool ov_preview = false;

		sm_ws_overlay_source_hooks_t ov_hooks;
		ov_hooks.list_sources = [&](bool) {
			sm_overlay_source_snapshot_t snap;
			snap.found = true;
			snap.uuid = "ov-uuid-1";
			snap.source_name = "PlacarCena";
			snap.has_visible_slot = ov_data.slot_list[0].visible;
			snap.template_data = ov_data;
			snap.preview_active = ov_preview;
			return std::vector<sm_overlay_source_snapshot_t>{snap};
		};
		ov_hooks.get_snapshot = [&](const std::string &uuid) {
			sm_overlay_source_snapshot_t snap;
			if (uuid != "ov-uuid-1")
				return snap;
			snap.found = true;
			snap.uuid = uuid;
			snap.source_name = "PlacarCena";
			snap.template_data = ov_data;
			snap.preview_active = ov_preview;
			return snap;
		};
		ov_hooks.activate_entry = [&](const std::string &uuid, const std::string &sk, const std::string &eid,
					      bool respect, bool toggle) {
			return uuid == "ov-uuid-1" &&
			       sm_template_activate_entry(&ov_data, sk, eid, respect, toggle);
		};
		ov_hooks.clear_source = [&](const std::string &uuid, const std::string &sk) {
			return uuid == "ov-uuid-1" && sm_template_clear_slots(&ov_data, sk);
		};
		ov_hooks.upsert_entry = [&](const std::string &uuid, const std::string &sk, const std::string &eid,
					    const std::string &lbl,
					    const std::vector<std::pair<std::string, std::string>> &vals, bool act,
					    std::string *out_id) {
			if (uuid != "ov-uuid-1" || sk != "placar")
				return false;
			(void)lbl;
			(void)vals;
			(void)act;
			if (out_id)
				*out_id = eid.empty() ? "new_e" : eid;
			return true;
		};
		ov_hooks.delete_entry = [&](const std::string &uuid, const std::string &sk, const std::string &eid) {
			return uuid == "ov-uuid-1" && sk == "placar" && !eid.empty();
		};
		ov_hooks.adjust_counter = [&](const std::string &uuid, const std::string &sk, const std::string &eid,
					      const std::string &fk, int delta, int *out_val) {
			return uuid == "ov-uuid-1" &&
			       sm_template_adjust_counter(&ov_data, sk, eid, fk, delta, 0, 9999, out_val);
		};
		ov_hooks.control_timer = [&](const std::string &uuid, const std::string &sk, const std::string &eid,
					     const std::string &fk, const std::string &act, int sec,
					     const std::string &dir, std::string *out_raw) {
			return uuid == "ov-uuid-1" &&
			       sm_template_control_timer(&ov_data, sk, eid, fk, act, 1000000, sec, dir, out_raw);
		};
		ov_hooks.preview_html = [&](const std::string &uuid, const std::string &html, const std::string &,
					    std::string *) {
			if (uuid != "ov-uuid-1" || html.empty())
				return false;
			ov_preview = true;
			return true;
		};
		ov_hooks.clear_preview = [&](const std::string &uuid) {
			if (uuid != "ov-uuid-1")
				return false;
			ov_preview = false;
			return true;
		};
		router.set_overlay_source_hooks(std::move(ov_hooks));

		SM_CHECK(router.dispatch(make_request("ListOverlaySources")).has_overlay_sources_json);
		{
			sm_ws_request_t r;
			r.command = "GetOverlaySourceState";
			r.overlay_uuid = "ov-uuid-1";
			const auto res = router.dispatch(r);
			SM_CHECK(res.ok && res.has_raw_json && res.raw_json.find("PlacarCena") != std::string::npos);
		}
		{
			sm_ws_request_t r;
			r.command = "AdjustOverlayCounter";
			r.overlay_uuid = "ov-uuid-1";
			r.secondary_string_arg = "placar";
			r.tertiary_string_arg = "match_1";
			r.field_key = "ptsA";
			r.delta_arg = 2;
			const auto res = router.dispatch(r);
			SM_CHECK(res.ok && res.has_counter_value && res.counter_value == 2);
		}
		{
			sm_ws_request_t r;
			r.command = "ControlOverlayTimer";
			r.overlay_uuid = "ov-uuid-1";
			r.secondary_string_arg = "placar";
			r.tertiary_string_arg = "match_1";
			r.field_key = "cronometro";
			r.action_arg = "set";
			r.seconds_arg = 45;
			const auto res = router.dispatch(r);
			SM_CHECK(res.ok && res.has_timer_raw && res.timer_display == "00:45");
		}
		{
			sm_ws_request_t r;
			r.command = "PreviewOverlayTemplate";
			r.overlay_uuid = "ov-uuid-1";
			r.has_secondary_string_arg = true;
			r.secondary_string_arg = "<html>preview</html>";
			const auto res = router.dispatch(r);
			SM_CHECK(res.ok && res.preview_active && ov_preview);
		}
		{
			sm_ws_request_t r;
			r.command = "ClearOverlayPreview";
			r.overlay_uuid = "ov-uuid-1";
			const auto res = router.dispatch(r);
			SM_CHECK(res.ok && !res.preview_active && !ov_preview);
		}
		{
			sm_ws_request_t r;
			r.command = "ClearOverlaySource";
			r.overlay_uuid = "ov-uuid-1";
			SM_CHECK(router.dispatch(r).ok);
		}
		{
			sm_ws_request_t r;
			r.command = "ActivateOverlayEntry";
			r.overlay_uuid = "ov-uuid-1";
			r.secondary_string_arg = "placar";
			r.tertiary_string_arg = "match_1";
			SM_CHECK(router.dispatch(r).ok);
		}
		{
			sm_ws_request_t r;
			r.command = "UpsertOverlayEntry";
			r.overlay_uuid = "ov-uuid-1";
			r.secondary_string_arg = "placar";
			r.tertiary_string_arg = "match_1";
			SM_CHECK(router.dispatch(r).ok);
		}
		{
			sm_ws_request_t r;
			r.command = "DeleteOverlayEntry";
			r.overlay_uuid = "ov-uuid-1";
			r.secondary_string_arg = "placar";
			r.tertiary_string_arg = "match_1";
			SM_CHECK(router.dispatch(r).ok);
		}

		// Also verify PreviewOverlayTemplate / ClearOverlayPreview directly on StreamMedia source inst_a
		{
			router.register_instance(inst_a.uuid(), &inst_a);
			sm_ws_request_t r;
			r.command = "PreviewOverlayTemplate";
			r.has_secondary_string_arg = true;
			r.secondary_string_arg = "<html>sm_prev</html>";
			SM_CHECK(send(r).ok);
			SM_CHECK(send(make_request("ClearOverlayPreview")).ok);
			router.unregister_instance(inst_a.uuid());
		}

		router.set_overlay_source_hooks({});
	}

	// Verify SetStopStreamOnPlaylistEnd, GetStreamOutputs & enriched AutomationTriggered event
	{
		router.register_instance(inst_a.uuid(), &inst_a);

		sm_ws_request_t set_pl;
		set_pl.command = "SetStopStreamOnPlaylistEnd";
		set_pl.uuid = inst_a.uuid();
		set_pl.has_bool_arg = true;
		set_pl.bool_arg = true;
		SM_CHECK(router.dispatch(set_pl).ok);

		sm_ws_request_t get_st;
		get_st.command = "GetStreamMediaState";
		get_st.uuid = inst_a.uuid();
		const sm_ws_response_t st_res = router.dispatch(get_st);
		SM_CHECK(st_res.ok && st_res.has_full_state && st_res.full_state.stop_stream_on_playlist_end);

		sm_ws_request_t get_pl;
		get_pl.command = "GetPlaylist";
		get_pl.uuid = inst_a.uuid();
		const sm_ws_response_t pl_res = router.dispatch(get_pl);
		SM_CHECK(pl_res.ok && pl_res.has_playlist && pl_res.stop_stream_on_playlist_end);

		sm_ws_request_t get_out;
		get_out.command = "GetStreamOutputs";
		get_out.has_bool_arg = true;
		get_out.bool_arg = true;
		const sm_ws_response_t out_res = router.dispatch(get_out);
		SM_CHECK(out_res.ok && out_res.has_stream_outputs);

		const size_t prev_events = emitted.size();
		sm_websocket_emit_automation_triggered(inst_a.uuid(), inst_a.source_name(), "PLAYLIST_END",
						       {"Instagram", "YouTube"});
		SM_CHECK(emitted.size() == prev_events + 1);
		SM_CHECK(emitted.back().event_name == "AutomationTriggered");
		SM_CHECK(emitted.back().trigger_reason == "PLAYLIST_END");
		SM_CHECK(emitted.back().stopped_outputs.size() == 2);
		SM_CHECK(emitted.back().message == "Instagram, YouTube");

		router.unregister_instance(inst_a.uuid());
	}

	router.set_event_sink(nullptr);

	std::cout << "[PASS] websocket-tests\n";
	return 0;
}
