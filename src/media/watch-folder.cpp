/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "media/watch-folder.h"

#include "settings/settings.h"
#include "video/video-engine.h"

#include <algorithm>
#include <chrono>
#include <filesystem>

#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QObject>
#include <QTimer>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#endif

namespace sm {

void sm_watch_stability_tracker_t::reset()
{
	known_keys_.clear();
	pending_.clear();
}

void sm_watch_stability_tracker_t::mark_known_paths(const std::vector<std::string> &existing_paths)
{
	for (const auto &p : existing_paths) {
		const std::string key = sm_playlist_normalize_path_key(p);
		if (!key.empty()) {
			known_keys_.insert(key);
			pending_.erase(key);
		}
	}
}

void sm_watch_stability_tracker_t::forget_absent_paths(const std::vector<std::string> &present_disk_paths,
						       const std::vector<std::string> &playlist_paths)
{
	std::unordered_set<std::string> keep;
	keep.reserve(present_disk_paths.size() + playlist_paths.size());
	for (const auto &p : present_disk_paths) {
		const std::string key = sm_playlist_normalize_path_key(p);
		if (!key.empty())
			keep.insert(key);
	}
	for (const auto &p : playlist_paths) {
		const std::string key = sm_playlist_normalize_path_key(p);
		if (!key.empty())
			keep.insert(key);
	}
	for (auto it = known_keys_.begin(); it != known_keys_.end();) {
		if (keep.find(*it) == keep.end())
			it = known_keys_.erase(it);
		else
			++it;
	}
}

std::vector<std::string> sm_watch_stability_tracker_t::evaluate_snapshot(
	const std::vector<std::pair<std::string, uint64_t>> &files_and_sizes, int64_t now_ms, int64_t min_stable_ms)
{
	std::vector<sm_watch_file_sample_t> samples;
	samples.reserve(files_and_sizes.size());
	for (const auto &entry : files_and_sizes)
		samples.push_back(sm_watch_file_sample_t{entry.first, entry.second, 0});
	return evaluate_samples(samples, now_ms, min_stable_ms);
}

std::vector<std::string>
sm_watch_stability_tracker_t::evaluate_samples(const std::vector<sm_watch_file_sample_t> &samples, int64_t now_ms,
					       int64_t min_stable_ms)
{
	std::vector<std::string> ready;
	std::unordered_set<std::string> seen_now;
	seen_now.reserve(samples.size());

	for (const auto &entry : samples) {
		const std::string &path = entry.path;
		const uint64_t sz = entry.size;
		const int64_t mtime = entry.mtime_ms;
		if (path.empty() || sz == 0)
			continue;
		const std::string key = sm_playlist_normalize_path_key(path);
		if (key.empty() || known_keys_.find(key) != known_keys_.end())
			continue;

		seen_now.insert(key);
		auto it = pending_.find(key);
		if (it == pending_.end()) {
			pending_[key] = pending_entry_t{path, sz, mtime, now_ms};
			continue;
		}
		if (it->second.last_size != sz || it->second.last_mtime_ms != mtime) {
			it->second.last_size = sz;
			it->second.last_mtime_ms = mtime;
			it->second.stable_since_ms = now_ms;
			continue;
		}
		if ((now_ms - it->second.stable_since_ms) >= std::max<int64_t>(0, min_stable_ms)) {
			ready.push_back(it->second.original_path);
			known_keys_.insert(key);
			pending_.erase(it);
		}
	}

	// Remove pending candidates that disappeared before stabilizing
	for (auto it = pending_.begin(); it != pending_.end();) {
		if (seen_now.find(it->first) == seen_now.end())
			it = pending_.erase(it);
		else
			++it;
	}

	return ready;
}

bool sm_watch_path_is_inside_folder(const std::string &file_path, const std::string &folder_path)
{
	if (file_path.empty() || folder_path.empty())
		return false;
	const std::filesystem::path f_parent = sm_path_from_utf8(file_path).parent_path();
	std::string a = sm_playlist_normalize_path_key(sm_path_to_utf8(f_parent));
	std::string b = sm_playlist_normalize_path_key(folder_path);
	auto strip_trailing = [](std::string &s) {
		while (s.size() > 1 && s.back() == '/') {
			if (s.size() == 3 && s[1] == ':')
				break;
			s.pop_back();
		}
	};
	strip_trailing(a);
	strip_trailing(b);
	return !a.empty() && a == b;
}

#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

namespace {

int64_t monotonic_now_ms()
{
	const auto now = std::chrono::steady_clock::now().time_since_epoch();
	return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
}

bool is_file_locked_for_write(const std::string &utf8_path)
{
#if defined(_WIN32)
	const std::wstring wpath = sm_path_from_utf8(utf8_path).wstring();
	if (wpath.empty())
		return false;
	// Omitting FILE_SHARE_WRITE fails with ERROR_SHARING_VIOLATION while another writer holds the file open
	HANDLE h = CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
			       FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		const DWORD err = GetLastError();
		return (err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION);
	}
	CloseHandle(h);
	return false;
#else
	(void)utf8_path;
	return false;
#endif
}

} // namespace

