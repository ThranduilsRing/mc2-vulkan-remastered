// Production assign functions, including their calls to the index helper. On base,
// keep these tests/CMake slices but omit layout_index.h: the old functions compile.
#include "doctest.h"
#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#if __has_include("../../code/layout_index.h")
#include "../../code/layout_index.h"
#endif

namespace {
int logLines = 0;
namespace mc2::fmt {
inline const char* safe(const char* s) { return s; }
template<class... Args> void print_err(const char*, Args&&...) { ++logLines; }
}
// Make the production helper visible beside the local logging stub.
#if __has_include("../../code/layout_index.h")
namespace mc2 { namespace layout = ::mc2::layout; }
#endif
constexpr int NO_ERR = 0, ICON_ANIM_COUNT = 4, ANIMATION_COUNT = 4;
struct FitIniFile {
    const char* value = nullptr;
    int readIdString(const char*, char* out, int) {
        if (!value) return 1;
        std::strcpy(out, value);
        return NO_ERR;
    }
    const char* getFilename() const { return "bad-list.fit"; }
};
struct Animation { int getState() const { return 0; } long getCurrentColor(int) const { return 7; } };
struct LogisticsMechIcon {
    void assignAnimation(FitIniFile&, long&);
    // Checked indexing turns the old negative outline access into a test failure.
    struct Animations {
        Animation value;
        Animation& operator[](long i) {
            if (i < 0 || i >= 4) throw std::out_of_range("outline animation");
            return value;
        }
    } animations;
    long outlineID = -1;
    long outlineColor() {
#include "broken_mod_outline.inc"
        return color;
    }
};
struct LogisticsPilotListBoxItem {
    static LogisticsPilotListBoxItem* s_templateItem;
    long pChildAnimations[7]{};
    Animation animations[3];
    void setAnimation(FitIniFile&, int);
};
struct MechListBoxItem {
    static MechListBoxItem* s_templateItem;
    long animationIDs[9]{};
    void assignAnimation(FitIniFile&, long&);
};
LogisticsPilotListBoxItem* LogisticsPilotListBoxItem::s_templateItem;
MechListBoxItem* MechListBoxItem::s_templateItem;
#include "broken_mod_list_assign.inc"

TEST_CASE("broken mod list assignments validate the real three list paths") {
    LogisticsMechIcon icon;
    LogisticsPilotListBoxItem pilot;
    MechListBoxItem mech;
    LogisticsPilotListBoxItem::s_templateItem = &pilot;
    MechListBoxItem::s_templateItem = &mech;
    for (const char* value : std::array<const char*, 4>{nullptr, "Animation3", "Animation4", "Animation9"}) {
        INFO(std::string(value ? value : "missing key"));
        FitIniFile file{value};
        const long parsed = value ? value[9] - '0' : -1;
        const long expected4 = parsed >= 0 && parsed < 4 ? parsed : -1;
        const long expected3 = parsed >= 0 && parsed < 3 ? parsed : -1;
        long number = 99, child = 0;
        logLines = 0;
        icon.assignAnimation(file, number);
        CHECK(number == expected4);
        CHECK(logLines == (parsed >= 4 ? 1 : 0));
        logLines = 0;
        pilot.setAnimation(file, 0);
        CHECK(pilot.pChildAnimations[0] == expected3);
        CHECK(logLines == (parsed >= 3 ? 1 : 0));
        logLines = 0;
        mech.assignAnimation(file, child);
        CHECK(child == 1);
        CHECK(mech.animationIDs[0] == expected4);
        CHECK(logLines == (parsed >= 4 ? 1 : 0));
    }
    long color = 0;
    CHECK_NOTHROW(color = icon.outlineColor());
    CHECK(color == static_cast<long>(0xffffffff));
    icon.outlineID = 3;
    CHECK(icon.outlineColor() == 7);
}
} // namespace
