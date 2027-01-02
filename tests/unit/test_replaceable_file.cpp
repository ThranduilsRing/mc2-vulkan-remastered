// A whole file replaced through a scratch file (Platform WriteStagedFile), and the build check that keeps direct writers from coming back.
#include "doctest.h"
#include "Platform/NativeFile.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>

namespace {
namespace fs = std::filesystem;

struct Folder {
    fs::path path;
    Folder() {
        path = fs::temp_directory_path() / ("mc2_replaceable_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(path);
    }
    ~Folder() { std::error_code ignored; fs::remove_all(path, ignored); }
};

std::string slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

const char* write(const fs::path& p, const std::string& text) {
    return mc2::platform::WriteStagedFile(p, std::span(reinterpret_cast<const unsigned char*>(text.data()), text.size()));
}

size_t entries(const fs::path& dir) { return static_cast<size_t>(std::distance(fs::directory_iterator(dir), fs::directory_iterator())); }

// Runs the check on a fixture tree holding one source file; returns the exit status, the output in `text`.
bool checkPasses(const std::string& source, const std::string& list, std::string& text) {
    Folder tree;
    put(tree.path / "code" / "a.cpp", source);
    put(tree.path / "cmake" / "list.txt", list);
    const fs::path out = tree.path / "out.txt";
    std::string command = "\"" + std::string(MC2_CMAKE_EXE) + "\" -DMC2_RAW_WRITERS_ROOT=\"" + tree.path.generic_string() +
        "\" -DMC2_RAW_WRITERS_LIST=\"" + (tree.path / "cmake" / "list.txt").generic_string() + "\" -P \"" + MC2_RAW_WRITERS_SCRIPT +
        "\" > \"" + out.string() + "\" 2>&1";
#ifdef _WIN32
    command = "\"" + command + "\"";
#endif
    const int status = std::system(command.c_str());
    text = slurp(out);
    return status == 0;
}
}

TEST_CASE("ReplaceableFile/replaces the bytes and leaves no scratch file") {
    Folder dir;
    put(dir.path / "f.txt", "old");
    CHECK(write(dir.path / "f.txt", "abc") == nullptr);
    CHECK(slurp(dir.path / "f.txt") == "abc");
    CHECK(entries(dir.path) == 1);
}

TEST_CASE("ReplaceableFile/a missing folder or a directory as destination fails and changes nothing") {
    Folder dir;
    CHECK(write(dir.path / "absent" / "f.txt", "abc") != nullptr);
    CHECK_FALSE(fs::exists(dir.path / "absent"));
    fs::create_directories(dir.path / "d");
    CHECK(write(dir.path / "d", "abc") != nullptr);
    CHECK(fs::is_directory(dir.path / "d"));
    CHECK(entries(dir.path / "d") == 0);
    CHECK(entries(dir.path) == 1);
}

TEST_CASE("ReplaceableFile/a scratch file left by a killed run does not stop the next write") {
    Folder dir;
    put(dir.path / "f.txt", "old");
    put(dir.path / "f.txt.pending.1.2.0", "half");
    CHECK(write(dir.path / "f.txt", "abc") == nullptr);
    CHECK(slurp(dir.path / "f.txt") == "abc");
}

TEST_CASE("RawWriters/check names file and line of a new direct writer") {
    std::string text;
    CHECK_FALSE(checkPasses("#include <fstream>\n\nvoid f() { std::ofstream out(\"x\"); }\n", "# none\n", text));
    CHECK(text.find("code/a.cpp") != std::string::npos);
    CHECK(text.find("line 3") != std::string::npos);
}

TEST_CASE("RawWriters/check is not fooled by words in comments or strings") {
    std::string text;
    CHECK(checkPasses("// std::ofstream a;\n/* fopen(p, \"wb\");\n   std::ofstream b; */\nconst char* s = \"std::ofstream\";\n"
                      "void f() { fopen(p, \"rb\"); }\n", "# none\n", text));
}

TEST_CASE("RawWriters/check sees a call split over two lines") {
    std::string text;
    CHECK_FALSE(checkPasses("void f() {\n  FILE* f = fopen(path,\n      \"wb\");\n}\n", "# none\n", text));
    CHECK(text.find("line 2") != std::string::npos);
}

TEST_CASE("RawWriters/an extra writer in a listed file fails, the listed one passes") {
    std::string text;
    CHECK(checkPasses("void f() { std::ofstream a(\"x\"); }\n", "code/a.cpp 1 # a log\n", text));
    CHECK_FALSE(checkPasses("void f() { std::ofstream a(\"x\"); std::ofstream b(\"y\"); }\n", "code/a.cpp 1 # a log\n", text));
}
