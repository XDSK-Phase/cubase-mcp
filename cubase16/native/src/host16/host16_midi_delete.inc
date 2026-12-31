#pragma once
// R20-D §6. The 15 bulk constructor is unqualified on 16; the alternate
// factory would require assigning the owner field. Do not call either route.
// Report precise exposure, preserving native Remove and normal Undo. No new
// restriction on deleting an event, even when its original tick has peers.
struct DeleteTies {
    unsigned ticks = 0, removed = 0, kept = 0;
};
static DeleteTies deleteTies;
static DeleteTies removalTies(const EditReq& e, const PartFrame& pf, const mr::MRow* source) {
    static host16_rows::Table<unsigned char> removed; static host16_rows::Table<unsigned> orderRows;
    DeleteTies result;
    if (pf.count < 2 || pf.count > mr::kMaxPartEvents || e.count > wc::kMaxRows) return result;
    removed.restart(); orderRows.restart(); if (!removed.room(pf.count) || !orderRows.room(pf.count)) return result;   // a report only
    unsigned* const order = orderRows;
    for (unsigned i = 0; i < pf.count; ++i) { removed[i] = false; order[i] = i; }
    for (size_t i = 0; i < e.count; ++i) if (reqRows[i].op == wc::RowOp::Delete) {
        const int k = beforeById.at(reqRows[i].id);
        if (k >= 0 && static_cast<unsigned>(k) < pf.count) removed[k] = true;
    }
    // Native order is not assumed to be sorted. Compare the original exact
    // tick (including sub-ticks), never a quantized or tolerance bucket.
    auto earlier = [&](unsigned i, unsigned j) { return source[i].local < source[j].local; };
    if (!std::is_sorted(order, order + pf.count, earlier)) std::sort(order, order + pf.count, earlier);
    for (unsigned begin = 0; begin < pf.count;) {
        unsigned end = begin, n = 0;
        do {
            n += removed[order[end]] ? 1u : 0u;
            ++end;
        } while (end < pf.count && source[order[end]].local == source[order[begin]].local);
        if (n && end - begin > 1) {
            ++result.ticks;
            result.removed += n;
            result.kept += end - begin - n;
        }
        begin = end;
    }
    return result;
}
static void emitDeleteTies(FILE* f, const DeleteTies& ties) {
    if (!ties.ticks) return;
    fprintf(f, ",\"delete_order\":{\"route\":\"native_remove\",\"same_tick_groups\":%u,\"removed_at_these_ticks\":%u,\"retained_at_these_ticks\":%u,\"undo_order_guaranteed\":false,\"reason\":\"native_remove_does_not_prove_same_tick_undo_order\",\"check\":\"restored_exact\"}",
            ties.ticks, ties.removed, ties.kept);
}
