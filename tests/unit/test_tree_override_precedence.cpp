#include "model_override_registry.h"
#include "doctest.h"

TEST_CASE("tree override: a Poly Haven record outranks tree maker") {
    ModelOverrideRecord pack;
    pack.overrideClass = "tree";
    pack.manifestDir = "data/model_overrides";
    CHECK_FALSE(ModelOverrideRegistry::treeMakerFillsIn(&pack));
}

TEST_CASE("tree override: a mod record keeps priority over tree maker") {
    ModelOverrideRecord mod;
    mod.overrideClass = "tree";
    mod.manifestDir = "mods/example";
    CHECK_FALSE(ModelOverrideRegistry::treeMakerFillsIn(&mod));
}

TEST_CASE("tree override: tree maker fills in a stock tree that has no record") {
    CHECK(ModelOverrideRegistry::treeMakerFillsIn(nullptr));
}
