// Optional interaction binding for W11 MIDI Part moves. No grants, synthetic edits or extra host calls.
// Only a move made with the existing live_ui::Hold suffix can produce a bound receipt.
// The ordinary 15 spelling keeps its original background behaviour.
namespace moves11 {
static bool peerPending();   // after the project / structure modules
struct Owner {
    uint64_t observation = 0, observedAt = 0, boundary = 0;
    uintptr_t window = 0, impl = 0;
    aw::AutomationSave before{}, after{};
    bool bound() const { return observation != 0; }
    bool sameClaim(const live_ui::Hold& hold) const {
        return hold.valid && hold.bound && bound() && observation == live_ui::claim &&
            observedAt == live_ui::observationEpoch && window == hold.window;
    }
    bool begin(const live_ui::Hold* hold, const History& h) {
        if (!hold || !hold->bound) return true;
        if (!hold->valid || !hold->before(h) || peerPending()) return false;
        observation = live_ui::claim;
        observedAt = live_ui::observationEpoch;
        window = hold->window;
        impl = h.impl;
        before.capture(h);
        return observation && impl && window;
    }
    // Cheap row guard, including callbacks from earlier setters. No tree or child scan per item.
    bool here(uintptr_t root) const {
        return !bound() || (observation == live_ui::claim && observedAt == live_ui::observationEpoch &&
               !peerPending() && granted(11) && !hostCallRefusal() && live_ui::handoff(root) && granted(11));
    }
    bool at(const live_ui::Hold* hold, const History& h) const {
        return !bound() || (hold && sameClaim(*hold) && impl == h.impl && !peerPending() &&
               aw::stillBound(*hold, h) && granted(11) && !hostCallRefusal());
    }
    bool pinAfter(const live_ui::Hold* hold, const History& h0, const History& h1) {
        if (!bound()) return true;
        if (h0.history != h1.history || h0.savedTop != h1.savedTop || h0.poolBit != h1.poolBit ||
            !h1.token || h1.modified != 1 || !at(hold, h1)) return false;
        after.capture(h1);
        boundary = h1.token;
        return true;
    }
    bool atReceipt(const live_ui::Hold& hold, const History& now) const {
        return bound() && boundary && hold.history == boundary && now.token == boundary &&
               after.matches(now) && at(&hold, now);
    }
    bool restored(const live_ui::Hold& hold, const History& h) const {
        return !bound() || (before.matches(h) && at(&hold, h));
    }
};
}   // namespace moves11
