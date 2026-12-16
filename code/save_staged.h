#pragma once
// Staged save: the file is written beside the target ("<final>.tmp") and moved over it only when complete, so a failed create,
// write or replace never costs the player the save it would have replaced. The steps are passed in so the sequence is testable
// without game state; call sites pass createWithCase / LogisticsData::save / ReplaceNativeFile / RemovePath.
#include <string>
#include "utils/mc2log.h"
#include "../mclib/mc2fmt.h"

namespace mc2 {

// create(scratch) -> true when the scratch file is open; write() -> 0 on success; close(); replace(scratch, final) -> true on
// success; remove(scratch) deletes the scratch file. Returns true when the target now holds the new save.
template <class Create, class Write, class Close, class Replace, class Remove>
bool saveStaged(const std::string& finalPath, Create&& create, Write&& write, Close&& close, Replace&& replace, Remove&& remove)
{
    const std::string scratch = finalPath + ".tmp";
    if (!create(scratch))
    {
        MC2_LOG(Io, Error, "save: couldn't open {}; the previous save is untouched", mc2::fmt::safe(scratch.c_str()));
        return false;
    }
    const long rc = write();
    close();
    if (rc == 0 && replace(scratch, finalPath))
        return true;
    MC2_LOG(Io, Error, "save: writing {} failed (code {}); the previous save is untouched", mc2::fmt::safe(finalPath.c_str()), rc);
    remove(scratch);
    return false;
}

} // namespace mc2
