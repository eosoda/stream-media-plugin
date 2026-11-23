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
#include <QDir>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QObject>
#include <QTimer>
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

std::vector<std::string> sm_watch_stability_tracker_t::evaluate_snapshot(
	const std::vector<std::pair<std::string, uint64_t>> &files_and_sizes, int64_t now_ms, int64_t min_stable_ms)
{
	std::vector<std::string> ready;
	std::unordered_set<std::string> seen_now;
	seen_now.reserve(files_and_sizes.size());

	for (const auto &entry : files_and_sizes) {
		const std::string &path = entry.first;
		const uint64_t sz = entry.second;
		if (path.empty() || sz == 0)
			continue;
		const std::string key = sm_playlist_normalize_path_key(path);
		if (key.empty() || known_keys_.find(key) != known_keys_.end())
			continue;

		seen_now.insert(key);
		auto it = pending_.find(key);
		if (it == pending_.end()) {
			pending_[key] = pending_entry_t{path, sz, now_ms};
			continue;
		}
		if (it->second.last_size != sz) {
			it->second.last_size = sz;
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

} // namespace

struct sm_watch_folder_monitor_t::impl_t {
	sm_watch_folder_config_t config;
	sm_watch_stability_tracker_t tracker;
	std::vector<std::string> tracked_playlist_paths;
	QFileSystemWatcher *watcher = nullptr;
	QTimer *scan_timer = nullptr;
	std::function<void(const std::vector<std::string> &)> on_ready;
	std::function<void(const std::vector<std::string> &)> on_missing;

	void scan_now()
	{
		if (!config.enabled || config.folder_path.empty())
			return;
		const QDir dir(QString::fromUtf8(config.folder_path.c_str()));
		if (!dir.exists())
			return;

		const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::Readable | QDir::NoDotAndDotDot,
								QDir::Name);
		std::vector<std::pair<std::string, uint64_t>> snapshot;
		snapshot.reserve(static_cast<size_t>(entries.size()));
		for (const QFileInfo &fi : entries) {
			const std::string full = fi.absoluteFilePath().toUtf8().constData();
			const bool ok_video = sm_video_is_supported_extension(full);
			const bool ok_image = config.include_images && sm_is_supported_image_extension(full);
			if (!ok_video && !ok_image)
				continue;
			const qint64 sz = fi.size();
			if (sz > 0)
				snapshot.emplace_back(full, static_cast<uint64_t>(sz));
		}

		const std::vector<std::string> ready = tracker.evaluate_snapshot(snapshot, monotonic_now_ms(), 1500);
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
	impl_->scan_timer->setInterval(1500);
	QObject::connect(impl_->watcher, &QFileSystemWatcher::directoryChanged, [this](const QString &) {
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

	if (!cfg.enabled || cfg.folder_path.empty() || !QDir(QString::fromUtf8(cfg.folder_path.c_str())).exists()) {
		stop();
		return;
	}

	if (path_changed || state_changed) {
		impl_->tracker.reset();
		if (!impl_->watcher->directories().isEmpty())
			impl_->watcher->removePaths(impl_->watcher->directories());
		impl_->watcher->addPath(QString::fromUtf8(cfg.folder_path.c_str()));
	}
	impl_->tracker.mark_known_paths(existing_paths);

	if (!impl_->scan_timer->isActive())
		impl_->scan_timer->start();
	if (path_changed || state_changed)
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
