/*
StreamMedia Engine - Browser Layer Unit Tests
*/

#include "browser/browser-layer.h"
#include "overlay/overlay-template.h"
#include "settings/settings.h"

#include <filesystem>
#include <fstream>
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
		SM_CHECK(reentrant_browser.content_generation() >= 2);
	}

	// 7. Overlay Template manifest parsing (inline HTML + invalid cases)
	{
		const std::string valid_html = R"(<!DOCTYPE html><html><head>
			<script id="sm-template-manifest" type="application/json">
			{
				"id": "tpl_test_news",
				"name": "GC Teste",
				"version": "1.0.0",
				"defaultStartBehavior": "auto_show",
				"defaultAutoHideSec": 8,
				"defaultHideOnStop": true,
				"slots": [
					{
						"key": "entrevistado",
						"label": "Entrevistado",
						"displayFormat": "{nome} — {profissao}",
						"subfields": [
							{ "key": "nome", "label": "Nome", "type": "text", "required": true },
							{ "key": "profissao", "label": "Profissão", "type": "text" }
						]
					},
					{
						"key": "materia",
						"label": "Matéria",
						"displayFormat": "{titulo}",
						"subfields": [
							{ "key": "titulo", "label": "Título", "type": "text", "required": true }
						]
					}
				],
				"options": [
					{ "key": "accentColor", "label": "Cor", "type": "color", "default": "#2563eb" },
					{ "key": "align", "label": "Alinhamento", "type": "select", "default": "left",
					  "options": [{ "value": "left", "label": "Esquerda" }, { "value": "right", "label": "Direita" }] }
				]
			}
			</script>
		</head><body></body></html>)";

		sm_overlay_template_def_t def;
		std::string err;
		SM_CHECK(sm_template_parse_manifest_from_html(valid_html, &def, &err));
		SM_CHECK(def.id == "tpl_test_news");
		SM_CHECK(def.name == "GC Teste");
		SM_CHECK(def.default_start_behavior == sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW);
		SM_CHECK(def.default_auto_hide_sec == 8);
		SM_CHECK(def.slot_list.size() == 2);
		SM_CHECK(def.slot_list[0].key == "entrevistado");
		SM_CHECK(def.slot_list[0].subfields.size() == 2);
		SM_CHECK(def.options.size() == 2);
		SM_CHECK(def.options[1].select_options.size() == 2);

		sm_overlay_template_def_t bad_def;
		SM_CHECK(!sm_template_parse_manifest_from_html("<html><body>No manifest</body></html>", &bad_def, &err));
		SM_CHECK(!sm_template_parse_manifest_from_html(
			"<script id=\"sm-template-manifest\">{invalid json</script>", &bad_def, &err));
	}

	// 8. Built-in base template discovery & validation (data/templates/news-gc-lower-third.html)
	{
		namespace fs = std::filesystem;
		std::string found_dir;
#if defined(SM_SOURCE_DIR)
		{
			const fs::path cand = fs::path(SM_SOURCE_DIR) / "data" / "templates";
			if (fs::exists(cand / "news-gc-lower-third.html"))
				found_dir = sm_path_to_utf8(cand);
		}
#endif
		if (found_dir.empty()) {
			fs::path probe = fs::current_path();
			for (int up = 0; up < 5; ++up) {
				const fs::path cand = probe / "data" / "templates";
				if (fs::exists(cand / "news-gc-lower-third.html")) {
					found_dir = sm_path_to_utf8(cand);
					break;
				}
				if (!probe.has_parent_path())
					break;
				probe = probe.parent_path();
			}
		}
		SM_CHECK(!found_dir.empty());
		const auto builtins = sm_template_discover_builtins(found_dir);
		SM_CHECK(builtins.size() >= 5);
		const sm_overlay_template_def_t *news = sm_template_find_by_id(builtins, SM_BUILTIN_NEWS_GC_TEMPLATE_ID);
		SM_CHECK(news != nullptr);
		SM_CHECK(news->is_builtin);
		SM_CHECK(news->slot_list.size() == 2);
		SM_CHECK(news->slot_list[0].key == "entrevistado");
		SM_CHECK(news->slot_list[1].key == "materia");
		SM_CHECK(news->options.size() >= 3);

		// Verify all 4 new v1.5.0 native templates are discovered and parsed cleanly
		SM_CHECK(sm_template_find_by_id(builtins, "builtin_breaking_news") != nullptr);
		SM_CHECK(sm_template_find_by_id(builtins, "builtin_corner_bug") != nullptr);
		SM_CHECK(sm_template_find_by_id(builtins, "builtin_speaker_credit") != nullptr);
		SM_CHECK(sm_template_find_by_id(builtins, "builtin_agenda_card") != nullptr);

		// Verify CSV import/export round-trip and sm_template_data_signature link target sensitivity
		sm_template_data_t csv_data;
		const std::string csv_in =
			"slot,label,field1,field2\n"
			"entrevistado,,Maria Silva,Engenheira\n"
			"materia,,Inovacao no Broadcast,AO VIVO\n";
		const int imported = sm_template_import_csv(*news, csv_in, &csv_data, true);
		SM_CHECK(imported == 2);
		SM_CHECK(sm_template_data_total_entries(csv_data) == 2);
		SM_CHECK(sm_template_data_has_any_links(csv_data));

		const std::string csv_out = sm_template_export_csv(*news, csv_data);
		SM_CHECK(csv_out.find("Maria Silva") != std::string::npos);
		SM_CHECK(csv_out.find("Inovacao no Broadcast") != std::string::npos);

		const std::string sig_before = sm_template_data_signature(csv_data);
		csv_data.option_values.push_back({"accentColor", "#ff0000"});
		SM_CHECK(sm_template_data_signature(csv_data) != sig_before);

		// Program start_delay_ms inheritance (item -> source -> 1000ms default) & signature check
		sm_template_data_t src_delay_data;
		sm_template_data_t item_delay_data;
		SM_CHECK(sm_template_resolve_start_delay_ms(news, &src_delay_data, &item_delay_data) ==
			 SM_TPL_DEFAULT_START_DELAY_MS);
		src_delay_data.start_delay_ms = 2500;
		SM_CHECK(sm_template_resolve_start_delay_ms(news, &src_delay_data, &item_delay_data) == 2500);
		item_delay_data.start_delay_ms = 0; // explicit immediate override on item
		SM_CHECK(sm_template_resolve_start_delay_ms(news, &src_delay_data, &item_delay_data) == 0);
		const std::string delay_sig_before = sm_template_data_signature(item_delay_data);
		item_delay_data.start_delay_ms = 1500;
		SM_CHECK(sm_template_data_signature(item_delay_data) != delay_sig_before);

		// Overlay stage decisions: NEVER flash on load unless configured for immediate AUTO_SHOW (delay_ms == 0)
		{
			const auto d_pgm = sm_template_decide_stage_overlay(
				sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW, 3000, 8, true, true);
			SM_CHECK(!d_pgm.show_immediately && !d_pgm.browser_visible);
			SM_CHECK(d_pgm.arm_delay_timer && d_pgm.delay_ms == 3000 && d_pgm.auto_hide_sec == 0);

			for (bool enter : {true, false}) {
				const auto d_prev = sm_template_decide_stage_overlay(
					sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW, 3000, 8, false, enter);
				SM_CHECK(!d_prev.show_immediately && !d_prev.browser_visible && !d_prev.arm_delay_timer);
			}

			const auto d_imm_pgm = sm_template_decide_stage_overlay(
				sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW, 0, 8, true, true);
			SM_CHECK(d_imm_pgm.show_immediately && d_imm_pgm.browser_visible &&
				 !d_imm_pgm.arm_delay_timer && d_imm_pgm.auto_hide_sec == 8);

			const auto d_imm_prev = sm_template_decide_stage_overlay(
				sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW, 0, 8, false, true);
			SM_CHECK(d_imm_prev.show_immediately && d_imm_prev.browser_visible &&
				 !d_imm_prev.arm_delay_timer && d_imm_prev.auto_hide_sec == 0);

			const auto d_cue_stop = sm_template_decide_stage_overlay(
				sm_template_start_behavior_t::SM_TPL_START_AUTO_SHOW, 0, 8, true, false);
			SM_CHECK(!d_cue_stop.show_immediately && !d_cue_stop.browser_visible);

			for (auto beh : {sm_template_start_behavior_t::SM_TPL_START_MANUAL,
					 sm_template_start_behavior_t::SM_TPL_START_ON_CUE}) {
				for (bool in_pgm : {false, true}) {
					const auto d_hid = sm_template_decide_stage_overlay(beh, 0, 8, in_pgm, true);
					SM_CHECK(!d_hid.show_immediately && !d_hid.browser_visible &&
						 !d_hid.arm_delay_timer);
				}
			}
		}
	}

	// 9. Dynamic slot entries, label formatting, optional bidirectional links, toggle off & pre-arm
	{
		sm_template_slot_def_t s_person;
		s_person.key = "entrevistado";
		s_person.label = "Entrevistado";
		s_person.display_format = "{nome} — {profissao}";
		s_person.subfields = {{"nome", "Nome"}, {"profissao", "Profissão"}};

		sm_template_slot_def_t s_mat;
		s_mat.key = "materia";
		s_mat.label = "Matéria";
		s_mat.display_format = "{titulo}";
		s_mat.subfields = {{"titulo", "Título"}};

		sm_overlay_template_def_t tpl;
		tpl.id = SM_BUILTIN_NEWS_GC_TEMPLATE_ID;
		tpl.name = "GC Notícias";
		tpl.slot_list = {s_person, s_mat};
		tpl.options = {{"accentColor", "Cor", sm_template_field_type_t::Color, "", "#2563eb", {}, false}};

		sm_template_entry_t e_jose;
		e_jose.id = "p-jose";
		e_jose.values = {{"nome", "José"}, {"profissao", "Pedreiro"}};
		e_jose.links = {{"materia", "m-pedreiro"}};

		sm_template_entry_t e_ricardo;
		e_ricardo.id = "p-ricardo";
		e_ricardo.values = {{"nome", "Ricardo"}, {"profissao", "Ajudante de pedreiro"}};
		e_ricardo.links = {{"materia", "m-ajudante"}};

		sm_template_entry_t e_solo;
		e_solo.id = "p-solo";
		e_solo.values = {{"nome", "Maria"}}; // no profession, no link

		sm_template_entry_t e_mat1;
		e_mat1.id = "m-pedreiro";
		e_mat1.values = {{"titulo", "Como é o trabalho de um pedreiro"}};

		sm_template_entry_t e_mat2;
		e_mat2.id = "m-ajudante";
		e_mat2.values = {{"titulo", "O que um ajudante de pedreiro faz"}};

		SM_CHECK(sm_template_format_entry_label(&s_person, e_jose) == "José — Pedreiro");
		SM_CHECK(sm_template_format_entry_label(&s_person, e_solo) == "Maria"); // trailing separator cleaned

		sm_template_data_t data;
		data.links_enabled = true;
		data.slot_list = {
			{"entrevistado", {e_jose, e_ricardo, e_solo}, "", false},
			{"materia", {e_mat1, e_mat2}, "", false},
		};

		SM_CHECK(sm_template_data_has_any_links(data));
		SM_CHECK(sm_template_entry_has_links(data, "entrevistado", "p-jose"));
		// Bidirectional reverse check: m-pedreiro is linked back to p-jose!
		SM_CHECK(sm_template_entry_has_links(data, "materia", "m-pedreiro"));
		SM_CHECK(!sm_template_entry_has_links(data, "entrevistado", "p-solo"));

		// Forward link activation: clicking José also activates Matéria 1
		SM_CHECK(sm_template_activate_entry(&data, "entrevistado", "p-jose", true, true));
		SM_CHECK(data.slot_list[0].active_entry_id == "p-jose" && data.slot_list[0].visible);
		SM_CHECK(data.slot_list[1].active_entry_id == "m-pedreiro" && data.slot_list[1].visible);

		// Reverse link activation: clicking Matéria 2 pulls Ricardo automatically
		SM_CHECK(sm_template_activate_entry(&data, "materia", "m-ajudante", true, true));
		SM_CHECK(data.slot_list[0].active_entry_id == "p-ricardo" && data.slot_list[0].visible);
		SM_CHECK(data.slot_list[1].active_entry_id == "m-ajudante" && data.slot_list[1].visible);

		// Live decouple (links_enabled = false): switching matéria does NOT change entrevistado
		data.links_enabled = false;
		SM_CHECK(sm_template_activate_entry(&data, "materia", "m-pedreiro", true, true));
		SM_CHECK(data.slot_list[0].active_entry_id == "p-ricardo" && data.slot_list[0].visible);
		SM_CHECK(data.slot_list[1].active_entry_id == "m-pedreiro" && data.slot_list[1].visible);

		// Toggle off: clicking active slot hides ONLY that slot
		SM_CHECK(sm_template_activate_entry(&data, "entrevistado", "p-ricardo", true, true));
		SM_CHECK(!data.slot_list[0].visible);
		SM_CHECK(data.slot_list[1].visible);

		// Pre-arming (for non-active playlist items): selects entries without setting visible = true
		data.links_enabled = true;
		SM_CHECK(sm_template_clear_slots(&data));
		data.slot_list[0].active_entry_id.clear();
		data.slot_list[1].active_entry_id.clear();
		SM_CHECK(sm_template_arm_entry(&data, "entrevistado", "p-jose", true));
		SM_CHECK(data.slot_list[0].active_entry_id == "p-jose" && !data.slot_list[0].visible);
		SM_CHECK(data.slot_list[1].active_entry_id == "m-pedreiro" && !data.slot_list[1].visible);

		// Auto-show activates pre-armed entries
		SM_CHECK(sm_template_show_armed_or_first(&data, true));
		SM_CHECK(data.slot_list[0].visible && data.slot_list[1].visible);

		// Build JS event JSON payload for streammedia:template
		const auto opts = sm_template_resolve_options(&tpl, nullptr, &data);
		const std::string js = sm_template_build_js_event_json(5, tpl.id, "item-42", true, true, &tpl, data, opts);
		SM_CHECK(js.find("\"revision\":5") != std::string::npos);
		SM_CHECK(js.find("\"nome\":\"José\"") != std::string::npos);
		SM_CHECK(js.find("\"titulo\":\"Como é o trabalho de um pedreiro\"") != std::string::npos);
		SM_CHECK(js.find("\"accentColor\":\"#2563eb\"") != std::string::npos);

		// 10. Playlist JSON round-trip & legacy use_custom_overlay migration
		sm_playlist_item_t pl_item = sm_playlist_make_item_from_path("C:\\Videos\\materia1.mp4");
		pl_item.overlay_mode = sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT;
		pl_item.overlay_template_data = data;

		const std::string pl_json = sm_playlist_serialize_json({pl_item});
		std::vector<sm_playlist_item_t> parsed_pl;
		SM_CHECK(sm_playlist_deserialize_json(pl_json, &parsed_pl));
		SM_CHECK(parsed_pl.size() == 1);
		SM_CHECK(parsed_pl[0].overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_INHERIT);
		SM_CHECK(sm_template_data_total_entries(parsed_pl[0].overlay_template_data) == 5);
		SM_CHECK(sm_template_entry_has_links(parsed_pl[0].overlay_template_data, "materia", "m-pedreiro"));

		// Legacy JSON with only use_custom_overlay=true maps cleanly to SM_ITEM_OVERLAY_BROWSER
		const std::string legacy_json =
			R"([{"id":"old1","title":"Legacy","file_path":"C:\\v.mp4","use_custom_overlay":true,"overlay_url":"https://example.com"}])";
		std::vector<sm_playlist_item_t> parsed_legacy;
		SM_CHECK(sm_playlist_deserialize_json(legacy_json, &parsed_legacy));
		SM_CHECK(parsed_legacy.size() == 1);
		SM_CHECK(parsed_legacy[0].overlay_mode == sm_item_overlay_mode_t::SM_ITEM_OVERLAY_BROWSER);

		// Global config JSON round-trip with registered custom overlay_templates
		sm_global_config_t gcfg;
		gcfg.dock_appearance.expand_show_overlay_controls = false;
		gcfg.overlay_auto_link_on_create = true;
		tpl.id = "custom_roundtrip";
		tpl.html_path = "C:\\Templates\\custom.html";
		gcfg.overlay_templates.push_back(tpl);
		const std::string gjson = sm_global_config_serialize_json(gcfg);
		sm_global_config_t gparsed;
		SM_CHECK(sm_global_config_deserialize_json(gjson, &gparsed));
		SM_CHECK(!gparsed.dock_appearance.expand_show_overlay_controls);
		SM_CHECK(gparsed.overlay_auto_link_on_create);
		SM_CHECK(gparsed.overlay_templates.size() == 1);
		SM_CHECK(gparsed.overlay_templates[0].id == "custom_roundtrip");
		SM_CHECK(gparsed.overlay_templates[0].slot_list.size() == 2);

		// 11. Overlay slot linking by order, custom pairs, auto-linking, and clear all
		sm_browser_settings_t bdef;
		SM_CHECK(bdef.template_id.empty()); // Built-in template not active by default

		sm_template_data_t tdata;
		sm_template_slot_data_t sa;
		sa.slot_key = "slot_a";
		sm_template_entry_t ea0; ea0.id = "a0"; ea0.values = {{"text", "A Zero"}};
		sm_template_entry_t ea1; ea1.id = "a1"; ea1.values = {{"text", "A One"}};
		sm_template_entry_t ea2; ea2.id = "a2"; ea2.values = {{"text", "A Two"}};
		sa.entries = {ea0, ea1, ea2};

		sm_template_slot_data_t sb;
		sb.slot_key = "slot_b";
		sm_template_entry_t eb0; eb0.id = "b0"; eb0.values = {{"text", "B Zero"}};
		sm_template_entry_t eb1; eb1.id = "b1"; eb1.values = {{"text", "B One"}};
		sm_template_entry_t eb2; eb2.id = "b2"; eb2.values = {{"text", "B Two"}};
		sb.entries = {eb0, eb1, eb2};

		tdata.slot_list = {sa, sb};

		// Link by order (1st <-> 1st, 2nd <-> 2nd, 3rd <-> 3rd)
		sm_template_link_by_order(&tdata, "slot_a", "slot_b");
		auto pairs = sm_template_collect_pairs(tdata, "slot_a", "slot_b");
		SM_CHECK(pairs.size() == 3);
		SM_CHECK(pairs[0].slot_a_entry_id == "a0" && pairs[0].slot_b_entry_id == "b0");
		SM_CHECK(pairs[1].slot_a_entry_id == "a1" && pairs[1].slot_b_entry_id == "b1");
		SM_CHECK(pairs[2].slot_a_entry_id == "a2" && pairs[2].slot_b_entry_id == "b2");

		// Custom pairs application (swap pairing)
		std::vector<sm_template_pair_t> custom_pairs = {
			{"a0", "b2"},
			{"a2", "b0"}
		};
		sm_template_apply_pairs(&tdata, "slot_a", "slot_b", custom_pairs);
		auto re_pairs = sm_template_collect_pairs(tdata, "slot_a", "slot_b");
		SM_CHECK(re_pairs.size() == 2);
		SM_CHECK(re_pairs[0].slot_a_entry_id == "a0" && re_pairs[0].slot_b_entry_id == "b2");
		SM_CHECK(re_pairs[1].slot_a_entry_id == "a2" && re_pairs[1].slot_b_entry_id == "b0");

		// Auto-link new entry at same index
		sm_template_entry_t ea3; ea3.id = "a3"; ea3.values = {{"text", "A Three"}};
		sm_template_entry_t eb3; eb3.id = "b3"; eb3.values = {{"text", "B Three"}};
		tdata.slot_list[0].entries.push_back(ea3);
		tdata.slot_list[1].entries.push_back(eb3);
		sm_template_auto_link_new_entry(&tdata, "slot_b", "b3");
		auto auto_pairs = sm_template_collect_pairs(tdata, "slot_a", "slot_b");
		SM_CHECK(auto_pairs.size() == 3);
		SM_CHECK(auto_pairs[2].slot_a_entry_id == "a3" && auto_pairs[2].slot_b_entry_id == "b3");

		// Clear all links
		sm_template_clear_all_links(&tdata);
		SM_CHECK(sm_template_collect_pairs(tdata, "slot_a", "slot_b").empty());
		SM_CHECK(tdata.slot_list[0].entries[0].links.empty());
		SM_CHECK(tdata.slot_list[1].entries[0].links.empty());
	}

	// 12. Sandboxed Template File Store (ID sanitize, path traversal guard, save/clone/delete)
	{
		SM_CHECK(sm_template_sanitize_id("Meu Template-01!") == "meu_template_01");
		SM_CHECK(sm_template_sanitize_id("../etc/passwd") == "etc_passwd");
		SM_CHECK(sm_template_sanitize_id("con") == "tpl_con");

		const std::filesystem::path tmp_root =
			std::filesystem::temp_directory_path() / "sm_template_store_unit_test";
		std::error_code ec;
		std::filesystem::remove_all(tmp_root, ec);

		const std::filesystem::path builtins_dir = tmp_root / "builtins";
		const std::filesystem::path user_dir = tmp_root / "user_templates";
		const std::filesystem::path outside_dir = tmp_root / "outside";
		std::filesystem::create_directories(builtins_dir, ec);
		std::filesystem::create_directories(user_dir, ec);
		std::filesystem::create_directories(outside_dir, ec);

		const std::string b_dir_u8 = builtins_dir.u8string().empty()
						     ? std::string()
						     : std::string(reinterpret_cast<const char *>(
									   builtins_dir.u8string().data()),
								   builtins_dir.u8string().size());
		const std::string u_dir_u8 =
			std::string(reinterpret_cast<const char *>(user_dir.u8string().data()),
				    user_dir.u8string().size());
		const std::string outside_file_u8 =
			std::string(reinterpret_cast<const char *>((outside_dir / "ext.html").u8string().data()),
				    (outside_dir / "ext.html").u8string().size());
		const std::string inside_file_u8 =
			std::string(reinterpret_cast<const char *>((user_dir / "safe.html").u8string().data()),
				    (user_dir / "safe.html").u8string().size());
		const std::string traversal_u8 = u_dir_u8 + "/../outside/ext.html";

		SM_CHECK(sm_template_is_path_inside_dir(inside_file_u8, u_dir_u8));
		SM_CHECK(!sm_template_is_path_inside_dir(outside_file_u8, u_dir_u8));
		SM_CHECK(!sm_template_is_path_inside_dir(traversal_u8, u_dir_u8));
		SM_CHECK(!sm_template_is_path_inside_dir(u_dir_u8, u_dir_u8));

		const std::string builtin_html = R"HTML(<!DOCTYPE html>
<html><head>
<script type="application/json" id="sm-template-manifest">
{
  "id": "builtin_sample_gc",
  "name": "Builtin Sample",
  "slots": [
    { "key": "entrevistado", "label": "Pessoa", "subfields": [{ "key": "nome", "label": "Nome", "type": "text" }] }
  ]
}
</script>
</head><body></body></html>)HTML";

		const std::filesystem::path builtin_fp = builtins_dir / "builtin_sample_gc.html";
		{
			std::ofstream out(builtin_fp, std::ios::binary);
			out << builtin_html;
		}
		{
			std::ofstream out(outside_dir / "ext.html", std::ios::binary);
			out << builtin_html;
		}

		const auto builtins = sm_template_discover_builtins(b_dir_u8);
		SM_CHECK(builtins.size() == 1 && builtins[0].id == "builtin_sample_gc");

		// Saving with built-in ID must auto-clone to a custom ID in user_dir without touching builtins_dir
		std::vector<sm_overlay_template_def_t> user_tpls;
		const auto save_clone = sm_template_save_custom_html(u_dir_u8, b_dir_u8, builtins, &user_tpls,
								     "builtin_sample_gc", builtin_html, true);
		SM_CHECK(save_clone.ok && save_clone.created && save_clone.cloned_from_builtin);
		SM_CHECK(save_clone.def.id != "builtin_sample_gc");
		SM_CHECK(!save_clone.def.is_builtin);
		SM_CHECK(sm_template_is_path_inside_dir(save_clone.def.html_path, u_dir_u8));
		SM_CHECK(!sm_template_is_path_inside_dir(save_clone.def.html_path, b_dir_u8));

		// Updating the saved custom template updates it in-place
		std::string edited_html;
		SM_CHECK(sm_template_rewrite_manifest_identity(builtin_html, save_clone.def.id, "Edited Name",
							       &edited_html));
		const auto save_upd = sm_template_save_custom_html(u_dir_u8, b_dir_u8, builtins, &user_tpls,
								   save_clone.def.id, edited_html, true);
		SM_CHECK(save_upd.ok && !save_upd.created && save_upd.def.name == "Edited Name");
		SM_CHECK(user_tpls.size() == 1);

		// Oversized HTML (> 5 MiB) and invalid manifest must be rejected
		const std::string huge_html(SM_TEMPLATE_MAX_HTML_BYTES + 64, 'a');
		SM_CHECK(!sm_template_save_custom_html(u_dir_u8, b_dir_u8, builtins, &user_tpls, "too_big", huge_html)
				  .ok);
		SM_CHECK(!sm_template_save_custom_html(u_dir_u8, b_dir_u8, builtins, &user_tpls, "bad", "<html></html>")
				  .ok);

		// Duplicate built-in preserves slot/subfield keys while assigning new ID & name
		const auto dup_res = sm_template_duplicate_to_custom(u_dir_u8, b_dir_u8, builtins, &user_tpls,
								     "builtin_sample_gc", "", "Meu Clone");
		SM_CHECK(dup_res.ok && dup_res.created && dup_res.cloned_from_builtin);
		SM_CHECK(dup_res.def.name == "Meu Clone");
		SM_CHECK(dup_res.def.slot_list.size() == 1 && dup_res.def.slot_list[0].key == "entrevistado");

		std::string read_back;
		SM_CHECK(sm_template_read_source_html(sm_template_merge_registry(builtins, user_tpls), dup_res.def.id,
						      &read_back));
		SM_CHECK(read_back.find("Meu Clone") != std::string::npos);

		// Deleting managed custom template deletes its managed file; deleting external keeps disk file
		bool deleted_file = false;
		SM_CHECK(sm_template_delete_custom(u_dir_u8, &user_tpls, dup_res.def.id, true, &deleted_file));
		SM_CHECK(deleted_file);

		sm_overlay_template_def_t ext_def = builtins[0];
		ext_def.id = "external_linked";
		ext_def.is_builtin = false;
		ext_def.html_path = outside_file_u8;
		user_tpls.push_back(ext_def);
		SM_CHECK(sm_template_delete_custom(u_dir_u8, &user_tpls, "external_linked", true, &deleted_file));
		SM_CHECK(!deleted_file);
		SM_CHECK(std::filesystem::exists(outside_dir / "ext.html", ec));

		// Built-in discovery must ignore _live_preview_*.html temp files
		{
			std::ofstream prev_out(builtins_dir / "_live_preview_temp.html", std::ios::binary);
			prev_out << builtin_html;
		}
		const auto builtins_after = sm_template_discover_builtins(b_dir_u8);
		SM_CHECK(builtins_after.size() == 1 && builtins_after[0].id == "builtin_sample_gc");

		// Interactive widgets: counter & timer manifest parsing, label skipping, mutators
		const std::string widget_html = R"HTML(<!DOCTYPE html>
