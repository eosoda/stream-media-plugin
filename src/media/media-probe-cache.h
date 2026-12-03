/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include <cstdint>
#include <string>

#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include <QImage>
#endif

namespace sm {

enum class sm_probe_state_t : int {
	Pending = 0,
	Ready = 1,
	Missing = 2,
};

struct sm_media_probe_result_t {
	sm_probe_state_t state = sm_probe_state_t::Pending;
	int64_t duration_ms = 0;
	uint32_t video_width = 0;
	uint32_t video_height = 0;
	uint32_t fps_x100 = 0;
	bool lufs_valid = false;
	bool lufs_attempted = false;
	int32_t lufs_x100 = 0;
	bool thumbnail_attempted = false;
#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
	QImage thumbnail;
#endif
};

struct sm_probe_disk_meta_t {
	uint64_t file_size = 0;
	int64_t mtime_sec = 0;
	int64_t duration_ms = 0;
	uint32_t video_width = 0;
	uint32_t video_height = 0;
	uint32_t fps_x100 = 0;
	bool lufs_valid = false;
	bool lufs_attempted = false;
	int32_t lufs_x100 = 0;
	int cache_ver = 0;
	int64_t last_access_sec = 0;
};

// Pure disk-cache helpers (standalone-testable without OBS/Qt)
std::string sm_probe_disk_cache_hash(const std::string &file_path);
bool sm_probe_disk_cache_read_meta(const std::string &cache_dir_utf8, const std::string &hash_key,
				   sm_probe_disk_meta_t &out_meta);
bool sm_probe_disk_cache_write_meta(const std::string &cache_dir_utf8, const std::string &hash_key,
				    const sm_probe_disk_meta_t &meta);
size_t sm_probe_disk_cache_prune(const std::string &cache_dir_utf8, size_t max_entries = 500);
void sm_probe_disk_cache_clear(const std::string &cache_dir_utf8);

// Thread-safe asynchronous media metadata + thumbnail + file-existence cache.
// All disk I/O (including slow NAS/network shares) and OS media probing run on a
// dedicated background worker thread so the OBS UI thread never blocks.
class sm_media_probe_cache_t {
public:
	static sm_media_probe_cache_t &instance();

	sm_media_probe_cache_t(const sm_media_probe_cache_t &) = delete;
	sm_media_probe_cache_t &operator=(const sm_media_probe_cache_t &) = delete;

	// Configures the persistent disk cache directory for thumbnails & durations.
	void set_disk_cache_directory(const std::string &dir_utf8);

	// Non-blocking lookup: returns cached result immediately or enqueues a
	// background probe and returns Pending.
	sm_media_probe_result_t request_or_get(const std::string &file_path, int64_t trim_in_ms, bool need_thumbnail);

	// Fast non-blocking duration lookup (returns 0 if unknown/pending).
	int64_t cached_duration_ms(const std::string &file_path) const;

	// Fast non-blocking existence state lookup (returns Pending if not yet probed).
	sm_probe_state_t cached_state(const std::string &file_path) const;

	// Fast non-blocking cached integrated loudness lookup (returns true if valid measurement exists).
	bool cached_lufs(const std::string &file_path, double *out_lufs, bool *out_attempted = nullptr) const;

	// Monotonic counter incremented each time a background probe finishes.
	uint64_t revision() const;

	// Clears in-memory and disk cache and forces re-checking file existence / metadata on next access.
	void invalidate_all();

	// Stops the background worker cleanly (safe to call multiple times).
	void shutdown();

private:
	sm_media_probe_cache_t();
	~sm_media_probe_cache_t();

	struct impl_t;
	impl_t *impl_ = nullptr;
};

} // namespace sm
