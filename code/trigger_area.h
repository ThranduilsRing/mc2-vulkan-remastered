// Mission trigger areas (ABL addTriggerArea / isTriggerAreaHit / resetTriggerArea / removeTriggerArea).
// Engine free so the unit tests include it; TriggerAreaManager::setHit, which reads movers, lives in trigger.cpp.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <utility>

#include "save_archive.h"

class Mover;

inline constexpr int MAX_TRIGGER_AREAS = 16;
// Trigger map tiles per side: MAX_MAP_CELL_WIDTH / 3 (static_assert in trigger.h).
inline constexpr long kTriggerMapTiles = 1024;

enum class TriggerAreaType : int {
	TRIGGER_AREA_NONE,
	TRIGGER_AREA_MOVER,
	TRIGGER_AREA_TEAM,
	TRIGGER_AREA_GROUP,
	TRIGGER_AREA_COMMANDER,
	NUM_TRIGGER_AREA_TYPES
};
using enum TriggerAreaType;

struct TriggerArea {
	char	type;
	long	param;
	long	dim[4];
	bool	hit;
};

class TriggerAreaManager {

	public:

		TriggerArea				triggerAreas[MAX_TRIGGER_AREAS];
		unsigned char			map[kTriggerMapTiles][kTriggerMapTiles];
		// Log only: the script was told "hit" since the area was set, reset or loaded. Not saved; no sim reads it.
		bool					answerLogged[MAX_TRIGGER_AREAS];
		// Not saved: a mover was in the area since takeOccupied last read it (the mission runner's area-entered edge).
		bool					occupied[MAX_TRIGGER_AREAS];
		std::uint32_t			generation[MAX_TRIGGER_AREAS] = {};   // bumped when a handle is given out or taken back: a poll of the old area must not carry over

	public:

		void init (void) {
			std::fill(std::begin(occupied), std::end(occupied), false);
			for (auto & triggerArea : triggerAreas)
				triggerArea.type = static_cast<char>(std::to_underlying(TRIGGER_AREA_NONE));
			std::fill(std::begin(answerLogged), std::end(answerLogged), false);
			for (auto & mapElem : map)
				for (long c = 0; c < kTriggerMapTiles; c++)
					mapElem[c] = 0;
		}

		TriggerAreaManager (void) {
			init();
		}

		void destroy (void) {
		}

		~TriggerAreaManager (void) {
			destroy();
		}

		long add (long ULrow, long ULcol, long LRrow, long LRcol, long type, long param) {
			int i;
			for (i = 1; i < MAX_TRIGGER_AREAS; ++i)
				if (triggerAreas[i].type == static_cast<char>(std::to_underlying(TRIGGER_AREA_NONE)))
					break;
			if (i < MAX_TRIGGER_AREAS) {
				triggerAreas[i].dim[0] = ULrow;
				triggerAreas[i].dim[1] = ULcol;
				triggerAreas[i].dim[2] = LRrow;
				triggerAreas[i].dim[3] = LRcol;
				triggerAreas[i].type = static_cast<char>(type);
				triggerAreas[i].param = param;
				triggerAreas[i].hit = false;
				occupied[i] = false;
				++generation[i];
				answerLogged[i] = false;

				fillMap(triggerAreas[i].dim, static_cast<unsigned char>(i));
				return(i);
			}
			return(0);
		}

		void remove (long areaHandle) {
			if (areaHandle < 1 || areaHandle >= MAX_TRIGGER_AREAS)
				return;
			if (triggerAreas[areaHandle].type == std::to_underlying(TRIGGER_AREA_NONE))
				return;

			const auto tileDims = tileSpan(triggerAreas[areaHandle].dim);
			for (long r = tileDims[0]; r < tileDims[2]; r++)
				for (long c = tileDims[1]; c < tileDims[3]; c++)
					if (map[r][c] == areaHandle)
						map[r][c] = 0;
			triggerAreas[areaHandle].type = static_cast<char>(std::to_underlying(TRIGGER_AREA_NONE));
			triggerAreas[areaHandle].hit = false;
			occupied[areaHandle] = false;
			++generation[areaHandle];
			answerLogged[areaHandle] = false;
		}

		// Which definition of the handle is live; changes when the area is removed or the handle is given out again.
		std::uint32_t areaGeneration (long areaHandle) const {
			return (areaHandle < 1 || areaHandle >= MAX_TRIGGER_AREAS) ? 0 : generation[areaHandle];
		}

		void reset (long areaHandle) {
			if (areaHandle < 1 || areaHandle >= MAX_TRIGGER_AREAS)
				return;
			triggerAreas[areaHandle].hit = false;
			answerLogged[areaHandle] = false;
		}

		// A matching mover is in the area: the script-visible latch stays set, and the area counts as occupied until takeOccupied reads it.
		void markHit (long areaHandle) {
			triggerAreas[areaHandle].hit = true;
			occupied[areaHandle] = true;
		}

