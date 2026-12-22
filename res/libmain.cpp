#include "libmain.h"

#include "strings.res.cpp"

#include <algorithm>
#include <iterator>
#include <vector>

namespace {
std::vector<StringResRecord> byId;
}

void mc2::resources::indexStrings()
{
    byId.assign(std::begin(StringRecords), std::end(StringRecords));
    std::sort(byId.begin(), byId.end(), [](const auto& left, const auto& right) {
        return left.id_ < right.id_;
    });
}

void mc2::resources::discardIndex()
{
    std::vector<StringResRecord>{}.swap(byId);
}

const char* mc2::resources::findString(unsigned int id)
{
    const auto entry = std::lower_bound(byId.cbegin(), byId.cend(), id,
        [](const StringResRecord& item, unsigned int wanted) {
            return static_cast<unsigned int>(item.id_) < wanted;
        });
    return entry != byId.cend() && static_cast<unsigned int>(entry->id_) == id
        ? entry->str_ : nullptr;
}
