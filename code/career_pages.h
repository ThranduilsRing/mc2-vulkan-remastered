#pragma once
// The pages of the career window: the dialog asks page() and never names a page's functions, so a new screen is one header and one row here.
#include "career_preview.h"
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::career {

struct Page {
    std::string_view name;
    std::vector<std::string> (*lines)();
    const char* (*primary)();
    const char* (*cancel)();
    const char* (*order)();
    Action (*pressPrimary)();
    void (*pressCancel)();
    void (*pressOrder)();
};

inline std::span<const Page> pageTable() {
    static const Page table[] = {
        {"classic", previewLines, previewPrimaryLabel, previewCancelLabel, previewOrderLabel, previewPrimary, previewCancelPress, previewOrderPress},
    };
    return table;
}

// Empty = "classic".
inline std::string& pageName() { static std::string name; return name; }

inline const Page* findPage(std::span<const Page> table, std::string_view name) {
    for (const Page& p : table) if (p.name == name) return &p;
    return nullptr;
}

// The table is a parameter so a test can run the same lookup over rows of its own.
inline const Page& page(std::span<const Page> table = pageTable()) {
    const Page* p = findPage(table, pageName().empty() ? std::string_view("classic") : std::string_view(pageName()));
    return p ? *p : pageTable().front();
}

// An unknown name is refused and the page stays.
inline bool openPage(std::string_view name, std::span<const Page> table = pageTable()) {
    if (!findPage(table, name)) return false;
    pageName() = std::string(name);
    return true;
}

}  // namespace mc2::career
