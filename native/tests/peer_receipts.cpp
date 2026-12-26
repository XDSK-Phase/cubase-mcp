// Synthetic only. No host, mailbox or UI required.
#include "plugin-recovery-disposition.hpp"
#include <cassert>
#include "p0_audio_event_properties_core.hpp"
#include "bridge-undo-fold.hpp"
using namespace plugin_recovery_disposition;

int main() {
    {
        using bridge_undo_fold::canRegisterReusedAddress;
        assert(canRegisterReusedAddress(false, 23, L"previous", true, 42, L"new"));
        assert(!canRegisterReusedAddress(true, 23, L"previous", true, 42, L"new"));
        assert(!canRegisterReusedAddress(false, 23, L"previous", false, 42, L"new"));
        assert(!canRegisterReusedAddress(false, 23, L"previous", true, 23, L"new"));
        assert(!canRegisterReusedAddress(false, 23, L"previous", true, 42, L"previous"));
        assert(!canRegisterReusedAddress(false, 23, L"", true, 42, L"new"));
    }
    {
        p0_audio_event_properties::PropertyGroup q;
        const std::string path = "expected_pid=123:expected_root=ab:event_id=1c";
        const std::string key(64,'a'), other(64,'b');
        const auto edit = path + ":gain_db=-3:muted=keep:token=" + key;
        assert(q.decode(path + ":peers=55,40,2b",false));
        assert(q.items.size()==4 && q.positions.at(0x40)==2);
        assert(q.decode(edit + ":peers=55." + other + ",40." + key,true));
        assert(q.items.at(1).stateToken==other && q.items.at(2).gainDb==-3);
        assert(!q.decode(path + ":peers=1c",false));
        assert(!q.decode(path + ":peers=2,02",false));
        assert(!q.decode(path + ":peers=44,",false));
        assert(!q.decode(path + ":peers=55." + key,false));
        assert(!q.decode(edit + ":peers=55",true));
        assert(!q.decode(edit + ":peers=55.a",true));
        assert(!q.decode(edit + ":peers=55." + std::string(64,'r'),true));
        assert(!q.decode(edit + ":peers=55." + key + ",55." + other,true));
        const std::string child = "expected_pid=123:expected_root=ab:part_id=bb:event_id=1c";
        assert(q.decode(child,false));
        assert(!q.decode(child + ":peers=55",false));
        assert(q.decode(edit,true) && q.items.size()==1 && q.positions.empty());
    }
    const Context a{19, 21, 77};
    auto allow = [&](Context owner, unsigned serial=9, unsigned others=1, bool committed=true, bool live=true){
        return settledPeerForHistory(a, owner, serial, 9, others, committed, live);
    };
    assert(allow(a));
    assert(!allow(a, 9, 1, false));
    assert(!allow(a, 9, 1, true, false));
    assert(!allow(a, 0));
    assert(!allow(a, 8));
    assert(!allow(a, 9, 0));
    assert(!allow(a, 9, 2));
    assert(!allow({20, 21, 77}));
    assert(!allow({19, 22, 77}));
    assert(!allow({19, 21, 78}));
    assert(!settledPeerForHistory({}, {}, 9, 9, 1, true, true));
    return 0;
}
