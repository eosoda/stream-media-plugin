/*
StreamMedia Engine
Copyright (C) 2026 StreamMedia Contributors
*/

#include "ui/undo-stack.h"

#include <utility>

namespace sm {

void sm_undo_stack_t::push(const std::string &source_uuid, std::string description,
			   std::vector<sm_playlist_item_t> playlist, std::string queued_next_item_id)
{
	if (source_uuid.empty())
		return;
	auto &q = stacks_[source_uuid];
	if (q.size() >= kMaxDepthPerSource)
		q.pop_front();
	sm_undo_entry_t entry;
	entry.source_uuid = source_uuid;
	entry.description = std::move(description);
	entry.playlist = std::move(playlist);
	entry.queued_next_item_id = std::move(queued_next_item_id);
	q.push_back(std::move(entry));
}

bool sm_undo_stack_t::can_undo(const std::string &source_uuid) const
{
	if (source_uuid.empty())
		return false;
	const auto it = stacks_.find(source_uuid);
	return it != stacks_.end() && !it->second.empty();
}

std::string sm_undo_stack_t::peek_description(const std::string &source_uuid) const
{
	if (source_uuid.empty())
		return {};
	const auto it = stacks_.find(source_uuid);
	if (it == stacks_.end() || it->second.empty())
		return {};
	return it->second.back().description;
}

bool sm_undo_stack_t::pop(const std::string &source_uuid, sm_undo_entry_t *out)
{
	if (source_uuid.empty())
		return false;
	const auto it = stacks_.find(source_uuid);
	if (it == stacks_.end() || it->second.empty())
		return false;
	if (out)
		*out = std::move(it->second.back());
	it->second.pop_back();
	if (it->second.empty())
		stacks_.erase(it);
	return true;
}

size_t sm_undo_stack_t::depth(const std::string &source_uuid) const
{
	if (source_uuid.empty())
		return 0;
	const auto it = stacks_.find(source_uuid);
	return (it == stacks_.end()) ? 0 : it->second.size();
}

void sm_undo_stack_t::clear_source(const std::string &source_uuid)
{
	if (source_uuid.empty())
		return;
	stacks_.erase(source_uuid);
}

void sm_undo_stack_t::clear_all()
{
	stacks_.clear();
}

} // namespace sm
