#pragma once

#include "../mclib/contact_visibility.h"
#include "../mclib/dobjclass.h"

// The tactical map (radar) never lists foot infantry / powered armor. Display-only: the units stay targetable,
// selectable, drawn in the world and counted in mission stats, and sensors are untouched.
namespace mc2::radar {

// footInfantry: a ground vehicle whose object type has IsSensorContact=FALSE (stock Infantry, Elemental, Parmor,
// poweredarmor; MCO/MC2X and MW5 infantry chassis), or an ELEMENTAL-class object.
inline bool listsOnRadar(bool footInfantry) { return !footInfantry; }
// The mover's own class and whether its type has IsSensorContact=FALSE (a null sensor signature).
inline bool listsOnRadar(ObjectClass cls, bool nullSignature) { return listsOnRadar(cls == ELEMENTAL || (cls == GROUNDVEHICLE && nullSignature)); }

// The world view's sensor-contact shape (the red marker over a unit seen by sensors only) skips the same units (owner 12-03).
// Only the drawn copy changes: targeting, hover and saves keep the mover's own contact.
inline ContactVisibility worldContact(ContactVisibility contact, ObjectClass cls, bool nullSignature) {
    if (!listsOnRadar(cls, nullSignature)) contact.blip = contact.blip && contact.model;
    return contact;
}

}  // namespace mc2::radar
