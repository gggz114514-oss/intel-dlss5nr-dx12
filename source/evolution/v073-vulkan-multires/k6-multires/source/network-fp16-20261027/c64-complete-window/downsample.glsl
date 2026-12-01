// Pool the four 2x2 blocks of each source tile directly from narrowed WO.
// Each M8 fragment supplies two pooled columns in one pooled row.
layout(set = 0, binding = 8) readonly buffer DsWeightBuf { float16_t nrf_w[]; };
layout(set = 0, binding = 9) writeonly buffer DsOutBuf { float16_t nrf_o[]; };

uint c64_pool_slot(uint row, uint col, uint channels) {
    return ((row / 8u) * (channels / 16u) + col / 16u) * 128u
           + (row % 8u) * 16u + col % 16u;
}

void c64_pool(MAT_H narrowed, uint token, uint channel, uint wx, uint wy, bool oob) {
    const uint lane = gl_SubgroupInvocationID;
    const uint even01 = packHalf2x16(f16vec2(narrowed[0], narrowed[1]));
    const uint even45 = packHalf2x16(f16vec2(narrowed[2], narrowed[3]));
    const uint odd01 = subgroupShuffleXor(even01, 16u);
    const uint odd45 = subgroupShuffleXor(even45, 16u);
    if (lane < 16u) {
        const uint tile = token / 16u;
        const uint lx = 2u * (tile & 1u);
        const uint ly = 2u * (tile >> 1u) + ((token / 8u) & 1u);
        const int py = 4 * int(wy) - 2 + int(ly);
        const f16vec2 e01 = unpackFloat2x16(even01);
        const f16vec2 e45 = unpackFloat2x16(even45);
        const f16vec2 o01 = unpackFloat2x16(odd01);
        const f16vec2 o45 = unpackFloat2x16(odd45);
        for (uint dx = 0u; dx < 2u; ++dx) {
            const uint px = 4u * wx + lx + dx;
            precise float16_t value = float16_t(0);
            if (!oob && px < uint(pc.p7.x) && py >= 0 &&
                uint(py) < uint(pc.p7.y) && uint(py) < uint(pc.p5.z)) {
                precise float16_t top = e01[dx] + o01[dx];
                precise float16_t bottom = e45[dx] + o45[dx];
                precise float16_t sum = top + bottom;
                value = sum * float16_t(0.25);
            }
            // V is retired at the context publication barrier. WO reads only
            // the distinct context planes at 2048..4095 and 6144..8191.
            qkv[c64_pool_slot(4u * ly + lx + dx, channel + lane, uint(pc.p6.x))] = value;
        }
    }
}

void c64_ds_scatter(uint group, int px0, int py0, uint width, uint height,
                    uint channels, uint base, MAT_H h) {
    const uint lane = gl_SubgroupInvocationID;
    for (uint ci = 0u; ci < 4u; ++ci) {
        const uint row = 2u * ci + (lane >> 4u);
        const int px = px0 + int(row & 3u);
        const int py = py0 + int(row >> 2u);
        if (px < 0 || py < 0 || uint(px) >= width || uint(py) >= height) continue;
        const uint tile = (uint(py) / 4u) * (width / 4u) + uint(px) / 4u;
        const uint slot = 4u * (uint(py) % 4u) + uint(px) % 4u;
        const uint index = (tile * (channels / 16u) + group) * 256u + slot * 16u + (lane & 15u);
        nrf_o[base + index] = h[ci];
    }
}

void c64_downsample(uint sg, uint wx, uint wy) {
    const uint width = uint(pc.p5.y), height = uint(pc.p5.z);
    const uint channels = uint(pc.p5.w), K = uint(pc.p6.x);
    const uint whalf = uint(pc.p6.y), base = uint(pc.p6.z);
    const uint sy = sg & 1u;
    const uint group = 2u * (sg >> 1u);
    const uint rowbase = 8u * sy;
    const int px0 = 4 * int(wx), py0 = 4 * int(wy) - 2 + 2 * int(sy);
    MAT_C acc0 = MAT_C(0.0), acc1 = MAT_C(0.0);
    for (uint k = 0u; k < K; k += 16u) {
        MAT_A a;
        coopMatLoad(a, qkv, c64_pool_slot(rowbase, k, K), 16u, LROW);
        MAT_B b;
        coopMatLoad(b, nrf_w, whalf + (group * (K / 16u) + k / 16u) * 256u, 16u, LCOL);
        acc0 = coopMatMulAdd(a, b, acc0);
        coopMatLoad(b, nrf_w, whalf + ((group + 1u) * (K / 16u) + k / 16u) * 256u, 16u, LCOL);
        acc1 = coopMatMulAdd(a, b, acc1);
    }
    c64_ds_scatter(group, px0, py0, width, height, channels, base, MAT_H(acc0));
    c64_ds_scatter(group + 1u, px0, py0, width, height, channels, base, MAT_H(acc1));
}
