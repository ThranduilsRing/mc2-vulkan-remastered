#include "../../tests/unit/doctest.h"
#include "CommandHistory.h"
#include "MissionPackage.h"
#include "TestInputs.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

using namespace editor::document;

TEST_CASE("revert restores earlier moves on failure and removes the sidecars on success") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("mc2-revert-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    const auto fit = dir / "mission.fit", pak = dir / "mission.pak";
    const auto ai = dir / "mission_ai.fit", specials = dir / "mission_specials.fit";
    for (const auto& path : {fit, ai, specials}) std::ofstream(path) << "override";
    fs::create_directory(pak);
    CHECK_FALSE(MissionDocument::revertOverride(fit));
    for (const auto& path : {fit, ai, specials}) CHECK(fs::file_size(path) == 8);
    fs::remove(pak);
    std::ofstream(pak) << "override";
    CHECK(MissionDocument::revertOverride(fit));
    CHECK(fs::is_empty(dir));
    {   // Windows deletes a read-only file: the failed-cleanup half needs a platform where that is refused
        const auto probe = dir / "probe";
        std::ofstream(probe) << "x";
        fs::permissions(probe, fs::perms::owner_read, fs::perm_options::replace);
        std::error_code removed;
        fs::remove(probe, removed);
        const bool deleted = !fs::exists(probe);
        if (!deleted) { fs::permissions(probe, fs::perms::owner_write, fs::perm_options::add); fs::remove(probe); }
        if (deleted) { fs::remove_all(dir); return; }
    }
    for (const auto& path : {fit, pak, ai, specials}) std::ofstream(path) << "override";
    fs::permissions(fit, fs::perms::owner_read, fs::perm_options::replace);
    const auto failedRemove = MissionDocument::revertOverride(fit);
    const auto backup = fs::path(fit.string() + ".revert-backup");
    REQUIRE_FALSE(failedRemove);
    CHECK(failedRemove.error().field == "revert_cleanup");
    CHECK(failedRemove.error().reason.find(backup.filename().string()) != std::string::npos);
    CHECK(fs::exists(backup));
    for (const auto& path : {pak, ai, specials}) CHECK_FALSE(fs::exists(path.string() + ".revert-backup"));
    fs::permissions(backup, fs::perms::owner_write, fs::perm_options::add);
    fs::remove(backup);
    fs::remove_all(dir);
}

