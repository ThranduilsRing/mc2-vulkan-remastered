#ifndef MECH_BODIES_H
#define MECH_BODIES_H
// The installed bodies (code/mech_body_table.h) as the mounted packs and the stock lists provide them.

#include "mech_body_table.h"

namespace mc2::bodies {

// Built on first use and again when the virtual file system changed, not at mission load: the
// options and the mech bay show it in the menu.
const std::vector<Body>& catalogue();

} // namespace mc2::bodies

#endif
