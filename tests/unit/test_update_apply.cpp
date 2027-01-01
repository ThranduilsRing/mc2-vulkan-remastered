// Trigger paths: tools/mc2_updater/apply.h. 1560: refusals before anything changes, the factory settings rule, and a kill after every journal
// step: the next start gives the complete old or the complete new folder, compared file by file. Only in a throw-away folder made here.
#include "doctest.h"
#include "../../tools/mc2_updater/apply.h"
#include "../../code/update_check.h"
#include <map>
#include <sstream>
#include <string>
#include <vector>
using namespace mc2::updater;
namespace fs = std::filesystem;

namespace {
using Files = std::vector<std::pair<std::string, std::string>>;
using Snapshot = std::map<std::string, std::string>;

void put16(std::string& s, std::uint64_t v) { s += static_cast<char>(v & 0xFF); s += static_cast<char>((v >> 8) & 0xFF); }
void put32(std::string& s, std::uint64_t v) { put16(s, v & 0xFFFF); put16(s, (v >> 16) & 0xFFFF); }

// A stored zip. external = the central directory's external attributes (a link: 0xA1FF << 16 with madeBy 3 << 8).
std::string rawDeflate(const std::string& data) {
    z_stream s{};
    deflateInit2(&s, 9, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
    std::string out(deflateBound(&s, static_cast<uLong>(data.size())), '\0');
    s.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    s.avail_in = static_cast<uInt>(data.size());
    s.next_out = reinterpret_cast<Bytef*>(out.data());
    s.avail_out = static_cast<uInt>(out.size());
    deflate(&s, Z_FINISH);
    out.resize(s.total_out);
    deflateEnd(&s);
    return out;
}
std::string makeZip(const Files& files, std::uint64_t madeBy = 20, std::uint64_t external = 0, bool deflated = false) {
    std::string out, cd;
    for (const auto& [name, plain] : files) {
        const auto crc = crc32(0L, reinterpret_cast<const Bytef*>(plain.data()), static_cast<uInt>(plain.size()));
        const std::string data = deflated ? rawDeflate(plain) : plain;
        const auto method = deflated ? 8 : 0;
        const auto offset = out.size();
        put32(out, 0x04034b50); put16(out, 20); put16(out, 0); put16(out, method); put16(out, 0); put16(out, 0);
        put32(out, crc); put32(out, data.size()); put32(out, plain.size()); put16(out, name.size()); put16(out, 0);
        out += name; out += data;
        put32(cd, 0x02014b50); put16(cd, madeBy); put16(cd, 20); put16(cd, 0); put16(cd, method); put16(cd, 0); put16(cd, 0);
        put32(cd, crc); put32(cd, data.size()); put32(cd, plain.size()); put16(cd, name.size()); put16(cd, 0); put16(cd, 0);
        put16(cd, 0); put16(cd, 0); put32(cd, external); put32(cd, offset);
        cd += name;
    }
    const auto cdOffset = out.size();
    out += cd;
    put32(out, 0x06054b50); put16(out, 0); put16(out, 0); put16(out, files.size()); put16(out, files.size());
    put32(out, cd.size()); put32(out, cdOffset); put16(out, 0);
    return out;
}
void write(const fs::path& p, const std::string& data) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << data;
}
std::string read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
// Every file of the game folder but our own working folders, by content.
Snapshot snapshot(const fs::path& game) {
    Snapshot s;
    for (const auto& e : fs::recursive_directory_iterator(game)) {
        const auto rel = e.path().lexically_relative(game).generic_string();
        if (rel.rfind(".mc2-update", 0) == 0 || rel.rfind(".mc2-factory", 0) == 0 || !e.is_regular_file()) continue;
        s[rel] = read(e.path());
    }
    return s;
}

const std::string oldExe = std::string("old program MechCommander 2 Vulkan 0.2.1") + '\0' + "tail";
const std::string newExe = std::string("new program MechCommander 2 Vulkan 0.2.2") + '\0' + "tail";
const Files update = {{"mc2.exe", newExe}, {"data/a.txt", "a new"}, {"data/c.txt", "c new"}, {"paks/b.mc2pak", "b new"},
                      {"system.cfg", "system factory 0.2.2"}, {"hiprefs.cfg", "hiprefs factory 0.2.2"}, {"mc2_updater.exe", "helper"}};

// A 0.2.1 install with the player's saves, options, a foreign mod and a changed system.cfg; the update zip in its working folder.
Options install(const fs::path& game, const std::string& zip = makeZip(update)) {
    std::error_code ec;
    fs::remove_all(game, ec);
    write(game / "mc2.exe", oldExe);
    write(game / "data/a.txt", "a old");
    write(game / "paks/b.mc2pak", "b old");
    write(game / "system.cfg", "system changed by the player");
    write(game / "options.cfg", "[MechCommander2]\nb UpdateCheck = TRUE\n");
    write(game / "savegame/one.sav", "save");
    write(game / "mods/foreign/mod.json", "{}");
    write(workFolder(game, "0.2.2") / "mc2-update-0.2.2.zip", zip);
    Options o;
    o.game = game;
    o.zip = workFolder(game, "0.2.2") / "mc2-update-0.2.2.zip";
    o.version = "0.2.2";
    o.retry = std::chrono::milliseconds(0);
    return o;
}
fs::path scratch(const char* name) { return fs::temp_directory_path() / "mc2_test_update_apply" / name; }
std::vector<ZipEntry> entries(std::initializer_list<const char*> names) {
    std::vector<ZipEntry> out;
    for (const char* n : names) { ZipEntry z; z.name = n; out.push_back(z); }
    return out;
}
}

TEST_CASE("updater: names that leave the folder or clash are refused") {
    CHECK(checkNames(entries({"mc2.exe", "data/a.txt", "data/"})).empty());
    CHECK_FALSE(checkNames(entries({"mc2.exe", "/etc/passwd"})).empty());
    CHECK_FALSE(checkNames(entries({"mc2.exe", "\\windows\\x"})).empty());
    CHECK_FALSE(checkNames(entries({"mc2.exe", "data\\a.txt"})).empty());
    CHECK_FALSE(checkNames(entries({"mc2.exe", "../mc2.exe"})).empty());
    CHECK_FALSE(checkNames(entries({"mc2.exe", "data/../../x"})).empty());
    CHECK_FALSE(checkNames(entries({"mc2.exe", "C:/x"})).empty());
    CHECK_FALSE(checkNames(entries({"mc2.exe", "data/a.txt:stream"})).empty());
    CHECK_FALSE(checkNames(entries({"mc2.exe", "data/A.txt", "DATA/a.TXT"})).empty());
    CHECK_FALSE(checkNames(entries({"data/a.txt"})).empty());   // no mc2.exe
    CHECK_FALSE(checkNames(entries({"mc2.exe", "data//a.txt"})).empty());
}

