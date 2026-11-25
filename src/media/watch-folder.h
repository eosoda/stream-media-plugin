/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sm {

struct sm_watch_folder_config_t {
	bool enabled = false;
	std::string folder_path;
	bool include_images = true;
	bool auto_remove_missing = false;
};

struct sm_watch_file_sample_t {
	std::string path;
	uint64_t size = 0;
	int64_t mtime_ms = 0;
};

// Pure file-size + mtime stability state machine (standalone-testable without Qt/OBS).
// Ensures files that are still being copied or exported to disk are only emitted
// once both their size and last-modified timestamp remain unchanged for at least `min_stable_ms`.
class sm_watch_stability_tracker_t {
public:
	void reset();
	void mark_known_paths(const std::vector<std::string> &existing_paths);
	void forget_absent_paths(const std::vector<std::string> &present_disk_paths,
				 const std::vector<std::string> &playlist_paths);
	std::vector<std::string> evaluate_snapshot(const std::vector<std::pair<std::string, uint64_t>> &files_and_sizes,
						   int64_t now_ms, int64_t min_stable_ms = 1500);
	std::vector<std::string> evaluate_samples(const std::vector<sm_watch_file_sample_t> &samples, int64_t now_ms,
						  int64_t min_stable_ms = 1500);
	bool has_pending() const { return !pending_.empty(); }

private:
	struct pending_entry_t {
		std::string original_path;
		uint64_t last_size = 0;
		int64_t last_mtime_ms = 0;
		int64_t stable_since_ms = 0;
	};

	std::unordered_set<std::string> known_keys_;
	std::unordered_map<std::string, pending_entry_t> pending_;
};

// Pure helper: returns true if `file_path` is a direct child of `folder_path`.
bool sm_watch_path_is_inside_folder(const std::string &file_path, const std::string &folder_path);

#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
class sm_watch_folder_monitor_t {
public:
	sm_watch_folder_monitor_t();
	~sm_watch_folder_monitor_t();

	sm_watch_folder_monitor_t(const sm_watch_folder_monitor_t &) = delete;
	sm_watch_folder_monitor_t &operator=(const sm_watch_folder_monitor_t &) = delete;

	void configure(const sm_watch_folder_config_t &cfg, const std::vector<std::string> &existing_paths,
		       std::function<void(const std::vector<std::string> &)> on_ready_files,
		       std::function<void(const std::vector<std::string> &)> on_missing_paths = nullptr);
	void update_known_paths(const std::vector<std::string> &existing_paths);
	void stop();
	bool is_active() const;

private:
	struct impl_t;
	impl_t *impl_ = nullptr;
};
#endif

} // namespace sm
