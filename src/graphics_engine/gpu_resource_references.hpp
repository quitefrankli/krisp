#pragma once

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <unordered_map>


// Counts graphics-thread users of shared GPU data keyed by a resource ID.
//
// Resource IDs are reused: an asset cache registers the same immutable content,
// with the same ID, every time it is instantiated. GPU data is therefore retired
// by graphics-side use rather than by the game releasing its last handle. Each
// time an unused ID gains a user it starts a new generation, so a retirement
// recorded for an earlier generation cannot free data that is in use again.
// Graphics thread only.
template<typename ID>
class GpuResourceReferences
{
public:
	void acquire(const ID id)
	{
		auto& entry = entries[id];
		if (entry.users++ == 0)
			++entry.generation;
	}

	// Returns the generation that became unused when this was its last user.
	std::optional<std::uint64_t> release(const ID id)
	{
		const auto found = entries.find(id);
		if (found == entries.end() || found->second.users == 0)
			throw std::logic_error("GpuResourceReferences: released an unreferenced resource");
		if (--found->second.users != 0)
			return std::nullopt;
		return found->second.generation;
	}

	// True, and forgets the ID, when it has stayed unused since `generation`
	// became unused; its GPU data may then be freed.
	bool take_if_unused(const ID id, const std::uint64_t generation)
	{
		const auto found = entries.find(id);
		if (found == entries.end() || found->second.users != 0
			|| found->second.generation != generation)
			return false;
		entries.erase(found);
		return true;
	}

private:
	struct Entry
	{
		std::uint32_t users = 0;
		std::uint64_t generation = 0;
	};

	std::unordered_map<ID, Entry> entries;
};
