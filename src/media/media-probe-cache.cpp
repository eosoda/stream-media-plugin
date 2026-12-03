/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "media/media-probe-cache.h"

#include "audio/audio-loudness.h"
#include "settings/settings.h"
#include "video/video-engine.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#include <QImageReader>
#include <QPainter>
#include <QString>
#endif

#if defined(_WIN32) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>
#include <propkey.h>
#include <propsys.h>
#include <shobjidl.h>
#endif

namespace sm {

namespace {

constexpr size_t kDiskCacheMaxEntries = 500;
constexpr uint32_t kDiskCachePruneInterval = 16;
constexpr int kProbeDiskCacheVersion = 3;

struct sm_probe_job_t {
	std::string cache_key;
	std::string file_path;
	int64_t trim_in_ms = 0;
	bool need_thumbnail = false;
};

std::string build_cache_key(const std::string &file_path, int64_t trim_in_ms)
{
	(void)trim_in_ms;
	return sm_playlist_normalize_path_key(file_path);
}

int64_t current_unix_seconds()
{
	const auto now = std::chrono::system_clock::now().time_since_epoch();
	return std::chrono::duration_cast<std::chrono::seconds>(now).count();
}

bool is_image_extension_local(const std::string &file_path)
{
	const std::filesystem::path p = sm_path_from_utf8(file_path);
	std::string ext = sm_path_to_utf8(p.extension());
	std::transform(ext.begin(), ext.end(), ext.begin(),
		       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
	static constexpr std::array<const char *, 5> kImageExts = {".png", ".jpg", ".jpeg", ".webp", ".bmp"};
	return std::find(kImageExts.begin(), kImageExts.end(), ext) != kImageExts.end();
}

bool query_file_stat(const std::string &file_path, uint64_t &out_size, int64_t &out_mtime_sec)
{
	std::error_code ec;
	const std::filesystem::path p = sm_path_from_utf8(file_path);
	if (!std::filesystem::exists(p, ec) || ec)
		return false;
	if (!std::filesystem::is_regular_file(p, ec) || ec)
		return false;
	const auto sz = std::filesystem::file_size(p, ec);
	if (ec)
		return false;
	const auto ftime = std::filesystem::last_write_time(p, ec);
	if (ec)
		return false;
	out_size = static_cast<uint64_t>(sz);
	out_mtime_sec = std::chrono::duration_cast<std::chrono::seconds>(ftime.time_since_epoch()).count();
	return true;
}

#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
QImage scale_thumbnail_192x108(const QImage &src)
{
	if (src.isNull())
		return {};
	constexpr int kW = 192;
	constexpr int kH = 108;
	QImage fitted = src.scaled(kW, kH, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	fitted.setDevicePixelRatio(1.0);
	QImage canvas(kW, kH, QImage::Format_ARGB32_Premultiplied);
	canvas.setDevicePixelRatio(1.0);
	canvas.fill(QColor(13, 17, 23));
	QPainter p(&canvas);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);
	const int x = (kW - fitted.width()) / 2;
	const int y = (kH - fitted.height()) / 2;
	p.drawImage(QRect(x, y, fitted.width(), fitted.height()), fitted);
	p.end();
	canvas.setDevicePixelRatio(2.0);
	return canvas;
}
#endif

#if defined(_WIN32) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)

QImage hbitmap_to_qimage(HBITMAP hbmp)
{
	if (!hbmp)
		return {};

	BITMAP bm{};
	if (GetObjectW(hbmp, sizeof(bm), &bm) == 0 || bm.bmWidth <= 0 || bm.bmHeight <= 0)
		return {};

	const int w = bm.bmWidth;
	const int h = bm.bmHeight;

	BITMAPINFO bmi{};
	bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bmi.bmiHeader.biWidth = w;
	bmi.bmiHeader.biHeight = -h; // top-down DIB
	bmi.bmiHeader.biPlanes = 1;
	bmi.bmiHeader.biBitCount = 32;
	bmi.bmiHeader.biCompression = BI_RGB;

	QImage img(w, h, QImage::Format_ARGB32);
	if (img.isNull())
		return {};
	img.fill(Qt::black);

	HDC hdc = GetDC(nullptr);
	if (!hdc)
		return {};
	const int lines = GetDIBits(hdc, hbmp, 0, static_cast<UINT>(h), img.bits(), &bmi, DIB_RGB_COLORS);
	ReleaseDC(nullptr, hdc);
	if (lines == 0)
		return {};

	// Ensure opaque alpha only when Shell thumbnailer leaves all alpha bytes zero
	bool any_nonzero_alpha = false;
	for (int y = 0; y < h && !any_nonzero_alpha; ++y) {
		const auto *row = reinterpret_cast<const uint32_t *>(img.constScanLine(y));
		for (int x = 0; x < w; ++x) {
			if ((row[x] & 0xFF000000u) != 0) {
				any_nonzero_alpha = true;
				break;
			}
		}
	}
	if (!any_nonzero_alpha) {
		for (int y = 0; y < h; ++y) {
			auto *row = reinterpret_cast<uint32_t *>(img.scanLine(y));
			for (int x = 0; x < w; ++x)
				row[x] |= 0xFF000000u;
		}
	}

	return scale_thumbnail_192x108(img);
}

void probe_audio_lufs_mf(const std::wstring &wpath, int64_t duration_ms, int32_t &out_lufs_x100, bool &out_lufs_valid,
			 bool &out_lufs_attempted)
{
	out_lufs_attempted = true;
	out_lufs_valid = false;
	out_lufs_x100 = 0;

	if (wpath.empty())
		return;

	IMFSourceReader *reader = nullptr;
	if (FAILED(MFCreateSourceReaderFromURL(wpath.c_str(), nullptr, &reader)) || !reader)
		return;

	auto cleanup_reader = [&]() {
		if (reader) {
			reader->Release();
			reader = nullptr;
		}
	};

	reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
	if (FAILED(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE))) {
		cleanup_reader();
		return;
	}

	IMFMediaType *partial_type = nullptr;
	if (FAILED(MFCreateMediaType(&partial_type)) || !partial_type) {
		cleanup_reader();
		return;
	}
	partial_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
	partial_type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
	const HRESULT hr_type = reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),
							    nullptr, partial_type);
	partial_type->Release();
	if (FAILED(hr_type)) {
		cleanup_reader();
		return;
	}

