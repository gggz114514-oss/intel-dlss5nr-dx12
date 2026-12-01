// CPU multi-resolution routing, memory pool, and shape contract verification for K6.
// Zero GPU/Vulkan device calls.
#include "port_network_bridge_backend.cpp"
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#define REQUIRE(x) do { if (!(x)) { std::ostringstream oss; oss << "REQUIRE failed at line " << __LINE__ << ": " << #x; throw std::runtime_error(oss.str()); } } while (0)

struct K6Counts {
    uint32_t front3a = 0;
    uint32_t front_fallback = 0;
    uint32_t f02 = 0;
    uint32_t c64_qhoist = 0;
    uint32_t c256_mlocal = 0;
    uint32_t c256_2b_f05 = 0;
    uint32_t c256_1a_f05 = 0;
    uint32_t c256_1b_f06 = 0;
    uint32_t split_l0 = 0;
    uint32_t split_l2 = 0;
    uint32_t vit_expand_m32 = 0;
    uint32_t vit_expand_tail = 0;
    uint32_t vit_expand_fallback = 0;
    uint32_t vit_contract = 0;
    uint32_t tail_mma = 0;
    uint32_t tail_fallback = 0;
    uint32_t total_k6_passes() const {
        return front3a + f02 + c64_qhoist + c256_mlocal + c256_2b_f05 + c256_1a_f05 +
               c256_1b_f06 + split_l0 + split_l2 + vit_expand_m32 + vit_expand_tail +
               vit_contract + tail_mma;
    }
};

static K6Counts count_k6_passes(const Plan& plan) {
    K6Counts c{};
    for (size_t i = 0; i < plan.passes.size(); ++i) {
        const auto fname = std::filesystem::path(plan.passes[i].spv).filename().string();
        if (fname.find("k4-wave3-front-3a.spv") != std::string::npos) ++c.front3a;
        else if (i == 0) ++c.front_fallback;
        if (fname.find("k3-f02-all48-lcol.spv") != std::string::npos) ++c.f02;
        if (fname.find("wave5-c64-qhoist.spv") != std::string::npos) ++c.c64_qhoist;
        if (fname.find("wave5-production-f04-mlocal-dc5f1634de7e.spv") != std::string::npos) ++c.c256_mlocal;
        if (fname.find("wave5-2b-production-f05-236aad961967.spv") != std::string::npos) ++c.c256_2b_f05;
        if (fname.find("wave3-1a-production-f05-236aad961967.spv") != std::string::npos) ++c.c256_1a_f05;
        if (fname.find("wave3-1b-production-f06-8f592cf9576f.spv") != std::string::npos) ++c.c256_1b_f06;
        if (fname.find("wave3-production-f09-p2-m16-splitl0-unbind.spv") != std::string::npos) ++c.split_l0;
        if (fname.find("wave3-splitl2-4b-procnorm-v2.spv") != std::string::npos) ++c.split_l2;
        if (fname.find("wave4-k2-vit-expand.spv") != std::string::npos) ++c.vit_expand_m32;
        else if (fname.find("wave4-k2-vit-expand-tail.spv") != std::string::npos) ++c.vit_expand_tail;
        else if (fname.find("vit-complete-expand.spv") != std::string::npos) ++c.vit_expand_fallback;
        if (fname.find("vit-contract-local256-k64-prefetch.spv") != std::string::npos) ++c.vit_contract;
        if (fname.find("k4-host-image-tail-f1-h0.spv") != std::string::npos) ++c.tail_mma;
        else if (i + 1 == plan.passes.size()) ++c.tail_fallback;
    }
    return c;
}

static VkResult VKAPI_CALL spy_alloc_memory(VkDevice, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks*, VkDeviceMemory* out) {
    if (!info || info->allocationSize == 0 || !out) return VK_ERROR_OUT_OF_HOST_MEMORY;
    static uintptr_t next_mem = 0x1000;
    *out = reinterpret_cast<VkDeviceMemory>(next_mem++);
    return VK_SUCCESS;
}
static VkResult VKAPI_CALL spy_bind_buffer(VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize) {
    return VK_SUCCESS;
}

