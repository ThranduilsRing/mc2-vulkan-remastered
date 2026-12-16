// Post-processing flag set of the skinned mech import (ImportGeometryFromFile). Shared with
// tests/unit/test_precook_scene_contract.cpp so the PRECOOK-03 scene contract is checked against the production set.
#pragma once

#include <assimp/postprocess.h>

namespace mc2mechanim {

inline constexpr unsigned kImportPostProcessFlags =
	aiProcess_Triangulate           |
	aiProcess_GenSmoothNormals      |
	aiProcess_JoinIdenticalVertices |
	aiProcess_ValidateDataStructure |
	aiProcess_SortByPType;

} // namespace mc2mechanim
