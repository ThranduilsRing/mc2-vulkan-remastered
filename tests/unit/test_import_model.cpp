#include "doctest.h"
#include "../../GuiRuntime/ImportModel.h"

// Trigger: GuiRuntime/ImportModel.h and the Mods window's import page.
using namespace PlayerFrontEnd::importmodel;

TEST_CASE("import progress lines") {
    auto l = parseLine("42% the 43 missions");
    CHECK(l.percent == 42);
    CHECK(l.text == "the 43 missions");
    l = parseLine("DONE x");
    CHECK(l.done);
    CHECK(l.percent == 100);
    CHECK(parseLine("ERROR bad folder").error);
    CHECK(parseLine("hello").percent == -1);
    l = parseLine("7%");
    CHECK(l.percent == 7);
    CHECK(l.text.empty());
    CHECK(lastLine("a\nb\n") == "b");
}

TEST_CASE("import command keeps each folder as one argument") {
    using V = std::vector<std::string>;
    CHECK(command({"py", "-3"}, "f.py", "mw4", "D:/old", "G:/game", false) == V{"py", "-3", "f.py", "mw4", "--from", "D:/old", "--install", "G:/game"});
    CHECK(command({"py", "-3"}, "f.py", "mw4", "", "", true) == V{"py", "-3", "f.py", "mw4", "--find"});
    const auto spaced = command({"py"}, "f.py", "mc1", "D:/Old Games/Mech's \xC3\xA4", "G:/my game", false);
    CHECK(spaced[3] == "--from");
    CHECK(spaced[4] == "D:/Old Games/Mech's \xC3\xA4");
    CHECK(spaced[6] == "G:/my game");
}

TEST_CASE("import ModDeps toggle") {
    CHECK(depsToggled("a,b", "c", true) == "a,b,c");
    CHECK(depsToggled("a,c,b", "c", false) == "a,b");
    CHECK(depsToggled("a,c", "c", true) == "a,c");
    CHECK(depsToggled("tex;mw4_mechs", "mw4_mechs", false) == "tex");
    CHECK(depsToggled("tex;mw4_mechs", "mw4_mechs", true) == "tex,mw4_mechs");
}
