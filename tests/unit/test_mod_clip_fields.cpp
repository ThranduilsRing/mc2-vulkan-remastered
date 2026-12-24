// tests/unit/test_mod_clip_fields.cpp
//
// MODDING-12.1: the mod chassis WalkClip / IdleClip fields (mclib/mod_clip_fields.h): which gestures a
// clip name binds, and which names are refused (the loader logs the named [MODCLIP] error for those).
#include "doctest.h"
#include "mod_clip_fields.h"
#include "anim_override_registry.h"

TEST_CASE("mod clip fields: walk binds Walk and reverse, idle binds Idle, others keep the host clip") {
	mc2clip::ModClips c;
	c.walk = "howto_walk";
	CHECK(mc2clip::clipForSuffix(c, "Walk") == &c.walk);
	CHECK(mc2clip::clipForSuffix(c, "Idle") == nullptr);
	CHECK(mc2clip::clipForSuffix(c, "Run") == nullptr);
	c.idle = "howto_idle";
	CHECK(*mc2clip::clipForSuffix(c, "Idle") == "howto_idle");
	CHECK(mc2clip::clipForSuffix(c, "") == nullptr);
}

TEST_CASE("mod clip fields: names must be bare file names") {
	CHECK(mc2clip::invalidReason("howto_walk").empty());
	CHECK_FALSE(mc2clip::invalidReason("").empty());
	CHECK_FALSE(mc2clip::invalidReason("..\\evil").empty());
	CHECK_FALSE(mc2clip::invalidReason("sub/clip").empty());
	CHECK_FALSE(mc2clip::invalidReason("sub\\clip").empty());  // 1217c: "/\:" was an escape typo that let '\' through
	CHECK_FALSE(mc2clip::invalidReason("C:clip").empty());
	CHECK_FALSE(mc2clip::invalidReason(std::string(200, 'a')).empty());
}

TEST_CASE("anim override join: one slash between the manifest dir and the clip, in all three forms") {
	// 1177: the dir had no trailing slash and was glued to the name, so a mod's run clip was never found.
	CHECK(animOverrideJoin("mods/mw4/data/anim_overrides", "stem_run") == "mods/mw4/data/anim_overrides/stem_run");
	CHECK(animOverrideJoin("mods/mw4/data/anim_overrides/", "stem_run") == "mods/mw4/data/anim_overrides/stem_run");
	CHECK(animOverrideJoin("mods/mw4/data/anim_overrides", "/stem_run") == "mods/mw4/data/anim_overrides/stem_run");
	CHECK(animOverrideJoin("data/anim_overrides\\", "\\stem_run") == "data/anim_overrides\\stem_run");
}

TEST_CASE("anim override mod id: mods/<id>/ names the mod, anything else is base") {
	CHECK(animOverrideModId("mods/mw4/data/anim_overrides") == "mw4");
	CHECK(animOverrideModId("data/anim_overrides") == "base");
}