TEST_CASE("updater: links and encrypted entries are refused") {
    ZipEntry link;
    link.name = "data/l";
    link.madeBy = 3 << 8;
    link.external = 0xA1FFul << 16;
    auto list = entries({"mc2.exe"});
    list.push_back(link);
    CHECK(checkNames(list).find("link") != std::string::npos);
    ZipEntry locked;
    locked.name = "data/x";
    locked.flags = 1;
    list = entries({"mc2.exe"});
    list.push_back(locked);
    CHECK(checkNames(list).find("encrypted") != std::string::npos);
}

TEST_CASE("updater: the zip directory is read and each file checked by CRC") {
    const auto game = scratch("crc");
    auto o = install(game);
    std::vector<ZipEntry> list;
    std::string error;
    REQUIRE(readZipDirectory(o.zip, list, error));
    CHECK(list.size() == update.size());
    CHECK(extractEntry(o.zip, list[1], game / "x.txt", error));
    CHECK(read(game / "x.txt") == "a new");
    auto bytes = read(o.zip);
    bytes[bytes.find("a new")] = 'A';   // one changed byte
    write(o.zip, bytes);
    CHECK_FALSE(extractEntry(o.zip, list[1], game / "y.txt", error));
    CHECK_FALSE(fs::exists(game / "y.txt"));
    fs::remove_all(game);
}

TEST_CASE("updater: deflated files of any length extract, also when zlib holds output after the last input") {
    const auto game = scratch("deflate");
    auto o = install(game);
    for (std::size_t n = 65530; n < 65545; ++n) {   // zero padding at the end of a file around the size of the output buffer
        const std::string data(n + 130000, '\0');   // zlib holds output after the last input byte
        write(o.zip, makeZip({{"mc2.exe", data}}, 20, 0, true));
        std::vector<ZipEntry> list;
        std::string error;
        REQUIRE(readZipDirectory(o.zip, list, error));
        CAPTURE(n);
        CHECK(extractEntry(o.zip, list[0], game / "d.bin", error));
        CHECK(read(game / "d.bin") == data);
    }
    fs::remove_all(game);
}

TEST_CASE("updater: the player's own files in the zip never replace theirs") {
    const auto game = scratch("player");
    auto o = install(game);
    write(o.zip, makeZip({{"mc2.exe", newExe}, {"options.cfg", "zip options"}, {"prefs.cfg", "zip prefs"}, {"data/a.txt", "a new"}}));
    REQUIRE(apply(o).result == Result::Done);
    CHECK(read(game / "options.cfg") == "[MechCommander2]\nb UpdateCheck = TRUE\n");
    CHECK(read(game / "prefs.cfg") == "zip prefs");   // none before: ours
    CHECK(read(game / "data/a.txt") == "a new");
    fs::remove_all(game);
}

TEST_CASE("updater: a refused zip changes nothing in the game folder") {
    const auto game = scratch("refused");
    for (const auto& zip : {makeZip({{"data/a.txt", "x"}}), makeZip({{"mc2.exe", oldExe}}), makeZip({{"mc2.exe", newExe}, {"../evil", "x"}}),
                            std::string("not a zip at all")}) {
        auto o = install(game, zip);
        const auto before = snapshot(game);
        const auto r = apply(o);
        CHECK(r.result == Result::Failed);
        CHECK(snapshot(game) == before);
    }
    fs::remove_all(game);
}

TEST_CASE("updater: a write that fails while unpacking says the disk, leaves no new/, and the next try completes") {
    const auto game = scratch("writefail");
    for (const bool deflated : {false, true}) {
        auto o = install(game, makeZip(update, 20, 0, deflated));
        const auto before = snapshot(game);
        o.failWrite = [](const std::string& name, std::uint64_t) { return name == "data/a.txt"; };   // mc2.exe is already unpacked
        const auto r = apply(o);
        CHECK(r.result == Result::Failed);
        CHECK(r.reason == kCannotWrite);
        CHECK_FALSE(fs::exists(workFolder(game, "0.2.2") / "new"));
        CHECK(fs::exists(o.zip));
        CHECK(snapshot(game) == before);
        o.failWrite = {};
        CHECK(apply(o).result == Result::Done);
        CHECK(read(game / "data/a.txt") == "a new");
    }
    fs::remove_all(game);
}

TEST_CASE("updater: a wrong byte in a later entry is still a damaged zip, with no new/ left") {
    const auto game = scratch("damagedlater");
    auto zip = makeZip(update);
    const auto at = zip.find("b new");   // the data of paks/b.mc2pak, after mc2.exe and data/ were unpacked
    REQUIRE(at != std::string::npos);
    zip[at + 4] = 'X';
    auto o = install(game, zip);
    const auto r = apply(o);
    CHECK(r.result == Result::Failed);
    CHECK(r.reason.find("damaged at paks/b.mc2pak") != std::string::npos);
    CHECK_FALSE(fs::exists(workFolder(game, "0.2.2") / "new"));
    CHECK(fs::exists(o.zip));
    CHECK(fs::exists(workFolder(game, "0.2.2") / "journal.txt"));
    fs::remove_all(game);
}

TEST_CASE("updater: a complete update keeps the player's files") {
    const auto game = scratch("complete");
    auto o = install(game);
    const auto before = snapshot(game);
    const auto r = apply(o);
    REQUIRE(r.result == Result::Done);
    const auto after = snapshot(game);
    CHECK(after.at("mc2.exe") == newExe);
    CHECK(after.at("data/a.txt") == "a new");
    CHECK(after.at("data/c.txt") == "c new");
    CHECK(after.at("paks/b.mc2pak") == "b new");
    CHECK(after.at("savegame/one.sav") == before.at("savegame/one.sav"));
    CHECK(after.at("options.cfg") == before.at("options.cfg"));
    CHECK(after.at("mods/foreign/mod.json") == before.at("mods/foreign/mod.json"));
    CHECK(after.at("system.cfg") == "system changed by the player");   // theirs stays
    CHECK(after.at("system.cfg.new") == "system factory 0.2.2");        // ours beside it
    CHECK(after.at("hiprefs.cfg") == "hiprefs factory 0.2.2");          // none before: ours
    CHECK(fs::exists(workFolder(game, "0.2.2") / "old" / "mc2.exe"));   // old stays until the new version reached its menu
    fs::remove_all(game);
}

TEST_CASE("updater: an unchanged factory setting is replaced") {
    const auto game = scratch("factory");
    auto o = install(game);
    write(game / "system.cfg", "system factory 0.2.1");
    write(game / ".mc2-factory/system.cfg", "system factory 0.2.1");
    REQUIRE(apply(o).result == Result::Done);
    CHECK(read(game / "system.cfg") == "system factory 0.2.2");
    CHECK_FALSE(fs::exists(game / "system.cfg.new"));
    CHECK(read(game / ".mc2-factory/system.cfg") == "system factory 0.2.2");
    fs::remove_all(game);
}

