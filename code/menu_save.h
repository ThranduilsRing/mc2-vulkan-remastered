#pragma once
// The campaign menu's save sequence behind a seam so it is testable without GUI state. `file` is a FitIniFile in production
// (createWithCase / close / writeFailed); save(file) is LogisticsData::save and returns 0 on success.
#include <string>
#include <string_view>
#include "utils/mc2log.h"
#include "../mclib/mc2fmt.h"

namespace mc2 {

template <class F, class Save, class Replace, class Remove>
bool saveLogisticsFile(std::string_view name, F& file, Save&& save, Replace&& replace, Remove&& remove)
{
    const std::string finalName( name );
    const std::string scratch = finalName + ".tmp";
    if ( 0 != file.createWithCase( scratch.c_str() ) )
    {
        MC2_LOG(Io, Error, "save: couldn't open {}; the previous save is untouched", mc2::fmt::safe(scratch.c_str()));
        return false;
    }
    const long saved = save( file );
    file.close();
    const bool ok = saved == 0 && replace( scratch, finalName );
    if ( !ok )
    {
        MC2_LOG(Io, Error, "save: writing {} failed (code {}); the previous save is untouched", mc2::fmt::safe(finalName.c_str()), saved);
        remove( scratch );
    }
    return ok;
}

} // namespace mc2