		// Whether a matching mover was in the area since the last call; clears it. Unlike isHit, leaving the area makes it false again.
		bool takeOccupied (long areaHandle) {
			if (areaHandle < 1 || areaHandle >= MAX_TRIGGER_AREAS)
				return(false);
			const bool was = occupied[areaHandle];
			occupied[areaHandle] = false;
			return(was && triggerAreas[areaHandle].type != static_cast<char>(std::to_underlying(TRIGGER_AREA_NONE)));
		}

		bool isHit (long areaHandle) {
			if (areaHandle < 1 || areaHandle >= MAX_TRIGGER_AREAS)
				return(false);
			if (triggerAreas[areaHandle].type == static_cast<char>(std::to_underlying(TRIGGER_AREA_NONE)))
				return(false);
			return(triggerAreas[areaHandle].hit);
		}

		// True once per hit for isTriggerAreaHit's log line: the first time the script is told "hit".
		bool firstHitAnswer (long areaHandle) {
			if (!isHit(areaHandle) || answerLogged[areaHandle])
				return(false);
			answerLogged[areaHandle] = true;
			return(true);
		}

		void setHit (Mover* mover);

		// TRIG v1 (optional save section): count, then (handle u8, type i8, param i32, dim i32[4], hit) per live area.
		// Empty when no area is live, so the section is absent and the load keeps its fresh manager, as every legacy load did.
		static constexpr std::uint32_t kSectionVersion = 1;

		mc2::save::Bytes saveSection (void) const {
			mc2::save::Archive a;
			std::uint32_t count = 0;
			for (long i = 1; i < MAX_TRIGGER_AREAS; i++)
				if (triggerAreas[i].type != static_cast<char>(std::to_underlying(TRIGGER_AREA_NONE)))
					count++;
			if (count == 0)
				return {};
			a(count);
			for (long i = 1; i < MAX_TRIGGER_AREAS; i++) {
				const TriggerArea& area = triggerAreas[i];
				if (area.type == static_cast<char>(std::to_underlying(TRIGGER_AREA_NONE)))
					continue;
				auto handle = static_cast<std::uint8_t>(i);
				auto type = static_cast<std::int8_t>(area.type);
				auto param = static_cast<std::int32_t>(area.param);
				std::array<std::int32_t, 4> dim{};
				for (int d = 0; d < 4; d++)
					dim[d] = static_cast<std::int32_t>(area.dim[d]);
				bool hit = area.hit;
				a(handle, type, param, dim, hit);
			}
			return a.good() ? a.bytes() : mc2::save::Bytes{};
		}

		// Replaces every area and rebuilds the map. False (bad version, payload or handle) leaves the manager untouched.
		bool restoreSection (std::span<const std::uint8_t> payload, std::uint32_t version) {
			if (version != kSectionVersion)
				return false;
			mc2::save::Archive a(payload);
			std::uint32_t count = 0;
			a(count);
			if (a.good() && count >= MAX_TRIGGER_AREAS)
				a.reject("trigger_count");
			std::array<TriggerArea, MAX_TRIGGER_AREAS> staged{};
			for (std::uint32_t k = 0; a.good() && k < count; k++) {
				std::uint8_t handle = 0;
				std::int8_t type = 0;
				std::int32_t param = 0;
				std::array<std::int32_t, 4> dim{};
				bool hit = false;
				a(handle, type, param, dim, hit);
				if (!a.good())
					break;
				if (handle < 1 || handle >= MAX_TRIGGER_AREAS || type == std::to_underlying(TRIGGER_AREA_NONE) ||
				    staged[handle].type != static_cast<char>(std::to_underlying(TRIGGER_AREA_NONE))) {
					a.reject("trigger_entry");
					break;
				}
				staged[handle].type = static_cast<char>(type);
				staged[handle].param = param;
				for (int d = 0; d < 4; d++)
					staged[handle].dim[d] = dim[d];
				staged[handle].hit = hit;
			}
			if (!a.finish())
				return false;
			init();
			for (long i = 1; i < MAX_TRIGGER_AREAS; i++) {
				if (staged[i].type == static_cast<char>(std::to_underlying(TRIGGER_AREA_NONE)))
					continue;
				triggerAreas[i] = staged[i];
				fillMap(triggerAreas[i].dim, static_cast<unsigned char>(i));
			}
			return true;
		}

	private:

		// Map tiles an area covers, clamped to the map: ABL passes script coordinates unchecked (#159).
		static std::array<long, 4> tileSpan (const long dim[4]) {
			auto clampTile = [](long tile) { return std::clamp(tile, 0L, kTriggerMapTiles); };
			return {clampTile(dim[0] / 3), clampTile(dim[1] / 3 + 1), clampTile(dim[2] / 3), clampTile(dim[3] / 3 + 1)};
		}

		void fillMap (const long dim[4], unsigned char handle) {
			const auto tileDims = tileSpan(dim);
			for (long r = tileDims[0]; r < tileDims[2]; r++)
				for (long c = tileDims[1]; c < tileDims[3]; c++) {
					map[r][c] = handle;
				}
		}
};