TEST_CASE("updater: a factory record that cannot be written keeps the old record, is not finished, and is tried again") {
    const auto game = scratch("factory-fail");
    auto o = install(game);
    write(game / "system.cfg", "system factory 0.2.1");
    write(game / ".mc2-factory/system.cfg", "system factory 0.2.1");
    fs::create_directories(game / ".mc2-factory/system.cfg.tmp");   // the copy cannot be made
    CHECK(apply(o).result == Result::Failed);
    CHECK(read(game / ".mc2-factory/system.cfg") == "system factory 0.2.1");   // old record kept
    const auto j = readJournal(workFolder(game, "0.2.2"));
    REQUIRE(j);
    CHECK(j->committed);
    CHECK_FALSE(j->finished);
    fs::remove_all(game / ".mc2-factory/system.cfg.tmp");
    CHECK(apply(o).result == Result::Done);   // the next start records it
    CHECK(read(game / ".mc2-factory/system.cfg") == "system factory 0.2.2");
    CHECK(readJournal(workFolder(game, "0.2.2"))->finished);
    fs::remove_all(game);
}

TEST_CASE("updater: a cut before any journal header ends as stopped; a read-only record is replaced") {
    const auto game = scratch("no-journal");
    auto o = install(game);
    o.resumed = true;   // state.txt said applying
    CHECK(apply(o).result == Result::RolledBack);
    CHECK(snapshot(game).at("mc2.exe") == oldExe);
    o.resumed = false;
    write(game / "system.cfg", "system factory 0.2.1");
    write(game / ".mc2-factory/system.cfg", "system factory 0.2.1");
    fs::permissions(game / ".mc2-factory/system.cfg", fs::perms::owner_read);
    CHECK(apply(o).result == Result::Done);
    CHECK(read(game / ".mc2-factory/system.cfg") == "system factory 0.2.2");
    fs::permissions(game / ".mc2-factory/system.cfg", fs::perms::owner_all);
    writeState(game, "applying", "version 0.2.2");
    CHECK(priorApplying(game, "0.2.2"));
    CHECK_FALSE(priorApplying(game, "0.2.3"));   // a stale applying of another version is not a resume of this one
    fs::remove_all(game);
}

TEST_CASE("updater: a shipped factory file the player removed after a failed copy is not recorded, and the update ends") {
    const auto game = scratch("factory-gone");
    auto o = install(game);
    write(game / "system.cfg", "system factory 0.2.1");
    write(game / ".mc2-factory/system.cfg", "system factory 0.2.1");
    fs::create_directories(game / ".mc2-factory/system.cfg.tmp");
    CHECK(apply(o).result == Result::Failed);
    fs::remove_all(game / ".mc2-factory/system.cfg.tmp");
    fs::remove(game / "system.cfg");
    CHECK(apply(o).result == Result::Done);
    CHECK(read(game / ".mc2-factory/system.cfg") == "system factory 0.2.1");
    fs::remove_all(game);
}

TEST_CASE("updater: a cut during unpacking leaves a journal the next start closes as stopped") {
    const auto game = scratch("cut-unpack");
    auto o = install(game);
    o.progress = [](double, const std::string&) { throw 1; };   // the kill, inside the unpacking
    CHECK_THROWS(apply(o));
    o.progress = nullptr;
    o.resumed = true;
    write(workFolder(game, "0.2.2") / "mc2_updater.exe", "helper");
    writeState(game, "applying", "version 0.2.2");
    CHECK(resumeCommand(game, 7).size() == 10);
    CHECK(apply(o).result == Result::RolledBack);   // what the resumed helper calls
    CHECK(snapshot(game).at("mc2.exe") == oldExe);
    CHECK(resumeCommand(game, 7).empty());
    fs::remove_all(game);
}

TEST_CASE("updater: a cut off before the journal says begin is resumed and ends as stopped before it changed the game") {
    const auto game = scratch("pre-begin");
    auto o = install(game);
    const auto work = workFolder(game, "0.2.2");
    write(work / "journal.txt", "mc2-update-journal 1\nversion 0.2.2\n");
    write(work / "mc2_updater.exe", "helper");
    writeState(game, "applying", "version 0.2.2");
    CHECK(resumeCommand(game, 7).size() == 10);
    CHECK(apply(o).result == Result::Done);   // a fresh start (state not applying) drops the begin-less journal and updates
    write(game / "mc2.exe", oldExe);
    write(work / "journal.txt", "mc2-update-journal 1\nversion 0.2.2\n");
    o.resumed = true;
    const auto r = apply(o);   // what the resumed helper calls
    CHECK(r.result == Result::RolledBack);
    CHECK(r.reason == "the update was stopped before it changed the game");
    CHECK(snapshot(game).at("mc2.exe") == oldExe);
    CHECK(resumeCommand(game, 7).empty());
    CHECK(apply(o).result == Result::Done);   // the offer works again
    fs::remove_all(game);
}

TEST_CASE("updater: a factory setting that cannot be read counts as changed and stays") {
    const auto game = scratch("unreadable");
    install(game);
    const auto work = workFolder(game, "0.2.2");
    write(work / "new/system.cfg", "system factory 0.2.2");
    write(game / "system.cfg", "system factory 0.2.3");   // one digit changed by the player: the same size as ours
#ifdef _WIN32
    HANDLE held = CreateFileW((game / "system.cfg").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);   // a scanner
    REQUIRE(held != INVALID_HANDLE_VALUE);
    CHECK(targetFor(game, work, "system.cfg") == "system.cfg.new");
    CloseHandle(held);
#else
    fs::permissions(game / "system.cfg", fs::perms::none);
    if (!std::ifstream(game / "system.cfg")) CHECK(targetFor(game, work, "system.cfg") == "system.cfg.new");   // root reads it anyway
    fs::permissions(game / "system.cfg", fs::perms::owner_all);
#endif
    CHECK(targetFor(game, work, "system.cfg") == "system.cfg.new");   // readable: the digit differs
    write(game / "system.cfg", "system factory 0.2.2");
    CHECK(targetFor(game, work, "system.cfg") == "system.cfg");
    fs::remove_all(game);
}

#ifdef _WIN32
TEST_CASE("updater: a finished journal left in the working folder does not make the next update of that version a no-op") {
    const auto game = scratch("finished-kept");
    auto o = install(game);
    REQUIRE(apply(o).result == Result::Done);
    write(game / "mc2.exe", oldExe);   // the old version put back by hand; .mc2-update/0.2.2 still holds its finished journal
    REQUIRE(apply(o).result == Result::Done);
    CHECK(snapshot(game).at("mc2.exe") == newExe);
    fs::remove_all(game);
}

TEST_CASE("updater: a restart Windows refuses is reported, not taken as started") {
    const auto game = scratch("restart");
    fs::create_directories(game);
    CHECK_FALSE(startGame(game));   // no mc2.exe there
    fs::remove_all(game);
}
#endif

