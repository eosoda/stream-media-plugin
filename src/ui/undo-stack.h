/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#pragma once

#include "settings/settings.h"

#include <cstddef>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace sm {

struct sm_undo_entry_t {
	std::string source_uuid;
	std::string description;
	std::vector<sm_playlist_item_t> playlist;
	std::string queued_next_item_id;
};

class sm_undo_stack_t {
public:
	static constexpr size_t kMaxDepthPerSource = 20;

	void push(const std::string &source_uuid, std::string description, std::vector<sm_playlist_item_t> playlist,
		  std::string queued_next_item_id);
	bool can_undo(const std::string &source_uuid) const;
	std::string peek_description(const std::string &source_uuid) const;
	bool pop(const std::string &source_uuid, sm_undo_entry_t *out);
	size_t depth(const std::string &source_uuid) const;
	void clear_source(const std::string &source_uuid);
	void clear_all();

private:
	std::unordered_map<std::string, std::deque<sm_undo_entry_t>> stacks_;
};

} // namespace sm
