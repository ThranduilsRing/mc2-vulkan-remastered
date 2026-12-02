#include "mc2_czstring.h"
#include "utilities.h"
#include "gameos_resource.hpp"
#include "utils/mc2log.h"
#include "../code/unit_display_name.h"
#include "../code/unit_name_slot.h"
#include <deque>
#include <string>

#include <cctype>
#include <cstring>

HSTRRES gosResourceHandle = nullptr;

namespace {

// Runtime IDs above any string-table ID: id - kSlotBase indexes the names.
constexpr unsigned int kSlotBase = mc2::names::kRuntimeNameBase;
std::deque<std::string>& slotNames() { static std::deque<std::string> v; return v; }

void report(mc2::czstring event, unsigned int id, size_t length, int capacity, size_t copied)
{
    mc2::log::event<"RESOURCE_STRING", 1>(mc2::log::Stream::Err,
        "event={} id={} source_length={} capacity={} copied={}",
        event, id, length, capacity, copied);
}

const char* resource(unsigned int id, HSTRRES handle, int capacity)
{
    if (id == 0)
        return nullptr;
    if (id >= kSlotBase && id - kSlotBase < slotNames().size())
        return slotNames()[id - kSlotBase].c_str();
    if (!handle) {
        report("null_handle", id, 0, capacity, 0);
        return nullptr;
    }
    if (!gos_ResourceStringLength(handle, id)) {
        report("missing_id", id, 0, capacity, 0);
        return nullptr;
    }
    const char* text = gos_GetResourceString(handle, id);
    if (!text)
        report("null_provider_result", id, 0, capacity, 0);
    return text;
}

} // namespace

std::string loadResourceString(unsigned int id, HSTRRES handle)
{
    const char* text = resource(id, handle, 0);
    return text ? std::string(text) : std::string();
}

int cLoadString(unsigned int id, char* destination, int capacity, HSTRRES handle)
{
    if (!destination || capacity <= 0) {
        report("invalid_destination", id, 0, capacity, 0);
        return 0;
    }
    std::memset(destination, 0, static_cast<size_t>(capacity));
    const char* text = resource(id, handle, capacity);
    if (!text)
        return 0;

    const size_t length = std::strlen(text);
    // Reject incomplete values so callers cannot mistake a prefix for valid text.
    if (length >= static_cast<size_t>(capacity)) {
        report("too_long", id, length, capacity, 0);
        return 0;
    }
    std::memcpy(destination, text, length);
    return static_cast<int>(length);
}

std::string cLoadString(unsigned int id)
{
    return loadResourceString(id);
}

std::string cLoadString(unsigned int id, int capacity)
{
    std::string value(capacity > 0 ? static_cast<size_t>(capacity) : 0, '\0');
    const int length = cLoadString(id, value.data(), capacity);
    value.resize(static_cast<size_t>(length));
    return value;
}

std::string mc2::names::resource(long id)
{
    const std::string text = cLoadString(static_cast<unsigned int>(id), 1024);
    return mc2::names::usable(text) ? text : std::string();
}

int mc2::names::displaySlot(int savedSlot, std::string_view name)
{
    // A missing, blank or runtime slot names nothing: the unit labels by its name (a mod row can carry free text or no ID).
    const int slot = savedSlot < 0 || isRuntimeNameId(savedSlot) ? 0 : savedSlot;
    return slotOrFallback(slot, resolve(resource(slot), name, "", ""));
}

int mc2::names::objectNameSlot(long typeNameId, std::string_view appearanceName, std::string_view classLabel)
{
    constexpr long kStringBase = 30000; // IDS_MC2_STRING_START
    const int slot = static_cast<int>(typeNameId < kStringBase ? typeNameId + kStringBase : typeNameId);
    std::string lower(appearanceName);
    for (char& c : lower)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const bool wall = lower.find("wall") != std::string::npos || lower.find("fence") != std::string::npos;
    return slotOrFallback(slot, wall ? std::string_view("Wall") : classLabel);
}

int mc2::names::slotOrFallback(int slot, std::string_view fallback)
{
    // A slot shared with another mod's paragraph (34212, an ammunition description) is no name.
    const std::string text = slot > 0 ? mc2::names::resource(slot) : std::string();
    if (!text.empty() && (mc2::names::nameLike(text) || text == fallback))
        return slot;
    if (!mc2::names::usable(fallback))
        return slot;
    auto& names = slotNames();
    for (size_t i = 0; i < names.size(); ++i)
        if (names[i] == fallback)
            return static_cast<int>(kSlotBase + i);
    names.emplace_back(fallback);
    return static_cast<int>(kSlotBase + names.size() - 1);
}
