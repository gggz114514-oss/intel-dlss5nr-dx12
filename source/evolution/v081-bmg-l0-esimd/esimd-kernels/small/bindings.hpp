#pragma once
#include "rounded_half.hpp"

// All tensor offsets are bytes in the frozen descriptor. slot[] already includes
// the binding offset. pc[] contains the original signed push words unchanged.
struct Bindings {
    std::array<half*,16> slot{};
    std::array<int32_t,32> pc{};
    std::array<unsigned,3> grid{};
    const half *x{}, *skip{};
    half *out{}, *scratch{};
    std::array<const half*,16> w{};
    const half *scale{};
    const float *aux{};
    int dense_rows=32, attention_rows=16;
    bool fused{};
    void (*barrier)(){};
};
// Frozen gain arrays can begin at an 8-halfword offset inside a weight asset.
constexpr auto raw_gain_hint=es::properties{es::alignment<4>,
    es::cache_hint_L1<es::cache_hint::cached>,es::cache_hint_L2<es::cache_hint::cached>};

