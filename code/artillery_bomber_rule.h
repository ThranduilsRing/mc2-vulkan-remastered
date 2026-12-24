// When the artillery bomber fly-over starts (see Artillery::updatePresentation).
#pragma once

namespace mc2 {
// The bomber fly-over starts inside 2.5 s of impact, once. A bomb run restored from a save has bombRunStarted set but
// no bomber gesture or contrails in this process, so the first presentation after a load starts it again, but only
// while the impact is still ahead (a save made after the impact has no fly-over left).
inline bool bomberRunShouldStart(bool bombRunStarted, bool presentationStart, float timeToImpact) {
    return timeToImpact <= 2.5f && (!bombRunStarted || (presentationStart && timeToImpact > 0.0f));
}
}