	uint32_t sample_rate = 48000;
	uint32_t channels = 2;
	auto read_actual_audio_format = [&]() {
		IMFMediaType *actual = nullptr;
		if (SUCCEEDED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),
							    &actual)) &&
		    actual) {
			UINT32 sr = 0;
			UINT32 ch = 0;
			if (SUCCEEDED(actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sr)) && sr >= 8000)
				sample_rate = sr;
			if (SUCCEEDED(actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch)) && ch >= 1)
				channels = std::min<uint32_t>(ch, static_cast<uint32_t>(SM_LOUDNESS_MAX_CHANNELS));
			actual->Release();
		}
	};
	read_actual_audio_format();

	sm_lufs_integrator_t integrator;
	integrator.reset(sample_rate, channels);

	auto decode_window = [&](int64_t seek_ms, int64_t max_window_ms) {
		if (seek_ms > 0) {
			PROPVARIANT pos;
			PropVariantInit(&pos);
			pos.vt = VT_I8;
			pos.hVal.QuadPart = seek_ms * 10000LL;
			const HRESULT shr = reader->SetCurrentPosition(GUID_NULL, pos);
			PropVariantClear(&pos);
			if (FAILED(shr))
				return;
		}
		integrator.start_new_segment();

		const uint64_t max_frames =
			(max_window_ms > 0) ? (static_cast<uint64_t>(sample_rate) * static_cast<uint64_t>(max_window_ms) / 1000ULL)
					    : (static_cast<uint64_t>(sample_rate) * 900ULL); // safety cap 15 min
		uint64_t window_frames = 0;

		while (window_frames < max_frames) {
			DWORD stream_idx = 0;
			DWORD flags = 0;
			LONGLONG ts = 0;
			IMFSample *sample = nullptr;
			const HRESULT rhr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM),
							       0, &stream_idx, &flags, &ts, &sample);
			if (FAILED(rhr))
				break;
			if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0) {
				const uint32_t prev_sr = sample_rate;
				const uint32_t prev_ch = channels;
				read_actual_audio_format();
				if (sample_rate != prev_sr || channels != prev_ch)
					integrator.reset(sample_rate, channels);
			}
			if (sample) {
				IMFMediaBuffer *buf = nullptr;
				if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf) {
					BYTE *ptr = nullptr;
					DWORD cur_len = 0;
					if (SUCCEEDED(buf->Lock(&ptr, nullptr, &cur_len)) && ptr && cur_len > 0) {
						const size_t bytes_per_frame =
							static_cast<size_t>(channels) * sizeof(float);
						if (bytes_per_frame > 0) {
							const size_t frames = static_cast<size_t>(cur_len) / bytes_per_frame;
							if (frames > 0) {
								integrator.process_interleaved(
									reinterpret_cast<const float *>(ptr), frames);
								window_frames += frames;
							}
						}
						buf->Unlock();
					}
					buf->Release();
				}
				sample->Release();
			}
			if ((flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0)
				break;
		}
	};

	if (duration_ms > 600000) {
		// Distributed multi-window sampling for >10 minute clips so probe queue stays snappy
		static constexpr int kWindows = 6;
		const int64_t span = std::max<int64_t>(1, duration_ms - 16000);
		for (int i = 0; i < kWindows; ++i) {
			const int64_t pos_ms = (span * i) / (kWindows - 1);
			decode_window(pos_ms, 15000);
		}
	} else {
		decode_window(0, 0);
	}

	cleanup_reader();

	const double lufs = integrator.finalize_lufs();
	if (lufs > SM_LUFS_INVALID + 1.0 && std::isfinite(lufs)) {
		out_lufs_valid = true;
		out_lufs_x100 = static_cast<int32_t>(std::llround(lufs * 100.0));
	}
}

