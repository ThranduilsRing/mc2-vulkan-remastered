#pragma once
#include <cmath>

namespace soft_splash {
inline bool eligible(bool missile, bool beam, float areaDamage, float areaRadius)
{
    return missile && !beam && !(areaDamage > 0.0f && areaRadius > 0.0f);
}
// Every mover is a candidate (mechs, vehicles, infantry) except the direct target, the inactive and friendlies.
inline bool candidate(bool inactive, bool direct, bool friendly)
{
    return !inactive && !direct && !friendly;
}
// Fraction of the per-missile damage at the impact point: infantry feel it most, mechs barely (mild splash).
inline float factor(bool marine, bool mech)
{
    return marine ? 0.5f : (mech ? 0.15f : 0.25f);
}
// The mech armor slot a splash lands on, from the blast's entry angle (degrees, 0 = front). A mech takes it on the torso side facing
// the blast; the result indexes the ARMOR table (shot.hitLocation), so a blast from behind uses the rear-center armor, not the front.
inline int mechArmorSlot(float entryAngle, int ctorso, int ltorso, int rtorso, int rearCtorso)
{
    const float a = std::fabs(entryAngle);
    if (a <= 45.0f) return ctorso;
    if (a >= 135.0f) return rearCtorso;
    return entryAngle > 0.0f ? rtorso : ltorso;
}
// MP keeps the 0.25 floor (the hit chunk is quantised to it); single player applies the float damage as is.
inline float damage(float shotDamage, float distanceSquared, float factor, bool quantisedFloor)
{
    if (!(distanceSquared >= 0.0f && distanceSquared <= 64.0f * 64.0f)) return 0.0f;
    const float result = shotDamage * factor * (1.0f - std::sqrt(distanceSquared) / 64.0f);
    if (quantisedFloor) return result >= 0.25f ? result : 0.0f;
    return result > 0.0f ? result : 0.0f;
}
}
