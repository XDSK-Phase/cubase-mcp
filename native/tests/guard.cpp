// Exercise the actual pre-dispatch checks without a host or a plug-in.
#include <cassert>
#include <cstdio>
#include <cstring>
#include "plugin-target-guard.hpp"
#include "p0_background_plugin_load_core.hpp"
#include "p0_transport_core.hpp"
#include "gesture.inc"

int main() {
    using namespace plugin_target_guard;
    // Bind a replacement to its previous instance. No partial or foreign guard.
    {
        using namespace p0_background_plugin_load;
        const std::string load = "load_instrument_suppress_editor_window:expected_pid=123:expected_root=ab:track_id=ff-3:track_ref=ce:cid=0123456789ABCDEF0123456789ABCDEF:suppress_editor_window=1";
        const std::string old = ":prior_cid=123456789ABCDEF0123456789ABCDEF0";
        const auto guarded = load + old + ":node=13:controller=2c";
        Request prior{}, plain{};
        assert(parse(load, plain) && !plain.previous.present);
        assert(parse(guarded, prior) && prior.previous.complete());
        assert(!compare(prior.previous, 123, 0xab, 0x13, 0x2c));
        assert(compare(prior.previous, 123, 0xab, 0x13, 0x2d) == instanceChanged);
        assert(compare(prior.previous, 123, 0xab, 0x14, 0x2c) == instanceChanged);
        for (const auto& bad : {load+old,load+old+":node=13",load+old+":node=0:controller=2c",
                               load+":node=13:controller=2c",guarded+":unknown=1",load+old+":node=13:controller=0"}) {
            Request ignored{};
            assert(!parse(bad, ignored));
        }
    }
    {
        p0_transport::MeterAnchor sample{};
        p0_transport::Snapshot state{};
        state.playing = true;
        state.left = 1;
        state.right = 3;
        state.position = 2.5;
        assert(sample.parse("1000,2.4,0,1,3"));
        assert(sample.agrees(state, 1100));
        assert(!sample.agrees(state, 800));
        state.position = 2;
        assert(!sample.agrees(state, 1100));
        state.position = 10;
        assert(!sample.agrees(state, 1100));
        state.position = 1.1;
        state.cycle = true;
        assert(!sample.agrees(state, 1700));
        assert(sample.parse("1000,2.4,1,1,3"));
        assert(sample.agrees(state, 1700));
        assert(sample.agrees(state, 5700));
        assert(!sample.agrees(state, 1100));
        state.recording = true;
        assert(!sample.agrees(state, 1700));
        assert(!sample.parse("1000,nan,1,1,3"));
        assert(!sample.parse("1000,1,1,1,3,1"));
    }
    Guard target;
    std::string prefix;
    const std::string base = "set_plugin_parameters:2a-2:0:1=0";
    assert(!splitSuffix(base.c_str(), prefix, target) && !target.present && base==prefix);
    const std::string expected = "expected_pid=42:expected_root=22:node=ca:controller=ba";
    assert(!splitSuffix((base + ":" + expected).c_str(), prefix, target));
    assert(prefix==base && target.complete() && wire(target)==expected);
    assert(!compare(target,42,0x22,0xca,0xba));
    assert(compare(target,43,0x22,0xca,0xba)==projectChanged);
    assert(compare(target,42,0x21,0xca,0xba)==projectChanged);
    assert(compare(target,42,0x22,0xcc,0xba)==instanceChanged);
    assert(compare(target,42,0x22,0xca,0xbb)==instanceChanged);
    for (const char* suffix : {
        ":controller=ba", ":expected_pid=42:expected_root=22:node=ca",
        ":expected_pid=42:expected_root=22:node=ca:controller=0",
        ":expected_pid=42:expected_root=22:node=ca:controller=ba:node=ca",
        ":expected_pid=4294967296:expected_root=22:node=ca:controller=ba"
    }) assert(splitSuffix((base+suffix).c_str(),prefix,target)==malformed);
    unsigned seen=0;
    target={};
    assert(field("node","ca",target,seen)==1 && fieldsComplete(target,seen)==malformed);
    assert(field("node","ca",target,seen)==-1);
    assert(field("controller","ba",target,seen)==1);
    assert(field("expected_pid","42",target,seen)==1);
    assert(field("expected_root","22",target,seen)==1 && !fieldsComplete(target,seen));
    assert(wire(target)==expected);

    GestureBudget budget;
    const char* op="inspect_mixer_controls_state";
    for (unsigned i=0; i<4; ++i) assert(budget.defer(1,op,100+i,true,true));
    assert(!budget.defer(1,op,104,true,true));
    budget.accept(104);
    assert(budget.acceptedYields==4 && budget.acceptedWait==4);
    assert(budget.defer(2,op,500,true,true));
    assert(!budget.defer(2,op,150500,true,true));
    assert(!budget.defer(3,op,600,false,true));
    assert(!budget.defer(4,op,700,true,false));
    for (auto immediate : {"transport_stop", "set_transport_position", "cancel_job",
                           "release_receipt", "status", "inspect_native_transport_state"})
        assert(!budget.defer(5,immediate,800,true,true));
    puts("PASS stale target, guard parsing, gesture yield budget and prompt transport");
}