#endif

sm_media_probe_result_t probe_media_file(const std::string &file_path, int64_t trim_in_ms, bool need_thumbnail,
					 const std::string &disk_cache_dir, uint32_t &disk_writes_since_prune)
{
	(void)trim_in_ms;
	sm_media_probe_result_t out;
	out.thumbnail_attempted = need_thumbnail;

	const bool is_img = is_image_extension_local(file_path);
	uint64_t file_size = 0;
	int64_t mtime_sec = 0;
	const bool file_ok = is_img ? query_file_stat(file_path, file_size, mtime_sec)
				    : (sm_video_validate_file(file_path, true).valid &&
				       query_file_stat(file_path, file_size, mtime_sec));
	if (!file_ok) {
		out.state = sm_probe_state_t::Missing;
		return out;
	}

	out.state = sm_probe_state_t::Ready;

	// 0. Check persistent disk cache first (validated by file_size + mtime + cache_ver)
	std::string hash_key;
	if (!disk_cache_dir.empty()) {
		hash_key = sm_probe_disk_cache_hash(file_path);
		sm_probe_disk_meta_t cached_meta;
		if (sm_probe_disk_cache_read_meta(disk_cache_dir, hash_key, cached_meta) &&
		    cached_meta.file_size == file_size && cached_meta.mtime_sec == mtime_sec &&
		    cached_meta.cache_ver >= kProbeDiskCacheVersion) {
			out.duration_ms = cached_meta.duration_ms;
			out.video_width = cached_meta.video_width;
			out.video_height = cached_meta.video_height;
			out.fps_x100 = cached_meta.fps_x100;
			out.lufs_valid = cached_meta.lufs_valid;
			out.lufs_attempted = cached_meta.lufs_attempted;
			out.lufs_x100 = cached_meta.lufs_x100;
			if (!need_thumbnail) {
				return out;
			}
#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
			const std::filesystem::path png_path =
				sm_path_from_utf8(disk_cache_dir) / (hash_key + ".png");
			std::error_code ec;
			if (std::filesystem::exists(png_path, ec) && !ec) {
				QImage loaded(QString::fromUtf8(sm_path_to_utf8(png_path).c_str()));
				if (!loaded.isNull()) {
					loaded.setDevicePixelRatio(2.0);
					out.thumbnail = std::move(loaded);
					cached_meta.last_access_sec = current_unix_seconds();
					sm_probe_disk_cache_write_meta(disk_cache_dir, hash_key, cached_meta);
					return out;
				}
			}
#else
			return out;
#endif
		}
	}

	// 1. Fast image path (Qt QImage / QImageReader direct load — crisp alpha & zero COM cost)
	if (is_img) {
#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
		const QString qpath = QString::fromUtf8(file_path.c_str());
		if (need_thumbnail) {
			QImage raw(qpath);
			if (!raw.isNull()) {
				out.video_width = static_cast<uint32_t>(std::max(0, raw.width()));
				out.video_height = static_cast<uint32_t>(std::max(0, raw.height()));
				out.thumbnail = scale_thumbnail_192x108(raw);
			}
		} else {
			QImageReader reader(qpath);
			const QSize sz = reader.size();
			if (sz.isValid()) {
				out.video_width = static_cast<uint32_t>(std::max(0, sz.width()));
				out.video_height = static_cast<uint32_t>(std::max(0, sz.height()));
			}
		}
#endif
	} else {
#if defined(_WIN32) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
		// Windows Shell parsing APIs reject forward slashes ('/') with E_INVALIDARG
		std::filesystem::path native_path = sm_path_from_utf8(file_path);
		native_path.make_preferred();
		std::wstring wpath = native_path.wstring();
		std::replace(wpath.begin(), wpath.end(), L'/', L'\\');
		if (!wpath.empty()) {
			// Duration, Resolution & FPS via Windows Property System (single IPropertyStore open)
			IPropertyStore *store = nullptr;
			if (SUCCEEDED(SHGetPropertyStoreFromParsingName(wpath.c_str(), nullptr, GPS_DEFAULT,
									IID_PPV_ARGS(&store))) &&
			    store) {
				auto read_prop = [&](const PROPERTYKEY &key, auto &&fn) {
					PROPVARIANT pv;
					PropVariantInit(&pv);
					if (SUCCEEDED(store->GetValue(key, &pv)))
						fn(pv);
					PropVariantClear(&pv);
				};
				read_prop(PKEY_Media_Duration, [&](const PROPVARIANT &pv) {
					if (pv.vt == VT_UI8 && pv.uhVal.QuadPart > 0)
						out.duration_ms = static_cast<int64_t>(pv.uhVal.QuadPart / 10000ULL);
					else if (pv.vt == VT_I8 && pv.hVal.QuadPart > 0)
						out.duration_ms = static_cast<int64_t>(pv.hVal.QuadPart / 10000LL);
				});
				read_prop(PKEY_Video_FrameWidth, [&](const PROPVARIANT &pv) {
					if (pv.vt == VT_UI4)
						out.video_width = pv.ulVal;
					else if (pv.vt == VT_I4 && pv.lVal > 0)
						out.video_width = static_cast<uint32_t>(pv.lVal);
				});
				read_prop(PKEY_Video_FrameHeight, [&](const PROPVARIANT &pv) {
					if (pv.vt == VT_UI4)
						out.video_height = pv.ulVal;
					else if (pv.vt == VT_I4 && pv.lVal > 0)
						out.video_height = static_cast<uint32_t>(pv.lVal);
				});
				read_prop(PKEY_Video_FrameRate, [&](const PROPVARIANT &pv) {
					if (pv.vt == VT_UI4 && pv.ulVal > 0)
						out.fps_x100 = (pv.ulVal + 5U) / 10U;
					else if (pv.vt == VT_I4 && pv.lVal > 0)
						out.fps_x100 = (static_cast<uint32_t>(pv.lVal) + 5U) / 10U;
				});
				store->Release();
			}

			// Thumbnail via Windows Shell IShellItemImageFactory (zero FFmpeg DLL coupling)
			if (need_thumbnail) {
				IShellItemImageFactory *factory = nullptr;
				if (SUCCEEDED(SHCreateItemFromParsingName(wpath.c_str(), nullptr,
									  IID_PPV_ARGS(&factory))) &&
				    factory) {
					HBITMAP hbmp = nullptr;
					const SIZE sz{240, 135};
					HRESULT hr = factory->GetImage(
						sz, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &hbmp);
					if (FAILED(hr) || !hbmp) {
						hr = factory->GetImage(sz, SIIGBF_RESIZETOFIT | SIIGBF_BIGGERSIZEOK,
								       &hbmp);
					}
					if (SUCCEEDED(hr) && hbmp) {
						out.thumbnail = hbitmap_to_qimage(hbmp);
						DeleteObject(hbmp);
					}
					factory->Release();
				}
			}

			probe_audio_lufs_mf(wpath, out.duration_ms, out.lufs_x100, out.lufs_valid,
					    out.lufs_attempted);
		}
#endif
	}

	// 2. Persist fresh probe result to disk cache
	if (!disk_cache_dir.empty() && !hash_key.empty()) {
		sm_probe_disk_meta_t meta;
		meta.file_size = file_size;
		meta.mtime_sec = mtime_sec;
		meta.duration_ms = out.duration_ms;
		meta.video_width = out.video_width;
		meta.video_height = out.video_height;
		meta.fps_x100 = out.fps_x100;
		meta.lufs_valid = out.lufs_valid;
		meta.lufs_attempted = out.lufs_attempted;
		meta.lufs_x100 = out.lufs_x100;
		meta.cache_ver = kProbeDiskCacheVersion;
		meta.last_access_sec = current_unix_seconds();
		if (sm_probe_disk_cache_write_meta(disk_cache_dir, hash_key, meta)) {
#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
			if (!out.thumbnail.isNull()) {
				const std::filesystem::path png_path =
					sm_path_from_utf8(disk_cache_dir) / (hash_key + ".png");
				out.thumbnail.save(QString::fromUtf8(sm_path_to_utf8(png_path).c_str()), "PNG");
			}
#endif
			++disk_writes_since_prune;
			if (disk_writes_since_prune >= kDiskCachePruneInterval) {
				disk_writes_since_prune = 0;
				sm_probe_disk_cache_prune(disk_cache_dir, kDiskCacheMaxEntries);
			}
		}
	}

	return out;
}

} // namespace