struct sm_watch_folder_monitor_t::impl_t {
	sm_watch_folder_config_t config;
	sm_watch_stability_tracker_t tracker;
	std::vector<std::string> tracked_playlist_paths;
	QFileSystemWatcher *watcher = nullptr;
	QTimer *scan_timer = nullptr;
	QTimer *debounce_timer = nullptr;
	std::function<void(const std::vector<std::string> &)> on_ready;
	std::function<void(const std::vector<std::string> &)> on_missing;

	void sync_poll_interval()
	{
		if (!scan_timer)
			return;
		const int desired_ms = tracker.has_pending() ? 1500 : 5000;
		if (scan_timer->interval() != desired_ms)
			scan_timer->setInterval(desired_ms);
	}

	void scan_now()
	{
		if (!config.enabled || config.folder_path.empty())
			return;
		const QDir dir(QString::fromUtf8(config.folder_path.c_str()));
		if (!dir.exists()) {
			// Keep timer running at slow 5s cadence so NAS/USB folders auto-reattach when back online;
			// never emit auto_remove_missing while the root folder itself is offline.
			sync_poll_interval();
			return;
		}
		const QString qpath = QString::fromUtf8(config.folder_path.c_str());
		if (watcher && !watcher->directories().contains(qpath))
			watcher->addPath(qpath);

		const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::Readable | QDir::NoDotAndDotDot,
								QDir::Name);
		std::vector<sm_watch_file_sample_t> snapshot;
		std::vector<std::string> present_disk_paths;
		snapshot.reserve(static_cast<size_t>(entries.size()));
		present_disk_paths.reserve(static_cast<size_t>(entries.size()));
		for (const QFileInfo &fi : entries) {
			const std::string full = fi.absoluteFilePath().toUtf8().constData();
			const bool ok_video = sm_video_is_supported_extension(full);
			const bool ok_image = config.include_images && sm_is_supported_image_extension(full);
			if (!ok_video && !ok_image)
				continue;
			present_disk_paths.push_back(full);
			const qint64 sz = fi.size();
			if (sz > 0 && !is_file_locked_for_write(full)) {
				const int64_t mtime_ms = fi.lastModified().toMSecsSinceEpoch();
				snapshot.push_back(sm_watch_file_sample_t{full, static_cast<uint64_t>(sz), mtime_ms});
			}
		}

		tracker.forget_absent_paths(present_disk_paths, tracked_playlist_paths);
		const std::vector<std::string> ready = tracker.evaluate_samples(snapshot, monotonic_now_ms(), 1500);
		sync_poll_interval();
		if (!ready.empty() && on_ready)
			on_ready(ready);

