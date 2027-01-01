// ABL compiler/runtime capacity checks (Astra HIGH 12-19 #62-#67, #2).
//
// The capacity decisions live in mclib/abl_bounds.h and are tested directly.
// The interpreter itself is not linked in this tier, so source pins hold each
// production site to its helper and to the order of check before write.

#include "doctest.h"
#include "abl_bounds.h"
#include "../../code/mod_limits.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>

#ifndef MC2_REPO_ROOT
#error "MC2_REPO_ROOT must be defined by the build"
#endif

namespace {

std::string readRepoFile(const char* relPath) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + relPath, std::ios::binary);
    REQUIRE_MESSAGE(in.good(), "cannot open " << relPath);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// The body of the first function whose header contains signature, through its closing brace at column 0.
std::string functionBody(const std::string& source, const std::string& signature) {
    const size_t start = source.find(signature);
    REQUIRE_MESSAGE(start != std::string::npos, "missing " << signature);
    size_t end = source.find("\n}", start);
    REQUIRE(end != std::string::npos);
    return source.substr(start, end - start);
}

// The text between two markers, the first marker searched after from.
std::string between(const std::string& source, const std::string& from, const std::string& to) {
    const size_t start = source.find(from);
    REQUIRE_MESSAGE(start != std::string::npos, "missing " << from);
    const size_t end = source.find(to, start + from.size());
    REQUIRE_MESSAGE(end != std::string::npos, "missing " << to);
    return source.substr(start, end - start);
}

// Windows long arithmetic as the old code performed it: 32-bit two's complement.
int32_t wrap32(int64_t value) { return static_cast<int32_t>(static_cast<uint32_t>(value)); }

} // namespace