std::string sm_probe_disk_cache_hash(const std::string &file_path)
{
	const std::string norm = sm_playlist_normalize_path_key(file_path);
	uint64_t h = 14695981039346656037ULL;
	for (unsigned char c : norm) {
		h ^= static_cast<uint64_t>(c);
		h *= 1099511628211ULL;
	}
	char buf[24];
	std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
	return std::string(buf);
}

bool sm_probe_disk_cache_read_meta(const std::string &cache_dir_utf8, const std::string &hash_key,
				   sm_probe_disk_meta_t &out_meta)
{
	if (cache_dir_utf8.empty() || hash_key.empty())
		return false;
	const std::filesystem::path meta_path = sm_path_from_utf8(cache_dir_utf8) / (hash_key + ".meta");
	std::ifstream ifs(meta_path);
	if (!ifs.is_open())
		return false;

	sm_probe_disk_meta_t parsed;
	bool saw_size = false;
	bool saw_mtime = false;
	std::string line;
	while (std::getline(ifs, line)) {
		const size_t eq = line.find('=');
		if (eq == std::string::npos)
			continue;
		const std::string k = line.substr(0, eq);
		const std::string v = line.substr(eq + 1);
		try {
			if (k == "size") {
				parsed.file_size = std::stoull(v);
				saw_size = true;
			} else if (k == "mtime") {
				parsed.mtime_sec = std::stoll(v);
				saw_mtime = true;
			} else if (k == "duration_ms") {
				parsed.duration_ms = std::stoll(v);
			} else if (k == "width") {
				parsed.video_width = static_cast<uint32_t>(std::stoul(v));
			} else if (k == "height") {
				parsed.video_height = static_cast<uint32_t>(std::stoul(v));
			} else if (k == "fps_x100") {
				parsed.fps_x100 = static_cast<uint32_t>(std::stoul(v));
			} else if (k == "lufs_valid") {
				parsed.lufs_valid = (std::stoi(v) != 0);
			} else if (k == "lufs_attempted") {
				parsed.lufs_attempted = (std::stoi(v) != 0);
			} else if (k == "lufs_x100") {
				parsed.lufs_x100 = static_cast<int32_t>(std::stoi(v));
			} else if (k == "cache_ver") {
				parsed.cache_ver = std::stoi(v);
			} else if (k == "accessed") {
				parsed.last_access_sec = std::stoll(v);
			}
		} catch (...) {
			return false;
		}
	}
	if (!saw_size || !saw_mtime)
		return false;
	out_meta = parsed;
	return true;
}

