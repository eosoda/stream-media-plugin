/*
StreamMedia Engine - Browser Layer Unit Tests
*/

#include "browser/browser-layer.h"

#include <iostream>
#include <string>

using namespace sm;

#define SM_CHECK(expr)                                                                                               \
	do {                                                                                                         \
		if (!(expr)) {                                                                                       \
			std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> " << #expr << "\n";           \
			return 1;                                                                                    \
		}                                                                                                    \
	} while (false)

int main()
{
	sm_browser_layer_t browser;
	int change_count = 0;
	browser.set_on_state_changed([&](const sm_browser_status_t &) { ++change_count; });

	// 1. Default reference config: 1920x1080, transparency enabled, zero margins, audio disabled
	const sm_browser_status_t initial = browser.get_status();
	SM_CHECK(initial.enabled);
	SM_CHECK(initial.visible);
	SM_CHECK(initial.auto_resolution);
	SM_CHECK(initial.width == 1920);
	SM_CHECK(initial.height == 1080);
	SM_CHECK(initial.transparent);
	SM_CHECK(!initial.audio_enabled);
	SM_CHECK(initial.fps == 30);
	SM_CHECK(initial.css.find("rgba(0, 0, 0, 0)") != std::string::npos);
	SM_CHECK(initial.css.find("margin: 0") != std::string::npos);
	SM_CHECK(initial.css.find("padding: 0") != std::string::npos);

	// 2. Canvas automatic resolution adaptation
	browser.sync_canvas_size(2560, 1440);
	SM_CHECK(browser.effective_width() == 2560);
	SM_CHECK(browser.effective_height() == 1440);

	// Manual resolution mode decouples from canvas size changes
	sm_browser_settings_t manual_cfg;
	manual_cfg.auto_resolution = false;
	manual_cfg.width = 1280;
	manual_cfg.height = 720;
	manual_cfg.fps = 200; // clamps to 120
	manual_cfg.transparent = false;
	browser.apply_settings(manual_cfg);
	SM_CHECK(browser.get_status().fps == 120);
	SM_CHECK(browser.get_status().css.find("rgba(0, 0, 0, 0)") == std::string::npos);
	SM_CHECK(browser.get_status().css.find("margin: 0") != std::string::npos);

	browser.sync_canvas_size(3840, 2160);
	SM_CHECK(browser.effective_width() == 1280);
	SM_CHECK(browser.effective_height() == 720);

	// 3. External URL vs Local HTML file detection
	SM_CHECK(sm_browser_looks_like_url("https://overlay.example.com/hud"));
	SM_CHECK(sm_browser_looks_like_url("http://localhost:3000/alert"));
	SM_CHECK(!sm_browser_looks_like_url("C:\\overlays\\hud.html"));

	browser.set_url("https://example.com/scoreboard");
	SM_CHECK(!browser.get_status().is_local_file);
	SM_CHECK(browser.get_status().url == "https://example.com/scoreboard");

	browser.set_url("C:\\overlays\\scoreboard.html");
	SM_CHECK(browser.get_status().is_local_file);
	SM_CHECK(browser.get_status().local_file == "C:\\overlays\\scoreboard.html");

	browser.set_local_file("/var/overlays/lower-third.html");
	SM_CHECK(browser.get_status().is_local_file);
	SM_CHECK(browser.get_status().local_file == "/var/overlays/lower-third.html");

	// 4. Visibility & reload independence
	browser.set_visible(false);
	SM_CHECK(!browser.get_status().visible);
	SM_CHECK(browser.get_status().enabled);

	SM_CHECK(browser.reload());
	SM_CHECK(browser.reload());
	SM_CHECK(browser.get_status().reload_count == 2);
	SM_CHECK(change_count > 0);

	// 5. JavaScript event JSON serialization & dispatch
	{
		sm_browser_js_event_t ev;
		ev.item_id = "id\"1";
		ev.title = "Intro\nTest";
		ev.file_path = "C:\\Videos\\intro.mp4";
		ev.state = "PLAYING";
		ev.position_ms = 1500;
		ev.duration_ms = 10000;
		ev.remaining_ms = 8500;
		ev.trim_in_ms = 500;
		ev.trim_out_ms = 9000;
		ev.loop = true;
		ev.note = "Bloco \"A\"";
		ev.color_tag = static_cast<int>(sm_item_color_t::SM_COLOR_BLUE);
		ev.color_hex = sm_item_color_hex(sm_item_color_t::SM_COLOR_BLUE);
		ev.in_program = true;
		ev.next_title = "Vinheta Final";

		const std::string payload = sm_browser_build_js_event_json(ev);
		SM_CHECK(payload.find("\"itemId\":\"id\\\"1\"") != std::string::npos);
		SM_CHECK(payload.find("\"title\":\"Intro\\nTest\"") != std::string::npos);
		SM_CHECK(payload.find("\"state\":\"PLAYING\"") != std::string::npos);
		SM_CHECK(payload.find("\"positionMs\":1500") != std::string::npos);
		SM_CHECK(payload.find("\"remainingMs\":8500") != std::string::npos);
		SM_CHECK(payload.find("\"loop\":true") != std::string::npos);
		SM_CHECK(payload.find("\"note\":\"Bloco \\\"A\\\"\"") != std::string::npos);
		SM_CHECK(payload.find("\"colorTag\":1") != std::string::npos);
		SM_CHECK(payload.find("\"colorHex\":\"#3b82f6\"") != std::string::npos);
		SM_CHECK(payload.find("\"inProgram\":true") != std::string::npos);
		SM_CHECK(payload.find("\"nextTitle\":\"Vinheta Final\"") != std::string::npos);

		SM_CHECK(browser.dispatch_js_event("streammedia:cue", payload));
		SM_CHECK(browser.dispatched_event_count() == 1);
		SM_CHECK(browser.last_dispatched_event_name() == "streammedia:cue");
		SM_CHECK(browser.last_dispatched_event_payload() == payload);
	}

	// 6. Re-entrant callback safety (same-thread queries inside on_state_changed must never deadlock)
	{
		sm_browser_layer_t reentrant_browser;
		int reentrant_callbacks = 0;
		bool reentrant_ok = true;
		reentrant_browser.set_on_state_changed([&](const sm_browser_status_t &st) {
			++reentrant_callbacks;
			const sm_browser_status_t cur = reentrant_browser.get_status();
			if (cur.visible != st.visible || reentrant_browser.effective_width() <= 0 ||
			    reentrant_browser.effective_height() <= 0) {
				reentrant_ok = false;
			}
		});
		sm_browser_settings_t cfg;
		cfg.url = "https://example.com/overlay";
		reentrant_browser.apply_settings(cfg);
		reentrant_browser.set_visible(false);
		reentrant_browser.set_url("https://example.com/updated");
		reentrant_browser.reload();
		SM_CHECK(reentrant_ok);
		SM_CHECK(reentrant_callbacks == 4);
	}

	std::cout << "[PASS] browser-tests\n";
	return 0;
}