<html><head>
<script type="application/json" id="sm-template-manifest">
{
  "id": "widget_test_tpl",
  "name": "Widget Test",
  "slots": [
    {
      "key": "placar",
      "label": "Placar",
      "subfields": [
        { "key": "timeA", "label": "Time A", "type": "text" },
        { "key": "ptsA", "label": "Gols A", "type": "counter", "default": "0" },
        { "key": "cronometro", "label": "Cronômetro", "type": "timer", "default": "0|0|up|0" }
      ]
    }
  ]
}
</script>
</head><body></body></html>)HTML";
		sm_overlay_template_def_t w_def;
		SM_CHECK(sm_template_parse_manifest_from_html(widget_html, &w_def));
		SM_CHECK(w_def.slot_list.size() == 1 && w_def.slot_list[0].subfields.size() == 3);
		SM_CHECK(w_def.slot_list[0].subfields[1].type == sm_template_field_type_t::Counter);
		SM_CHECK(w_def.slot_list[0].subfields[2].type == sm_template_field_type_t::Timer);

		sm_template_data_t td;
		sm_template_slot_data_t sd;
		sd.slot_key = "placar";
		sm_template_entry_t ent;
		ent.id = "p1";
		ent.values = {{"timeA", "BRA"}, {"ptsA", "2"}, {"cronometro", "0|0|up|0"}};
		sd.entries.push_back(ent);
		sd.active_entry_id = "p1";
		td.slot_list.push_back(sd);

		// Fallback label must skip timer field raw wire value
		const std::string auto_lbl =
			sm_template_format_entry_label(&w_def.slot_list[0], td.slot_list[0].entries[0]);
		SM_CHECK(auto_lbl.find("0|0|up|0") == std::string::npos);

		int new_pts = 0;
		SM_CHECK(sm_template_adjust_counter(&td, "placar", "p1", "ptsA", 1, 0, 99, &new_pts));
		SM_CHECK(new_pts == 3);
		SM_CHECK(sm_template_adjust_counter(&td, "placar", "p1", "ptsA", -10, 0, 99, &new_pts));
		SM_CHECK(new_pts == 0);

		std::string t_raw;
		SM_CHECK(sm_template_control_timer(&td, "placar", "p1", "cronometro", "set", 1000000, 90, "down", &t_raw));
		SM_CHECK(sm_timer_state_parse(t_raw).base_sec == 90);
		SM_CHECK(sm_timer_state_parse(t_raw).count_down);
		SM_CHECK(sm_template_control_timer(&td, "placar", "p1", "cronometro", "start", 1000000, 0, "", &t_raw));
		const sm_timer_state_t st_run = sm_timer_state_parse(t_raw);
		SM_CHECK(st_run.running);
		SM_CHECK(sm_timer_effective_seconds(st_run, 1005000) == 85);
		SM_CHECK(sm_timer_format_mmss(85) == "01:25");
		SM_CHECK(sm_template_control_timer(&td, "placar", "p1", "cronometro", "pause", 1005000, 0, "", &t_raw));
		SM_CHECK(!sm_timer_state_parse(t_raw).running && sm_timer_state_parse(t_raw).base_sec == 85);
		SM_CHECK(sm_template_control_timer(&td, "placar", "p1", "cronometro", "reset", 1006000, 0, "", &t_raw));
		SM_CHECK(sm_timer_state_parse(t_raw).base_sec == 0 && !sm_timer_state_parse(t_raw).running);

		std::filesystem::remove_all(tmp_root, ec);
	}

	std::cout << "[PASS] browser-tests\n";
	return 0;
}
