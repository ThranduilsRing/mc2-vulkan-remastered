#pragma once
// The pages of the career window: the dialog asks page() and never names a page's functions, so a new screen is one header and one row here.
#include "career_preview.h"
#include "career_page_start.h"
#include "career_page_zones.h"
#include "career_page_offers.h"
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
        {"start", startPageLines, startPagePrimary, startPageNone, startPageOrder, startPagePress, startPageNoPress, startPageOrderPress},
        {"zones", zonesPageLines, zonesPagePrimary, zonesPageCancel, zonesPageOrder, zonesPagePress, zonesPageToContracts, zonesPageNext},
        {"offers", offersPageLines, offersPagePrimary, offersPageCancel, offersPageOrder, previewPrimary, offersPageCancelPress, previewOrderPress},
    };
    return table;
}

inline const Page* findPage(std::span<const Page> table, std::string_view name) {
    for (const Page& p : table) if (p.name == name) return &p;
    return nullptr;
}

// The table is a parameter so a test can run the same lookup over rows of its own.
inline const Page& page(std::span<const Page> table = pageTable()) {
    const Page* p = findPage(table, pageName().empty() ? std::string_view("classic") : std::string_view(pageName()));
    return p ? *p : table.front();
}

// The page a window opens on: no company yet starts from the start page, a War Zones company plays on its contracts, any other keeps the
// classic page (a save this build cannot read has no company and no start either: classic says so).
inline const char* homePage() {
    const auto* data = LogisticsData::instance;
    if (!data) return "classic";
    if (data->career.active()) return zg::isZones(data->career) ? "offers" : "classic";
    return data->careerRaw.empty() ? "start" : "classic";
}
// After a START the company exists and the start page has nothing more to show.
inline void followCompany() {
    if (pageName() == "start" && LogisticsData::instance && LogisticsData::instance->career.active()) pageName() = homePage();
}

// An unknown name is refused and the page stays.
inline bool openPage(std::string_view name, std::span<const Page> table = pageTable()) {
    if (!findPage(table, name)) return false;
    pageName() = std::string(name);
    return true;
}

}  // namespace mc2::career
