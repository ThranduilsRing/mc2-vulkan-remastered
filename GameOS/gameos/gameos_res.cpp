#include "gameos.hpp"

#include "FileSystem.hpp"
#include "gameos_resource.hpp"
#include "mc2fmt.h"

#include <algorithm>
#include <cctype>
#include <string_view>

struct gos_StringRes
{
    using Lookup = const char* (*)(unsigned int);

    void* library = nullptr;
    Lookup lookup = nullptr;
};

namespace {
using ResourceHook = void (*)();

bool usesStockCatalog(mc2::czstring filename)
{
    if (!filename)
        return false;

    constexpr std::string_view prefix = "mc2res";
    const std::string_view path(filename);
    return std::search(path.begin(), path.end(), prefix.begin(), prefix.end(),
        [](unsigned char actual, char expected) { return std::tolower(actual) == expected; }) != path.end();
}

// An empty DLL string is valid. The stock catalog treats an empty entry as missing.
std::optional<std::string_view> lookupResourceString(HSTRRES handle, DWORD id)
{
    if (!handle)
        return std::nullopt;
    if (!handle->library)
    {
        const char* text = MC2Strings::GetByLegacyId(static_cast<long>(id));
        if (text && *text)
            return std::string_view(text);
    }
    else if (handle->lookup)
    {
        if (const char* text = handle->lookup(id))
            return std::string_view(text);
    }
    return std::nullopt;
}
}  // namespace

HSTRRES __stdcall gos_OpenResourceDLL(mc2::czstring filename, const char**, int)
{
    namespace platform = mc2::platform;
    if (usesStockCatalog(filename))
    {
        if (MC2Strings::Load())
            return new gos_StringRes{};
        mc2::fmt::print_err("[MC2Strings] catalog empty, falling back to legacy DLL: {}\n", mc2::fmt::safe(filename));
    }

    void* library = platform::OpenSharedLibrary(filename);
    if (!library)
    {
        mc2::fmt::print_err("Couldn't open resource DLL: {}\n", mc2::fmt::safe(platform::SharedLibraryError()));
        return nullptr;
    }

    const auto lookup = reinterpret_cast<gos_StringRes::Lookup>(platform::LoadSharedFunction(library, "getStringById"));
    const auto init = lookup
        ? reinterpret_cast<ResourceHook>(platform::LoadSharedFunction(library, "initStringResources"))
        : nullptr;
    if (!init)
    {
        mc2::fmt::print_err("Couldn't load function {} in {} (not exported?): {}\n",
            lookup ? "initStringResources" : "getStringById", mc2::fmt::safe(filename),
            mc2::fmt::safe(platform::SharedLibraryError()));
        platform::CloseSharedLibrary(library);
        return nullptr;
    }

    init();
    return new gos_StringRes{library, lookup};
}

void __stdcall gos_CloseResourceDLL(HSTRRES handle)
{
    namespace platform = mc2::platform;
    gosASSERT(handle);
    if (handle && handle->library)
    {
        const auto release = reinterpret_cast<ResourceHook>(platform::LoadSharedFunction(handle->library, "freeStringResources"));
        if (release)
            release();
        else
            mc2::fmt::print_err("Couldn't load function freeStringResources: {}\n", mc2::fmt::safe(platform::SharedLibraryError()));
        platform::CloseSharedLibrary(handle->library);
    }
    delete handle;
}

const char* __stdcall gos_GetResourceString(HSTRRES handle, DWORD id)
{
    gosASSERT(handle);
    if (const auto text = lookupResourceString(handle, id))
        return text->data();
    if (handle)
    {
        if (!handle->library)
            return MC2Strings::MissingLegacyId(static_cast<long>(id));
        if (handle->lookup)
            mc2::fmt::print_err("Requested string id: {:d} not found, return missing marker\n", mc2::fmt::as_i32(id));
    }
    return MC2Strings::MissingResourceId(id);
}

std::string gos_FormatResourceMessage(HSTRRES handle, DWORD id, std::span<const MC2Strings::ArgKind> signature, std::span<const MC2Strings::MessageArg> args)
{
    gosASSERT(handle);
    // Catalog handles share one compiled template per catalog revision; a legacy DLL handle is rare and compiled per call.
    if (handle && !handle->library)
        return MC2Strings::FormatLegacyMessage(static_cast<long>(id), signature, args);

    MC2Strings::CompiledMessage compiled;
    std::string why;
    const char* text = gos_GetResourceString(handle, id);
    if (!MC2Strings::CompileMessage(text ? text : "", signature, compiled, &why))
    {
        mc2::fmt::print_err("[MC2Strings] message id={:d} template rejected ({}); printing it as plain text\n", mc2::fmt::as_i32(id), mc2::fmt::safe(why.c_str()));
        return text ? std::string(text) : std::string();
    }
    return MC2Strings::FormatCompiledMessage(compiled, args);
}

std::optional<std::size_t> gos_ResourceStringLength(HSTRRES handle, DWORD id)
{
    if (const std::optional<std::string_view> text = lookupResourceString(handle, id))
        return text->size();
    return std::nullopt;
}
