#include "doctest.h"
#include "logistics_save_version.h"
#include <algorithm>
#include <iterator>
#include <memory>
#include <vector>

namespace {
struct FitIniFile {};
constexpr long BAD_WRITE_ERR = -7;
struct Variant {
    bool designer = false;
    bool isDesignerMech() const { return designer; }
};
struct LogisticsData {
    std::vector<int> pilots, inventory, hiredPilots;
    std::vector<std::shared_ptr<Variant>> variants;
    long save(FitIniFile& file);
};
#define MC2_LOG(...) ((void)0)
#include "campaign_save_guard.inc"
#undef MC2_LOG

struct Record {
    int armor = 0;
    bool armorExplicit = false;
    bool electronicsExplicit = false;
};
struct MigratedVariant {
    Record locationRecord() const { return {}; }
};
Record migrate(const Record* record) {
    MigratedVariant variant;
    auto* pVariant = &variant;
#include "campaign_migration_metadata.inc"
    return migrated;
}
}

TEST_CASE("campaign save integrity: refuse 4097 custom variants before writing") {
    LogisticsData data;
    FitIniFile file;
    data.variants.assign(4096, std::make_shared<Variant>());
    CHECK(data.save(file) == 0);
    data.variants.push_back(std::make_shared<Variant>(Variant{true}));
    CHECK(data.save(file) == 0); // designer variants are not serialized
    data.variants.push_back(std::make_shared<Variant>());
    CHECK(data.save(file) == BAD_WRITE_ERR);
}

TEST_CASE("campaign save integrity: migration retains explicit electronics removal") {
    Record saved{75, true, true};
    auto restored = migrate(&saved);
    CHECK(restored.armor == 75);
    CHECK(restored.armorExplicit);
    CHECK(restored.electronicsExplicit); // false would restore chassis-default electronics
    saved.electronicsExplicit = false;
    CHECK_FALSE(migrate(&saved).electronicsExplicit); // legacy implicit equipment stays implicit
}
