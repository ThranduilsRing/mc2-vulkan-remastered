"""The destructive catalog rebuild must follow a full saved-variant probe."""
from pathlib import Path
ROOT = Path(__file__).resolve().parents[2]


def source(path="code/logisticsdata_save.cpp"):
    return (ROOT / path).read_text(encoding="utf-8", errors="replace")


def test_saved_variants_probed_before_rebuild():
    src = source()
    load = src.split("// A save keeps the chassis it owns", 1)[1].split("if (!missionInfo)", 1)[0]
    assert "preflightModCampaignSave(file)" in load, "base rebuilds before checking saved variants"
    names = src.split("savedChassisNames(FitIniFile& file)", 1)[1].split("LogisticsData::save(", 1)[0]
    assert "variantCountValid(count)" in names
    assert "return std::unexpected(INVALID_FILE_NAME);" in names
    assert load.index("savedChassisNames(file)") < load.index("preflightModCampaignSave(file)") < load.index("reloadForModLayers();")
    assert load.count("reloadForModLayers();") == 1
    refusal = load.split("preflightModCampaignSave(file)", 1)[1].split("reloadForModLayers();", 1)[0]
    assert "!checked" in refusal and "return checked;" in refusal
    assert "savedChassisWanted =" in refusal
    assert "if (m_phaseBComplete)" not in load


def test_preflight_seeds_saved_chassis():
    src = source()
    probe = src.split("LogisticsData::preflightModCampaignSave(", 1)[1].split("LogisticsData::readSavedVariant(", 1)[0]
    assert "probe.savedChassisWanted =" in probe, "base omits saved compat chassis from probe"
    assert probe.index("probe.savedChassisWanted =") < probe.index("probe.initVariants();")


def test_preflight_rolls_back_new_weapon_table():
    probe = source().split("LogisticsData::preflightModCampaignSave(", 1)[1].split("LogisticsData::readSavedVariant(", 1)[0]
    assert "!MasterComponent::masterList" in probe, "base leaves probe weapons published after refusal"
    assert probe.index("!MasterComponent::masterList") < probe.index("probe.initComponents();")
    assert "if (!accepted)" in probe
    assert "if (masterWasEmpty) MasterComponent::freeMasterList();" in probe
    assert "globals.accepted = result.has_value();" in probe


def test_preflight_rolls_back_package_registry_and_generation():
    probe = source().split("LogisticsData::preflightModCampaignSave(", 1)[1].split("LogisticsData::readSavedVariant(", 1)[0]
    assert "packageChassisSnapshotRegistry()" in probe, "base loses the running package registry on refusal"
    assert probe.index("packageChassisSnapshotRegistry()") < probe.index("probe.initVariants();")
    assert "packageChassisRestoreRegistry(std::move(packages));" in probe
    registry = source("code/package_chassis_registry.cpp")
    assert "return {g_chassis, g_generation};" in registry
    assert "g_chassis = std::move(snapshot.chassis);" in registry
    assert "g_generation = snapshot.generation;" in registry


def test_mods_scratch_save_restores_live_rules_before_queueing():
    body = source("code/mechbayscreen_update.cpp").split("bool written =", 1)[1]
    before_queue = body.split("pendingSave =", 1)[0]
    assert "setRules( before );" in before_queue, "base queues the switch with new live rules"


def test_mission_refusal_restores_saved_chassis_names():
    body = source().split("if (const auto restored = missionInfo->load(file); !restored)", 1)[1]
    refusal = body.split("return std::unexpected(restored.error());", 1)[0]
    assert "savedChassisWanted = std::move(previousWanted);" in refusal, "base retains refused save names"


def test_missing_variant_block_is_logged_and_refused_before_rebuild():
    src = source()
    assert "static std::expected<std::vector<std::string>, long> savedChassisNames(" in src
    names = src.split("savedChassisNames(FitIniFile& file)", 1)[1].split("LogisticsData::save(", 1)[0]
    assert "[Variant{}] is missing; refusing the file" in names
    refusal = names.split("[Variant{}] is missing; refusing the file", 1)[1]
    assert "return std::unexpected(INVALID_FILE_NAME);" in refusal


def test_save_caps_only_custom_variants_before_writing():
    body = source().split("// A roster the loader refuses", 1)[1].split('file.writeBlock( "Version" );', 1)[0]
    assert "if (!variant->isDesignerMech()) ++customVariants;" in body, "base never counts saved variants before writing"
    assert body.index("++customVariants;") < body.index("savedCountsWritable(") < body.index("(*vIter)->save(")
    assert "hiredPilots.size()), customVariants )" in body
    assert "{} custom variants (cap {})" in body