TEST_SUITE("ABL bounds") {

TEST_CASE("#64 static array count is checked without a signed multiply") {
    // The old rule, 4 * numValues > size in 32-bit long, accepts 0x40000000 against a 4-byte array.
    CHECK_FALSE(wrap32(4LL * 0x40000000LL) > 4);
    CHECK_FALSE(abl::arrayCountFits(4, 0x40000000L, sizeof(int)));
    CHECK_FALSE(abl::arrayCountFits(4, 0x7fffffffL, sizeof(float)));
    CHECK_FALSE(abl::arrayCountFits(8, -1, sizeof(int)));
    CHECK_FALSE(abl::arrayCountFits(-4, 0, sizeof(int)));
    CHECK(abl::arrayCountFits(8, 2, sizeof(int)));
    CHECK_FALSE(abl::arrayCountFits(8, 3, sizeof(int)));
    CHECK(abl::arrayCountFits(4, 0, sizeof(int)));
    CHECK(abl::arrayCountFits(10, 2, sizeof(int)));  // partial trailing element is not a third slot

    const std::string source = readRepoFile("mclib/ablenv.cpp");
    CHECK(source.find("* numValues > symbol->typePtr->size") == std::string::npos);
    for (const char* setter : {"int ABLModule::setStaticIntegerArray", "int ABLModule::setStaticRealArray"}) {
        CAPTURE(setter);
        const std::string body = functionBody(source, setter);
        const size_t check = body.find("abl::arrayCountFits(symbol->typePtr->size, numValues");
        CHECK(check != std::string::npos);
        CHECK(check < body.find("memcpy("));
    }
}

TEST_CASE("#65 a one-element array takes neither two values nor a negative count") {
    // A negative count never becomes a huge copy.
    CHECK_FALSE(abl::arrayCountFits(4, 2, sizeof(float)));
    CHECK_FALSE(abl::arrayCountFits(4, -1, sizeof(float)));
}

TEST_CASE("#63 local sizes are summed with a checked limit") {
    // integer[250000000] a, b, c: the old unchecked sum wraps negative and passes the final > 32000 check.
    const int32_t wrapped = wrap32(3LL * 1000000000LL);
    CHECK(wrapped < 0);
    CHECK_FALSE(wrapped > 32000);

    long total = 0;
    CHECK_FALSE(abl::addWithinLimit(total, 1000000000L, 32000));
    CHECK(total == 0);
    CHECK(abl::addWithinLimit(total, 16000, 32000));
    CHECK(abl::addWithinLimit(total, 16000, 32000));
    CHECK(total == 32000);
    CHECK_FALSE(abl::addWithinLimit(total, 1, 32000));
    CHECK(total == 32000);
    long negative = 0;
    CHECK_FALSE(abl::addWithinLimit(negative, -1, 32000));

    const std::string source = readRepoFile("mclib/abldecl.cpp");
    const std::string normal = between(source, "case VAR_TYPE_NORMAL:", "break;");
    CHECK(normal.find("totalSize += size") == std::string::npos);
    CHECK(normal.find("abl::addWithinLimit(totalSize, size, 32000)") != std::string::npos);
    CHECK(normal.find("ABL_ERR_SYNTAX_TOO_MANY_LOCAL_VARIABLES") != std::string::npos);
}

TEST_CASE("#62 eternal declarations stop at the table and stack capacity") {
    CHECK(abl::tableHasRoom(4999, 5000));
    CHECK_FALSE(abl::tableHasRoom(5000, 5000));
    CHECK_FALSE(abl::tableHasRoom(-1, 5000));

    const std::string source = readRepoFile("mclib/abldecl.cpp");
    const std::string eternal = between(source, "case VAR_TYPE_ETERNAL: {", "eternalOffset++;");
    const size_t table = eternal.find("abl::tableHasRoom(eternalOffset, MaxEternalVariables)");
    const size_t stack = eternal.find("abl::tableHasRoom(eternalOffset, static_cast<long>(stackCount))");
    const size_t error = eternal.find("syntaxError(ABL_ERR_SYNTAX_TOO_MANY_ETERNAL_VARS)");
    const size_t write = eternal.find("EternalVariablesSizes[eternalOffset]");
    const size_t slot = eternal.find("reinterpret_cast<StackItemPtr>(stack) + eternalOffset");
    REQUIRE(write != std::string::npos);
    REQUIRE(slot != std::string::npos);
    CHECK(table < error);
    CHECK(stack < error);
    CHECK(error < slot);
    CHECK(error < eternal.find("idPtr->defn.info.data.offset = eternalOffset"));
}

TEST_CASE("#67 a 26th library aborts the compile before the table write") {
    CHECK(abl::tableHasRoom(24, 25));
    CHECK_FALSE(abl::tableHasRoom(25, 25));

    const std::string body = functionBody(readRepoFile("mclib/ablsymt.cpp"), "void recordLibraryUsed (");
    // ABL_Fatal returns when the game callback does: it cannot be the guard.
    CHECK(body.find("ABL_Fatal(") == std::string::npos);
    const size_t guard = body.find("abl::tableHasRoom(NumLibrariesUsed, MAX_LIBRARIES_USED)");
    const size_t abort = body.find("syntaxError(ABL_ERR_SYNTAX_TOO_MANY_LIBRARIES)");
    const size_t write = body.find("LibrariesUsed[NumLibrariesUsed++]");
    REQUIRE(write != std::string::npos);
    CHECK(guard < abort);
    CHECK(abort < write);

    // syntaxError never returns: it throws into the compile rollback.
    const std::string errors = readRepoFile("mclib/ablerr.cpp");
    CHECK(errors.find("[[noreturn]] void syntaxError") != std::string::npos);
    CHECK(errors.find("\"Too many libraries referenced\"") != std::string::npos);
    CHECK(errors.find("\"Too many eternal variables\"") != std::string::npos);
}

TEST_CASE("#66 restoring a module in place clears its quarantine like a fresh load") {
    abl::RuntimeQuarantine quarantine;
    CHECK_FALSE(quarantine.noteError("bad index"));
    CHECK_FALSE(quarantine.noteError("bad index"));
    CHECK(quarantine.noteError("bad index"));
    REQUIRE(quarantine.failed);
    quarantine.reset();
    const abl::RuntimeQuarantine fresh;
    CHECK(quarantine.failed == fresh.failed);
    CHECK(quarantine.repeats == fresh.repeats);
    CHECK(quarantine.lastError == fresh.lastError);
    // A different message restarts the count; a success clears the repeats but not a latched failure.
    CHECK_FALSE(quarantine.noteError("a"));
    CHECK_FALSE(quarantine.noteError("b"));
    CHECK(quarantine.repeats == 1);
    quarantine.noteSuccess();
    CHECK(quarantine.repeats == 0);

    const std::string source = readRepoFile("mclib/ablenv.cpp");
    const std::string read = functionBody(source, "void ABLModule::read (ABLFile* moduleFile, bool values)");
    const std::string restore = between(read, "initCalled = savedInitCalled; // Libraries", "if (fresh) {");
    CHECK(restore.find("quarantine.reset();") != std::string::npos);
    CHECK(source.find("runtimeFailed = runtimeErrorRepeats") == std::string::npos);
}

TEST_CASE("#2 constructed text is never a STOP or PAUSE format") {
    // STOP((s)) hands s to vsnprintf as the format; a %s or %n in it reads arguments that were never passed.
    const std::regex bare(R"(\b(STOP|PAUSE)\(\(\s*[A-Za-z_][^"]*\)\)\s*;)");
    const std::filesystem::path root(MC2_REPO_ROOT);
    int scanned = 0;
    for (const char* dir : {"code", "mclib", "GameOS", "gui"}) {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root / dir)) {
            const auto ext = entry.path().extension();
            if (!entry.is_regular_file() || (ext != ".cpp" && ext != ".h" && ext != ".hpp"))
                continue;
            std::ifstream in(entry.path(), std::ios::binary);
            ++scanned;
            int lineNumber = 0;
            for (std::string line; std::getline(in, line);) {
                ++lineNumber;
                const size_t code = line.find_first_not_of(" \t");
                if (code == std::string::npos || line.compare(code, 2, "//") == 0)
                    continue;
                if (line.find("STOP((") == std::string::npos && line.find("PAUSE((") == std::string::npos)
                    continue;
                CHECK_MESSAGE(!std::regex_search(line, bare), entry.path().string() << ":" << lineNumber << ": " << line);
            }
        }
    }
    CHECK(scanned > 100);
}

TEST_CASE("state table: 127 states load, the 128th and a 128-letter name are refused") {
    constexpr long table = 128;          // slot 0 stays unused, so the last entry index is table - 1
    constexpr std::size_t nameBytes = 128;
    for (long used : {0L, 1L, table - 1})
        CHECK(mc2::limits::stateFits(used, table, 1, nameBytes));
    CHECK_FALSE(mc2::limits::stateFits(table, table, 1, nameBytes));
    CHECK_FALSE(mc2::limits::stateFits(table + 1, table, 1, nameBytes));
    CHECK_FALSE(mc2::limits::stateFits(-1, table, 1, nameBytes));
    CHECK_FALSE(mc2::limits::stateFits(0x7fffffffL, table, 1, nameBytes));
    CHECK(mc2::limits::stateFits(0, table, 0, nameBytes));
    CHECK(mc2::limits::stateFits(0, table, nameBytes - 1, nameBytes));
    CHECK_FALSE(mc2::limits::stateFits(0, table, nameBytes, nameBytes));
    CHECK_FALSE(mc2::limits::stateFits(0, table, static_cast<std::size_t>(-1), nameBytes));
}

}