bool sm_probe_disk_cache_write_meta(const std::string &cache_dir_utf8, const std::string &hash_key,
				    const sm_probe_disk_meta_t &meta)
{
	if (cache_dir_utf8.empty() || hash_key.empty())
		return false;
	std::error_code ec;
	const std::filesystem::path dir_path = sm_path_from_utf8(cache_dir_utf8);
	std::filesystem::create_directories(dir_path, ec);
	if (ec)
		return false;

	const std::filesystem::path meta_path = dir_path / (hash_key + ".meta");
	std::ofstream ofs(meta_path, std::ios::binary | std::ios::trunc);
	if (!ofs.is_open())
		return false;
	ofs << "size=" << meta.file_size << "\n"
	    << "mtime=" << meta.mtime_sec << "\n"
	    << "duration_ms=" << meta.duration_ms << "\n"
	    << "width=" << meta.video_width << "\n"
	    << "height=" << meta.video_height << "\n"
	    << "fps_x100=" << meta.fps_x100 << "\n"
	    << "lufs_valid=" << (meta.lufs_valid ? 1 : 0) << "\n"
	    << "lufs_attempted=" << (meta.lufs_attempted ? 1 : 0) << "\n"
	    << "lufs_x100=" << meta.lufs_x100 << "\n"
	    << "cache_ver=" << meta.cache_ver << "\n"
	    << "accessed=" << meta.last_access_sec << "\n";
	return ofs.good();
}

