// Mission trigger areas (ABL addTriggerArea / isTriggerAreaHit / resetTriggerArea / removeTriggerArea).
// Engine free so the unit tests include it; TriggerAreaManager::setHit, which reads movers, lives in trigger.cpp.
#pragma once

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

	public:

		void init (void) {
			for (auto & triggerArea : triggerAreas)
				triggerArea.type = static_cast<char>(std::to_underlying(TRIGGER_AREA_NONE));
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
			for (i = 1; i < MAX_TRIGGER_AREAS; i++)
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

				std::array<long, 4> tileDims;
				tileDims[0] = ULrow / 3;
				tileDims[1] = ULcol / 3 + 1;
				tileDims[2] = LRrow / 3;
				tileDims[3] = LRcol / 3 + 1;
				for (long r = tileDims[0]; r < tileDims[2]; r++)
					for (long c = tileDims[1]; c < tileDims[3]; c++) {
						//assert((map[r][c] == 0) || (map[r][c] == i), i," Duplicate Trigger ");
						map[r][c] = i;
					}
				return(i);
			}
			return(0);
		}

		void remove (long areaHandle) {
			if (areaHandle < 1 || areaHandle >= MAX_TRIGGER_AREAS)
				return;
			if (triggerAreas[areaHandle].type == std::to_underlying(TRIGGER_AREA_NONE))
				return;

			std::array<long, 4> tileDims;
			tileDims[0] = triggerAreas[areaHandle].dim[0] / 3;
			tileDims[1] = triggerAreas[areaHandle].dim[1] / 3 + 1;
			tileDims[2] = triggerAreas[areaHandle].dim[2] / 3;
			tileDims[3] = triggerAreas[areaHandle].dim[3] / 3 + 1;
			for (long r = tileDims[0]; r < tileDims[2]; r++)
				for (long c = tileDims[1]; c < tileDims[3]; c++)
					if (map[r][c] == areaHandle)
						map[r][c] = 0;
			triggerAreas[areaHandle].type = static_cast<char>(std::to_underlying(TRIGGER_AREA_NONE));
			triggerAreas[areaHandle].hit = false;
		}

		void reset (long areaHandle) {
			if (areaHandle < 1 || areaHandle >= MAX_TRIGGER_AREAS)
				return;
			triggerAreas[areaHandle].hit = false;
		}

		bool isHit (long areaHandle) {
			if (areaHandle < 1 || areaHandle >= MAX_TRIGGER_AREAS)
				return(false);
			if (triggerAreas[areaHandle].type == static_cast<char>(std::to_underlying(TRIGGER_AREA_NONE)))
				return(false);
			return(triggerAreas[areaHandle].hit);
		}

		void setHit (Mover* mover);

		// RED STAND-IN for origin/main: no trigger state is saved, and a load leaves the fresh manager.
		mc2::save::Bytes saveSection (void) const {
			return {};
		}

		bool restoreSection (std::span<const std::uint8_t>, std::uint32_t) {
			return false;
		}
};
