#pragma once
// Staged save: the file is written beside the target ("<final>.tmp") and moved over it only when complete, so a failed create,
// write or replace never costs the player the save it would have replaced. The steps are passed in so the sequence is testable
// without game state; call sites pass createWithCase / LogisticsData::save / ReplaceNativeFile / RemovePath.
#include <exception>
#include <string>
#include <string_view>
#include "utils/mc2log.h"
#include "../mclib/mc2fmt.h"

namespace mc2 {

// create(scratch) -> true when the scratch file is open; write() -> 0 on success; close() -> true when every write and the close took (File::writeFailed); replace(scratch, final) -> true on
// success; remove(scratch) deletes the scratch file. Returns true when the target now holds the new save.
template <class Create, class Write, class Close, class Replace, class Remove>
bool saveStaged(std::string_view finalPath, Create&& create, Write&& write, Close&& close, Replace&& replace, Remove&& remove)
{
    std::string scratch( finalPath ); scratch += ".tmp";
    if (!create(scratch))
    {
        MC2_LOG(Io, Error, "save: couldn't open {}; the previous save is untouched", mc2::fmt::safe(scratch.c_str()));
        return false;
    }
    long rc = -1;
    try { rc = write(); }
    catch (const std::exception& e) { MC2_LOG(Io, Error, "save: writer threw ({}); the previous save is untouched", e.what()); }
    catch (...) { MC2_LOG(Io, Error, "save: writer threw; the previous save is untouched"); }
    const bool closeOk = close();
    if (rc == 0 && closeOk && replace(scratch, std::string(finalPath)))
        return true;
    MC2_LOG(Io, Error, "save: writing {} failed (code {}, close {}); the previous save is untouched", mc2::fmt::safe(std::string(finalPath).c_str()), rc, closeOk ? "ok" : "failed");
    remove(scratch);
    return false;
}

} // namespace mc2