size_t sm_probe_disk_cache_prune(const std::string &cache_dir_utf8, size_t max_entries)
{
	if (cache_dir_utf8.empty() || max_entries == 0)
		return 0;
	std::error_code ec;
	const std::filesystem::path dir_path = sm_path_from_utf8(cache_dir_utf8);
	if (!std::filesystem::exists(dir_path, ec) || ec)
		return 0;

	struct cache_entry_t {
		std::string stem;
		int64_t accessed = 0;
	};
	std::vector<cache_entry_t> entries;
	for (const auto &it : std::filesystem::directory_iterator(dir_path, ec)) {
		if (ec)
			break;
		std::error_code entry_ec;
		if (!it.is_regular_file(entry_ec) || entry_ec)
			continue;
		const std::filesystem::path p = it.path();
		if (p.extension() != ".meta")
			continue;
		const std::string stem = sm_path_to_utf8(p.stem());
		sm_probe_disk_meta_t m;
		int64_t acc = 0;
		if (sm_probe_disk_cache_read_meta(cache_dir_utf8, stem, m))
			acc = m.last_access_sec;
		entries.push_back({stem, acc});
	}

	if (entries.size() <= max_entries)
		return 0;

	std::sort(entries.begin(), entries.end(), [](const cache_entry_t &a, const cache_entry_t &b) {
		if (a.accessed != b.accessed)
			return a.accessed < b.accessed;
		return a.stem < b.stem;
	});

	const size_t to_remove = entries.size() - max_entries;
	size_t removed = 0;
	for (size_t i = 0; i < to_remove; ++i) {
		std::error_code rm_ec;
		std::filesystem::remove(dir_path / (entries[i].stem + ".meta"), rm_ec);
		std::filesystem::remove(dir_path / (entries[i].stem + ".png"), rm_ec);
		++removed;
	}
	return removed;
}

void sm_probe_disk_cache_clear(const std::string &cache_dir_utf8)
{
	if (cache_dir_utf8.empty())
		return;
	std::error_code ec;
	const std::filesystem::path dir_path = sm_path_from_utf8(cache_dir_utf8);
	if (!std::filesystem::exists(dir_path, ec) || ec)
		return;
	for (const auto &it : std::filesystem::directory_iterator(dir_path, ec)) {
		if (ec)
			break;
		const std::filesystem::path ext = it.path().extension();
		if (ext == ".meta" || ext == ".png") {
			std::error_code rm_ec;
			std::filesystem::remove(it.path(), rm_ec);
		}
	}
}

struct sm_media_probe_cache_t::impl_t {
	mutable std::mutex mutex;
	std::mutex disk_mutex;
	std::condition_variable cv;
	std::unordered_map<std::string, sm_media_probe_result_t> cache;
	std::unordered_map<std::string, int64_t> duration_by_path;
	std::unordered_map<std::string, sm_probe_state_t> state_by_path;
	struct lufs_cache_entry_t {
		bool valid = false;
		bool attempted = false;
		int32_t x100 = 0;
	};
	std::unordered_map<std::string, lufs_cache_entry_t> lufs_by_path;
	std::unordered_set<std::string> queued_keys;
	std::deque<sm_probe_job_t> queue;
	std::string disk_cache_dir;
	uint32_t disk_writes_since_prune = 0;
	uint64_t invalidation_epoch = 0;
	std::atomic<uint64_t> revision{0};
	bool stop_requested = false;
	bool worker_started = false;
	std::thread worker;

