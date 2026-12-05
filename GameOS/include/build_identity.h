#pragma once
// Stable declarations: git identity lives in one generated translation unit.
extern const char MC2_BUILD_GIT_SHA[];
extern const int MC2_BUILD_GIT_DIRTY;
extern const char MC2_BUILD_GIT_BRANCH[];
extern const char MC2_BUILD_TIME_ISO[];
extern const char MC2_BUILD_SRC_WORKTREE[];
extern const char MC2_BUILD_FP_LITERAL[];
// SHA-256 over the sources listed in cmake/pipeline_definition_sources.txt: changes only when pipeline state code changes.
extern const char MC2_PIPELINE_SRC_HASH[];
void mc2PrintBuildFingerprint();
