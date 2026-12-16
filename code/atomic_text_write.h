#pragma once
// Whole-file text writes that never damage the file they replace. The bytes go to an exclusively created scratch file beside the target
// (Platform WriteStagedFile: checked write, flush and close), then one same-directory replace moves it over the target. A failure at any
// step removes the scratch file and leaves the old target byte for byte as it was.
// Guarantee: interruption safety of a same-directory replace (a crash or a failed step leaves the old file or the new one, never a
// truncated one). It is NOT power-loss durability: the replace wrappers give no data-flush guarantee.
#include <filesystem>
#include <span>
#include <string_view>
#include "Platform/NativeFile.hpp"

namespace mc2::io {

using StagedWriter = const char* (*)(const std::filesystem::path&, std::span<const unsigned char>);

// The writer every call below uses unless given another; unit tests swap it to interrupt the commit sequence.
inline StagedWriter& stagedWriter() { static StagedWriter writer = &mc2::platform::WriteStagedFile; return writer; }

// nullptr on success, else the failing step ("file_create", "file_write", "file_flush", "file_replace").
inline const char* writeTextFileAtomic(const std::filesystem::path& path, std::string_view text, StagedWriter writer = nullptr)
{
    const auto* bytes = reinterpret_cast<const unsigned char*>(text.data());
    return (writer ? writer : stagedWriter())(path, std::span<const unsigned char>(bytes, text.size()));
}

// The "Save ruleset" button's write: <rulesetFolder>/<name>.cfg. nullptr on success, else the failing step.
inline const char* writeRulesetFile(const std::filesystem::path& path, std::string_view text, StagedWriter writer = nullptr)
{
    return writeTextFileAtomic(path, text, writer);
}

} // namespace mc2::io