	void ensure_worker_locked()
	{
		if (worker_started || stop_requested)
			return;
		worker_started = true;
		worker = std::thread([this]() { worker_loop(); });
	}

	void worker_loop()
	{
#if defined(_WIN32) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
		const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
		const HRESULT mf_hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
#endif
		for (;;) {
			sm_probe_job_t job;
			std::string cache_dir_copy;
			uint64_t job_epoch = 0;
			{
				std::unique_lock<std::mutex> lock(mutex);
				cv.wait(lock, [this]() { return stop_requested || !queue.empty(); });
				if (stop_requested)
					break;
				job = std::move(queue.front());
				queue.pop_front();
				cache_dir_copy = disk_cache_dir;
				job_epoch = invalidation_epoch;
			}

			sm_media_probe_result_t result;
			{
				std::lock_guard<std::mutex> dlock(disk_mutex);
				result = probe_media_file(job.file_path, job.trim_in_ms, job.need_thumbnail,
							  cache_dir_copy, disk_writes_since_prune);
			}
			const std::string norm_path = sm_playlist_normalize_path_key(job.file_path);

			{
				std::lock_guard<std::mutex> lock(mutex);
				queued_keys.erase(job.cache_key);
				if (!stop_requested && job_epoch == invalidation_epoch) {
					bool changed = true;
					auto existing = cache.find(job.cache_key);
					if (existing != cache.end()) {
						const sm_media_probe_result_t &prev = existing->second;
#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
						if (!job.need_thumbnail && prev.thumbnail_attempted &&
						    !prev.thumbnail.isNull()) {
							result.thumbnail = prev.thumbnail;
							result.thumbnail_attempted = true;
						}
						const bool thumb_changed =
							(prev.thumbnail.isNull() != result.thumbnail.isNull());
#else
						const bool thumb_changed = false;
#endif
						changed = (prev.state != result.state ||
							   prev.duration_ms != result.duration_ms ||
							   prev.video_width != result.video_width ||
							   prev.video_height != result.video_height ||
							   prev.fps_x100 != result.fps_x100 ||
							   prev.lufs_valid != result.lufs_valid ||
							   prev.lufs_attempted != result.lufs_attempted ||
							   prev.lufs_x100 != result.lufs_x100 || thumb_changed);
					}
					cache[job.cache_key] = std::move(result);
					state_by_path[norm_path] = cache[job.cache_key].state;
					if (cache[job.cache_key].duration_ms > 0)
						duration_by_path[norm_path] = cache[job.cache_key].duration_ms;
					lufs_by_path[norm_path] = {cache[job.cache_key].lufs_valid,
								   cache[job.cache_key].lufs_attempted,
								   cache[job.cache_key].lufs_x100};
					if (changed)
						revision.fetch_add(1, std::memory_order_relaxed);
				}
			}
		}
#if defined(_WIN32) && defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
		if (SUCCEEDED(mf_hr))
			MFShutdown();
		if (SUCCEEDED(com_hr))
			CoUninitialize();
#endif
	}
};

sm_media_probe_cache_t &sm_media_probe_cache_t::instance()
{
	static sm_media_probe_cache_t inst;
	return inst;
}

sm_media_probe_cache_t::sm_media_probe_cache_t() : impl_(new impl_t()) {}

sm_media_probe_cache_t::~sm_media_probe_cache_t()
{
	shutdown();
	delete impl_;
	impl_ = nullptr;
}

void sm_media_probe_cache_t::set_disk_cache_directory(const std::string &dir_utf8)
{
	if (!impl_)
		return;
	std::lock_guard<std::mutex> lock(impl_->mutex);
	impl_->disk_cache_dir = dir_utf8;
}