		if (config.auto_remove_missing && on_missing && !tracked_playlist_paths.empty()) {
			std::vector<std::string> missing;
			for (const auto &p : tracked_playlist_paths) {
				if (sm_watch_path_is_inside_folder(p, config.folder_path) &&
				    !QFileInfo::exists(QString::fromUtf8(p.c_str()))) {
					missing.push_back(p);
				}
			}
			if (!missing.empty())
				on_missing(missing);
		}
	}
};

sm_watch_folder_monitor_t::sm_watch_folder_monitor_t() : impl_(new impl_t())
{
	impl_->watcher = new QFileSystemWatcher();
	impl_->scan_timer = new QTimer();
	impl_->scan_timer->setInterval(5000);
	impl_->debounce_timer = new QTimer();
	impl_->debounce_timer->setSingleShot(true);
	impl_->debounce_timer->setInterval(250);
	QObject::connect(impl_->watcher, &QFileSystemWatcher::directoryChanged, [this](const QString &) {
		if (impl_ && impl_->debounce_timer)
			impl_->debounce_timer->start();
	});
	QObject::connect(impl_->debounce_timer, &QTimer::timeout, [this]() {
		if (impl_)
			impl_->scan_now();
	});
	QObject::connect(impl_->scan_timer, &QTimer::timeout, [this]() {
		if (impl_)
			impl_->scan_now();
	});
}

sm_watch_folder_monitor_t::~sm_watch_folder_monitor_t()
{
	stop();
	if (impl_) {
		delete impl_->debounce_timer;
		delete impl_->scan_timer;
		delete impl_->watcher;
		delete impl_;
		impl_ = nullptr;
	}
}

void sm_watch_folder_monitor_t::configure(const sm_watch_folder_config_t &cfg,
					  const std::vector<std::string> &existing_paths,
					  std::function<void(const std::vector<std::string> &)> on_ready_files,
					  std::function<void(const std::vector<std::string> &)> on_missing_paths)
{
	if (!impl_)
		return;

	const bool path_changed = (sm_playlist_normalize_path_key(impl_->config.folder_path) !=
				   sm_playlist_normalize_path_key(cfg.folder_path));
	const bool state_changed = (impl_->config.enabled != cfg.enabled ||
				    impl_->config.include_images != cfg.include_images);

	impl_->config = cfg;
	impl_->tracked_playlist_paths = existing_paths;
	impl_->on_ready = std::move(on_ready_files);
	impl_->on_missing = std::move(on_missing_paths);

	if (!cfg.enabled || cfg.folder_path.empty()) {
		stop();
		return;
	}

	const QString qpath = QString::fromUtf8(cfg.folder_path.c_str());
	const bool exists_now = QDir(qpath).exists();
	if (path_changed || state_changed) {
		impl_->tracker.reset();
		if (!impl_->watcher->directories().isEmpty())
			impl_->watcher->removePaths(impl_->watcher->directories());
		if (exists_now)
			impl_->watcher->addPath(qpath);
	}
	impl_->tracker.mark_known_paths(existing_paths);

	if (!impl_->scan_timer->isActive())
		impl_->scan_timer->start();
	if ((path_changed || state_changed) && exists_now)
		impl_->scan_now();
}

void sm_watch_folder_monitor_t::update_known_paths(const std::vector<std::string> &existing_paths)
{
	if (!impl_)
		return;
	impl_->tracked_playlist_paths = existing_paths;
	impl_->tracker.mark_known_paths(existing_paths);
}

void sm_watch_folder_monitor_t::stop()
{
	if (!impl_)
		return;
	if (impl_->debounce_timer && impl_->debounce_timer->isActive())
		impl_->debounce_timer->stop();
	if (impl_->scan_timer && impl_->scan_timer->isActive())
		impl_->scan_timer->stop();
	if (impl_->watcher && !impl_->watcher->directories().isEmpty())
		impl_->watcher->removePaths(impl_->watcher->directories());
	impl_->tracker.reset();
}

bool sm_watch_folder_monitor_t::is_active() const
{
	return impl_ && impl_->config.enabled && !impl_->config.folder_path.empty() && impl_->scan_timer &&
	       impl_->scan_timer->isActive();
}

#endif

} // namespace sm
