#pragma once
#include <atomic>

namespace H {
// track engine requests separately from the menu's temporary cursor release.
class MouseModePolicy {
public:
    void Requested(bool relative) { requested.store(relative ? 1 : 0); }
    bool Effective(bool menuOpen, bool initialRelative) const {
        const int mode=requested.load();
        return !menuOpen && (mode<0 ? initialRelative : mode!=0);
    }
private:
    std::atomic_int requested{-1};
};
}