sm_media_probe_result_t sm_media_probe_cache_t::request_or_get(const std::string &file_path, int64_t trim_in_ms,
							       bool need_thumbnail)
{
	if (!impl_ || file_path.empty()) {
		sm_media_probe_result_t missing;
		missing.state = sm_probe_state_t::Missing;
		return missing;
	}

	const std::string key = build_cache_key(file_path, trim_in_ms);
	std::lock_guard<std::mutex> lock(impl_->mutex);
	if (impl_->stop_requested)
		return {};

	auto it = impl_->cache.find(key);
	if (it != impl_->cache.end()) {
#if defined(SM_HAS_QT) && !defined(SM_STANDALONE_TESTS)
		const bool missing_thumb =
			(need_thumbnail && it->second.state == sm_probe_state_t::Ready &&
			 !it->second.thumbnail_attempted && it->second.thumbnail.isNull());
		if (missing_thumb && impl_->queued_keys.find(key) == impl_->queued_keys.end()) {
			impl_->ensure_worker_locked();
			impl_->queued_keys.insert(key);
			impl_->queue.push_back({key, file_path, trim_in_ms, true});
			impl_->cv.notify_one();
		}
#endif
		return it->second;
	}

	if (impl_->queued_keys.find(key) == impl_->queued_keys.end()) {
		impl_->ensure_worker_locked();
		impl_->queued_keys.insert(key);
		impl_->queue.push_back({key, file_path, trim_in_ms, need_thumbnail});
		impl_->cv.notify_one();
	}

	return {};
}

int64_t sm_media_probe_cache_t::cached_duration_ms(const std::string &file_path) const
{
	if (!impl_ || file_path.empty())
		return 0;
	const std::string norm = sm_playlist_normalize_path_key(file_path);
	std::lock_guard<std::mutex> lock(impl_->mutex);
	const auto it = impl_->duration_by_path.find(norm);
	return (it != impl_->duration_by_path.end()) ? it->second : 0;
}

sm_probe_state_t sm_media_probe_cache_t::cached_state(const std::string &file_path) const
{
	if (!impl_ || file_path.empty())
		return sm_probe_state_t::Missing;
	const std::string norm = sm_playlist_normalize_path_key(file_path);
	std::lock_guard<std::mutex> lock(impl_->mutex);
	const auto it = impl_->state_by_path.find(norm);
	return (it != impl_->state_by_path.end()) ? it->second : sm_probe_state_t::Pending;
}

bool sm_media_probe_cache_t::cached_lufs(const std::string &file_path, double *out_lufs, bool *out_attempted) const
{
	if (out_lufs)
		*out_lufs = 0.0;
	if (out_attempted)
		*out_attempted = false;
	if (!impl_ || file_path.empty())
		return false;
	const std::string norm = sm_playlist_normalize_path_key(file_path);
	std::lock_guard<std::mutex> lock(impl_->mutex);
	const auto it = impl_->lufs_by_path.find(norm);
	if (it == impl_->lufs_by_path.end())
		return false;
	if (out_attempted)
		*out_attempted = it->second.attempted;
	if (!it->second.valid)
		return false;
	if (out_lufs)
		*out_lufs = static_cast<double>(it->second.x100) / 100.0;
	return true;
}

uint64_t sm_media_probe_cache_t::revision() const
{
	return impl_ ? impl_->revision.load(std::memory_order_relaxed) : 0;
}

void sm_media_probe_cache_t::invalidate_all()
{
	if (!impl_)
		return;
	std::string cache_dir_copy;
	{
		std::lock_guard<std::mutex> lock(impl_->mutex);
		++impl_->invalidation_epoch;
		impl_->cache.clear();
		impl_->duration_by_path.clear();
		impl_->state_by_path.clear();
		impl_->lufs_by_path.clear();
		impl_->queued_keys.clear();
		impl_->queue.clear();
		cache_dir_copy = impl_->disk_cache_dir;
		impl_->revision.fetch_add(1, std::memory_order_relaxed);
	}
	if (!cache_dir_copy.empty()) {
		std::lock_guard<std::mutex> dlock(impl_->disk_mutex);
		sm_probe_disk_cache_clear(cache_dir_copy);
	}
}

void sm_media_probe_cache_t::shutdown()
{
	if (!impl_)
		return;
	std::thread to_join;
	{
		std::lock_guard<std::mutex> lock(impl_->mutex);
		impl_->stop_requested = true;
		impl_->queue.clear();
		impl_->queued_keys.clear();
		impl_->cv.notify_all();
		if (impl_->worker.joinable())
			to_join = std::move(impl_->worker);
	}
	if (to_join.joinable())
		to_join.join();
}

} // namespace sm