TEST_CASE("updater: a stop at any step, a scanner taking files from new/, then the restart path leaves the complete old or new folder") {
    const auto reference = scratch("reference");
    auto ro = install(reference);
    const Snapshot oldFolder = snapshot(reference);
    int steps = 0;
    ro.beforeStep = [&](int step) { steps = std::max(steps, step + 1); return true; };
    REQUIRE(apply(ro).result == Result::Done);
    const Snapshot newFolder = snapshot(reference);
    REQUIRE(steps > 8);
    int sawOld = 0, sawNew = 0;
    for (const bool lose : {false, true})   // true: a scanner removes every file still in new/ while the helper is stopped
    for (int kill = 0; kill < steps; ++kill) {
        CAPTURE(kill);
        CAPTURE(lose);
        const auto game = scratch("kill");
        auto o = install(game);
        o.beforeStep = [kill](int step) { return step != kill; };
        REQUIRE(apply(o).result == Result::Killed);
        for (const auto& file : oldFolder) CHECK_MESSAGE(fs::exists(game / file.first), file.first << " is missing after a stop");   // the game can still start
        const auto work = workFolder(game, "0.2.2");
        std::error_code ec;
        if (lose) fs::remove_all(work / "new", ec);
        // the restart path: the game starts, finds the cut-off update, starts the helper copy, which finishes or undoes
        writeState(game, "applying", "version 0.2.2");
        write(work / "mc2_updater.exe", "helper");
        CHECK(resumeCommand(game, 7).size() == 10);
        Options again = o;
        again.beforeStep = {};
        const auto r = apply(again);
        CHECK((r.result == Result::Done || r.result == Result::RolledBack));
        const auto now = snapshot(game);
        const bool isOld = now == oldFolder, isNew = now == newFolder;
        CHECK((isOld || isNew));
        CHECK(fs::exists(game / "mc2.exe"));
        sawOld += isOld;
        sawNew += isNew;
        // the journal is closed: a third start of the same helper finds nothing unfinished
        const auto j = readJournal(work);
        REQUIRE(j);
        CHECK((j->committed || j->undone));
    }
    CHECK(sawOld > 0);
    CHECK(sawNew > 0);
    std::error_code ec;
    fs::remove_all(scratch("kill"), ec);
    fs::remove_all(reference, ec);
}

TEST_CASE("updater: a journal line that cannot be written (full disk) undoes the update") {
    const auto game = scratch("full");
    auto o = install(game);
    const auto before = snapshot(game);
    const auto journal = workFolder(game, "0.2.2") / "journal.txt";
    o.beforeStep = [&](int step) {   // the journal can no longer be appended to
        if (step == 4) { std::error_code ec; fs::remove(journal, ec); fs::create_directory(journal, ec); }
        return true;
    };
    const auto r = apply(o);
    CHECK(r.result != Result::Killed);
    CHECK(snapshot(game) == before);
    fs::remove_all(game);
}

TEST_CASE("updater: a journal without sizes and checksums cannot prove a finished update: undone") {
    const auto game = scratch("nosum");
    auto o = install(game);
    const Snapshot before = snapshot(game);
    int last = 0;
    o.beforeStep = [&](int step) { last = step; return true; };
    REQUIRE(apply(o).result == Result::Done);
    o = install(game);
    o.beforeStep = [&](int step) { return step != last; };   // every file in place, the commit missing
    REQUIRE(apply(o).result == Result::Killed);
    const auto journal = workFolder(game, "0.2.2") / "journal.txt";
    std::string text = read(journal), cut;
    for (std::size_t at = 0; at < text.size();) {   // the plan lines as an older helper wrote them
        const auto end = text.find('\n', at);
        std::string line = text.substr(at, end - at);
        if (line.rfind("plan\t", 0) == 0) for (int k = 0; k < 2; ++k) line.resize(line.rfind('\t'));
        cut += line + "\n";
        at = end + 1;
    }
    write(journal, cut);
    o.beforeStep = {};
    CHECK(apply(o).result == Result::RolledBack);
    CHECK(snapshot(game) == before);
    fs::remove_all(game);
}

#ifdef _WIN32
TEST_CASE("updater: a placed file that cannot be read at rollback leaves the journal open for the next try") {
    const auto game = scratch("lockedundo");
    auto o = install(game);
    const Snapshot before = snapshot(game);
    int last = 0;
    o.beforeStep = [&](int step) { last = step; return true; };
    REQUIRE(apply(o).result == Result::Done);
    o = install(game);
    o.beforeStep = [&](int step) { return step != last; };   // every file in place, the commit missing
    REQUIRE(apply(o).result == Result::Killed);
    const auto work = workFolder(game, "0.2.2");
    const auto j = readJournal(work);
    REQUIRE(j);
    o.beforeStep = {};
    const std::wstring held = (game / "data/a.txt").wstring();
    HANDLE h = CreateFileW(held.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);   // no sharing: unreadable
    REQUIRE(h != INVALID_HANDLE_VALUE);
    CHECK_FALSE(undo(o, *j));
    CHECK_FALSE(readJournal(work)->undone);
    CloseHandle(h);
    CHECK(undo(o, *j));
    CHECK(snapshot(game) == before);
    fs::remove_all(game);
}