static void verify_pool_and_contracts(NRVK_Backend& b, const NRGeometry& g) {
    b.vkAllocateMemory = spy_alloc_memory;
    b.vkBindBufferMemory = spy_bind_buffer;
    // 1. Simulate Vulkan buffer memory requirements cleanly for CPU pool validation
    uintptr_t next_buf = 0x100;
    for (auto& buf : b.plan.buffers) {
        if (buf.production_unused) continue;
        REQUIRE(buf.bytes > 0);
        buf.handle = reinterpret_cast<VkBuffer>(next_buf++);
        buf.memoryType = 0;
        buf.alignment = 256;
        buf.allocated = (buf.bytes + 255ull) / 256ull * 256ull;
        buf.memory = VK_NULL_HANDLE;
        buf.memoryOffset = 0;
    }
    pool_buffers(&b);

    // 2. Check pool alignment and ZERO active-interval overlaps among pooled non-resident buffers
    std::vector<size_t> pooled;
    for (size_t i = 0; i < b.plan.buffers.size(); ++i) {
        const auto& buf = b.plan.buffers[i];
        if (buf.production_unused) continue;
        const VkDeviceSize expected_align =
            (buf.allocated > 4096 && buf.allocated <= 65536 && buf.alignment < 4096) ? 4096 : buf.alignment;
        REQUIRE(buf.memoryOffset % expected_align == 0);
        if (!buf.resident) pooled.push_back(i);
    }
    for (size_t a_idx = 0; a_idx < pooled.size(); ++a_idx) {
        const auto& a = b.plan.buffers[pooled[a_idx]];
        for (size_t b_idx = a_idx + 1; b_idx < pooled.size(); ++b_idx) {
            const auto& c = b.plan.buffers[pooled[b_idx]];
            if (a.memoryType != c.memoryType) continue;
            const bool time_overlap = !(a.lastPass < c.firstPass || c.lastPass < a.firstPass);
            if (!time_overlap) continue;
            const uint64_t a_end = a.memoryOffset + a.allocated;
            const uint64_t c_end = c.memoryOffset + c.allocated;
            const bool mem_overlap = !(a_end <= c.memoryOffset || c_end <= a.memoryOffset);
            REQUIRE(!mem_overlap);
        }
    }

    // 3. Verify every pass binding range fits inside target buffer and touches no unused buffer
    for (const auto& pass : b.plan.passes) {
        REQUIRE(pass.gx > 0 && pass.gy > 0 && pass.gz > 0);
        for (const auto& bind : pass.bindings) {
            REQUIRE(bind.resource < b.plan.buffers.size());
            const auto& target = b.plan.buffers[bind.resource];
            REQUIRE(!target.production_unused);
            REQUIRE(bind.offset + bind.bytes <= target.bytes);
        }
    }

    // 4. Verify grid & buffer element coverage across every stage family
    const uint32_t live = static_cast<uint32_t>(g.levels[6].pixels());
    REQUIRE(live % 16u == 0u);
    REQUIRE(b.plan.passes.size() == 193);

    // Front (ord 0)
    {
        const auto& front = b.plan.passes.front();
        const auto fname = std::filesystem::path(front.spv).filename().string();
        if (b.direct_images) {
            REQUIRE(uint64_t(front.gx) * 8ull >= g.padded.w);
            REQUIRE(uint64_t(front.gy) * 8ull >= g.padded.h);
            if (g.padded.w <= 2u * g.network.w - 1u && g.padded.h <= 2u * g.network.h - 1u) {
                REQUIRE(fname == "badc0a0cfdeda47b5d8920466f6a74a32822862f6bf467d7adaf34e8b29c8244__k4-wave3-front-3a.spv");
            } else {
                REQUIRE(fname == "94e55dcdd597cfb2928bb83fd85d6e5e7306c5d59856996046d933a6324b863e__host-image-front.spv");
            }
        }
    }

    // f02 all-48 LCOL [1, 2, 3, 189, 190, 191]
    for (const size_t ord : {1u, 2u, 3u, 189u, 190u, 191u}) {
        const auto& p = b.plan.passes[ord];
        REQUIRE(std::filesystem::path(p.spv).filename() == "d0d040bf18f9450acde7c33d89736d678ec32832ebf5420264fcc8934cb5f0db__k3-f02-all48-lcol.spv");
        REQUIRE(uint64_t(p.gx) * 8ull >= uint64_t(p.push.at(0)) * 4ull);
        REQUIRE(uint64_t(p.gy) * 8ull >= uint64_t(p.push.at(14)) * 4ull);
    }

    // C64 subbar/qhoist [5, 6, 7, 184, 185, 186, 187]
    for (const size_t ord : {5u, 6u, 7u, 184u, 185u, 186u, 187u}) {
        const auto& p = b.plan.passes[ord];
        REQUIRE(std::filesystem::path(p.spv).filename() == "3555c8ff67905eae1e464b2d1062e85e610df98b4b393fe1013c159709a7ff7f__wave5-c64-qhoist.spv");
        REQUIRE(uint64_t(p.gx) * 8ull >= g.levels[2].w);
        REQUIRE(uint64_t(p.gy) * 8ull >= g.levels[2].h);
    }

    // C256 Swin internal + boundary
    for (const size_t ord : {17u, 20u, 23u, 26u, 29u, 32u, 35u, 152u, 155u, 158u, 161u, 164u, 167u, 170u}) {
        const auto& p = b.plan.passes[ord];
        REQUIRE(std::filesystem::path(p.spv).filename() == "1a0e6dcf21454e52d944bee1b6c85f22ba89023e6a4029129014bdf99f97bdb7__wave5-production-f04-mlocal-dc5f1634de7e.spv");
        REQUIRE(uint64_t(p.gx) * 8ull >= g.levels[4].w);
        REQUIRE(uint64_t(p.gy) * 8ull >= g.levels[4].h);
    }
    for (const size_t ord : {18u, 21u, 24u, 27u, 30u, 33u, 36u, 153u, 156u, 159u, 162u, 165u, 168u, 171u}) {
        const auto& p = b.plan.passes[ord];
        REQUIRE(std::filesystem::path(p.spv).filename() == "516df4e5e19a78cd909bcd539957e7878baabb5a0df0ac117ea808d8c3f8c926__wave5-2b-production-f05-236aad961967.spv");
        REQUIRE(uint64_t(p.gx) * 8ull >= g.levels[4].w);
        REQUIRE(uint64_t(p.gy) * 8ull >= g.levels[4].h);
    }

    // Split16 L0 + L2
    for (const size_t ord : {41u, 45u, 49u, 53u, 57u, 61u, 65u, 69u, 115u, 119u, 123u, 127u, 131u, 135u, 139u, 143u}) {
        const auto& p = b.plan.passes[ord];
        REQUIRE(std::filesystem::path(p.spv).filename() == "6734339a40967a70d89b05e7cc2bea1f77f7045e14942ba7cccf7519a8873db0__wave3-production-f09-p2-m16-splitl0-unbind.spv");
        REQUIRE(uint64_t(p.gx) * 16ull >= g.levels[5].pixels());
        REQUIRE(p.gy == 8u);
    }
    for (const size_t ord : {43u, 47u, 51u, 55u, 59u, 63u, 67u, 71u, 117u, 121u, 125u, 129u, 133u, 137u, 141u, 145u}) {
        const auto& p = b.plan.passes[ord];
        REQUIRE(std::filesystem::path(p.spv).filename() == "2aeeffc01bb68611cbf3891ba0f47d0479bc9f15a84230716a76b6ab0e59e234__wave3-splitl2-4b-procnorm-v2.spv");
        REQUIRE(uint64_t(p.gx) * 8ull >= g.levels[5].w);
        REQUIRE(uint64_t(p.gy) * 8ull >= g.levels[5].h);
    }

    // ViT Expand + Contract + QKV + Attention + Projection
    for (const size_t ord : {74u, 79u, 84u, 89u, 94u, 99u, 104u, 109u}) {
        const auto& p = b.plan.passes[ord];
        const auto fname = std::filesystem::path(p.spv).filename().string();
        if (live % 32u == 0u) {
            REQUIRE(fname == "6261ca3cede6669088181ae9d3ae304e46e113091afbf92b94f4306c00d879a6__wave4-k2-vit-expand.spv");
            REQUIRE(uint64_t(p.gx) * 64ull >= live);
        } else {
            REQUIRE(fname == "90178722b89bdaf3ee516eee48e7e98c3f9a64f7c8fafcc628dddbc5c3d621b7__wave4-k2-vit-expand-tail.spv");
            REQUIRE(uint64_t(p.gx) * 64ull >= live);
        }
        // Validate input x (>= live * 1024 * 2) and aHidden (>= live * 4096 * 2)
        for (const auto& bind : p.bindings) {
            if (bind.binding == 2) REQUIRE(b.plan.buffers[bind.resource].bytes >= uint64_t(live) * 1024ull * 2ull);
            if (bind.binding == 4) REQUIRE(b.plan.buffers[bind.resource].bytes >= uint64_t(live) * 4096ull * 2ull);
        }
    }
    for (const size_t ord : {75u, 80u, 85u, 90u, 95u, 100u, 105u, 110u}) {
        const auto& p = b.plan.passes[ord];
        REQUIRE(std::filesystem::path(p.spv).filename() == "bfa12e05a408c3f1f65a651e0ca46d009738d309ad9685fc29fd644d6875e44a__vit-contract-local256-k64-prefetch.spv");
        REQUIRE(uint64_t(p.gx) * 128ull >= live);
    }

    // Tail (ord 192)
    {
        const auto& tail = b.plan.passes.back();
        const auto fname = std::filesystem::path(tail.spv).filename().string();
        if (b.direct_images) {
            REQUIRE(fname == "24f12cb37ecc65ee832daf5c4e86334f9490229d55fa980e9ff0b68c6414cc62__k4-host-image-tail-f1-h0.spv");
            REQUIRE(std::filesystem::path(b.image_tail16_spv).filename() == "9d188d72edcce7730d5640d0294c5cfc4d8a08448d4a4a6789ee15aa1e8d9e86__k4-host-image-tail-f1-h1.spv");
            REQUIRE(uint64_t(tail.gx) * 8ull >= g.network.w);
            REQUIRE(uint64_t(tail.gy) * 8ull >= g.network.h);
        } else {
            REQUIRE(fname.find("c32-register-tail-f1-h") != std::string::npos);
            REQUIRE(uint64_t(tail.gx) * 8ull >= g.network.w);
            REQUIRE(uint64_t(tail.gy) * 8ull >= g.network.h);
        }
    }
}