namespace {
void require(bool value, const char* name) { if (!value) throw std::runtime_error(name); }
void u32(std::vector<std::byte>& bytes, std::size_t p, std::uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) bytes[p + i] = static_cast<std::byte>(value >> (8 * i));
}
std::vector<std::byte> fixturePak()
{
    std::vector<std::byte> bytes(28 + 128);
    u32(bytes, 0, 0xfeedface); u32(bytes, 4, 28); u32(bytes, 8, 28);
    for (std::size_t i = 1; i < 5; ++i) u32(bytes, 8 + i * 4, 0xe0000000 | 156);
    return bytes;
}
std::string fixtureFit() { return
    "FITini\r\n// an extension remains authored\r\n[MissionSettings]\r\n"
    "st MissionName = \"Original\" // comment\r\nst Blurb2 = \"second\"\r\nuc scenarioTuneNum = 0\r\n"
    "[Parts]\r\nul NumParts = 0\r\n[Music]\r\nuc scenarioTuneNum = 0\r\n"
    "[Script]\r\nst ScenarioScript = \"unit\"\r\n[Extension]\r\nf[3] Values = 1.00,0.5,0.30,\r\nul[0] Empty = \r\n"
    "Brain { compatibilityMode = \"Enhanced\"; OPORD { type = Patrol; } }\r\n"
    "[Objectives Version]\r\nul Version = 2\r\n[Objectives]\r\nul NumObjectives = 0\r\nFITend\r\n"; }
}
int q3DocumentTests()
{
    try {
        const auto fixture = fixtureFit();
        std::vector<std::string> logs;
        const Diagnostic log = [&](const std::string& text) { logs.push_back(text); };
        auto loaded = MissionDocument::decode(fixture, fixturePak(), "unit", log);
        require(loaded.has_value() && logs.empty(), "valid_import");
        auto document = std::move(*loaded);
        require(document.fitBytes() == fixture && document.archive().originalBytes == fixturePak(), "lossless_fit_pak");
        require(document.terrainSide() == 2 && document.terrain().size() == 4, "typed_terrain");
        require(document.find("Extension", "Values")->value.size() == 3, "typed_array");
        require(document.find("Extension", "Empty")->value.empty(), "optional_empty_array");
        auto multiline = fixture;
        multiline.replace(multiline.find("\"Original\""), 10, "\"first\r\nsecond = text\"" );
        auto multilineDocument = MissionDocument::decode(multiline, fixturePak(), "multiline", log);
        require(multilineDocument && std::get<std::string>(multilineDocument->find("MissionSettings", "MissionName")->value[0]) == "first\nsecond = text", "CR_semantics");
        CommandHistory multilineHistory(*multilineDocument);
        require(multilineHistory.setText(multilineDocument->find("MissionSettings", "MissionName")->id, "replacement", "Name").has_value() &&
            multilineHistory.undo() && multilineDocument->fitBytes() == multiline, "multiline_undo_original_bytes");
        auto withObjective = fixture;
        withObjective.replace(withObjective.find("NumObjectives = 0"), 17, "NumObjectives = 1");
        withObjective.insert(withObjective.find("FITend"),
            "[Objective0]\r\nul NumConditions = 1\r\nul NumActions = 1\r\n"
            "[Objective0Condition0]\r\nst ConditionSpeciesString = \"MoveAnyUnitToArea\"\r\n"
            "f TargetCenterX = 12.0\r\nf TargetCenterY = 3.0\r\nf TargetRadius = 5.0\r\n"
            "[Team0Objective0Action0]\r\nst ActionSpeciesString = \"DisplayTextMessage\"\r\nst Message = \"message\"\r\n");
        auto objectives = MissionDocument::decode(withObjective, fixturePak(), "unit", log);
        require(objectives && objectives->objectives().size() == 1 && objectives->objectives()[0].entries[0].size() == 1 &&
            std::get<ConditionSpecies>(objectives->objectives()[0].entries[0][0].species) == ConditionSpecies::moveAny, "typed_objective");
        CommandHistory history(document);
        const auto title = document.find("MissionSettings", "MissionName")->id;
        require(history.setText(title, "changed", "Name").has_value(), "production_command");
        const auto changed = document.fitBytes();
        require(changed != fixture && document.modified(), "changed_dirty");
        require(changed.find("// comment\r\n") != std::string::npos && changed.find("compatibilityMode") != std::string::npos, "preserve_extensions");
        require(history.undo() && document.fitBytes() == fixture && !document.modified(), "undo_original");
        require(history.redo() && document.fitBytes() == changed, "redo_changed");
        require(history.undo() && history.setText(title, "branch", "Name").has_value() && !history.canRedo(), "redo_branch");
        require(history.undo() && history.setText(title, "Original", "Noop").has_value() && !document.modified(), "noop");
        require(!history.setText(title, std::string("bad\0text", 8), "Bad").has_value() && document.fitBytes() == fixture, "invalid_command_atomic");
        CommandHistory bounded(document, 1000);
        for (int i = 0; i < 20; ++i) require(bounded.setText(title, std::to_string(i), "Name").has_value(), "budget_edits");
        require(bounded.evicted() > 0 && bounded.bytesUsed() <= 1000, "history_eviction");
        require(bounded.undo(), "replacement_retains_redo_setup");
        auto badFit = [&](std::string input, const char* name) {
            logs.clear(); auto result = MissionDocument::decode(std::move(input), fixturePak(), "bad", log);
            require(!result && logs.size() == 1 && logs[0].find("rejected=1") != std::string::npos, name);
        };
        const auto rejectField = [&](std::string input, std::string_view field) {
            const auto before = document.fitBytes();
            const auto revision = document.revision();
            const auto pak = document.archive().originalBytes;
            const auto dirty = document.modified();
            const auto used = bounded.bytesUsed(), evicted = bounded.evicted();
            const auto undo = bounded.canUndo(), redo = bounded.canRedo();
            logs.clear();
            auto result = bounded.replace(std::move(input), fixturePak(), "bad", log);
            require(!result && logs.size() == 1 && logs[0].find("field=" + std::string(field) + " ") != std::string::npos &&
                logs[0].find("rejected=1") != std::string::npos && document.fitBytes() == before && document.revision() == revision &&
                document.archive().originalBytes == pak && document.modified() == dirty && bounded.bytesUsed() == used &&
                bounded.evicted() == evicted && bounded.canUndo() == undo && bounded.canRedo() == redo,
                "malformed_field_single_log_unchanged");
            require(bounded.redo() && bounded.undo() && document.fitBytes() == before, "replacement_retains_executable_history");
        };
        auto withPart = fixture;
        withPart.replace(withPart.find("NumParts = 0"), 12, "NumParts = 1");
        withPart.insert(withPart.find("FITend"), "[Part1]\r\nul ObjectNumber = 1\r\nf PositionX = 1.0\r\nf PositionY = 2.0\r\n");
        const auto appendPart = [&](std::string declaration) {
            auto input = withPart; input.insert(input.find("FITend"), declaration + "\r\n"); return input;
        };
        for (const auto declaration : {"f TeamID = 1e30", "st TeamID = \"bad\"", "l TeamID = -2", "l TeamID = 8",
                 "ul TeamID = 4294967295", "l[2] TeamID = 0,1,"})
            rejectField(appendPart(declaration), "Part1/TeamID");
        for (const auto field : {"PositionZ", "Rotation"})
            for (const auto prefix : {"st ", "l "})
                rejectField(appendPart(std::string(prefix) + field + (std::string_view(prefix) == "st " ? " = \"bad\"" : " = 10")),
                    "Part1/" + std::string(field));
        for (const auto team : {-1, 0, 7}) {
            logs.clear();
            auto valid = MissionDocument::decode(appendPart("l TeamID = " + std::to_string(team) + "\r\nf PositionZ = 3.0\r\nf Rotation = 12.0"), fixturePak(), "valid", log);
            require(valid && logs.empty() && valid->entities()[0].team == team && valid->entities()[0].position[2] == 3 && valid->entities()[0].rotation == 12,
                "valid_part_payload_boundaries");
        }
        auto absentPart = MissionDocument::decode(withPart, fixturePak(), "valid", log);
        require(absentPart && absentPart->entities()[0].team == 0 && absentPart->entities()[0].position[2] == 0 && absentPart->entities()[0].rotation == 0,
            "absent_optional_part_defaults");
        for (const auto suffix : {"Condition", "Action"}) {
            const auto entry = std::string(std::string_view(suffix) == "Condition" ? "Objective0" : "Team0Objective0") + suffix + "0";
            const auto species = std::string_view(suffix) == "Condition" ? "BooleanFlagIsSet" : "SetBooleanFlag";
            const auto flagFixture = [&](std::string declaration) {
                auto input = fixture;
                input.replace(input.find("NumObjectives = 0"), 17, "NumObjectives = 1");
                input.insert(input.find("FITend"), "[Objective0]\r\nul NumConditions = " + std::string(std::string_view(suffix) == "Condition" ? "1" : "0") +
                    "\r\nul NumActions = " + (std::string_view(suffix) == "Action" ? "1" : "0") + "\r\n[" + entry + "]\r\nst " + suffix +
                    "SpeciesString = \"" + species + "\"\r\n" + declaration + "\r\n");
                return input;
            };
            for (const auto declaration : {"st FlagIndex = \"bad\"", "f FlagIndex = 1e30", "l FlagIndex = -1", "ul FlagIndex = 2147483648",
                     "ul FlagIndex = 4294967295", "l[2] FlagIndex = 0,1,"}) {
                for (const bool canonical : {false, true}) {
                    const auto input = flagFixture(std::string(declaration) + (canonical ? "\r\nst FlagID = \"valid\"" : ""));
                    auto preserved = MissionDocument::decode(input, fixturePak(), "preserved-flag", {});
                    require(preserved && preserved->fitBytes() == input, "flag_alias_preserved_without_load_rejection");
                    const auto& payload = preserved->objectives()[0].entries[std::string_view(suffix) == "Condition" ? 0 : 1][0].flag;
                    require(payload.has_value() && (!canonical || (payload->id == "valid" && !payload->indexFallback)), "readable_flag_id_wins_over_any_alias");
                }
            }
            for (const auto index : {"0", "2147483647"}) {
                logs.clear(); auto valid = MissionDocument::decode(flagFixture("ul FlagIndex = " + std::string(index)), fixturePak(), "valid", log);
                require(valid && logs.empty(), "valid_legacy_flag_boundaries");
            }
        }
        badFit("FITini\n[Block]\nst A = \"unclosed\nst B = \"next\"\nFITend", "quote_boundary");
        badFit("FITini\n[Block]\nst A = \"a\" garbage\nFITend", "literal_garbage");
        auto nul = fixture; nul.insert(40, 1, '\0'); badFit(nul, "embedded_nul");
        badFit("FITini\n[B]\nf A = nan\nFITend", "nonfinite");
        badFit("FITini\n[B]\nf[2] A = 1,\nFITend", "array_count");
        badFit("FITini\n[B]\nst A = \"x\"\nst A = \"y\"\nFITend", "duplicate_field");
        auto missing = fixture; missing.erase(missing.find("st MissionName"), missing.find("st Blurb2") - missing.find("st MissionName"));
        badFit(missing, "missing_required");
        auto missingRadius = withObjective;
        missingRadius.erase(missingRadius.find("f TargetRadius"), 22);
        auto skipped = MissionDocument::decode(missingRadius, fixturePak(), "skipped-payload", log);
        require(skipped && skipped->fitBytes() == missingRadius && !skipped->objectives()[0].entries[0][0].policy.empty(), "missing_objective_payload_preserved");
        for (const auto scale : {"0", "-1", "1e100"}) {
            auto input = withObjective;
            input.insert(input.find("[Objective0Condition0]"), "f ModelScale = " + std::string(scale) + "\r\n");
            if (std::string_view(scale) == "1e100") {
                rejectField(std::move(input), "Objective0/ModelScale");
            } else {
                logs.clear();
                auto preserved = MissionDocument::decode(input, fixturePak(), "preserved", log);
                require(preserved && preserved->fitBytes() == input && logs.empty(),
                    "game_consumed_scale_preserved");
            }
        }
        auto invalidSpecies = withObjective;
        invalidSpecies.replace(invalidSpecies.find("MoveAnyUnitToArea"), 17, "UnknownSpecies");
        auto opaqueSpecies = MissionDocument::decode(invalidSpecies, fixturePak(), "opaque", log);
        require(opaqueSpecies && opaqueSpecies->fitBytes() == invalidSpecies &&
            std::holds_alternative<std::monostate>(opaqueSpecies->objectives()[0].entries[0][0].species), "opaque_species_preserved");
        auto depth = std::string("FITini\n[Extension]\n");
        for (std::size_t i = 0; i < nestingLimit + 2; ++i) depth += "Nested { ";
        for (std::size_t i = 0; i < nestingLimit + 2; ++i) depth += " }";
        badFit(depth + "\nFITend", "depth_limit");
        badFit(std::string(fitByteLimit + 1, ' '), "file_limit");
        auto packets = fixturePak(); u32(packets, 8, 29);
        logs.clear(); require(!MissionDocument::decode(fixture, packets, "bad", log) && logs.size() == 1, "packet_bounds");
        packets = fixturePak(); u32(packets, 28, 0x7fc00000);
        logs.clear(); require(!MissionDocument::decode(fixture, packets, "bad", log) && logs.size() == 1, "terrain_nan");
        const auto directory = std::filesystem::path("scratch/q3-document-tests") / std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        std::filesystem::create_directories(directory);
        require(document.save(directory / "mission", log).has_value() && !document.modified(), "savepoint");
        require(history.setText(title, "published", "Name").has_value() && document.modified(), "edit_after_savepoint");
        require(document.save(directory / "mission", log).has_value(), "replace_saved_pair");
        auto reopened = MissionDocument::read(directory / "mission.fit", directory / "mission.pak", log);
        require(reopened && reopened->fitBytes() == document.fitBytes(), "transaction_reopen");
        auto importedLongName = fixture;
        const std::string longName = "long name " + std::string(8192, 'x') + " retained tail";
        importedLongName.replace(importedLongName.find("\"Original\""), 10, '"' + longName + '"');
        auto longDocument = MissionDocument::decode(importedLongName, fixturePak(), "long-name", log);
        require(longDocument.has_value(), "valid_long_name_import");
        CommandHistory longHistory(*longDocument);
        const auto longId = longDocument->find("MissionSettings", "MissionName")->id;
        require(longHistory.setText(longId, std::get<std::string>(longDocument->field(longId)->value[0]), "Apply").has_value() &&
            longDocument->fitBytes() == importedLongName && !longHistory.canUndo() && longDocument->save(directory / "long-name", log).has_value(),
            "long_name_apply_save_preserved");
        auto longReopen = MissionDocument::read(directory / "long-name.fit", directory / "long-name.pak", log);
        require(longReopen && std::get<std::string>(longReopen->field(longId)->value[0]) == longName, "long_name_reopen_exact");
        const auto journal = directory / "mission.transaction.interrupted";
        { std::ofstream pending(journal); pending << "pending\n"; }
        logs.clear();
        require(MissionDocument::read(directory / "mission.fit", directory / "mission.pak", log) && logs.empty() &&
            !std::filesystem::exists(journal), "interrupted_publication_healed_by_read");
        require(history.setText(title, "pending save", "Name").has_value(), "pending_save_edit");
        { std::ofstream pending(journal); pending << "pending\n"; }
        logs.clear();
        require(document.save(directory / "mission", log) && !std::filesystem::exists(journal), "pending_journal_healed_by_save");
        require(history.undo(), "pending_save_history_kept");
        const auto activeJournal = directory / "reserved.transaction.active";
        { std::ofstream reserved(activeJournal); reserved << "committed\nexclusive sentinel\n"; }
        logs.clear();
        const auto reservedFiles = std::distance(std::filesystem::directory_iterator(directory), std::filesystem::directory_iterator{});
        auto collision = document.save(directory / "reserved", log);
        std::ifstream sentinel(activeJournal);
        const std::string sentinelBytes{std::istreambuf_iterator<char>(sentinel), {}};
        require(!collision && collision.error().reason == "journal_write_failed" && logs.size() == 1 &&
            sentinelBytes == "committed\nexclusive sentinel\n" &&
            reservedFiles == std::distance(std::filesystem::directory_iterator(directory), std::filesystem::directory_iterator{}),
            "exclusive_create_preserves_existing_journal_and_creates_no_stages");
        for (const auto state : {"", "unknown\n"}) {
            const auto brokenJournal = directory / "broken.transaction.retained";
            { std::ofstream broken(brokenJournal, std::ios::trunc); broken << state; }
            logs.clear();
            auto healed = document.save(directory / "broken", log);
            require(healed && std::filesystem::exists(directory / "broken.fit"), "malformed_journal_healed_then_saves");
            std::filesystem::remove(directory / "broken.fit"); std::filesystem::remove(directory / "broken.pak");
        }
        require(history.undo() && document.modified(), "undo_past_savepoint");
        std::filesystem::create_directory(directory / "blocked.pak");
        logs.clear();
        const auto retained = document.fitBytes();
        require(!document.save(directory / "blocked", log) && logs.size() == 1 && document.modified() && document.fitBytes() == retained &&
            !std::filesystem::exists(directory / "blocked.fit"), "failed_save_retains_document_and_savepoint");
        require(bounded.replace(fixture, fixturePak(), "replacement", log).has_value() && document.fitBytes() == fixture &&
            !document.modified() && !bounded.canUndo() && !bounded.canRedo() && bounded.bytesUsed() == 0 && bounded.evicted() == 0,
            "successful_replacement_resets_history_and_savepoint");
        std::cout << "editor_document_tests: PASS (syntax, ownership, typed values, commands, malformed input)\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << "editor_document_tests: FAIL " << error.what() << '\n'; return 1; }
}
TEST_CASE("document/Q3 lossless syntax, history and publication")
{
    CHECK(q3DocumentTests() == 0);
}

TEST_CASE("document/a mission cannot replace or revert another mission's FIT")
{
    namespace fs = std::filesystem;
    auto doc = MissionDocument::decode(fixtureFit(), fixturePak(), "packed", {});
    REQUIRE(doc);
    const auto dir = fs::temp_directory_path() / ("mc2-sidecars-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    doc->importBrainSidecars({std::string("ai\r\n"), std::string{}});
    CHECK_FALSE(doc->modified());
    REQUIRE(doc->save(dir / "base", {}, true));
    auto copy = MissionDocument::read(dir / "base.fit", dir / "base.pak", {});
    REQUIRE(copy);
    CHECK(copy->brainSidecars() == doc->brainSidecars());
    auto mounted = MissionDocument::read(dir / "base.fit", dir / "base.pak", {}, {}, false);
    REQUIRE(mounted);
    CHECK(mounted->brainSidecars() == BrainSidecars{});
    CHECK_FALSE(readBrainSidecar(dir).has_value());
    doc->importBrainSidecars({});
    CHECK_FALSE(doc->save(dir / "base", {}, true));
    for (const std::string suffix : {"_ai", "_specials"}) {
        CHECK_FALSE(doc->save(dir / ("base" + suffix), {}));
        CHECK_FALSE(MissionDocument::revertOverride(dir / ("base" + suffix + ".fit")));
        const auto name = "ridge" + suffix;
        REQUIRE(doc->save(dir / name, {}, true));
        CHECK_FALSE(doc->save(dir / "ridge", {}));
        CHECK_FALSE(MissionDocument::revertOverride(dir / "ridge.fit"));
        CHECK(MissionDocument::read(dir / (name + ".fit"), dir / (name + ".pak"), {}).has_value());
        REQUIRE(MissionDocument::revertOverride(dir / (name + ".fit")));
    }
    CHECK(fs::file_size(dir / "base_ai.fit") == 4);
    CHECK(fs::file_size(dir / "base_specials.fit") == 0);
    fs::remove_all(dir);
}

TEST_CASE("document/a save keeps a companion file it did not load")
{
    namespace fs = std::filesystem;
    auto doc = MissionDocument::decode(fixtureFit(), fixturePak(), "keep", {});
    REQUIRE(doc);
    const auto dir = fs::temp_directory_path() / ("mc2-keep-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(doc->save(dir / "x", {}));
    std::ofstream(dir / "x_ai.fit", std::ios::binary) << "mine";
    REQUIRE(doc->save(dir / "x", {}));
    CHECK(fs::file_size(dir / "x_ai.fit") == 4);
    fs::remove_all(dir);
}

TEST_CASE("document/a save to another mission refuses a companion file it does not hold")
{
    namespace fs = std::filesystem;
    auto doc = MissionDocument::decode(fixtureFit(), fixturePak(), "a", {});
    REQUIRE(doc);
    const auto dir = fs::temp_directory_path() / ("mc2-other-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(doc->save(dir / "a", {}));
    std::ofstream(dir / "b_ai.fit", std::ios::binary) << "mine";
    CHECK_FALSE(doc->save(dir / "b", {}));
    CHECK(fs::file_size(dir / "b_ai.fit") == 4);
    fs::remove_all(dir);
}

TEST_CASE("document/a save to the same mission by another spelling of its path keeps its companion file")
{
    namespace fs = std::filesystem;
    auto doc = MissionDocument::decode(fixtureFit(), fixturePak(), "spell", {});
    REQUIRE(doc);
    const fs::path relative = "scratch/spelling/m";
    fs::create_directories(relative.parent_path());
    REQUIRE(doc->save(fs::absolute(relative), {}));
    auto read = MissionDocument::read(fs::path(relative).concat(".fit"), fs::path(relative).concat(".pak"), {});
    REQUIRE(read);
    std::ofstream(fs::path(relative).concat("_ai.fit"), std::ios::binary) << "mine";
    CHECK(read->save(fs::absolute(relative), {}));
    CHECK(fs::file_size(fs::path(relative).concat("_ai.fit")) == 4);
    auto packed = MissionDocument::decode(fixtureFit(), fixturePak(), "spell", {});
    REQUIRE(packed);
    CHECK_FALSE(packed->save(fs::absolute(relative), {}));
    packed->setMissionPath(fs::absolute(relative).concat(".fit").string());
    CHECK(packed->save(fs::absolute(relative), {}));
    CHECK(fs::file_size(fs::path(relative).concat("_ai.fit")) == 4);
    fs::remove_all(relative.parent_path());
}

TEST_CASE("document/controller links move with the packet through undo and redo")
{
    auto doc = MissionDocument::decode(fixtureFit(), fixturePak(), "links", {});
    REQUIRE(doc);
    CommandHistory history(*doc);
    const auto controller = history.insertBuilding({.objectNumber = 1});
    REQUIRE(controller);
    const auto turret = history.insertBuilding({.objectNumber = 2, .transform = {{-64, 0, 0}}, .parentCell = 0x30003});
    const auto gate = history.insertBuilding({.objectNumber = 3, .transform = {{0, -64, 0}}, .parentCell = 0x30003});
    REQUIRE(turret);
    REQUIRE(gate);
    CHECK_FALSE(history.erase(*controller));
    CHECK_FALSE(history.transform(*controller, {{-64, 0, 0}}));
    CHECK_FALSE(history.transform(*controller, {{-128, 128, 0}}));
    REQUIRE(history.transform(*controller, {{48, 48, 0}}));
    const std::array<std::uint32_t, 2> before{3, 3}, after{1, 4};
    CHECK(doc->parentCell(*turret) == after);
    REQUIRE(history.undo());
    CHECK(doc->parentCell(*turret) == before);
    CHECK(doc->parentCell(*gate) == before);
    REQUIRE(history.redo());
    CHECK(doc->parentCell(*gate) == after);
    CHECK_FALSE(history.erase(*controller));
    auto reopened = MissionDocument::decode(doc->fitBytes(), {doc->pakBytes().begin(), doc->pakBytes().end()}, "links", {});
    REQUIRE(reopened);
    CHECK(reopened->parentCell(*turret) == after);
    CHECK(reopened->parentCell(*gate) == after);
    CommandHistory edits(*reopened);
    REQUIRE(edits.setTeam(*controller, 2));
    CHECK_FALSE(reopened->needsMapRebuild());
    REQUIRE(edits.transform(*controller, {{0, 0, 0}}));
    CHECK(reopened->needsMapRebuild());
    REQUIRE(edits.undo());
    CHECK_FALSE(reopened->needsMapRebuild());
}

TEST_CASE("document/in-game terrain brush save and undo")
{
    auto document = MissionDocument::decode(fixtureFit(), fixturePak(), "terrain", {});
    REQUIRE(document);
    CommandHistory history(*document);
    auto edited = document->archive().packets[0].decoded;
    const auto put = [&](std::size_t offset, std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) edited[offset + i] = static_cast<std::byte>(value >> (8 * i));
    };
    put(12, std::bit_cast<std::uint32_t>(96.25f));
    put(16, 0xffff0123);
    put(24, 4);
    REQUIRE(history.setTerrain(edited));
    CHECK(document->needsMapRebuild());
    CHECK(document->modified());
    REQUIRE(history.undo());
    CHECK_FALSE(document->needsMapRebuild());
    CHECK_FALSE(document->modified());
    REQUIRE(history.redo());
    CHECK(document->needsMapRebuild());
    const auto path = std::filesystem::absolute("scratch/terrain-brush");
    std::filesystem::create_directories(path.parent_path());
    REQUIRE(document->save(path, {}));
    CHECK_FALSE(document->modified());
    auto reloaded = MissionDocument::read(path.string() + ".fit", path.string() + ".pak", {});
    REQUIRE(reloaded);
    CHECK(reloaded->archive().packets[0].decoded == edited);
    CHECK(reloaded->fitBytes() == document->fitBytes());
    CHECK(reloaded->terrain().front().elevation == 96.25f);
    CHECK(reloaded->terrain().front().texture == 0xffff0123);
    CHECK(reloaded->terrain().front().material == 4);
    CHECK(reloaded->archive().packets[1].decoded == document->archive().packets[1].decoded);
    REQUIRE(history.undo());
    CHECK(document->modified());
}

TEST_CASE("document/painted plants, climate and weather go through undo, Save, Save As and Revert")
{
  namespace fs = std::filesystem;
  for (std::size_t kindIndex = 0; kindIndex < companionCount; ++kindIndex) {
    const auto kind = static_cast<Companion>(kindIndex);
    const std::string suffix = companionSuffix[kindIndex];
    CAPTURE(suffix);
    auto document = MissionDocument::decode(fixtureFit(), fixturePak(), "plants", {});
    REQUIRE(document);
    CommandHistory history(*document);
    const std::string painted = "MC2PLANTS 1\ncells 2 64\nlayer grass 1x0 3x128\nend\n";
    const auto dir = fs::temp_directory_path() / ("mc2-plants-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto text = [](const fs::path& path) { std::ifstream in(path, std::ios::binary); return std::string(std::istreambuf_iterator<char>{in}, {}); };
    const auto file = [&](const char* stem) { return dir / (std::string(stem) + suffix); };
    REQUIRE(document->save(dir / "a", {}));
    std::ofstream(file("a"), std::ios::binary) << "not ours";
    REQUIRE(document->save(dir / "a", {}));
    CHECK(text(file("a")) == "not ours");   // unchanged text under the map's own name: the file is not touched
    REQUIRE(history.setCompanion(kind, painted));
    CHECK(document->modified());
    REQUIRE(history.undo());
    CHECK_FALSE(document->modified());
    REQUIRE(history.redo());
    REQUIRE(document->save(dir / "a", {}));
    CHECK(text(file("a")) == painted);
    CHECK_FALSE(fs::exists(file("a").string() + ".stage"));
    REQUIRE(document->save(dir / "b", {}, true));
    CHECK(text(file("b")) == painted);
    std::ofstream(file("c"), std::ios::binary) << "keep";
    CHECK_FALSE(document->save(dir / "c", {}, true));   // create-only never takes over an occupied companion name
    CHECK(text(file("c")) == "keep");
    fs::create_directories(file("d"));
    CHECK_FALSE(document->save(dir / "d", {}, true));
    CHECK(fs::is_directory(file("d")));
    CHECK_FALSE(fs::exists(dir / "d.fit"));
    {   // a bare name (current directory) with no plants file beside it still saves
        const auto before = fs::current_path();
        fs::current_path(dir);
        const auto bare = document->save("bare", {}, true);
        fs::current_path(before);
        CHECK(bare);
    }
    auto reloaded = MissionDocument::read(dir / "b.fit", dir / "b.pak", {});
    REQUIRE(reloaded);
    CHECK(reloaded->companion(kind) == painted);
    REQUIRE(history.setCompanion(kind, {}));
    REQUIRE(document->save(dir / "b", {}));
    CHECK_FALSE(fs::exists(file("b")));   // back to automatic everywhere: no file
    REQUIRE(MissionDocument::revertOverride(dir / "a.fit"));
    CHECK(fs::exists(file("a")) == (kind != Companion::plants));   // Revert leaves the climate and weather files: a shipped one is not ours to delete
    CHECK_FALSE(history.setCompanion(kind, std::string(companionByteLimit[kindIndex] + 1, 'x')));
    fs::remove_all(dir);
  }
}

TEST_CASE("document/a failed plants step keeps the map name")
{
    namespace fs = std::filesystem;
    auto document = MissionDocument::decode(fixtureFit(), fixturePak(), "plants", {});
    REQUIRE(document);
    const auto dir = fs::temp_directory_path() / ("mc2-plants-fail-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(document->save(dir / "a", {}));
    std::ofstream(dir / "a.plants", std::ios::binary) << "not ours";
    fs::create_directories(dir / "b.plants" / "x");   // a non-empty folder where b's plants file belongs
    CommandHistory history(*document);
    REQUIRE(history.setMissionSetting("TimeLimit", 900.0));
    CHECK_FALSE(document->save(dir / "b", {}));
    CHECK(document->modified());   // the failed Save As did not take the saved baseline of the still-active map
    REQUIRE(document->save(dir / "a", {}));
    CHECK_FALSE(document->modified());
    {
        std::ifstream in(dir / "a.plants", std::ios::binary);
        CHECK(std::string(std::istreambuf_iterator<char>{in}, {}) == "not ours");   // still the own map: file untouched
    }
    CHECK_FALSE(document->save(dir / "b", {}));   // the retry runs the plants step again
    fs::remove_all(dir);
}

// Trigger: MissionPackage.* and EditorInterface_imgui.cpp's package action.
TEST_CASE("package/saved mission round trip and export refusal")
{
    namespace fs = std::filesystem;
    using mc2::editor_package::exportMissionPackage;
    auto document = MissionDocument::decode(fixtureFit(), fixturePak(), "fixture", {});
    REQUIRE(document);
    const auto directory = fs::absolute(fs::path("scratch/package-roundtrip") /
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(directory);
    REQUIRE(document->save(directory / "authored", {}));
    { std::ofstream sidecar(directory / "authored.foliage.json"); sidecar << "{\"instances\":[]}"; }
    { std::ofstream sidecar(directory / "authored.weather.json"); sidecar << "{\"rain\":0.5}"; }
    { std::ofstream sidecar(directory / "authored.plants", std::ios::binary); sidecar << "MC2PLANTS 1\nend\n"; }
    const auto read = [](const fs::path& path) {
        std::ifstream input(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>{input}, {});
    };
    std::string status;
    REQUIRE(exportMissionPackage(directory / "authored.pak", directory / "mods", "roundtrip", {}, status));
    const auto root = directory / "mods/roundtrip";
    auto reloaded = MissionDocument::read(root / "data/missions/authored.fit", root / "data/missions/authored.pak", {});
    REQUIRE(reloaded);
    CHECK(reloaded->fitBytes() == document->fitBytes());
    CHECK(reloaded->archive().originalBytes == document->archive().originalBytes);
    CHECK(read(root / "data/missions/authored.foliage.json") == "{\"instances\":[]}");
    CHECK(read(root / "data/missions/authored.weather.json") == "{\"rain\":0.5}");
    CHECK(read(root / "data/missions/authored.plants") == "MC2PLANTS 1\nend\n");
    const auto manifest = nlohmann::json::parse(read(root / "package.json"));
    CHECK(manifest["schema"] == "mc2-package/1");
    CHECK(manifest["files"].size() == 7);
    CHECK(read(root / "data/campaign/roundtrip.fit").find("st FileName = \"authored\"") != std::string::npos);
    CHECK_FALSE(exportMissionPackage(directory / "authored.pak", directory / "mods", "roundtrip", {}, status));
    CHECK(read(root / "package.json") == manifest.dump(2) + '\n');
    for (const auto* id : {"../escape", "", "UPPER", "bad.", "a/b"})
        CHECK_FALSE(exportMissionPackage(directory / "authored.pak", directory / "mods", id, {}, status));
    CHECK_FALSE(exportMissionPackage(directory / "missing.pak", directory / "mods", "missing", {}, status));
    CHECK_FALSE(fs::exists(directory / "mods/missing"));
    REQUIRE(exportMissionPackage(directory / "authored.pak", directory / "mods", "dependent", {"sample_equipment"}, status));
    CHECK(nlohmann::json::parse(read(directory / "mods/dependent/mod.json"))["dependencies"][0] == "sample_equipment");
    CHECK_FALSE(exportMissionPackage(directory / "authored.pak", directory / "mods", "self", {"self"}, status));
    {   // name, author, description, the climate file and the script of the mission's own stem
        const auto setScript = [&](const char* stem, const std::string& script) {
            auto fit = read(directory / (std::string(stem) + ".fit"));
            const auto key = fit.find("ScenarioScript");
            const auto open = fit.find('"', key), close = fit.find('"', open + 1);
            REQUIRE(key != std::string::npos);
            fit.replace(open + 1, close - open - 1, script);
            std::ofstream(directory / (std::string(stem) + ".fit"), std::ios::binary) << fit;
        };
        REQUIRE(document->save(directory / "owned", {}));
        setScript("owned", "owned");
        std::ofstream(directory / "owned.biome.fit") << "FITini\n[TerrainMaterials]\nst Biome = \"desert\"\nFITend\n";
        for (const auto* suffix : {".abl", ".abi", ".abx"}) std::ofstream(directory / (std::string("owned") + suffix), std::ios::binary) << "script";
        const mc2::editor_package::PackageInfo info{"ownedmod", "Owned Mission", "A. Author", "Two maps.", {}};
        REQUIRE(exportMissionPackage(directory / "owned.pak", directory / "mods", info, status));
        const auto modJson = nlohmann::json::parse(read(directory / "mods/ownedmod/mod.json"));
        CHECK(modJson["name"] == "Owned Mission");
        CHECK(modJson["author"] == "A. Author");
        CHECK(modJson["description"] == "Two maps.");
        const auto owned = nlohmann::json::parse(read(directory / "mods/ownedmod/package.json"));
        for (const auto* suffix : {".biome.fit", ".abl", ".abi", ".abx"}) {
            const auto path = std::string("data/missions/owned") + suffix;
            CHECK(read(directory / "mods/ownedmod" / path) == read(directory / (std::string("owned") + suffix)));
            CHECK(std::ranges::any_of(owned["files"], [&](const auto& file) { return file["path"] == path; }));
        }
        REQUIRE(exportMissionPackage(directory / "owned.pak", directory / "mods", mc2::editor_package::PackageInfo{"plainmod", {}, {}, {}, {}}, status));
        const auto plain = nlohmann::json::parse(read(directory / "mods/plainmod/mod.json"));
        CHECK(plain["name"] == "plainmod");
        CHECK_FALSE(plain.contains("author"));
        CHECK_FALSE(plain.contains("description"));
        // a script of another stem belongs to that mission: not copied, and the status says so
        setScript("owned", "mc2_01");
        REQUIRE(exportMissionPackage(directory / "owned.pak", directory / "mods", "sharedmod", {}, status));
        CHECK(status.find("Uses the script of mc2_01") != std::string::npos);
        for (const auto* suffix : {".abl", ".abi", ".abx"})
            CHECK_FALSE(fs::exists(directory / "mods/sharedmod/data/missions" / (std::string("owned") + suffix)));
    }
    std::cout << "PACKAGE_PROOF=" << root.string() << '\n';
}

TEST_CASE("package follows the game's effective ScenarioScript")
{
    namespace fs = std::filesystem;
    auto document = MissionDocument::decode(fixtureFit(), fixturePak(), "fixture", {});
    REQUIRE(document);
    const auto directory = fs::absolute(fs::path("scratch/package-script") /
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto read = [](const fs::path& path) { std::ifstream in(path, std::ios::binary); return std::string(std::istreambuf_iterator<char>{in}, {}); };
    // Saves the map as `stem`, rewrites its [Script] block with `script`, puts the given script files beside it and exports it.
    const auto exported = [&](const std::string& stem, const std::string& script, std::initializer_list<const char*> files, const std::string& shared) {
        REQUIRE(document->save(directory / stem, {}));
        auto fit = read(directory / (stem + ".fit"));
        const auto at = fit.find("[Script]");
        REQUIRE(at != std::string::npos);
        const auto end = fit.find('[', at + 1);
        fit.replace(at, end - at, "[Script]\r\n" + script + "\r\n");
        std::ofstream(directory / (stem + ".fit"), std::ios::binary) << fit;
        for (const auto* suffix : files) std::ofstream(directory / (stem + suffix), std::ios::binary) << stem << suffix;
        if (!shared.empty()) for (const auto* suffix : {".abl", ".abi", ".abx"}) std::ofstream(directory / (shared + suffix), std::ios::binary) << "shared";
        std::string status;
        REQUIRE(mc2::editor_package::exportMissionPackage(directory / (stem + ".pak"), directory / "mods", stem, {}, status));
        return std::pair{directory / "mods" / stem / "data/missions", status};
    };
    const auto carried = [&](const std::pair<fs::path, std::string>& result, const std::string& stem, const char* suffix) {
        return fs::exists(result.first / (stem + suffix));
    };
    { const auto r = exported("lowerkey", "st scenarioscript = \"lowerkey\"", {".abl", ".abi"}, "");
      CHECK(carried(r, "lowerkey", ".abl")); CHECK(carried(r, "lowerkey", ".abi")); }
    { const auto r = exported("dotted", "st ScenarioScript = \"dotted.v2\"", {".abl"}, "");
      CHECK_FALSE(carried(r, "dotted", ".abl"));   // the script name is taken whole: "dotted.v2" is not "dotted"
      CHECK(r.second.find("Uses the script of dotted.v2") != std::string::npos); }
    { const auto r = exported("mixedcase", "st ScenarioScript = \"MixedCase\"", {".abl"}, "");
      CHECK(carried(r, "mixedcase", ".abl")); }
    { const auto r = exported("legacy", "st ScenarioScript = \"\"\r\nst LegacyScenarioScript = \"legacy\"", {".abl"}, "");
      CHECK(carried(r, "legacy", ".abl")); }
    { const auto r = exported("commented", "; ScenarioScript = \"other\"\r\nst ScenarioScript = \"commented\"", {".abl"}, "");
      CHECK(carried(r, "commented", ".abl")); }
    { const auto r = exported("multiline", "st ScenarioScript = \"\r\nmultiline\"", {".abl"}, "");
      CHECK(carried(r, "multiline", ".abl")); }   // the game drops the break after an opening quote that ends its line
    { const auto r = exported("repeat", "st ScenarioScript = \"repeat\"\r\nst ScenarioScript = \"other\"", {".abl"}, "");
      CHECK(carried(r, "repeat", ".abl")); }   // the first declaration wins
    { const auto r = exported("casedsec", "st ScenarioScript = \"\"\r\n[script]\r\nst ScenarioScript = \"casedsec\"", {".abl"}, "");
      CHECK_FALSE(carried(r, "casedsec", ".abl"));   // block names match exactly: [script] is not [Script]
      CHECK(r.second.find("Uses the script") == std::string::npos); }
    { const auto r = exported("onlyabi","st ScenarioScript = \"onlyabi\"", {".abi"}, "");
      CHECK_FALSE(carried(r, "onlyabi", ".abi")); }   // no .abl, no script of its own
    { const auto r = exported("sharing", "st ScenarioScript = \"shared1\"", {".abl"}, "shared1");
      CHECK_FALSE(carried(r, "sharing", ".abl"));
      for (const auto* suffix : {".abl", ".abi", ".abx"}) CHECK_FALSE(fs::exists(r.first / (std::string("shared1") + suffix)));
      CHECK(r.second.find("Uses the script of shared1") != std::string::npos);
      const auto manifest = nlohmann::json::parse(read(r.first / "../../package.json"));
      CHECK(std::ranges::none_of(manifest["files"], [](const auto& file) { return file["path"].template get<std::string>().find("shared1") != std::string::npos; })); }
    fs::remove_all(directory);
}

TEST_CASE("document/game-supported weather survives document read and Save As")
{
    namespace fs = std::filesystem;
    auto document = MissionDocument::decode(fixtureFit(), fixturePak(), "weather", {});
    REQUIRE(document);
    const auto dir = fs::temp_directory_path() / ("mc2-weather-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(document->save(dir / "a", {}));
    const std::string weather = "{\"rain\":0.5}" + std::string(100 * 1024, ' ');   // valid JSON above the old 64 KiB cap, inside the game's 512 KiB
    std::ofstream(dir / "a.weather.json", std::ios::binary) << weather;
    auto loaded = MissionDocument::read(dir / "a.fit", dir / "a.pak", {});
    REQUIRE(loaded);
    CHECK(loaded->companion(Companion::weather) == weather);
    REQUIRE(loaded->save(dir / "b", {}, true));
    {
        std::ifstream in(dir / "b.weather.json", std::ios::binary);
        CHECK(std::string(std::istreambuf_iterator<char>{in}, {}) == weather);
    }
    fs::remove_all(dir);
}

TEST_CASE("package/stock bytes export intact" * doctest::test_suite("stock-fixture"))
{
    namespace fs = std::filesystem;
    const auto directory = fs::absolute(fs::path("scratch/package-stock") /
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto source = editor::tests::inputs().stockDirectory / "mc2_01.pak";
    std::string status;
    REQUIRE(mc2::editor_package::exportMissionPackage(source, directory, "exported-stock", {}, status));
    for (const auto* suffix : {".fit", ".pak"}) {
        const auto read = [](const fs::path& path) {
            std::ifstream input(path, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>{input}, {});
        };
        CHECK(read(source.parent_path() / (std::string("mc2_01") + suffix)) ==
            read(directory / "exported-stock/data/missions" / (std::string("mc2_01") + suffix)));
    }
    std::cout << "STOCK_PACKAGE_PROOF=" << (directory / "exported-stock").string() << '\n';
}

namespace {
// The tests' own cut-off journals are seconds old: repair them at once (the product waits a minute for another program's save).
std::filesystem::path saveScratch(const char* tag)
{
    const auto dir = std::filesystem::temp_directory_path() / (std::string("mc2-") + tag + "-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(dir);
    return dir;
}
std::size_t countNamed(const std::filesystem::path& dir, std::string_view part)
{
    std::size_t n = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) n += entry.path().filename().string().find(part) != std::string::npos;
    return n;
}
}

TEST_CASE("document/a preview leaves no copies and a save keeps only its own newest previous set")
{
    namespace fs = std::filesystem;
    auto doc = MissionDocument::decode(fixtureFit(), fixturePak(), "copies", {});
    REQUIRE(doc);
    const auto dir = saveScratch("copies");
    for (int i = 0; i < 4; ++i) REQUIRE(doc->save(dir / "preview", {}, false, true));
    CHECK(countNamed(dir, ".previous.") == 0);
    CHECK(countNamed(dir, ".transaction.") == 0);
    std::ofstream(dir / "map.fit.previous.1") << "older session";   // a player's copy that is already there
    for (int i = 0; i < 4; ++i) REQUIRE(doc->save(dir / "map", {}));
    CHECK(fs::exists(dir / "map.fit.previous.1"));
    CHECK(countNamed(dir, ".previous.") == 1 + 2);
    CHECK(countNamed(dir, ".transaction.") == 1);
    fs::remove_all(dir);
}

TEST_CASE("document/companion publication failure restores the complete destination")
{
    namespace fs = std::filesystem;
    const auto text = [](const fs::path& path) { std::ifstream in(path, std::ios::binary); return std::string(std::istreambuf_iterator<char>{in}, {}); };
    auto doc = MissionDocument::decode(fixtureFit(), fixturePak(), "companions", {});
    REQUIRE(doc);
    CommandHistory history(*doc);
    const auto dir = saveScratch("companions");
    REQUIRE(history.setCompanion(Companion::weather, "{\"a\":1}"));
    REQUIRE(doc->save(dir / "m", {}));
    const auto before = text(dir / "m.fit");
    REQUIRE(history.setMissionSetting("TimeLimit", 900.0));
    REQUIRE(history.setCompanion(Companion::weather, "{\"a\":2}"));
    {   // a companion that cannot be replaced fails the Save before anything is committed
        fs::create_directories(dir / "n.biome.fit" / "x");
        REQUIRE(history.setCompanion(Companion::biome, "x"));
        CHECK_FALSE(doc->save(dir / "n", {}));
        CHECK_FALSE(fs::exists(dir / "n.fit"));
        CHECK(countNamed(dir, ".stage.") == 0);
        fs::remove_all(dir / "n.biome.fit");
        REQUIRE(history.setCompanion(Companion::biome, {}));
    }
#ifdef _WIN32
    {   // a companion that cannot be moved after the map files were published: the whole save is rolled back
        std::ifstream hold(dir / "m.weather.json");
        REQUIRE_FALSE(doc->save(dir / "m", {}));
        CHECK(text(dir / "m.fit") == before);
        CHECK(text(dir / "m.weather.json") == "{\"a\":1}");
        CHECK(countNamed(dir, ".stage.") == 0);
        CHECK(countNamed(dir, ".transaction.active") == 0);
    }
    {   // a new Save As cut right after the journal commit, and one cut between the two companion moves: reopening finishes or
        // rolls back, and a create-only retry on a rolled-back name works
        REQUIRE(history.setCompanion(Companion::biome, "{\"set\":1}"));
        for (int cut = 1; cut <= 20; ++cut) {
            CAPTURE(cut);
            const auto target = dir / ("r" + std::to_string(cut));
            MissionDocument::saveCutAfter = cut;
            const auto cutSave = doc->save(target, {}, true);
            MissionDocument::saveCutAfter = 0;
            if (cutSave) { REQUIRE(fs::exists(target.string() + ".weather.json")); break; }
            auto reopened = MissionDocument::read(target.string() + ".fit", target.string() + ".pak", {});
            if (reopened) {
                CHECK(reopened->companion(Companion::weather) == "{\"a\":2}");
                CHECK(reopened->companion(Companion::biome) == "{\"set\":1}");
            } else {
                CHECK(reopened.error().reason != "recovery_required");
                CHECK(doc->save(target, {}, true));
            }
            CHECK(countNamed(dir, "r" + std::to_string(cut) + ".weather.json.stage.") == 0);
        }
        REQUIRE(history.setCompanion(Companion::biome, {}));
    }
    REQUIRE(doc->save(dir / "m", {}));
    CHECK(text(dir / "m.weather.json") == "{\"a\":2}");
    CHECK(countNamed(dir, "m.weather.json.previous.") == 1);
#endif
    fs::remove_all(dir);
}

TEST_CASE("document/a map another program is saving or repairing is left alone")
{
    namespace fs = std::filesystem;
    auto doc = MissionDocument::decode(fixtureFit(), fixturePak(), "lock", {});
    REQUIRE(doc);
    const auto dir = saveScratch("lock");
    REQUIRE(doc->save(dir / "m", {}));
    MissionDocument::saveCutAfter = 3;
    REQUIRE_FALSE(doc->save(dir / "m", {}));
    MissionDocument::saveCutAfter = 0;
    {
        const auto other = MissionDocument::lockMap(dir / "m.fit");
        REQUIRE(other);
        const auto held = MissionDocument::read(dir / "m.fit", dir / "m.pak", {});
        REQUIRE_FALSE(held);
        CHECK(held.error().reason == "recovery_required");
        CHECK(countNamed(dir, ".stage.") == 2);
        CHECK(countNamed(dir, ".transaction.active") == 1);
        const auto busy = doc->save(dir / "m", {});
        REQUIRE_FALSE(busy);
        CHECK(busy.error().reason == "map_busy");
        CHECK_FALSE(MissionDocument::lockMap(dir / "m.fit"));
    }
    CHECK(MissionDocument::read(dir / "m.fit", dir / "m.pak", {}));
    CHECK(countNamed(dir, ".stage.") == 0);
#ifdef _WIN32
    CHECK(countNamed(dir, "save.lock") == 0);   // Windows deletes the lock file on close; POSIX keeps it so the lock is never split over two files
#endif
    fs::remove_all(dir);
}

TEST_CASE("document/a repair cut before it archives the journal is finished by the next one")
{
    namespace fs = std::filesystem;
    auto doc = MissionDocument::decode(fixtureFit(), fixturePak(), "verdict", {});
    REQUIRE(doc);
    const auto dir = saveScratch("verdict");
    REQUIRE(doc->save(dir / "m", {}));
    MissionDocument::saveCutAfter = 3;
    REQUIRE_FALSE(doc->save(dir / "m", {}));
    MissionDocument::saveCutAfter = 0;
    MissionDocument::healCutBeforeArchive = true;
    (void)MissionDocument::recover(dir / "m.fit");
    MissionDocument::healCutBeforeArchive = false;
    CHECK(countNamed(dir, ".transaction.active") == 1);   // the verdict is written but the journal is still under the live name
    CHECK(MissionDocument::recover(dir / "m.fit"));
    CHECK(countNamed(dir, ".transaction.active") == 0);
    CHECK(doc->save(dir / "m", {}));
    fs::remove_all(dir);
}

#ifdef _WIN32
TEST_CASE("document/a rollback that fails half way is finished later and never becomes a committed mixed map")
{
    namespace fs = std::filesystem;
    const auto bytes = [](const fs::path& p) { std::ifstream in(p, std::ios::binary); return std::string(std::istreambuf_iterator<char>(in), {}); };
    auto doc = MissionDocument::decode(fixtureFit(), fixturePak(), "half", {});
    REQUIRE(doc);
    const auto dir = saveScratch("half");
    REQUIRE(doc->save(dir / "m", {}));
    const auto oldFit = bytes(dir / "m.fit"), oldPak = bytes(dir / "m.pak");
    {
        CommandHistory history(*doc);
        REQUIRE(history.setMissionSetting("TimeLimit", 900.0));
        auto edited = doc->archive().packets[0].decoded;
        edited[12] = static_cast<std::byte>(0x42);
        REQUIRE(history.setTerrain(edited));
    }
    MissionDocument::saveCutAfter = 6;   // the new FIT is published, the PAK is backed up
    REQUIRE_FALSE(doc->save(dir / "m", {}));
    MissionDocument::saveCutAfter = 0;
    const auto pakPath = (dir / "m.fit").wstring();
    const HANDLE locked = CreateFileW(pakPath.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(locked != INVALID_HANDLE_VALUE);
    CHECK_FALSE(MissionDocument::recover(dir / "m.fit"));   // the new FIT cannot be removed
    CHECK_FALSE(MissionDocument::recover(dir / "m.fit"));   // and a second try must not call the half-restored map finished
    CloseHandle(locked);
    CHECK(MissionDocument::recover(dir / "m.fit"));
    CHECK(bytes(dir / "m.fit") == oldFit);
    CHECK(bytes(dir / "m.pak") == oldPak);
    CHECK(countNamed(dir, ".stage.") == 0);
    CHECK(countNamed(dir, ".journal.new") == 0);   // the journal changes state by rename over itself, leaving nothing beside it
    fs::remove_all(dir);
}
#endif

TEST_CASE("document/a save cut off at any step is finished or rolled back, never refused")
{
    namespace fs = std::filesystem;
    for (const bool hadOld : {true, false}) {
      for (const bool sidecar : {false, true}) {
        for (int cut = 1; cut <= 20; ++cut) {
            CAPTURE(hadOld); CAPTURE(sidecar); CAPTURE(cut);
            auto oldDoc = MissionDocument::decode(fixtureFit(), fixturePak(), "cut", {});
            auto newDoc = MissionDocument::decode(fixtureFit(), fixturePak(), "cut", {});
            REQUIRE((oldDoc && newDoc));
            if (sidecar) { oldDoc->importBrainSidecars({std::string("old\r\n"), {}}); newDoc->importBrainSidecars({std::string("new\r\n"), {}}); }
            {
                CommandHistory history(*newDoc);
                REQUIRE(history.setMissionSetting("TimeLimit", 900.0));
                auto edited = newDoc->archive().packets[0].decoded;
                edited[12] = static_cast<std::byte>(0x42);   // the ground changes too: the PAK differs
                REQUIRE(history.setTerrain(edited));
            }
            REQUIRE(oldDoc->fitBytes() != newDoc->fitBytes());
            REQUIRE(!std::ranges::equal(oldDoc->pakBytes(), newDoc->pakBytes()));
            oldDoc->importCompanion(Companion::weather, "{\"old\":1}");
            { CommandHistory history(*newDoc); newDoc->importCompanion(Companion::weather, "{\"old\":1}"); REQUIRE(history.setCompanion(Companion::weather, "{\"new\":2}")); }
            const auto dir = saveScratch("cut");
            if (hadOld) REQUIRE(oldDoc->save(dir / "m", {}));
            MissionDocument::saveCutAfter = cut;
            const auto cutSave = newDoc->save(dir / "m", {});
            MissionDocument::saveCutAfter = 0;
            if (cutSave) { CHECK(cut > 9); fs::remove_all(dir); break; }   // the save has no step this late: every step was cut before
            if (cut == 5 && hadOld && !sidecar) {   // no read() in between: a Save As onto the cut map must not swallow the player's map
                const auto asNew = newDoc->save(dir / "m", {}, true);
                REQUIRE_FALSE(asNew);
                CHECK(asNew.error().reason == "Mission name already in use");
            }
            auto reopened = MissionDocument::read(dir / "m.fit", dir / "m.pak", {});
            if (reopened) {
                const bool isOld = hadOld && reopened->fitBytes() == oldDoc->fitBytes() && std::ranges::equal(reopened->pakBytes(), oldDoc->pakBytes()) &&
                    (!sidecar || reopened->brainSidecars()[0] == oldDoc->brainSidecars()[0]) && reopened->companion(Companion::weather) == oldDoc->companion(Companion::weather);
                const bool isNew = reopened->fitBytes() == newDoc->fitBytes() && std::ranges::equal(reopened->pakBytes(), newDoc->pakBytes()) &&
                    (!sidecar || reopened->brainSidecars()[0] == newDoc->brainSidecars()[0]) && reopened->companion(Companion::weather) == newDoc->companion(Companion::weather);
                CHECK((isOld || isNew));
            } else CHECK((!hadOld && reopened.error().reason != "recovery_required"));   // a new map may be absent, never refused
            CHECK(countNamed(dir, ".stage.") == 0);
            CHECK(newDoc->save(dir / "m", {}, !hadOld && !reopened));   // a map that rolled back to nothing takes a create-only retry
            fs::remove_all(dir);
      }
        }
    }
}