TEST_CASE("updater: a record that is held during the --undo leaves the undo open for the next try") {
    const auto game = scratch("undo_held_record");
    const auto o = install(game);
    write(game / ".mc2-factory/system.cfg", "record of the update before");
    REQUIRE(apply(o).result == Result::Done);
    const std::wstring held = (game / ".mc2-factory/system.cfg").wstring();
    HANDLE h = CreateFileW(held.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    CHECK(undoCommitted(o).result == Result::Failed);
    CHECK(readJournal(workFolder(game, "0.2.2"))->undoCut());   // the state stays applying: the game resumes it, nothing deletes the helper
    CloseHandle(h);
    CHECK(undoCommitted(o).result == Result::RolledBack);
    CHECK(read(game / ".mc2-factory/system.cfg") == "record of the update before");
    CHECK_FALSE(readJournal(workFolder(game, "0.2.2"))->undoCut());
    fs::remove_all(game);
}

TEST_CASE("updater: an --undo that fails on a held file keeps old/ and is resumed, not ended as failed") {
    const auto game = scratch("undo_held");
    auto o = install(game);
    const Snapshot before = snapshot(game);
    REQUIRE(apply(o).result == Result::Done);
    const auto work = workFolder(game, "0.2.2");
    write(work / "mc2_updater.exe", "helper");
    const std::wstring held = (game / "data/a.txt").wstring();
    HANDLE h = CreateFileW(held.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    CHECK(undoCommitted(o).result == Result::Failed);
    CHECK(fs::is_directory(work / "old"));
    REQUIRE(readJournal(work));
    CHECK(readJournal(work)->undoCut());
    CHECK(apply(o).result == Result::Failed);   // a fresh update finishes the stopped undo first: old/ stays while the file is held
    CHECK(fs::is_directory(work / "old"));
    CHECK(readJournal(work)->undoCut());
    REQUIRE(writeState(game, "applying", "version 0.2.2"));
    const auto resume = resumeCommand(game, 1);
    REQUIRE_FALSE(resume.empty());
    CHECK(std::find(resume.begin(), resume.end(), "--undo") != resume.end());
    CloseHandle(h);
    CHECK(undoCommitted(o).result == Result::RolledBack);
    CHECK(snapshot(game) == before);
    fs::remove_all(game);
}

TEST_CASE("updater: a lost kept copy of a file that cannot be read is refused at once, and one lost between two tries of an --undo is refused, not 'undone'") {
    const auto game = scratch("undo_held_lost");
    const auto o = install(game);
    REQUIRE(apply(o).result == Result::Done);
    const auto work = workFolder(game, "0.2.2");
    fs::rename(work / "old/data/a.txt", game / "lost-a.bak");
    const auto after = snapshot(game);
    const std::wstring held = (game / "data/a.txt").wstring();
    HANDLE h = CreateFileW(held.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    CHECK(undoCommitted(o).result == Result::Failed);
    CHECK_FALSE(readJournal(work)->undoing);   // nothing moved, "undoing" not written: the new exe stays with the new data
    CloseHandle(h);
    CHECK(snapshot(game) == after);
    // a try that began, then the copy is lost
    fs::rename(game / "lost-a.bak", work / "old/data/a.txt");
    h = CreateFileW(held.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    CHECK(undoCommitted(o).result == Result::Failed);
    REQUIRE(readJournal(work)->undoCut());
    fs::rename(work / "old/data/a.txt", game / "lost-a.bak");
    CloseHandle(h);
    const auto resumed = undoCommitted(o);
    CHECK(resumed.result == Result::Failed);   // undo() itself stops at the file that has no copy to give back
    CHECK_FALSE(readJournal(work)->undone);
    fs::remove_all(game);
}
#endif

TEST_CASE("updater: read-only files are replaced and the kept copy stays read-only") {
    const auto game = scratch("readonly");
    auto o = install(game);
    for (const char* name : {"mc2.exe", "data/a.txt"}) fs::permissions(game / name, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove);
    REQUIRE(apply(o).result == Result::Done);
    CHECK(read(game / "mc2.exe") == newExe);
    CHECK(read(game / "data/a.txt") == "a new");
    CHECK(read(workFolder(game, "0.2.2") / "old/data/a.txt") == "a old");
    CHECK((fs::status(workFolder(game, "0.2.2") / "old/mc2.exe").permissions() & fs::perms::owner_write) == fs::perms::none);
    std::error_code ec;
    fs::remove_all(game, ec);
}

TEST_CASE("updater: the game starts the helper at most twice for one stopped update") {
    const auto game = scratch("tries");
    install(game);
    CHECK(resumeTries(game) == 0);
    REQUIRE(noteResumeTry(game));
    REQUIRE(noteResumeTry(game));
    CHECK(resumeTries(game) == maxResumeTries);
    clearResumeTries(game);
    CHECK(resumeTries(game) == 0);
    fs::remove_all(game);
}

TEST_CASE("updater: a file that cannot be put in place undoes everything") {
    const auto game = scratch("held");
    auto o = install(game);
    const auto before = snapshot(game);
    o.beforeStep = [&](int step) {   // the new paks file vanishes (as if held open beyond the retry) when its turn comes
        if (step == 4) { std::error_code ec; fs::remove(workFolder(game, "0.2.2") / "new" / "paks" / "b.mc2pak", ec); }
        return true;
    };
    const auto r = apply(o);
    CHECK(r.result == Result::RolledBack);
    CHECK(snapshot(game) == before);
    fs::remove_all(game);
}

TEST_CASE("updater: the game restarts an update cut off while applying") {
    const auto game = scratch("resume");
    auto o = install(game);
    o.beforeStep = [](int step) { return step != 3; };
    REQUIRE(apply(o).result == Result::Killed);
    writeState(game, "applying", "version 0.2.2");
    CHECK(resumeCommand(game, 7).empty());   // no helper copy in the working folder yet
    write(workFolder(game, "0.2.2") / "mc2_updater.exe", "helper");
    const auto cmd = resumeCommand(game, 7);
    REQUIRE(cmd.size() == 10);
    CHECK(cmd[0] == toUtf8(workFolder(game, "0.2.2") / "mc2_updater.exe"));
    CHECK(cmd[6] == "0.2.2");
    CHECK(cmd[8] == "7");
    writeState(game, "done", "updated to 0.2.2");
    CHECK(resumeCommand(game, 7).empty());
    fs::remove_all(game);
}

TEST_CASE("updater: only an unfinished journal is resumed, the newest by number, and a finish is recorded once") {
    const auto game = scratch("resume2");
    auto o = install(game);
    REQUIRE(apply(o).result == Result::Done);   // 0.2.2: committed and finished
    write(workFolder(game, "0.2.2") / "mc2_updater.exe", "helper");
    write(workFolder(game, "0.2.3") / "mc2_updater.exe", "helper");   // 0.2.3 was cut off while unpacking: no journal yet
    writeState(game, "applying", "version 0.2.3");
    CHECK(resumeCommand(game, 7).size() == 10);   // no journal header reached the disk: the helper ends it as stopped
    write(game / "system.cfg", "the player edited this later");
    const auto j = readJournal(workFolder(game, "0.2.2"));
    REQUIRE(j);
    CHECK(j->finished);
    finish(o, *j);   // a second finish must not record the player's later edit as the factory copy
    CHECK(read(game / ".mc2-factory/system.cfg") != "the player edited this later");
    write(workFolder(game, "0.2.4") / "mc2_updater.exe", "helper");   // committed, cut off before the factory settings were recorded
    write(workFolder(game, "0.2.4") / "journal.txt", "mc2-update-journal 1\nversion 0\nbegin\ncommit\n");
    CHECK(resumeCommand(game, 7)[6] == "0.2.3");   // state.txt names 0.2.3, not this folder
    writeState(game, "applying", "version 0.2.4");
    REQUIRE(resumeCommand(game, 7).size() == 10);
    CHECK(resumeCommand(game, 7)[6] == "0.2.4");
    const auto w = workFolder(game, "0.2.10");   // numbers, not text: 0.2.10 is a folder of its own
    write(w / "mc2_updater.exe", "helper");
    write(w / "journal.txt", "mc2-update-journal 1\nversion 0\nbegin\n");
    writeState(game, "applying", "version 0.2.10");
    REQUIRE(resumeCommand(game, 7).size() == 10);
    CHECK(resumeCommand(game, 7)[6] == "0.2.10");
    writeState(game, "applying", "version ../..");
    CHECK(resumeCommand(game, 7).empty());
    fs::remove_all(game);
}

// The system.cfg of vulkan-0.2.1: res/system.cfg lost five lines after it (6eeb87ff35); they are put back before the line each preceded.
std::string stock021System() {
    const std::pair<const char*, const char*> removed[] = {
        {"ul soundHeapSize", "ul logisticsHeapSize = 16777215\n"},
        {"st savePath", "st paletteName = \"palette\"\nst palettePath = \"data/palette/\"\n"},
        {"st tilePath", "st tile90Path = \"data/tiles/\"\n"},
        {"st missionPath", "st missionName = \"MechCmdr1\"\n"}};
    std::istringstream today(read(fs::path(MC2_UPDATE_SOURCE_ROOT) / "res" / "system.cfg"));
    std::string shipped, line;
    while (std::getline(today, line)) {
        for (const auto& [before, extra] : removed)
            if (line.rfind(before, 0) == 0) shipped += extra;
        shipped += line + "\n";
    }
    return shipped;
}

TEST_CASE("updater: the 0.2.1 factory settings are known by size and CRC") {
    const fs::path res = fs::path(MC2_UPDATE_SOURCE_ROOT) / "res";   // hiprefs.cfg is unchanged since vulkan-0.2.1
    const auto game = scratch("stock021");
    write(game / "system.cfg", stock021System());
    CHECK(isShippedCopy(game / "system.cfg", "system.cfg"));
    CHECK(isShippedCopy(res / "hiprefs.cfg", "hiprefs.cfg"));
    CHECK_FALSE(isShippedCopy(game / "system.cfg", "hiprefs.cfg"));
    CHECK_FALSE(isShippedCopy(game / "system.cfg", "minprefs.cfg"));
    fs::remove_all(game);
}

TEST_CASE("updater: an untouched system.cfg of 0.2.2 to 0.2.4 is replaced without a record, an edited one stays with .new") {
    const auto game = scratch("shipped024");
    const auto work = game / ".mc2-update" / "0.2.5";
    write(work / "new/system.cfg", "system factory 0.2.5");
    const fs::path res = fs::path(MC2_UPDATE_SOURCE_ROOT) / "res" / "system.cfg";   // the 0.2.4 copy (1205 bytes, unchanged since 0.2.2)
    write(game / "system.cfg", read(res));
    CHECK(targetFor(game, work, "system.cfg") == "system.cfg");
    write(game / "system.cfg", read(res) + " ");
    CHECK(targetFor(game, work, "system.cfg") == "system.cfg.new");
    fs::remove_all(game);
}

TEST_CASE("updater: a 0.2.1 factory system.cfg is replaced by today's, a changed one is kept") {
    const auto game = scratch("stock021plan");
    const auto work = game / ".mc2-update" / "0.2.2";
    write(work / "new/system.cfg", "system factory 0.2.2");
    write(game / "system.cfg", stock021System());
    CHECK(targetFor(game, work, "system.cfg") == "system.cfg");
    write(game / "system.cfg", stock021System() + " ");
    CHECK(targetFor(game, work, "system.cfg") == "system.cfg.new");
    fs::remove_all(game);
}

TEST_CASE("updater: a game started while the helper's lock exists goes on only after an end word") {
    for (const char* word : {"done", "rolledback", "failed"}) CHECK(helperHasEnded(word));
    for (const char* word : {"applying", "", "ready", "downloading", "garbage"}) CHECK_FALSE(helperHasEnded(word));
    for (const bool editor : {false, true}) {   // the Mission Editor start is blocked like the game's while the helper swaps files
        CHECK(startAction(editor, true, "applying") == StartAction::Block);
        CHECK(startAction(editor, true, "") == StartAction::Block);
        CHECK(startAction(editor, true, "done") == StartAction::Go);
    }
    CHECK(startAction(true, false, "applying") == StartAction::Go);       // no helper: the editor never starts a recovery
    CHECK(startAction(false, false, "applying") == StartAction::Recover);
}

TEST_CASE("updater: a version that is not X.Y.Z names no folder") {
    CHECK(versionParts("0.2.10"));
    for (const char* v : {"", "..", "0.2", "0.2.", "0..2", "1.2.3.4", "0.2.x", "0.2.1234567", "../x.1.2"}) CHECK_FALSE(versionParts(v));
    const auto game = scratch("dots");
    auto o = install(game);
    o.version = "..";
    CHECK(apply(o).result == Result::Failed);
    fs::remove_all(game);
}

TEST_CASE("updater: mc2.exe must carry the version it is installed as") {
    const auto game = scratch("version");
    write(game / "mc2.exe", newExe);
    CHECK(exeHasVersion(game / "mc2.exe", "0.2.2"));
    CHECK_FALSE(exeHasVersion(game / "mc2.exe", "0.2.21"));
    CHECK_FALSE(exeHasVersion(game / "mc2.exe", "0.2.1"));
    fs::remove_all(game);
}

TEST_CASE("updater: a shipped mod file the player edited stays, ours goes beside it without replacing any .new") {
    const std::string mod = "mods/magic-x/data/objects/compbas.csv";
    const auto game = scratch("modfile");
    auto o = install(game, makeZip({{"mc2.exe", newExe}, {mod, "ours 0.2.2"}}));
    write(game / mod, "edited by the player");   // no record: an unknown edit
    write(game / (mod + ".new"), "an earlier edit kept beside");
    REQUIRE(apply(o).result == Result::Done);
    CHECK(read(game / mod) == "edited by the player");
    CHECK(read(game / (mod + ".new")) == "an earlier edit kept beside");
    CHECK(read(game / (mod + ".new2")) == "ours 0.2.2");
    CHECK(read(game / ".mc2-factory" / mod) == "ours 0.2.2");   // the record of a nested path
    // the next update: an unchanged file (the record says it was ours) is replaced
    auto o2 = install(game, makeZip({{"mc2.exe", newExe}, {mod, "ours 0.2.3"}}));
    write(game / mod, "ours 0.2.2");
    write(game / ".mc2-factory" / mod, "ours 0.2.2");
    REQUIRE(apply(o2).result == Result::Done);
    CHECK(read(game / mod) == "ours 0.2.3");
    fs::remove_all(game);
}

TEST_CASE("updater: our own tree pack is replaced without a record, a magic mod edit stays") {
    const std::string tree = "mods/remastered-trees/data/palm.glb", magic = "mods/magic-x/mod.json";
    const auto game = scratch("ownpack");
    auto o = install(game, makeZip({{"mc2.exe", newExe}, {tree, "palm 0.2.3"}, {magic, "ours 0.2.3"}}));
    write(game / tree, "palm 0.2.2");   // hand-unpacked: no .mc2-factory record
    write(game / magic, "edited by the player");
    REQUIRE(apply(o).result == Result::Done);
    CHECK(read(game / tree) == "palm 0.2.3");
    CHECK_FALSE(fs::exists(game / (tree + ".new")));
    CHECK(read(game / magic) == "edited by the player");
    CHECK(read(game / (magic + ".new")) == "ours 0.2.3");
    fs::remove_all(game);
}

TEST_CASE("updater: the game puts an older updater's .new tree files in place, only with the record, only in our pack") {
    const std::string tree = "mods/remastered-trees/data/palm.glb", foreign = "mods/remastered-trees/data/oak.glb", other = "mods/magic-x/a.csv";
    const auto game = scratch("repair");
    write(game / tree, "old");                               write(game / (tree + ".new"), "ours");
    write(game / ".mc2-factory" / tree, "ours");
    write(game / foreign, "mine");                           write(game / (foreign + ".new"), "ours");   // no record
    write(game / other, "mine");                             write(game / (other + ".new"), "ours");
    write(game / ".mc2-factory" / other, "ours");
    write(game / (tree.substr(0, tree.size() - 4) + "2.glb.new"), "unrelated");   // not a leftover of palm.glb
    const auto log = mc2::update::repairOwnPackLeftovers(game);
    CHECK(read(game / tree) == "ours");
    CHECK_FALSE(fs::exists(game / (tree + ".new")));
    CHECK(read(game / foreign) == "mine");                   // no record: untouched
    CHECK(read(game / (foreign + ".new")) == "ours");
    CHECK(log.size() == 2);                                  // oak.glb and palm2.glb have no record
    CHECK(read(game / other) == "mine");                     // another mod: untouched
    CHECK(read(game / (other + ".new")) == "ours");
    write(game / (tree + ".new"), "player edit");            // other bytes than the record: nothing changes
    write(game / (tree + ".new2"), "other");
    mc2::update::repairOwnPackLeftovers(game);
    CHECK(read(game / tree) == "ours");
    CHECK(read(game / (tree + ".new")) == "player edit");
    CHECK(read(game / (tree + ".new2")) == "other");
    fs::remove_all(game);
}

TEST_CASE("updater: --undo after a finished update gives the bytes of before, a second undo and a cut one change nothing wrong") {
    const auto game = scratch("undo_done");
    const auto o = install(game);
    const auto before = snapshot(game);
    REQUIRE(apply(o).result == Result::Done);
    CHECK(snapshot(game) != before);
    // a cut half way: one old file already back, its kept copy still there, the journal not closed
    const auto old = workFolder(game, "0.2.2") / "old" / "data/a.txt";
    REQUIRE(fs::exists(old));
    fs::rename(old, game / "data/a.txt");
    write(workFolder(game, "0.2.2") / "old" / "data/a.txt", "a old");
    CHECK(undoCommitted(o).result == Result::RolledBack);
    CHECK(snapshot(game) == before);
    CHECK_FALSE(fs::exists(game / ".mc2-factory" / "system.cfg"));   // our record went with the files it described
    const auto again = undoCommitted(o);
    CHECK(again.result == Result::RolledBack);
    CHECK(snapshot(game) == before);
    fs::remove_all(workFolder(game, "0.2.2") / "old");
    write(game / "data/a.txt", "a old");
    CHECK(undoCommitted(o).result == Result::RolledBack);   // the journal says undone: nothing is touched
    CHECK(snapshot(game) == before);
    fs::remove_all(game);
}

TEST_CASE("updater: after an --undo the record of an accepted factory file is the old file, so the next update replaces it") {
    const auto game = scratch("undo_record");
    const std::string mod = "mods/magic-x/a.csv";
    const std::string same = "mods/magic-x/b.csv";
    const auto o = install(game, makeZip({{"mc2.exe", newExe}, {mod, "new 1"}, {same, "unchanged"}, {"mods/magic-x/d.csv", "shipped d 2"}}));
    write(game / "mods/magic-x/d.csv", "edited by the player");
    write(game / ".mc2-factory/mods/magic-x/d.csv", "shipped d 1");
    write(game / same, "unchanged");
    write(game / ".mc2-factory" / same, "unchanged");
    write(game / mod, "old factory");
    write(game / ".mc2-factory" / mod, "old factory");
    REQUIRE(apply(o).result == Result::Done);
    CHECK(read(game / ".mc2-factory" / mod) == "new 1");
    REQUIRE(undoCommitted(o).result == Result::RolledBack);
    CHECK(read(game / mod) == "old factory");
    CHECK(read(game / ".mc2-factory" / mod) == "old factory");
    CHECK(read(game / ".mc2-factory" / same) == "unchanged");   // the same bytes before and after: the record stays
    CHECK(read(game / ".mc2-factory/mods/magic-x/d.csv") == "shipped d 1");   // laid aside as .new: its old record is back, the edit untouched
    CHECK(read(game / "mods/magic-x/d.csv") == "edited by the player");
    {   // a cut between the "undone" line and the records: the next --undo puts the record back, once
        write(game / ".mc2-factory/mods/magic-x/d.csv", "shipped d 2");
        const auto journal = workFolder(game, "0.2.2") / "journal.txt";
        auto text = read(journal);
        text.erase(text.rfind("records"));
        write(journal, text);
        REQUIRE(readJournal(workFolder(game, "0.2.2"))->undoCut());
        CHECK(undoCommitted(o).result == Result::RolledBack);
        CHECK(read(game / ".mc2-factory/mods/magic-x/d.csv") == "shipped d 1");
        CHECK_FALSE(readJournal(workFolder(game, "0.2.2"))->undoCut());
    }
    write(o.zip, makeZip({{"mc2.exe", newExe}, {mod, "new 1"}, {same, "changed in the next release"}}));
    REQUIRE(apply(o).result == Result::Done);   // the update again, now with b.csv changed
    CHECK(read(game / mod) == "new 1");
    CHECK_FALSE(fs::exists(game / (mod + ".new")));
    CHECK(read(game / same) == "changed in the next release");
    CHECK_FALSE(fs::exists(game / (same + ".new")));
    fs::remove_all(game);
}

TEST_CASE("updater: --undo refuses when the old files are gone or the update is not finished") {
    const auto game = scratch("undo_refused");
    const auto o = install(game);
    CHECK(undoCommitted(o).result == Result::Failed);   // no journal
    REQUIRE(apply(o).result == Result::Done);
    const auto after = snapshot(game);
    fs::remove_all(workFolder(game, "0.2.2") / "old");
    CHECK(undoCommitted(o).result == Result::Failed);
    CHECK(snapshot(game) == after);
    fs::remove_all(game);
}

TEST_CASE("updater: --undo with one kept copy gone is refused by name and moves nothing; a resumed one still completes") {
    const auto game = scratch("undo_lost_copy");
    const auto o = install(game);
    REQUIRE(apply(o).result == Result::Done);
    const auto old = workFolder(game, "0.2.2") / "old";
    REQUIRE(fs::exists(old / "data/a.txt"));
    fs::rename(old / "data/a.txt", game / "lost-a.bak");
    const auto after = snapshot(game);
    const auto refused = undoCommitted(o);
    CHECK(refused.result == Result::Failed);
    CHECK(refused.reason.find("data/a.txt") != std::string::npos);
    CHECK(snapshot(game) == after);   // no other file went back, and "undoing" was not written
    CHECK_FALSE(readJournal(workFolder(game, "0.2.2"))->undoing);
    fs::rename(game / "lost-a.bak", old / "data/a.txt");
    CHECK(undoCommitted(o).result == Result::RolledBack);
    fs::remove_all(game);
}

TEST_CASE("updater: the game puts an older helper's .new settings in place once, only over a shipped copy, never over an edit") {
    const std::string shipped = read(fs::path(MC2_UPDATE_SOURCE_ROOT) / "res" / "system.cfg");
    const auto game = scratch("repair_settings");
    write(game / "system.cfg", shipped);               write(game / "system.cfg.new", "ours 0.2.5");
    write(game / ".mc2-factory/system.cfg", "ours 0.2.5");
    write(game / "hiprefs.cfg", "edited by the player"); write(game / "hiprefs.cfg.new", "ours 0.2.5");
    write(game / ".mc2-factory/hiprefs.cfg", "ours 0.2.5");
    write(game / "mods/magic-x/a.csv", shipped);       write(game / "mods/magic-x/a.csv.new", "ours");   // not in the table
    write(game / ".mc2-factory/mods/magic-x/a.csv", "ours");
    const auto log = mc2::update::repairSettingsLeftovers(game);
    CHECK(read(game / "system.cfg") == "ours 0.2.5");
    CHECK_FALSE(fs::exists(game / "system.cfg.new"));
    CHECK(read(game / "hiprefs.cfg") == "edited by the player");
    CHECK(read(game / "hiprefs.cfg.new") == "ours 0.2.5");
    CHECK(read(game / "mods/magic-x/a.csv") == shipped);
    CHECK(log.size() == 2);
    mc2::update::repairSettingsLeftovers(game);        // the second run changes nothing
    CHECK(read(game / "system.cfg") == "ours 0.2.5");
    CHECK(read(game / "hiprefs.cfg") == "edited by the player");
    fs::remove_all(game);
}

TEST_CASE("updater: the repair removes only leftovers equal to the record or the replaced file, never a player's .newN") {
    const std::string tree = "mods/remastered-trees/data/palm.glb";
    const auto game = scratch("repair_keep");
    write(game / tree, "old");
    write(game / (tree + ".new"), "old");            // a copy of the replaced file: goes
    write(game / (tree + ".new2"), "player edit");   // the player's own: stays
    write(game / (tree + ".new3"), "ours");          // the newest, equal to the record: put in place
    write(game / ".mc2-factory" / tree, "ours");
    mc2::update::repairOwnPackLeftovers(game);
    CHECK(read(game / tree) == "ours");
    CHECK_FALSE(fs::exists(game / (tree + ".new")));
    CHECK(read(game / (tree + ".new2")) == "player edit");
    CHECK_FALSE(fs::exists(game / (tree + ".new3")));
    fs::remove_all(game);
}

TEST_CASE("updater: a new file that is gone before the commit is rolled back, never reported as done") {
    const auto game = scratch("vanished");
    auto o = install(game);
    int steps = 0;
    {
        auto count = install(scratch("vanished-ref"));
        count.beforeStep = [&](int step) { steps = std::max(steps, step + 1); return true; };
        REQUIRE(apply(count).result == Result::Done);
        fs::remove_all(scratch("vanished-ref"));
    }
    o.beforeStep = [&](int step) {
        if (step == steps - 1) fs::remove(game / "mc2.exe");   // the scanner quarantines it after the last rename
        return true;
    };
    const auto r = apply(o);
    CHECK(r.result == Result::RolledBack);
    CHECK(read(game / "mc2.exe") == oldExe);
    CHECK(read(game / "data/a.txt") == "a old");
    fs::remove_all(game);
}

#ifdef _WIN32
TEST_CASE("updater: finish() with a record folder that cannot be asked about does not throw, is not finished, and is tried again") {
    const auto game = scratch("finish_denied_2");
    const auto o = install(game);
    REQUIRE(apply(o).result == Result::Done);
    const auto work = workFolder(game, "0.2.2");
    auto j = *readJournal(work);
    j.finished = false;
    fs::remove_all(work / "records-before");
    const std::string dir = (game / ".mc2-factory").string();
    REQUIRE(std::system(("icacls \"" + dir + "\" /deny *S-1-1-0:(OI)(CI)(RX) >nul 2>&1").c_str()) == 0);
    bool threw = false, ended = true;
    try { ended = finish(o, j); } catch (const std::exception&) { threw = true; }
    std::system(("icacls \"" + dir + "\" /remove:d *S-1-1-0 >nul 2>&1").c_str());
    CHECK_FALSE(threw);
    CHECK_FALSE(ended);
    fs::remove_all(game);
}
#endif

TEST_CASE("updater: a refused --undo before anything moved keeps the update's state, so the undo can be tried again") {
    const auto game = scratch("undo_refused_state");
    const auto o = install(game);
    REQUIRE(apply(o).result == Result::Done);
    const auto work = workFolder(game, "0.2.2");
    fs::rename(work / "old/data/a.txt", game / "lost-a.bak");
    CHECK(undoCommitted(o).result == Result::Failed);
    const auto j = readJournal(work);
    REQUIRE(j);
    CHECK(undoRefusedBeforeUndoing(*j));   // "undoing" was never written
    CHECK(undoKeepsDone(true, j, "failed"));   // every refusal end of the helper (early checks too) writes done, not failed
    CHECK_FALSE(undoKeepsDone(true, j, "rolledback"));
    CHECK_FALSE(undoKeepsDone(false, j, "failed"));   // an update that failed is still failed
    fs::rename(game / "lost-a.bak", work / "old/data/a.txt");
    CHECK(undoCommitted(o).result == Result::RolledBack);   // the second try works
    CHECK_FALSE(undoRefusedBeforeUndoing(*readJournal(work)));
    fs::remove_all(game);
}

TEST_CASE("updater: the game repairs a missing tree file from its record, leaves a missing settings file, and replaces a read-only target") {
    const std::string tree = "mods/remastered-trees/data/palm.glb", ro = "mods/remastered-trees/data/fir.glb", mod = "mods/magic-x/a.csv";
    const auto game = scratch("repair_missing");
    write(game / (tree + ".new"), "ours");   write(game / ".mc2-factory" / tree, "ours");   // the target is missing
    write(game / ro, "old");                 write(game / (ro + ".new"), "ours");   write(game / ".mc2-factory" / ro, "ours");
    fs::permissions(game / ro, fs::perms::owner_write, fs::perm_options::remove);
    write(game / (mod + ".new"), "ours");    write(game / ".mc2-factory" / mod, "ours");
    mc2::update::repairOwnPackLeftovers(game);
    CHECK(read(game / tree) == "ours");
    CHECK(read(game / ro) == "ours");
    CHECK_FALSE(fs::exists(game / (ro + ".new")));
    const auto log = mc2::update::repairSettingsLeftovers(game);
    CHECK_FALSE(fs::exists(game / mod));   // a missing settings file is not put back
    CHECK(fs::exists(game / (mod + ".new")));
    CHECK_FALSE(log.empty());
    fs::remove_all(game);
}