static void verify_frame_supported_check(NRVK_Backend& b, NRSize render, uint32_t input_height) {
    PortNetworkBridgeFrameIO io{};
    NRVK_FrameParams params{};
    params.abi_size = sizeof(params);
    params.render_width = render.w;
    params.render_height = render.h;
    params.output_width = render.w;
    params.output_height = render.h;
    params.pre_exposure = 1.0f;
    params.exposure_scale = 1.0f;
    params.motion_scale_origin = NRB_MV_DLSS_NGX;
    io.v3.params = &params;
    io.nrb_controls.abi_size = sizeof(NRB_Controls);
    io.nrb_controls.input_height = input_height;
    io.model_controls[9] = float(b.geometry.network.w);
    io.model_controls[10] = float(b.geometry.network.h);
    for (unsigned idx : {0u, 1u, 4u}) {
        io.images[idx].image = reinterpret_cast<VkImage>(static_cast<uintptr_t>(idx + 1));
        io.images[idx].layout = VK_IMAGE_LAYOUT_GENERAL;
        io.images[idx].format = (idx == 1u) ? VK_FORMAT_R16G16_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT;
        io.images[idx].usage = (idx == 4u) ? VK_IMAGE_USAGE_STORAGE_BIT : VK_IMAGE_USAGE_SAMPLED_BIT;
        io.images[idx].queue_family = b.family;
        io.images[idx].extent = {render.w, render.h};
        io.images[idx].valid_rect = {{0, 0}, {render.w, render.h}};
    }
    REQUIRE(frame_supported(&b, io));
    // Verify network mismatch fails cleanly
    io.model_controls[9] = float(b.geometry.network.w + 1);
    REQUIRE(!frame_supported(&b, io));
}

