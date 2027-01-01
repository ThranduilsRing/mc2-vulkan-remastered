#pragma once
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
// Which road piece a tile gets from its four neighbours. The tables are the old editor's
// (editor/OverlayBrush.cpp), so they are Microsoft's part of the source like the file they come from.
// NOT in here: the two-kind tables (OverlayBrush.cpp:114, :125) and the kind pairs (:370-386).
// A road kind with the 15 pieces uses these two tables; a tile where two kinds meet does not.

#include <array>
#include <cstdint>

namespace mc2::road {

// The order of OverlayBrush.cpp:22-25; the bit of a side in a set is 1 << side (OverlayBrush.cpp:88-91).
enum class RoadSide { up, right, down, left };

inline constexpr unsigned sideBit(RoadSide side) { return 1u << static_cast<unsigned>(side); }

// OverlayBrush.cpp:85 ConnectivityMaskToIndexOffsetMapping: a set of road sides to the piece number.
// Sets 0 (no road neighbour) and 15 (all four) both give piece 6, the crossing (comment at :529).
inline constexpr std::array<int, 16> kPieceOfSides{6, 13, 12, 5, 11, 0, 4, 10, 14, 2, 1, 7, 3, 8, 9, 6};

// OverlayBrush.cpp:92 IndexOffsetToConnectivityMaskMapping: the way back, piece number to set of sides.
inline constexpr std::array<unsigned, 15> kSidesOfPiece{
	1u | 4u,			// 0 up down
	2u | 8u,			// 1 right left
	1u | 8u,			// 2 up left
	4u | 8u,			// 3 down left
	2u | 4u,			// 4 right down
	1u | 2u,			// 5 up right
	1u | 2u | 4u | 8u,	// 6 all four
	1u | 2u | 8u,		// 7 up right left
	1u | 4u | 8u,		// 8 up down left
	2u | 4u | 8u,		// 9 right down left
	1u | 2u | 4u,		// 10 up right down
	4u,					// 11 down
	2u,					// 12 right
	1u,					// 13 up
	8u					// 14 left
};

// Piece number of a set of road sides (bits of sideBit); bits above the four are ignored.
inline constexpr int roadPiece(unsigned sides) { return kPieceOfSides[sides & 15u]; }

// The set of road sides of a piece; a piece out of range gives 0.
inline constexpr unsigned roadSides(int piece)
{
	return (piece >= 0 && piece < static_cast<int>(kSidesOfPiece.size())) ? kSidesOfPiece[static_cast<std::size_t>(piece)] : 0u;
}

inline constexpr unsigned roadSidesFromNeighbours(bool up, bool right, bool down, bool left)
{
	return (up ? sideBit(RoadSide::up) : 0u) | (right ? sideBit(RoadSide::right) : 0u)
		| (down ? sideBit(RoadSide::down) : 0u) | (left ? sideBit(RoadSide::left) : 0u);
}

} // namespace mc2::road
