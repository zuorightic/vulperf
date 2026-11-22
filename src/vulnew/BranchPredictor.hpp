#pragma once

#include <defhelper.hpp>

#include "header.hpp"

INTERFACE() {
    PARAMETER(ENABLE_DYNAMIC, 1);
    SERVICE(predict, ARG(uint64_t) pc, RESP(BranchPrediction) prediction);
    SERVICE(update, ARG(bool) enable, ARG(BranchUpdate) update_info);
}

REGISTER(btb_valid, bool, dims=[CORE_BTB_ENTRIES], ports=1) {
    for (uint32_t i = 0; i < CORE_BTB_ENTRIES; ++i) {
        btb_valid[i] = false;
    }
}

// 56 bits is the whole used range: the tag is pc[63:8], as in the reference.
REGISTER(btb_tag, Int<56>, dims=[CORE_BTB_ENTRIES], ports=1) {
    for (uint32_t i = 0; i < CORE_BTB_ENTRIES; ++i) {
        btb_tag[i] = 0;
    }
}

REGISTER(btb_target, uint64_t, dims=[CORE_BTB_ENTRIES], ports=1) {
    for (uint32_t i = 0; i < CORE_BTB_ENTRIES; ++i) {
        btb_target[i] = 0;
    }
}

REGISTER(btb_conditional, bool, dims=[CORE_BTB_ENTRIES], ports=1) {
    for (uint32_t i = 0; i < CORE_BTB_ENTRIES; ++i) {
        btb_conditional[i] = false;
    }
}

// Two-bit saturating counters, as in the reference.
REGISTER(bht_counter, Int<2>, dims=[CORE_BTB_ENTRIES], ports=1) {
    for (uint32_t i = 0; i < CORE_BTB_ENTRIES; ++i) {
        bht_counter[i] = 1U;
    }
}

REGISTER(prediction_count, uint64_t) {
    prediction_count = 0;
}

REGISTER(misprediction_count, uint64_t) {
    misprediction_count = 0;
}

REGISTER(btb_hit_count, uint64_t) {
    btb_hit_count = 0;
}

SERVICE(predict, ARG(uint64_t) pc, RESP(BranchPrediction) prediction) {
    // 64 entries => 6 bit index; tag = pc[63:8].
    Int<6> index = (pc >> 2) & CORE_BTB_INDEX_MASK;
    Int<56> tag = pc >> 8;
    bool hit = false;
    bool taken = false;

    if (ENABLE_DYNAMIC != 0) {
        uint32_t idx = index.to<uint32_t>();
        hit = btb_valid[idx] && btb_tag[idx] == tag;
        if (hit) {
            taken = !btb_conditional[idx] || bht_counter[idx] >= 2U;
        }
    }

    prediction.hit = hit;
    prediction.taken = taken;
    prediction.next_pc = taken ? btb_target[index.to<uint32_t>()] : (pc + 4ULL);
}

SERVICE(update, ARG(bool) enable, ARG(BranchUpdate) update_info) {
    if (!enable) return;
    prediction_count.setnext(prediction_count + 1ULL);
    if (update_info.actual_next_pc != update_info.predicted_next_pc) {
        misprediction_count.setnext(misprediction_count + 1ULL);
    } else {
        misprediction_count.setnext(misprediction_count);
    }
    if (update_info.predicted_hit) {
        btb_hit_count.setnext(btb_hit_count + 1ULL);
    } else {
        btb_hit_count.setnext(btb_hit_count);
    }

    if (ENABLE_DYNAMIC != 0) {
        Int<6> index = (update_info.pc >> 2) & CORE_BTB_INDEX_MASK;
        Int<56> tag = update_info.pc >> 8;
        uint32_t idx = index.to<uint32_t>();
        bool matching_entry = btb_valid[idx] && btb_tag[idx] == tag;

        btb_valid.setnext<0>(idx, true);
        btb_tag.setnext<0>(idx, tag);
        btb_conditional.setnext<0>(idx, update_info.conditional);

        // An unchanged entry holds locally; no 64-way old-target readback.
        if (!matching_entry || !update_info.conditional || update_info.taken) {
            btb_target.setnext<0>(idx, update_info.target);
        }

        // Two-bit saturating update directly from the OLD counter. This avoids
        // feeding a conditional increment into a conditional decrement.
        Int<2> old_counter = bht_counter[idx];
        bool hi = static_cast<bool>(old_counter.at<1>());
        bool lo = static_cast<bool>(old_counter.at<0>());
        Int<2> next_counter = 1U;
        if (matching_entry && btb_conditional[idx] && update_info.conditional) {
            next_counter.at<1>() = update_info.taken ? (hi || lo) : (hi && lo);
            next_counter.at<0>() = update_info.taken ? (hi || !lo) : (hi && !lo);
        }
        bht_counter.setnext<0>(idx, next_counter);
    }
}

QUERY(stats, BranchPredictorStats) {
    BranchPredictorStats result;
    result.prediction_count = prediction_count;
    result.misprediction_count = misprediction_count;
    result.btb_hit_count = btb_hit_count;
    return result;
}