int main(int argc, char** argv) {
    try {
        REQUIRE(argc == 2);
        REQUIRE(_putenv_s("NR_DIAGNOSTIC_DEBUG", "0") == 0);
        const char* manifest_dir = argv[1];
        const Plan base_plan = checked_plan(manifest_dir);

        struct Case {
            const char* label;
            NRSize render;
            uint32_t input_height;
        };
        const std::vector<Case> cases{
            // Native resolutions
            {"640x360_native",    {640, 360},   0},
            {"854x480_native",    {854, 480},   0},
            {"960x540_native",    {960, 540},   0},
            {"1280x720_native",   {1280, 720},  0},
            {"1366x768_native",   {1366, 768},  0},
            {"1600x900_native",   {1600, 900},  0},
            {"1920x1080_native",  {1920, 1080}, 0},
            {"2560x1440_native",  {2560, 1440}, 0},
            {"1720x720_21_9",     {1720, 720},  0},
            {"3840x2160_native",  {3840, 2160}, 0},
            // Variable input_height matrix on 1080p, 1440p, 720p
            {"1280x720_h360",     {1280, 720},  360},
            {"1280x720_h480",     {1280, 720},  480},
            {"1280x720_h540",     {1280, 720},  540},
            {"1280x720_h720",     {1280, 720},  720},
            {"1920x1080_h360",    {1920, 1080}, 360},
            {"1920x1080_h480",    {1920, 1080}, 480},
            {"1920x1080_h540",    {1920, 1080}, 540},
            {"1920x1080_h720",    {1920, 1080}, 720},
            {"1920x1080_h810",    {1920, 1080}, 810},
            {"1920x1080_h900",    {1920, 1080}, 900},
            {"1920x1080_h1080",   {1920, 1080}, 1080},
            {"2560x1440_h720",    {2560, 1440}, 720},
            {"2560x1440_h900",    {2560, 1440}, 900},
            {"2560x1440_h1080",   {2560, 1440}, 1080},
            {"1720x720_h540",     {1720, 720},  540},
            // Single-reflection boundary guard case
            {"160x160_guard",     {160, 160},   0},
        };

        std::cout << "MULTIRES_K6_MATRIX_BEGIN\n";
        for (const auto& tc : cases) {
            const NRSize network = nr_network_size(tc.render, tc.input_height);
            const NRGeometry g = nr_geometry(tc.render, network, tc.render);

            NRVK_Backend b{};
            b.geometry = g;
            b.family = 0;
            route_production_plan(&b, base_plan, manifest_dir);
            verify_pool_and_contracts(b, g);
            verify_frame_supported_check(b, tc.render, tc.input_height);

            const K6Counts counts = count_k6_passes(b.plan);
            const uint32_t live = static_cast<uint32_t>(g.levels[6].pixels());
            if (tc.render == NRSize{1280, 720} && (tc.input_height == 0 || tc.input_height == 720)) {
                REQUIRE(b.direct_images);
                REQUIRE(counts.total_k6_passes() == 107);
                REQUIRE(counts.vit_expand_tail == 0);
                REQUIRE(counts.front_fallback == 0);
                REQUIRE(counts.tail_fallback == 0);
            }
            if (tc.render == NRSize{1720, 720} && tc.input_height == 0) {
                REQUIRE(live == 336 && live % 32 == 16);
                REQUIRE(counts.vit_expand_tail == 8);
                REQUIRE(counts.vit_expand_m32 == 0);
            }
            if (tc.render == NRSize{160, 160}) {
                REQUIRE(counts.front3a == 0 && counts.front_fallback == 1);
                REQUIRE(counts.tail_mma == 1);
            }

            std::cout << "CASE=" << tc.label
                      << " render=" << tc.render.w << "x" << tc.render.h
                      << " input_h=" << tc.input_height
                      << " network=" << g.network.w << "x" << g.network.h
                      << " padded=" << g.padded.w << "x" << g.padded.h
                      << " L6=" << g.levels[6].w << "x" << g.levels[6].h
                      << " live=" << live
                      << " direct=" << (b.direct_images ? 1 : 0)
                      << " k6_hits=" << counts.total_k6_passes()
                      << " expand=" << (counts.vit_expand_m32 ? "m32" : counts.vit_expand_tail ? "m32_tail" : "fallback")
                      << " front=" << (counts.front3a ? "3a" : "fallback")
                      << " tail=" << (counts.tail_mma ? "mma" : "fallback")
                      << "\n";
        }
        std::cout << "MULTIRES_K6_PASS total_cases=" << cases.size() << " pool_overlaps=0\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "MULTIRES_K6_FAIL: " << e.what() << "\n";
        return 1;
    }
}
