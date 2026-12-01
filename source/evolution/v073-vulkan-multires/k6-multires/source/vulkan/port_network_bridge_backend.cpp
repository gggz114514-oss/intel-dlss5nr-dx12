// External-device adapter extracted from the frozen basicVMM model runner.
// No frame submit, external-image import, device creation or game installation.
#define VK_NO_PROTOTYPES
#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS
#include "port_network_bridge_backend.h"
#include <bcrypt.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "port_network_bridge_backend_model_identity.inc"
#include "port_network_bridge_backend_plan.inc"
#include "nr_geometry.h"
#include "nr_resample.h"
#include "nr_network_shape.inc"
#include "port_network_bridge_backend_frozen.inc"

static thread_local std::string last_error;
extern "C" const char* port_network_bridge_backend_last_error() { return last_error.c_str(); }
#define CHECK(x) do { const VkResult port_bridge_result_=(x); if(port_bridge_result_!=VK_SUCCESS) throw std::runtime_error(std::string(#x)+" VkResult="+std::to_string(port_bridge_result_)); } while(0)
#define DEVICE_FUNCTIONS(F) \
 F(vkCreateCommandPool) F(vkDestroyCommandPool) F(vkAllocateCommandBuffers) \
 F(vkResetCommandBuffer) F(vkBeginCommandBuffer) F(vkEndCommandBuffer) \
 F(vkCreateBuffer) F(vkDestroyBuffer) F(vkGetBufferMemoryRequirements2) \
 F(vkAllocateMemory) F(vkFreeMemory) F(vkBindBufferMemory) F(vkMapMemory) F(vkUnmapMemory) \
 F(vkCreateDescriptorSetLayout) F(vkDestroyDescriptorSetLayout) F(vkCreateDescriptorPool) \
 F(vkDestroyDescriptorPool) F(vkAllocateDescriptorSets) F(vkUpdateDescriptorSets) \
 F(vkCreateShaderModule) F(vkDestroyShaderModule) F(vkCreatePipelineLayout) \
 F(vkDestroyPipelineLayout) F(vkCreateComputePipelines) F(vkDestroyPipeline) \
 F(vkCmdBindPipeline) F(vkCmdBindDescriptorSets) F(vkCmdPushConstants) F(vkCmdDispatch) \
 F(vkCmdFillBuffer) F(vkCmdUpdateBuffer) F(vkCmdCopyBuffer) F(vkCmdPipelineBarrier) \
 F(vkCreateFence) F(vkDestroyFence) F(vkResetFences) F(vkWaitForFences) F(vkGetFenceStatus) \
 F(vkQueueSubmit) F(vkQueueWaitIdle) F(vkCreateSampler) F(vkDestroySampler) \
 F(vkCreateImage) F(vkDestroyImage) F(vkGetImageMemoryRequirements2) \
 F(vkBindImageMemory) F(vkCreateImageView) F(vkDestroyImageView)
struct NRVK_Backend {
    std::string manifest_dir;
    HMODULE loader=nullptr;
    VkDevice device=VK_NULL_HANDLE; VkQueue queue=VK_NULL_HANDLE; uint32_t family=0;
    Plan plan; VkPhysicalDeviceMemoryProperties memory{};
    std::vector<std::vector<size_t>> clear_buffers;
    NRGeometry geometry=nr_geometry({1280,720},{1280,720},{1280,720});
    std::vector<VkDeviceMemory> pool_memory; std::vector<Pipeline> pipelines;
    VkDescriptorPool descriptors=VK_NULL_HANDLE;
    Pipeline gather{},scatter{},scatter32{}; VkDescriptorSet gather_set=VK_NULL_HANDLE,scatter_set=VK_NULL_HANDLE;
    Pipeline low_gather{},low_scatter{},low_scatter32{};VkDescriptorSet low_gather_set=VK_NULL_HANDLE,low_scatter_set=VK_NULL_HANDLE;
    Buffer resample,filter_tables;
    NRFilterAxis filter_axes[6]{};std::vector<uint32_t> filter_words;
    VkSampler sampler=VK_NULL_HANDLE;
    VkCommandPool startup_pool=VK_NULL_HANDLE; VkCommandBuffer startup_cb=VK_NULL_HANDLE;
    VkFence startup_fence=VK_NULL_HANDLE;
    Buffer staging; void* mapped=nullptr;
    size_t pre=0,post=0,output=0;
    bool direct_images=false; Pipeline image_tail16{}; std::string image_tail16_spv;
    VkImage history_images[2]{}; VkDeviceMemory history_memory[2]{};
    VkImageView history_views[2]{}; VkSampler history_sampler=VK_NULL_HANDLE;
    bool record_pending=false,history_committed=false;
    unsigned history_bank=0; // Old=pre history or frame_out history; swap only after successful submit.
    uint64_t pending_frame=0,pending_epoch=0,committed_frame=0,committed_epoch=0;
    VkFence last_network_fence=VK_NULL_HANDLE; VkQueryPool ts_query_pool=VK_NULL_HANDLE; uint32_t ts_base_query=0; PFN_vkCmdWriteTimestamp vkCmdWriteTimestamp=nullptr;
#define FN(f) PFN_##f f=nullptr;
    DEVICE_FUNCTIONS(FN)
#undef FN
};

int port_network_bridge_backend_direct_images(const NRVK_Backend* b) { return b&&b->direct_images; }

static std::string sha256(const std::filesystem::path& path) {
    auto bytes=read_bytes(path.string()); BCRYPT_ALG_HANDLE alg=nullptr; BCRYPT_HASH_HANDLE hash=nullptr;
    if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)throw std::runtime_error("SHA256 provider");
    unsigned char digest[32];
    NTSTATUS rc=BCryptCreateHash(alg,&hash,nullptr,0,nullptr,0,0);
    if(rc>=0)rc=BCryptHashData(hash,reinterpret_cast<PUCHAR>(bytes.data()),ULONG(bytes.size()),0);
    if(rc>=0)rc=BCryptFinishHash(hash,digest,sizeof(digest),0);
    if(hash)BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(alg,0);
    if(rc<0)throw std::runtime_error("SHA256 failed");
    std::ostringstream s;for(auto x:digest)s<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(x);return s.str();
}
static Plan checked_plan(const char* directory) {
    if(!directory)throw std::runtime_error("manifest_dir missing");
    auto dir=std::filesystem::path(directory);
    if(sha256(dir/"port_network_manifest.json")!=frozen_manifest_sha ||
       sha256(dir/"port_network_runtime.txt")!=frozen_runtime_sha)
        throw std::runtime_error("requires exact build-frozen manifest/runtime (backend-adapter/port_queue_backend_frozen.json)");
    for(const auto& f:frozen_files)if(sha256(dir/f.path)!=f.sha)throw std::runtime_error(std::string("frozen file hash: ")+f.path);
    Plan p=read_plan((dir/"port_network_runtime.txt").string());
    if(p.passes.size()!=kPlanPasses || p.outputs.size()!=kPlanOutputs || p.history.size()!=kPlanHistory || p.buffers.size()!=kPlanBuffers)
        throw std::runtime_error("prepared plan dimensions differ from this build profile");
    return p;
}
// Production images have identical source/motion/depth and controls every frame.
// Keep the frozen/direct plan intact; only a checked, reshaped private instance
// drops its redundant post input. F21 retains its exact prefix descriptor range.
static void share_production_inputs(Plan& p,const NRGeometry& g) {
    size_t pre=p.buffers.size(),post=p.buffers.size();
    for(size_t i=0;i<p.buffers.size();++i){if(p.buffers[i].name==kPreImageName)pre=i;if(p.buffers[i].name==kPostImageName)post=i;}
    if(pre==p.buffers.size()||post==p.buffers.size()||p.buffers[pre].bytes!=g.pre_bytes||p.buffers[post].bytes!=g.post_bytes||p.buffers[pre].path!="-"||p.buffers[post].path!="-")throw std::runtime_error("production shared IO identity");
    if(p.history.size()!=2)throw std::runtime_error("production shared history count");
    const auto& a=p.history[0];const auto& z=p.history[1];
    if(a.destination!=pre||z.destination!=post||a.source!=z.source||a.sourceOffset!=z.sourceOffset||a.destinationOffset!=z.destinationOffset||a.bytes!=z.bytes||a.controlsOffset!=z.controlsOffset)throw std::runtime_error("production shared history identity");
    unsigned bindings=0;
    for(size_t i=0;i<p.passes.size();++i)for(auto& bind:p.passes[i].bindings)if(bind.resource==post){
        if(i+1!=p.passes.size()||bind.binding!=1||bind.offset||bind.bytes!=g.post_bytes)throw std::runtime_error("production shared F21 prefix identity");
        bind.resource=uint32_t(pre);++bindings;
    }
    if(bindings!=1)throw std::runtime_error("production shared F21 binding count");
    p.buffers[post].production_unused=true;p.history.pop_back();
}
// Reuse both already allocated history regions. Whole-buffer descriptors avoid
// imposing storage-offset alignment on the pre bundle's 80-byte controls gap.
static void route_production_history(Plan& p,const NRGeometry& g,const std::string& dir) {
    if(p.history.size()!=1)throw std::runtime_error("production history link identity");
    const auto& h=p.history.front();
    if(h.sourceOffset!=g.network.pixels()*16||h.destinationOffset!=uint64_t(g.history)*4||h.bytes!=g.network.pixels()*16||!p.buffers[h.source].resident||!p.buffers[h.destination].resident)throw std::runtime_error("production persistent history regions");
    auto& first=p.passes.front();auto& last=p.passes.back();
    if(first.bindings.size()!=8||last.bindings.size()!=8)throw std::runtime_error("production history shader ABI");
    first.spv=(std::filesystem::path(dir)/history_f01_spv).lexically_normal().string();
    last.spv=(std::filesystem::path(dir)/history_f21_spv).lexically_normal().string();
    first.bindings[6]={6,uint32_t(h.destination),0,p.buffers[h.destination].bytes};
    last.bindings.push_back({8,uint32_t(h.destination),0,p.buffers[h.destination].bytes});
    last.bindings.push_back({9,uint32_t(h.source),0,p.buffers[h.source].bytes});
}
// Production N=R only: no planar input/application buffer materialization.
// This route runs after C32 fusion; direct runner and diagnostic ABI are intact.
static std::string route_production_images(Plan& p,const NRGeometry& g,const std::string& dir) {
    if(g.render!=g.network || p.passes.back().name!=kC32ReorganizedPost)return {};
    auto& h=p.history.front();auto& first=p.passes.front();auto& last=p.passes.back();
    const bool flags=std::filesystem::path(last.spv).filename().string().find("-f1-h1.spv")!=std::string::npos;
    auto asset=[&](const char* n){return (std::filesystem::path(dir)/n).lexically_normal().string();};
    first.spv=asset("../assets/spv/94e55dcdd597cfb2928bb83fd85d6e5e7306c5d59856996046d933a6324b863e__host-image-front.spv");
    last.spv=asset(flags?"../assets/spv/4dfb8003feee55d3ebccbc81b8755d7e50b93b17ed0f3a91acdc16a2bd8b2dba__host-image-tail-f1-h0.spv":"../assets/spv/2e7c7743a135e26747929143e63ebb1fcbf7168e1141be0a3fe374fc7bc8b477__host-image-tail-f0-h0.spv");
    h.controlsOffset=0;h.destinationOffset=0;h.sourceOffset=0;
    p.buffers[h.destination].bytes=128;p.buffers[h.source].bytes=h.bytes;p.buffers[h.source].production_unused=true;
    // The source/motion/depth/history offsets are no longer read by these modules.
    first.push[24]=last.push[24]=0;first.push[25]=last.push[25]=0;last.push[29]=0;
    first.bindings.erase(std::remove_if(first.bindings.begin(),first.bindings.end(),[](const Binding& x){return x.binding==6;}),first.bindings.end());
    last.bindings.erase(std::remove_if(last.bindings.begin(),last.bindings.end(),[](const Binding& x){return x.binding==7||x.binding==8||x.binding==9;}),last.bindings.end());
    for(auto& pass:p.passes)for(auto& bind:pass.bindings) {
        if(bind.resource==h.source)throw std::runtime_error("direct_images unexpected binding to unused history source buffer");
        if(bind.resource==h.destination){bind.offset=0;bind.bytes=p.buffers[bind.resource].bytes;}
    }
    return asset(flags?"../assets/spv/10b0daf462ba26c4c8ab9abaa83a94b03cf3dcad635d8cec48e1603369cdb45a__host-image-tail-f1-h1.spv":"../assets/spv/53ad0b2c1006e12555245c430732da2f5c9705dd8df5c2235053a6c87ce6aecf__host-image-tail-f0-h1.spv");
}

template <size_t Count>
static void replace_combo_shader(Plan& plan, const size_t (&ordinals)[Count],
                                 const char* old_name, const char* new_name, bool split_z = false) {
    for (const size_t ordinal : ordinals) {
        auto& pass = plan.passes.at(ordinal);
        const auto shader = std::filesystem::path(pass.spv);
        if (shader.filename() != old_name || (split_z && pass.gz != 1))
            throw std::runtime_error("unexpected frozen COMBO4 production route: " + pass.name);
        pass.spv = (shader.parent_path() / new_name).string();
        if (split_z)
            pass.gz = 2;
    }
}

static uint32_t k_c256_window_dim(uint32_t level4_dim, uint32_t shift_word) {
    const int32_t shift = static_cast<int32_t>(shift_word);
    return static_cast<uint32_t>((static_cast<int32_t>(level4_dim) - 4 * shift + 7) / 8);
}

static void route_combo4(Plan& plan, const NRGeometry& geometry, bool direct_images) {
    (void)geometry;
    (void)direct_images;
    const auto* diagnostic = std::getenv("NR_DIAGNOSTIC_DEBUG");
    if (diagnostic && std::string(diagnostic) == "1")
        return;

    constexpr size_t p0_1[]{41, 45, 49, 53, 57, 61, 65, 69, 115, 119, 123, 127, 131, 135, 139, 143};
    replace_combo_shader(plan, p0_1,
        "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv",
        "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv");

    constexpr size_t p0_4[]{43, 47, 51, 55, 59, 63, 67, 71, 117, 121, 125, 129, 133, 137, 141, 145};
    replace_combo_shader(plan, p0_4,
        "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv",
        "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv");

    constexpr size_t p0_5[]{19, 22, 25, 28, 31, 34, 37, 151, 154, 157, 160, 163, 166, 169, 172};
    replace_combo_shader(plan, p0_5,
        "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv",
        "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", true);

    constexpr size_t p11[]{18, 21, 24, 27, 30, 33, 36, 39, 150, 153, 156, 159, 162, 165, 168, 171};
    replace_combo_shader(plan, p11,
        "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv",
        "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv");
}


static void route_expand(Plan& plan, const NRGeometry& geometry, bool direct_images) {
    (void)direct_images;
    const auto* diagnostic = std::getenv("NR_DIAGNOSTIC_DEBUG");
    if (diagnostic && std::string(diagnostic) == "1")
        return;

    const uint32_t live = static_cast<uint32_t>(geometry.levels[6].pixels());
    const uint32_t expected_old_gx = (live + 31u) / 32u;
    const uint32_t new_gx = (live + 63u) / 64u;
    constexpr size_t ordinals[]{74, 79, 84, 89, 94, 99, 104, 109};
    for (const size_t ordinal : ordinals) {
        auto& pass = plan.passes.at(ordinal);
        const auto shader = std::filesystem::path(pass.spv);
        if (shader.filename() != "85584519e2c55e0249536834ce3107d058387c93cbbf218d9c01c4a25dce2ca3__vit-complete-expand.spv" ||
            pass.gx != expected_old_gx || pass.gy != 32 || pass.gz != 1 || pass.subgroup != 32 || pass.push.at(0) != live)
            throw std::runtime_error("unexpected frozen Expand route: " + pass.name);
        if (live % 32u == 0u) {
            pass.spv = (shader.parent_path() / "6261ca3cede6669088181ae9d3ae304e46e113091afbf92b94f4306c00d879a6__wave4-k2-vit-expand.spv").string();
            pass.gx = new_gx;
            pass.gy = 32;
        } else if (live % 16u == 0u) {
            pass.spv = (shader.parent_path() / "90178722b89bdaf3ee516eee48e7e98c3f9a64f7c8fafcc628dddbc5c3d621b7__wave4-k2-vit-expand-tail.spv").string();
            pass.gx = new_gx;
            pass.gy = 32;
        }
    }
}

static void route_k4(Plan& plan, const NRGeometry& geometry, bool direct_images, std::string& image_tail16_spv) {
    (void)geometry;
    const auto* diagnostic = std::getenv("NR_DIAGNOSTIC_DEBUG");
    if (diagnostic && std::string(diagnostic) == "1")
        return;

    // 1. ViT Contract local256 + K64 prefetch [75, 80, 85, 90, 95, 100, 105, 110]
    constexpr size_t contract[]{75, 80, 85, 90, 95, 100, 105, 110};
    replace_combo_shader(plan, contract, "fac83b05e652a5281bee1e1812277d3dd741bd88af8d05eeecb0728ea9385bdd__vit-complete-contract.spv", "bfa12e05a408c3f1f65a651e0ca46d009738d309ad9685fc29fd644d6875e44a__vit-contract-local256-k64-prefetch.spv");

    // 2. f02 all-48 LCOL [1, 2, 3, 189, 190, 191] (Front ord 0 stays on d64x64t + sampler2D history)
    constexpr size_t f02_ordinals[]{1, 2, 3, 189, 190, 191};
    for (const size_t ordinal : f02_ordinals) {
        auto& pass = plan.passes.at(ordinal);
        const auto shader = std::filesystem::path(pass.spv);
        if (shader.filename() != "4e2fe9c74d75a27b98ee2571be2b9696e646feb88359ee9ed5c0afc7708c10cb__f02-4c034a532ce6.spv" ||
            pass.subgroup != 32 || pass.push.size() < 16 ||
            pass.push.at(4) != 9344 || pass.push.at(5) != 5248 ||
            pass.push.at(6) != 13440 || pass.push.at(7) != 0 ||
            pass.bindings.empty() || pass.bindings.at(0).binding != 0 ||
            pass.bindings.at(0).offset != 0 || pass.bindings.at(0).bytes != 33296)
            throw std::runtime_error("unexpected frozen f02 route: " + pass.name);
        auto& wbuf = plan.buffers.at(pass.bindings.at(0).resource);
        const auto wpath = std::filesystem::path(wbuf.path);
        const char* expected_w = nullptr;
        const char* packed_w = nullptr;
        switch (ordinal) {
        case 1: expected_w = "6d9e9c3ab473381568b14b7f7754b83c8de39135363d5dc784fe7347e88ccec1__swin_1_weights.fp16.bin"; packed_w = "5b6dd0015783d55216b69c609f11404004fa3273b9e5ce1d7e76e437ad68b6d7__swin_1_weights_k3_all48_lcol.fp16.bin"; break;
        case 2: expected_w = "f65c6517f2ac3a819dde69b6f17f02d6a10d941952fe359c37bf5101196af16c__swin_2_weights.fp16.bin"; packed_w = "fe78e536a32154b752392afd0ccbcc94d124b758a8aa58169524aa3919e69f70__swin_2_weights_k3_all48_lcol.fp16.bin"; break;
        case 3: expected_w = "6d4031fb05465c01d75b76648646bd19c94597c06616d208170bf9a752474289__swin_3_weights.fp16.bin"; packed_w = "56825e7df550109e06485a4c7e05ad2d521862705604e54eaa1189588e7a2389__swin_3_weights_k3_all48_lcol.fp16.bin"; break;
        case 189: expected_w = "ca05454198fe26a5dc12845ee6b476d942a31d5a805999c2a00239b5a1c9b63b__swin_67_weights.fp16.bin"; packed_w = "ae25be99b8d50cfbee6265d38ba917253ba93713412ad37663789aee7a6e36ae__swin_67_weights_k3_all48_lcol.fp16.bin"; break;
        case 190: expected_w = "2e21fee98f459f7097f9d1e38fb78012bb2310e571c0c721b55821b049c1323a__swin_68_weights.fp16.bin"; packed_w = "b2022b151747f289a08f6e457a08d9b1417819584975a191e252cf8beecc11a1__swin_68_weights_k3_all48_lcol.fp16.bin"; break;
        case 191: expected_w = "7a67e7fe6b65857d86f8cf3fb39d9d1f65fe9b85c02f17255fa7c2561cd17a70__swin_69_weights.fp16.bin"; packed_w = "f1e67c9388dae08040daa796ba11312786d6e133c40b5d2327fe8bc0fc58cf45__swin_69_weights_k3_all48_lcol.fp16.bin"; break;
        default: throw std::runtime_error("unexpected f02 ordinal");
        }
        if (wpath.filename() != expected_w)
            throw std::runtime_error("unexpected f02 weight asset: " + wbuf.path);
        pass.spv = (shader.parent_path() / "d0d040bf18f9450acde7c33d89736d678ec32832ebf5420264fcc8934cb5f0db__k3-f02-all48-lcol.spv").string();
        wbuf.path = (wpath.parent_path() / packed_w).string();
    }

    // 3. Tail 32->4 MMA + History sampler2D + rgba32f imageStore (ord 192 + 36,480B cold pack)
    if (direct_images) {
        auto& tail_pass = plan.passes.at(192);
        const auto tail_shader = std::filesystem::path(tail_pass.spv);
        const auto tail16 = std::filesystem::path(image_tail16_spv);
        if (tail_shader.filename() != "4dfb8003feee55d3ebccbc81b8755d7e50b93b17ed0f3a91acdc16a2bd8b2dba__host-image-tail-f1-h0.spv" || tail16.filename() != "10b0daf462ba26c4c8ab9abaa83a94b03cf3dcad635d8cec48e1603369cdb45a__host-image-tail-f1-h1.spv" ||
            tail_pass.bindings.empty() || tail_pass.bindings.at(0).binding != 0 ||
            tail_pass.bindings.at(0).offset != 0 || tail_pass.bindings.at(0).bytes != 35456)
            throw std::runtime_error("unexpected tail mma+history route: " + tail_pass.name);
        const size_t wres = tail_pass.bindings.at(0).resource;
        auto& wbuf = plan.buffers.at(wres);
        const auto wpath = std::filesystem::path(wbuf.path);
        if (wpath.filename() != "a5e8a86a379fb68c6702bdb410a1c208597af3d99e21f43f79571046c770e908__ioport_70_ioport_pack.fp16.bin" || wbuf.bytes != 35456)
            throw std::runtime_error("unexpected tail cold weight asset: " + wbuf.path);
        tail_pass.spv = (tail_shader.parent_path() / "24f12cb37ecc65ee832daf5c4e86334f9490229d55fa980e9ff0b68c6414cc62__k4-host-image-tail-f1-h0.spv").string();
        image_tail16_spv = (tail16.parent_path() / "9d188d72edcce7730d5640d0294c5cfc4d8a08448d4a4a6789ee15aa1e8d9e86__k4-host-image-tail-f1-h1.spv").string();
        wbuf.path = (wpath.parent_path() / "30d41093e99ed24e214cb39bea50bacdba2c49decfc26ad3a154c00f4d70c8f8__ioport_70_ioport_pack_tail_mma.fp16.bin").string();
        wbuf.bytes = 36480;
        for (auto& p : plan.passes) {
            for (auto& b : p.bindings) {
                if (b.resource == wres)
                    b.bytes = 36480;
            }
        }
    }
}

static void route_k5(Plan& plan, const NRGeometry& geometry, bool direct_images) {
    const auto* diagnostic = std::getenv("NR_DIAGNOSTIC_DEBUG");
    if (diagnostic && std::string(diagnostic) == "1")
        return;

    // 1. Wave 3 Track 3A Front (ord 0: SG32 sampler2D history, single-reflection guarded)
    if (direct_images &&
        geometry.padded.w <= 2u * geometry.network.w - 1u &&
        geometry.padded.h <= 2u * geometry.network.h - 1u) {
        auto& fpass = plan.passes.at(0);
        const auto fshader = std::filesystem::path(fpass.spv);
        if (fshader.filename() != "94e55dcdd597cfb2928bb83fd85d6e5e7306c5d59856996046d933a6324b863e__host-image-front.spv")
            throw std::runtime_error("unexpected K4 front base SPV: " + fpass.spv);
        fpass.spv = (fshader.parent_path() / "badc0a0cfdeda47b5d8920466f6a74a32822862f6bf467d7adaf34e8b29c8244__k4-wave3-front-3a.spv").string();
    }

    // 2. Wave 3 Track 2 C64 subbar528 [5, 6, 7, 184, 185, 186, 187]
    {
        constexpr size_t c64_ordinals[]{5, 6, 7, 184, 185, 186, 187};
        for (const size_t ordinal : c64_ordinals) {
            auto& pass = plan.passes.at(ordinal);
            const auto shader = std::filesystem::path(pass.spv);
            if (shader.filename() != "eaae07202d0e4ca946a31b235c3f733a5b9c63ef6d9277ae66b046535c2ab20c__c64-complete-window.spv" ||
                pass.subgroup != 32 || pass.shared != 16384)
                throw std::runtime_error("unexpected K4 C64 route: " + pass.name);
            pass.spv = (shader.parent_path() / "a71fb9a60c26eaddd1668bfff58ed06aba77ac6dff12876552afd2487b43547a__wave3-c64-subbar528.spv").string();
        }
    }

    // 3. Wave 3 Track 1A f05 across all 16 c256 Swin f05 passes (39, 150 stay on 1A)
    {
        constexpr size_t f05_ordinals[]{18, 21, 24, 27, 30, 33, 36, 39, 150, 153, 156, 159, 162, 165, 168, 171};
        replace_combo_shader(plan, f05_ordinals,
            "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv",
            "2bef181cc864dc60d3147a0af895247e8281b30f38be822cccb8a4f90ae912a1__wave3-1a-production-f05-236aad961967.spv");
    }

    // 4. Wave 3 Track 1B exact 42-dispatch gY closure + boundary guard (38, 39, 150, 151 untouched)
    {
        struct BlockTriple {
            uint32_t block;
            size_t ord_f04, ord_f05, ord_f06;
        };
        static constexpr BlockTriple triples[]{
            {15u, 17u, 18u, 19u},
            {16u, 20u, 21u, 22u},
            {17u, 23u, 24u, 25u},
            {18u, 26u, 27u, 28u},
            {19u, 29u, 30u, 31u},
            {20u, 32u, 33u, 34u},
            {21u, 35u, 36u, 37u},
            {49u, 152u, 153u, 154u},
            {50u, 155u, 156u, 157u},
            {51u, 158u, 159u, 160u},
            {52u, 161u, 162u, 163u},
            {53u, 164u, 165u, 166u},
            {54u, 167u, 168u, 169u},
            {55u, 170u, 171u, 172u}
        };

        auto find_binding6 = [](const Pass& p) -> const Binding& {
            for (const auto& b : p.bindings) {
                if (b.binding == 6)
                    return b;
            }
            throw std::runtime_error("missing binding 6 (gY) on " + p.name);
        };

        std::vector<bool> allowed_pass(plan.passes.size(), false);
        std::vector<bool> tiled_y_res(plan.buffers.size(), false);
        size_t tiled_y_count = 0;

        for (const auto& t : triples) {
            auto& p4 = plan.passes.at(t.ord_f04);
            auto& p5 = plan.passes.at(t.ord_f05);
            auto& p6 = plan.passes.at(t.ord_f06);
            const auto s4 = std::filesystem::path(p4.spv);
            const auto s5 = std::filesystem::path(p5.spv);
            const auto s6 = std::filesystem::path(p6.spv);
            const std::string prefix = "block" + std::to_string(t.block) + "_swin_body_";
            if (p4.name != prefix + "1" || p5.name != prefix + "3" || p6.name != prefix + "4")
                throw std::runtime_error("unexpected 1B block triple names: " + p4.name + ", " + p5.name + ", " + p6.name);
            if (s4.filename() != "2ff362800c1c984439551259b54185b942b8a4f8133c6d5c5e073fbffbbb83e1__production-f04-dc5f1634de7e.spv" ||
                s5.filename() != "2bef181cc864dc60d3147a0af895247e8281b30f38be822cccb8a4f90ae912a1__wave3-1a-production-f05-236aad961967.spv" ||
                s6.filename() != "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv")
                throw std::runtime_error("unexpected 1B parent SPVs on block " + std::to_string(t.block));
            if (p4.push.size() < 23 || p5.push.size() < 23 || p6.push.size() < 23 ||
                p4.push.at(22) != 0 || p5.push.at(22) != 0 || p6.push.at(22) != 0)
                throw std::runtime_error("unexpected nonzero Y_half_base on block " + std::to_string(t.block));
            const uint32_t expected_gx = k_c256_window_dim(geometry.levels[4].w, p4.push.at(2));
            const uint32_t expected_gy = k_c256_window_dim(geometry.levels[4].h, p4.push.at(3));
            if (p4.subgroup != 32 || p5.subgroup != 32 || p6.subgroup != 32 ||
                p4.gx != expected_gx || p4.gy != expected_gy || p4.gz != 4 ||
                p5.gx != expected_gx || p5.gy != expected_gy || p5.gz != 4 ||
                p6.gx != expected_gx || p6.gy != expected_gy || p6.gz != 2)
                throw std::runtime_error("unexpected 1B dispatch grid on block " + std::to_string(t.block));

            const uint64_t required_bytes = uint64_t(expected_gx) * uint64_t(expected_gy) * 64ull * 256ull * 2ull;
            const auto& b4 = find_binding6(p4);
            const auto& b5 = find_binding6(p5);
            const auto& b6 = find_binding6(p6);
            if (b4.resource != b5.resource || b4.resource != b6.resource ||
                b4.offset != 0 || b5.offset != 0 || b6.offset != 0 ||
                b4.bytes != required_bytes || b5.bytes != required_bytes || b6.bytes != required_bytes)
                throw std::runtime_error("1B gY resource/range mismatch on block " + std::to_string(t.block));
            if (tiled_y_res.at(b4.resource))
                throw std::runtime_error("1B gY exact buffer fit / uniqueness check failed on block " + std::to_string(t.block));

            tiled_y_res[b4.resource] = true;
            ++tiled_y_count;
            allowed_pass[t.ord_f04] = true;
            allowed_pass[t.ord_f05] = true;
            allowed_pass[t.ord_f06] = true;
        }
        if (tiled_y_count != 14)
            throw std::runtime_error("expected 14 closed 1B gY buffers");

        for (size_t i = 0; i < plan.passes.size(); ++i) {
            for (const auto& b : plan.passes[i].bindings) {
                if (tiled_y_res.at(b.resource) && (!allowed_pass[i] || b.binding != 6))
                    throw std::runtime_error("1B gY closure violation at pass " + plan.passes[i].name);
            }
        }
        for (const auto& o : plan.outputs) {
            if (tiled_y_res.at(o.resource))
                throw std::runtime_error("1B gY buffer unexpectedly listed in outputs");
        }
        for (const auto& h : plan.history) {
            if (tiled_y_res.at(h.source) || tiled_y_res.at(h.destination))
                throw std::runtime_error("1B gY buffer unexpectedly listed in history");
        }

        auto check_untiled = [&](size_t ord, const char* expected_name, const char* expected_spv, uint32_t expected_gz) {
            const auto& p = plan.passes.at(ord);
            const auto& b6 = find_binding6(p);
            if (p.name != expected_name || std::filesystem::path(p.spv).filename() != expected_spv ||
                p.gz != expected_gz || tiled_y_res.at(b6.resource))
                throw std::runtime_error("1B boundary guard violation on " + p.name);
        };
        check_untiled(38, "block22_swin_body_1", "2ff362800c1c984439551259b54185b942b8a4f8133c6d5c5e073fbffbbb83e1__production-f04-dc5f1634de7e.spv", 4);
        check_untiled(39, "block22_swin_body_3", "2bef181cc864dc60d3147a0af895247e8281b30f38be822cccb8a4f90ae912a1__wave3-1a-production-f05-236aad961967.spv", 4);
        check_untiled(150, "block48_swin_body_3", "2bef181cc864dc60d3147a0af895247e8281b30f38be822cccb8a4f90ae912a1__wave3-1a-production-f05-236aad961967.spv", 4);
        check_untiled(151, "block48_swin_body_4", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 2);

        for (const auto& t : triples) {
            auto& p4 = plan.passes.at(t.ord_f04);
            auto& p5 = plan.passes.at(t.ord_f05);
            auto& p6 = plan.passes.at(t.ord_f06);
            p4.spv = (std::filesystem::path(p4.spv).parent_path() / "7a6f38a107ec74c43d6c06c5d4648e3c28641a3bcb0c1f738363696e20c44322__wave3-1b-production-f04-dc5f1634de7e.spv").string();
            p5.spv = (std::filesystem::path(p5.spv).parent_path() / "812249f89f8eb2f7446a071db70b5684e2524022643e4c67e8ef2da96ed6321e__wave3-1b-production-f05-236aad961967.spv").string();
            p6.spv = (std::filesystem::path(p6.spv).parent_path() / "08cd39c3db28d4e2f1d1883b75e3056c649c9e1e1f26df1989eced9220b37fe0__wave3-1b-production-f06-8f592cf9576f.spv").string();
        }
    }

    // 5. Wave 3 Track 5 Split L0 Unbind (16 passes, gy: 2 -> 8)
    {
        const uint32_t expected_split_gx = static_cast<uint32_t>((geometry.levels[5].pixels() + 15ull) / 16ull);
        constexpr size_t splitl0_ordinals[]{41, 45, 49, 53, 57, 61, 65, 69, 115, 119, 123, 127, 131, 135, 139, 143};
        for (const size_t ordinal : splitl0_ordinals) {
            auto& pass = plan.passes.at(ordinal);
            const auto shader = std::filesystem::path(pass.spv);
            if (shader.filename() != "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv" ||
                pass.gx != expected_split_gx || pass.gy != 2 || pass.gz != 1 || pass.subgroup != 32)
                throw std::runtime_error("unexpected K4 split-l0 route: " + pass.name);
            pass.spv = (shader.parent_path() / "6734339a40967a70d89b05e7cc2bea1f77f7045e14942ba7cccf7519a8873db0__wave3-production-f09-p2-m16-splitl0-unbind.spv").string();
            pass.gy = 8;
        }
    }

    // 6. Wave 3 Track 4B Split L2 procnorm-v2 (16 passes)
    {
        constexpr size_t splitl2_ordinals[]{43, 47, 51, 55, 59, 63, 67, 71, 117, 121, 125, 129, 133, 137, 141, 145};
        replace_combo_shader(plan, splitl2_ordinals,
            "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv",
            "2aeeffc01bb68611cbf3891ba0f47d0479bc9f15a84230716a76b6ab0e59e234__wave3-splitl2-4b-procnorm-v2.spv");
    }
}

static void route_k6(Plan& plan, const NRGeometry& geometry, bool direct_images) {
    (void)direct_images;
    const auto* diagnostic = std::getenv("NR_DIAGNOSTIC_DEBUG");
    if (diagnostic && std::string(diagnostic) == "1")
        return;

    // 1. Wave 5 Track W5-1 C64 score Q^T hoist [5, 6, 7, 184, 185, 186, 187]
    {
        constexpr size_t c64_ordinals[]{5, 6, 7, 184, 185, 186, 187};
        for (const size_t ordinal : c64_ordinals) {
            auto& pass = plan.passes.at(ordinal);
            const auto shader = std::filesystem::path(pass.spv);
            if (shader.filename() != "a71fb9a60c26eaddd1668bfff58ed06aba77ac6dff12876552afd2487b43547a__wave3-c64-subbar528.spv" ||
                pass.subgroup != 32 || pass.shared != 16384)
                throw std::runtime_error("unexpected K5 C64 route before K6: " + pass.name);
            pass.spv = (shader.parent_path() / "3555c8ff67905eae1e464b2d1062e85e610df98b4b393fe1013c159709a7ff7f__wave5-c64-qhoist.spv").string();
        }
    }

    // 2. Wave 5 Track W5-2 Arm 2B C256 f05 K + V^T wide SLM load (14 internal; 39, 150 kept on 1A)
    {
        constexpr size_t f05_internal[]{18u, 21u, 24u, 27u, 30u, 33u, 36u, 153u, 156u, 159u, 162u, 165u, 168u, 171u};
        for (const size_t ordinal : f05_internal) {
            auto& pass = plan.passes.at(ordinal);
            const auto shader = std::filesystem::path(pass.spv);
            if (shader.filename() != "812249f89f8eb2f7446a071db70b5684e2524022643e4c67e8ef2da96ed6321e__wave3-1b-production-f05-236aad961967.spv" ||
                pass.subgroup != 32 || pass.gz != 4)
                throw std::runtime_error("unexpected K5 f05 route before K6 2B: " + pass.name);
            pass.spv = (shader.parent_path() / "516df4e5e19a78cd909bcd539957e7878baabb5a0df0ac117ea808d8c3f8c926__wave5-2b-production-f05-236aad961967.spv").string();
        }
        for (const size_t boundary : {39u, 150u}) {
            const auto& bpass = plan.passes.at(boundary);
            if (std::filesystem::path(bpass.spv).filename() != "2bef181cc864dc60d3147a0af895247e8281b30f38be822cccb8a4f90ae912a1__wave3-1a-production-f05-236aad961967.spv" || bpass.gz != 4)
                throw std::runtime_error("unexpected K5 f05 boundary route before K6 2B: " + bpass.name);
        }
    }

    // 3. Wave 5 Track W5-3 C256 f04 cooperative mLocal[4096] preload (14 internal; ord 38 kept untiled)
    {
        constexpr size_t f04_internal[]{17, 20, 23, 26, 29, 32, 35, 152, 155, 158, 161, 164, 167, 170};
        const auto& boundary38 = plan.passes.at(38);
        if (boundary38.name != "block22_swin_body_1" ||
            std::filesystem::path(boundary38.spv).filename() != "2ff362800c1c984439551259b54185b942b8a4f8133c6d5c5e073fbffbbb83e1__production-f04-dc5f1634de7e.spv") {
            throw std::runtime_error("unexpected ord 38 boundary before K6 f04 mlocal");
        }
        for (const size_t ordinal : f04_internal) {
            auto& pass = plan.passes.at(ordinal);
            const auto shader = std::filesystem::path(pass.spv);
            if (pass.push.size() < 16)
                throw std::runtime_error("unexpected K5 f04 push size before K6 mlocal: " + pass.name);
            const uint32_t expected_gx = k_c256_window_dim(geometry.levels[4].w, pass.push.at(2));
            const uint32_t expected_gy = k_c256_window_dim(geometry.levels[4].h, pass.push.at(3));
            if (shader.filename() != "7a6f38a107ec74c43d6c06c5d4648e3c28641a3bcb0c1f738363696e20c44322__wave3-1b-production-f04-dc5f1634de7e.spv" ||
                pass.gx != expected_gx || pass.gy != expected_gy || pass.gz != 4 || pass.subgroup != 32) {
                throw std::runtime_error("unexpected K5 f04 route before K6 mlocal: " + pass.name);
            }
            pass.spv = (shader.parent_path() / "1a0e6dcf21454e52d944bee1b6c85f22ba89023e6a4029129014bdf99f97bdb7__wave5-production-f04-mlocal-dc5f1634de7e.spv").string();
        }
    }
}

static void route_production_plan(NRVK_Backend* backend, Plan plan, const char* manifest_dir) {
    reshape_plan(plan, backend->geometry);
    share_production_inputs(plan, backend->geometry);
    route_production_history(plan, backend->geometry, manifest_dir);
    route_window_union(plan, manifest_dir);
    backend->manifest_dir = manifest_dir;
    backend->plan = std::move(plan);
    backend->image_tail16_spv = route_production_images(backend->plan, backend->geometry, backend->manifest_dir);
    backend->direct_images = !backend->image_tail16_spv.empty();
    route_combo4(backend->plan, backend->geometry, backend->direct_images);
    route_expand(backend->plan, backend->geometry, backend->direct_images);
    route_k4(backend->plan, backend->geometry, backend->direct_images, backend->image_tail16_spv);
    route_k5(backend->plan, backend->geometry, backend->direct_images);
    route_k6(backend->plan, backend->geometry, backend->direct_images);
}

static void bind_production_history(NRVK_Backend* b) {
    if(b->direct_images){
        const unsigned old_idx=b->history_bank?1u:0u,next_idx=b->history_bank?0u:1u;
        VkDescriptorImageInfo info[2]={{b->history_sampler,b->history_views[old_idx],VK_IMAGE_LAYOUT_GENERAL},{VK_NULL_HANDLE,b->history_views[next_idx],VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet writes[3]{};
        for(unsigned i=0;i<3;++i){auto& w=writes[i];w.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;w.dstSet=i?b->plan.passes.back().set:b->plan.passes.front().set;w.dstBinding=i?i+7:6;w.descriptorCount=1;w.descriptorType=i==2?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;w.pImageInfo=&info[i==2?1:0];}
        b->vkUpdateDescriptorSets(b->device,3,writes,0,nullptr);
        return;
    }
    const auto& h=b->plan.history.front();
    const size_t old=b->history_bank?h.source:h.destination,next=b->history_bank?h.destination:h.source;
    VkDescriptorBufferInfo info[2]={{b->plan.buffers[old].handle,0,b->plan.buffers[old].bytes},{b->plan.buffers[next].handle,0,b->plan.buffers[next].bytes}};
    VkWriteDescriptorSet writes[3]{};
    for(unsigned i=0;i<3;++i){auto& w=writes[i];w.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;w.dstSet=i?b->plan.passes.back().set:b->plan.passes.front().set;w.dstBinding=i?i+7:6;w.descriptorCount=1;w.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;w.pBufferInfo=&info[i==2?1:0];}
    b->vkUpdateDescriptorSets(b->device,3,writes,0,nullptr);
}
// These buffers and descriptor ranges are immutable for this geometry instance.
// Only image views and the successful-submit history bank vary per frame.
static void init_io_buffer_descriptors(NRVK_Backend* b) {
    if(b->direct_images)return;
    const bool low=b->geometry.render!=b->geometry.network;
    VkDescriptorBufferInfo info[]={
        {b->plan.buffers[b->pre].handle,0,b->plan.buffers[b->pre].bytes},
        {b->plan.buffers[b->pre].handle,0,b->plan.buffers[b->post].bytes},
        {b->plan.buffers[b->output].handle,0,b->plan.buffers[b->output].bytes},
        {b->resample.handle,0,b->resample.bytes},
        {b->filter_tables.handle,0,b->filter_tables.bytes}};
    VkWriteDescriptorSet writes[8]{};
    const unsigned count=low?8:3;
    const unsigned low_bindings[]={3,4,5,6,0,3,4,5};
    const unsigned low_buffers[]={0,1,3,4,2,0,3,4};
    for(unsigned i=0;i<count;++i){auto& w=writes[i];
        w.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;w.descriptorCount=1;w.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.dstSet=low?(i<4?b->low_gather_set:b->low_scatter_set):(i<2?b->gather_set:b->scatter_set);
        w.dstBinding=low?low_bindings[i]:(i<2?i+3:0);
        w.pBufferInfo=&info[low?low_buffers[i]:i];
    }
    b->vkUpdateDescriptorSets(b->device,count,writes,0,nullptr);
}
// Build from the final private production plan, preserving buffer order and
// the frozen firstPass/resident/clearFirst predicate. Handles remain owned by
// the original plan and pool; this table only stores indices.
static void init_clear_passes(NRVK_Backend* b) {
    b->clear_buffers.assign(b->plan.passes.size(),{});
    for(size_t i=0;i<b->plan.passes.size();++i)
        for(size_t j=0;j<b->plan.buffers.size();++j){const auto& x=b->plan.buffers[j];
            if(!x.resident&&x.firstPass==i&&x.clearFirst)b->clear_buffers[i].push_back(j);
        }
}
extern "C" int nrvk_backend_probe(const char* dir) {
    if(!dir){last_error="manifest_dir missing";return -1;}
    try {auto p=checked_plan(dir);last_error.clear();return 0;}
    catch(const std::exception& e){last_error=e.what();return -2;}
}
static void barrier(NRVK_Backend* b,VkCommandBuffer cb,VkPipelineStageFlags src,VkPipelineStageFlags dst,VkAccessFlags a,VkAccessFlags z) {
    VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER};m.srcAccessMask=a;m.dstAccessMask=z;
    b->vkCmdPipelineBarrier(cb,src,dst,0,1,&m,0,nullptr,0,nullptr);
}
static void make_buffer(NRVK_Backend* b,Buffer& buf,VkBufferUsageFlags usage,VkMemoryPropertyFlags flags) {
    VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};ci.size=buf.bytes;ci.usage=usage;
    CHECK(b->vkCreateBuffer(b->device,&ci,nullptr,&buf.handle));
    std::fprintf(stderr,"[shared-resource] buffer=%s bytes=%llu handle=%p\n",buf.name.c_str(),(unsigned long long)buf.bytes,(void*)buf.handle);
    VkMemoryDedicatedRequirements dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 req{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};req.pNext=&dedicated;
    VkBufferMemoryRequirementsInfo2 query{VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2};query.buffer=buf.handle;
    b->vkGetBufferMemoryRequirements2(b->device,&query,&req);
    const auto& need=req.memoryRequirements;uint32_t type=0;
    while(type<b->memory.memoryTypeCount && !((need.memoryTypeBits&(1u<<type)) &&
        (b->memory.memoryTypes[type].propertyFlags&flags)==flags))++type;
    if(type==b->memory.memoryTypeCount)throw std::runtime_error("required memory type: "+buf.name);
    buf.memoryType=type;buf.allocated=need.size;buf.alignment=need.alignment;buf.typeBits=need.memoryTypeBits;
    buf.dedicatedRequired=dedicated.requiresDedicatedAllocation;buf.dedicatedPreferred=dedicated.prefersDedicatedAllocation;
    if((flags&VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)||buf.dedicatedRequired) {
        VkMemoryDedicatedAllocateInfo di{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};di.buffer=buf.handle;
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.allocationSize=need.size;ai.memoryTypeIndex=type;ai.pNext=buf.dedicatedRequired?&di:nullptr;
        CHECK(b->vkAllocateMemory(b->device,&ai,nullptr,&buf.memory));std::fprintf(stderr,"[shared-resource] dedicated=%s allocated=%llu memory=%p\n",buf.name.c_str(),(unsigned long long)ai.allocationSize,(void*)buf.memory);CHECK(b->vkBindBufferMemory(b->device,buf.handle,buf.memory,0));
    }
}
static void pool_buffers(NRVK_Backend* b) {
    struct Slot {VkDeviceSize offset,size;uint32_t last;};
    std::map<std::pair<uint32_t,bool>,std::vector<size_t>> groups;
    for(size_t i=0;i<b->plan.buffers.size();++i){auto& x=b->plan.buffers[i];if(!x.production_unused&&!x.memory)groups[{x.memoryType,x.resident}].push_back(i);}
    for(auto& group:groups) {
        auto ids=group.second;std::sort(ids.begin(),ids.end(),[&](size_t a,size_t c){return b->plan.buffers[a].firstPass<b->plan.buffers[c].firstPass;});
        VkDeviceSize size=0;std::vector<Slot> slots;
        for(auto id:ids) {
            auto& x=b->plan.buffers[id];Slot* selected=nullptr;
            // Small's tested B580 pool-layout workaround: preserve the Vulkan requirement
            // and page-align medium-small buffers. No per-frame work is added.
            VkDeviceSize slotAlign=x.alignment;
            if(x.allocated>4096 && x.allocated<=65536 && slotAlign<4096)slotAlign=4096;
            if(!x.resident)for(auto& s:slots)if(s.last<x.firstPass && s.size>=x.allocated && s.offset%slotAlign==0)
                if(!selected||s.size<selected->size)selected=&s;
            if(selected){x.memoryOffset=selected->offset;selected->last=x.lastPass;}
            else{x.memoryOffset=(size+slotAlign-1)/slotAlign*slotAlign;slots.push_back({x.memoryOffset,x.allocated,x.lastPass});size=x.memoryOffset+x.allocated;}
            x.ownsMemory=false;
        }
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.allocationSize=size;ai.memoryTypeIndex=group.first.first;
        VkDeviceMemory mem;CHECK(b->vkAllocateMemory(b->device,&ai,nullptr,&mem));b->pool_memory.push_back(mem);std::fprintf(stderr,"[shared-resource] pool type=%u resident=%u allocated=%llu memory=%p\n",group.first.first,unsigned(group.first.second),(unsigned long long)size,(void*)mem);
        for(auto id:ids){auto& x=b->plan.buffers[id];x.memory=mem;CHECK(b->vkBindBufferMemory(b->device,x.handle,mem,x.memoryOffset));}
    }
}
static Pipeline pipeline(NRVK_Backend* b,const std::string& spv,const std::vector<VkDescriptorSetLayoutBinding>& bindings,uint32_t push_bytes,uint32_t subgroup,bool spatial_tail=false,bool scalar_post=false) {
    Pipeline p{};
    try {
    VkDescriptorSetLayoutCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};di.bindingCount=uint32_t(bindings.size());di.pBindings=bindings.data();
    CHECK(b->vkCreateDescriptorSetLayout(b->device,&di,nullptr,&p.descriptors));
    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT,0,push_bytes};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};li.setLayoutCount=1;li.pSetLayouts=&p.descriptors;li.pushConstantRangeCount=push_bytes?1:0;li.pPushConstantRanges=&range;
    CHECK(b->vkCreatePipelineLayout(b->device,&li,nullptr,&p.layout));
    auto bytes=read_bytes(spv);std::vector<uint32_t> words(bytes.size()/4);memcpy(words.data(),bytes.data(),bytes.size());
    // The accepted fused post-body has exactly three references to the source
    // dimensions (x bound, y bound, raster stride). Change only its OpConstant
    // literals after the frozen file has been checked. IDs and NoContraction
    // decorations stay untouched. Native720 uses the unmodified frozen module.
    if(spatial_tail)reshape_tail_spirv(words,b->geometry.network);
    if(scalar_post)reshape_post_local_size(words,b->geometry.network);
    VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};mi.codeSize=bytes.size();mi.pCode=words.data();VkShaderModule module;
    CHECK(b->vkCreateShaderModule(b->device,&mi,nullptr,&module));
    VkPipelineShaderStageRequiredSubgroupSizeCreateInfo sg{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO};sg.requiredSubgroupSize=subgroup;
    VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};ci.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.pNext=&sg;ci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;ci.stage.module=module;ci.stage.pName="main";ci.layout=p.layout;
    VkResult r=b->vkCreateComputePipelines(b->device,VK_NULL_HANDLE,1,&ci,nullptr,&p.handle);b->vkDestroyShaderModule(b->device,module,nullptr);CHECK(r);return p;
    } catch(...) {
        if(p.handle)b->vkDestroyPipeline(b->device,p.handle,nullptr);
        if(p.layout)b->vkDestroyPipelineLayout(b->device,p.layout,nullptr);
        if(p.descriptors)b->vkDestroyDescriptorSetLayout(b->device,p.descriptors,nullptr);
        throw;
    }
}
static VkDescriptorSet allocate_set(NRVK_Backend* b,VkDescriptorSetLayout layout) {
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};ai.descriptorPool=b->descriptors;ai.descriptorSetCount=1;ai.pSetLayouts=&layout;
    VkDescriptorSet set;CHECK(b->vkAllocateDescriptorSets(b->device,&ai,&set));return set;
}
static void init_resources(NRVK_Backend* b) {
    for(auto& x:b->plan.buffers){if(x.production_unused)continue;make_buffer(b,x,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);b->staging.bytes=std::max(b->staging.bytes,x.bytes);}
    pool_buffers(b);
    if(b->geometry.render!=b->geometry.network){
        b->resample.name="resample_separable";b->resample.bytes=uint64_t(b->geometry.render.w)*b->geometry.network.h*24;
        make_buffer(b,b->resample,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        // Scratch is intentionally outside the network alias pool: both resize
        // phases and residual recovery consume it on opposite sides of NR.
        if(!b->resample.memory){VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.allocationSize=b->resample.allocated;ai.memoryTypeIndex=b->resample.memoryType;CHECK(b->vkAllocateMemory(b->device,&ai,nullptr,&b->resample.memory));CHECK(b->vkBindBufferMemory(b->device,b->resample.handle,b->resample.memory,0));}
        auto& g=b->geometry;auto& words=b->filter_words;
        b->filter_axes[0]=nr_filter_axis(words,g.render.h,g.network.h,0);b->filter_axes[1]=nr_filter_axis(words,g.render.w,g.network.w,0);
        b->filter_axes[2]=nr_filter_axis(words,g.render.h,g.network.h,1);b->filter_axes[3]=nr_filter_axis(words,g.render.w,g.network.w,1);
        b->filter_axes[4]=nr_filter_axis(words,g.network.w,g.render.w,2);b->filter_axes[5]=nr_filter_axis(words,g.network.h,g.render.h,2);
        auto& t=b->filter_tables;t.name="resample_filter_tables";t.bytes=words.size()*4;
        make_buffer(b,t,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if(!t.memory){VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.allocationSize=t.allocated;ai.memoryTypeIndex=t.memoryType;CHECK(b->vkAllocateMemory(b->device,&ai,nullptr,&t.memory));CHECK(b->vkBindBufferMemory(b->device,t.handle,t.memory,0));}
        b->staging.bytes=std::max(b->staging.bytes,t.bytes);
    }
    b->staging.name="startup_staging";make_buffer(b,b->staging,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    CHECK(b->vkMapMemory(b->device,b->staging.memory,0,VK_WHOLE_SIZE,0,&b->mapped));
    VkCommandPoolCreateInfo cp{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};cp.queueFamilyIndex=b->family;cp.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    CHECK(b->vkCreateCommandPool(b->device,&cp,nullptr,&b->startup_pool));
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};ca.commandPool=b->startup_pool;ca.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;ca.commandBufferCount=1;
    CHECK(b->vkAllocateCommandBuffers(b->device,&ca,&b->startup_cb));VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};CHECK(b->vkCreateFence(b->device,&fc,nullptr,&b->startup_fence));
    std::vector<Buffer*> startup;for(auto& x:b->plan.buffers)startup.push_back(&x);if(b->filter_tables.handle)startup.push_back(&b->filter_tables);
    for(auto* ptr:startup) {auto& x=*ptr;
        if(x.production_unused||(!x.resident&&!x.dedicatedRequired))continue;
        if(ptr==&b->filter_tables)memcpy(b->mapped,b->filter_words.data(),size_t(x.bytes));
        else if(x.path=="-")memset(b->mapped,0,size_t(x.bytes));
        else{auto data=read_bytes(x.path);if(data.size()!=x.bytes)throw std::runtime_error("cold size: "+x.name);memcpy(b->mapped,data.data(),data.size());}
        CHECK(b->vkResetCommandBuffer(b->startup_cb,0));VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        CHECK(b->vkBeginCommandBuffer(b->startup_cb,&bi));VkBufferCopy copy{0,0,x.bytes};b->vkCmdCopyBuffer(b->startup_cb,b->staging.handle,x.handle,1,&copy);
        barrier(b,b->startup_cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        CHECK(b->vkEndCommandBuffer(b->startup_cb));CHECK(b->vkResetFences(b->device,1,&b->startup_fence));
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};si.commandBufferCount=1;si.pCommandBuffers=&b->startup_cb;CHECK(b->vkQueueSubmit(b->queue,1,&si,b->startup_fence));
        CHECK(b->vkWaitForFences(b->device,1,&b->startup_fence,VK_TRUE,60ULL*1000*1000*1000));
    }
    if(b->direct_images){
        VkImageMemoryBarrier barriers[2]{};
        for(unsigned i=0;i<2;++i){
            VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            ici.imageType=VK_IMAGE_TYPE_2D;ici.format=VK_FORMAT_R32G32B32A32_SFLOAT;
            ici.extent={b->geometry.network.w,b->geometry.network.h,1};ici.mipLevels=1;ici.arrayLayers=1;
            ici.samples=VK_SAMPLE_COUNT_1_BIT;ici.tiling=VK_IMAGE_TILING_OPTIMAL;
            ici.usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            ici.sharingMode=VK_SHARING_MODE_EXCLUSIVE;ici.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
            CHECK(b->vkCreateImage(b->device,&ici,nullptr,&b->history_images[i]));
            VkMemoryDedicatedRequirements dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
            VkMemoryRequirements2 req{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};req.pNext=&dedicated;
            VkImageMemoryRequirementsInfo2 query{VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2};query.image=b->history_images[i];
            b->vkGetImageMemoryRequirements2(b->device,&query,&req);
            const auto& need=req.memoryRequirements;uint32_t type=0;
            while(type<b->memory.memoryTypeCount && !((need.memoryTypeBits&(1u<<type)) &&
                (b->memory.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)==VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))++type;
            if(type==b->memory.memoryTypeCount)throw std::runtime_error("required memory type: history_image");
            VkMemoryDedicatedAllocateInfo di{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};di.image=b->history_images[i];
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ai.allocationSize=need.size;ai.memoryTypeIndex=type;
            ai.pNext=dedicated.requiresDedicatedAllocation?&di:nullptr;
            CHECK(b->vkAllocateMemory(b->device,&ai,nullptr,&b->history_memory[i]));
            CHECK(b->vkBindImageMemory(b->device,b->history_images[i],b->history_memory[i],0));
            VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vci.image=b->history_images[i];vci.viewType=VK_IMAGE_VIEW_TYPE_2D;vci.format=VK_FORMAT_R32G32B32A32_SFLOAT;
            vci.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
            CHECK(b->vkCreateImageView(b->device,&vci,nullptr,&b->history_views[i]));
            barriers[i]={VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barriers[i].oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;barriers[i].newLayout=VK_IMAGE_LAYOUT_GENERAL;
            barriers[i].srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;barriers[i].dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
            barriers[i].image=b->history_images[i];barriers[i].subresourceRange=vci.subresourceRange;
            barriers[i].srcAccessMask=0;barriers[i].dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        }
        CHECK(b->vkResetCommandBuffer(b->startup_cb,0));VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};bi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        CHECK(b->vkBeginCommandBuffer(b->startup_cb,&bi));
        b->vkCmdPipelineBarrier(b->startup_cb,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,0,nullptr,2,barriers);
        CHECK(b->vkEndCommandBuffer(b->startup_cb));CHECK(b->vkResetFences(b->device,1,&b->startup_fence));
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};si.commandBufferCount=1;si.pCommandBuffers=&b->startup_cb;CHECK(b->vkQueueSubmit(b->queue,1,&si,b->startup_fence));
        CHECK(b->vkWaitForFences(b->device,1,&b->startup_fence,VK_TRUE,60ULL*1000*1000*1000));
    }
    b->vkUnmapMemory(b->device,b->staging.memory);b->mapped=nullptr;
    b->vkDestroyBuffer(b->device,b->staging.handle,nullptr);b->staging.handle=VK_NULL_HANDLE;
    b->vkFreeMemory(b->device,b->staging.memory,nullptr);b->staging.memory=VK_NULL_HANDLE;
    b->vkDestroyFence(b->device,b->startup_fence,nullptr);b->startup_fence=VK_NULL_HANDLE;
    b->vkDestroyCommandPool(b->device,b->startup_pool,nullptr);b->startup_pool=VK_NULL_HANDLE;b->startup_cb=VK_NULL_HANDLE;
    std::map<std::string,size_t> cache;uint32_t count=11;
    for(auto& pass:b->plan.passes) {
        count+=uint32_t(pass.bindings.size());std::string key=pass.spv+":"+std::to_string(pass.push.size())+":"+std::to_string(pass.subgroup);
        for(auto& bind:pass.bindings)key+=":"+std::to_string(bind.binding);
        if(cache.count(key)){pass.pipeline=cache[key];continue;}
        std::vector<VkDescriptorSetLayoutBinding> bindings;for(auto& bind:pass.bindings)bindings.push_back({bind.binding,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        if(b->direct_images&&(&pass==&b->plan.passes.front()||&pass==&b->plan.passes.back())) {
            const bool first=&pass==&b->plan.passes.front();
            for(unsigned slot:first?std::vector<unsigned>{6,8,9,10}:std::vector<unsigned>{8,10,11})bindings.push_back({slot,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
            if(!first){
                bindings.push_back({9,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
                bindings.push_back({12,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
                b->image_tail16=pipeline(b,b->image_tail16_spv,bindings,uint32_t(pass.push.size()*4),pass.subgroup);
            }
        }
        pass.pipeline=b->pipelines.size();cache[key]=pass.pipeline;b->pipelines.push_back(pipeline(b,pass.spv,bindings,uint32_t(pass.push.size()*4),pass.subgroup,pass.name.find("s37_")!=std::string::npos,&pass==&b->plan.passes.back() && pass.name!=kC32ReorganizedPost));
    }
    if(!b->direct_images){
    b->gather=pipeline(b,(std::filesystem::path(b->manifest_dir)/gather_spv).string(),{{0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}},64,32);
    b->scatter=pipeline(b,(std::filesystem::path(b->manifest_dir)/scatter_spv).string(),{{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}},16,32);
    b->scatter32=pipeline(b,(std::filesystem::path(b->manifest_dir)/scatter32_spv).string(),{{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}},16,32);
    }
    if(b->resample.handle){
        b->low_gather=pipeline(b,(std::filesystem::path(b->manifest_dir)/low_gather_spv).string(),{{0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{6,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}},112,32);
        std::vector<VkDescriptorSetLayoutBinding> bindings={{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
        bindings.push_back({5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
        b->low_scatter=pipeline(b,(std::filesystem::path(b->manifest_dir)/low_scatter_spv).string(),bindings,64,32);
        b->low_scatter32=pipeline(b,(std::filesystem::path(b->manifest_dir)/low_scatter32_spv).string(),bindings,64,32);
    }
    VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,count},{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,10},{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,4}};
    VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};di.maxSets=uint32_t(b->plan.passes.size()+4);di.poolSizeCount=3;di.pPoolSizes=sizes;CHECK(b->vkCreateDescriptorPool(b->device,&di,nullptr,&b->descriptors));
    for(auto& pass:b->plan.passes) {
        std::fprintf(stderr,"[shared-route] ordinal=%llu name=%s spv=%s grid=%u,%u,%u\n",(unsigned long long)(&pass-b->plan.passes.data()),pass.name.c_str(),pass.spv.c_str(),pass.gx,pass.gy,pass.gz);
        for(const auto& bind:pass.bindings)std::fprintf(stderr,"[shared-binding] ordinal=%llu binding=%u resource=%u offset=%llu bytes=%llu\n",(unsigned long long)(&pass-b->plan.passes.data()),bind.binding,bind.resource,(unsigned long long)bind.offset,(unsigned long long)bind.bytes);
        pass.set=allocate_set(b,b->pipelines[pass.pipeline].descriptors);std::vector<VkDescriptorBufferInfo> info(pass.bindings.size());std::vector<VkWriteDescriptorSet> writes(pass.bindings.size());
        for(size_t i=0;i<pass.bindings.size();++i){auto& x=pass.bindings[i];info[i]={b->plan.buffers[x.resource].handle,x.offset,x.bytes};writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[i].dstSet=pass.set;writes[i].dstBinding=x.binding;writes[i].descriptorCount=1;writes[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;writes[i].pBufferInfo=&info[i];}
        b->vkUpdateDescriptorSets(b->device,uint32_t(writes.size()),writes.data(),0,nullptr);
    }
    if(!b->direct_images){b->gather_set=allocate_set(b,b->gather.descriptors);b->scatter_set=allocate_set(b,b->scatter.descriptors);}
    if(b->resample.handle){b->low_gather_set=allocate_set(b,b->low_gather.descriptors);b->low_scatter_set=allocate_set(b,b->low_scatter.descriptors);}
    VkSamplerCreateInfo sc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};sc.magFilter=VK_FILTER_NEAREST;sc.minFilter=VK_FILTER_NEAREST;sc.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;sc.addressModeU=sc.addressModeV=sc.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;sc.maxLod=0;
    CHECK(b->vkCreateSampler(b->device,&sc,nullptr,&b->sampler));
    if(b->direct_images){
        VkSamplerCreateInfo hc{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};hc.magFilter=VK_FILTER_LINEAR;hc.minFilter=VK_FILTER_LINEAR;hc.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;hc.addressModeU=hc.addressModeV=hc.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;hc.maxLod=0;
        CHECK(b->vkCreateSampler(b->device,&hc,nullptr,&b->history_sampler));
    }
    // 102's first pass is the F1 transport. Binding 1 is its aux pack, not the
    // image bundle. Select the frozen IO bundles by their semantic names.
    bool found_pre=false,found_post=false;
    for(size_t i=0;i<b->plan.buffers.size();++i) {
        if(b->plan.buffers[i].name==kPreImageName){b->pre=i;found_pre=true;}
        if(b->plan.buffers[i].name==kPostImageName){b->post=i;found_post=true;}
    }
    if(!found_pre||!found_post)throw std::runtime_error("Small ioport image bundles missing");
    if(b->plan.buffers[b->pre].bytes!=(b->direct_images?128:b->geometry.pre_bytes) || b->plan.buffers[b->post].bytes!=b->geometry.post_bytes)
        throw std::runtime_error("102 ioport bundle size mismatch");
    b->output=b->plan.outputs.front().resource;
    if(!b->direct_images && b->plan.buffers[b->output].bytes!=b->geometry.frame_bytes)throw std::runtime_error("frame_out geometry size mismatch");
    init_io_buffer_descriptors(b);
    const auto& h=b->plan.history.front();
    for(size_t bank=0;bank<2;++bank){
        if(b->direct_images){
            std::fprintf(stderr,"[history-resource] bank=%llu image=%p view=%p memory=%p format=R32G32B32A32_SFLOAT extent=%ux%u\n",(unsigned long long)bank,(void*)b->history_images[bank],(void*)b->history_views[bank],(void*)b->history_memory[bank],b->geometry.network.w,b->geometry.network.h);
        }else{
            const auto& x=b->plan.buffers[bank?h.source:h.destination];
            std::fprintf(stderr,"[history-resource] bank=%llu resource=%llu buffer=%p memory=%p memoryOffset=%llu bufferBytes=%llu historyOffset=%llu historyBytes=%llu resident=%u\n",(unsigned long long)bank,(unsigned long long)(bank?h.source:h.destination),(void*)x.handle,(void*)x.memory,(unsigned long long)x.memoryOffset,(unsigned long long)x.bytes,(unsigned long long)(bank?h.sourceOffset:h.destinationOffset),(unsigned long long)h.bytes,unsigned(x.resident));
        }
    }

}

int nrvk_backend_init_geometry(VkInstance instance,VkDevice device,VkPhysicalDevice phy,VkQueue queue,uint32_t family,const NRVK_Config* cfg,NRSize render,NRSize network,NRVK_Backend** out) {
    if(!out||!cfg||cfg->abi_size!=sizeof(*cfg)||!instance||!device||!phy||!queue){last_error="init external device/config missing";return -1;}*out=nullptr;
    NRVK_Backend* b=nullptr;int failure=-2;
    try {
        auto plan=checked_plan(cfg->manifest_dir);b=new NRVK_Backend();b->geometry=nr_geometry(render,network,render);route_production_plan(b,std::move(plan),cfg->manifest_dir);init_clear_passes(b);b->device=device;b->queue=queue;b->family=family;
        failure=-4;b->loader=LoadLibraryA("vulkan-1.dll");if(!b->loader)throw std::runtime_error("vulkan-1.dll missing");
        auto gipa=reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(b->loader,"vkGetInstanceProcAddr"));
        auto gdpa=reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(instance,"vkGetDeviceProcAddr"));
#define LOAD(f) b->f=reinterpret_cast<PFN_##f>(gdpa(device,#f));if(!b->f)throw std::runtime_error("missing device function " #f);
        DEVICE_FUNCTIONS(LOAD) b->vkCmdWriteTimestamp=reinterpret_cast<PFN_vkCmdWriteTimestamp>(gdpa(device,"vkCmdWriteTimestamp"));
#undef LOAD
        failure=-3;auto props=reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(gipa(instance,"vkGetPhysicalDeviceProperties2"));
        VkPhysicalDeviceProperties2 physical{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};props(phy,&physical);
        if(physical.properties.vendorID!=0x8086||physical.properties.deviceID!=0xe20b||physical.properties.limits.maxComputeSharedMemorySize<49152)throw std::runtime_error("expected B580/shared48KiB");
        const auto& limits=physical.properties.limits;
        for(const auto& pass:b->plan.passes)if(pass.gx>limits.maxComputeWorkGroupCount[0]||pass.gy>limits.maxComputeWorkGroupCount[1]||pass.gz>limits.maxComputeWorkGroupCount[2])throw std::runtime_error("geometry dispatch exceeds device limits: "+pass.name);
        for(const auto& buffer:b->plan.buffers)if(buffer.bytes>limits.maxStorageBufferRange)throw std::runtime_error("geometry storage range exceeds device limit: "+buffer.name);
        uint64_t bridge_pixels=std::max(render.pixels(),std::max(network.pixels(),uint64_t(render.w)*network.h));
        if((bridge_pixels+255)/256>limits.maxComputeWorkGroupCount[0])throw std::runtime_error("geometry bridge dispatch exceeds device limit");
        failure=-4;auto features_fn=reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(gipa(instance,"vkGetPhysicalDeviceFeatures2"));
        VkPhysicalDeviceCooperativeMatrixFeaturesKHR cm{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR};
        VkPhysicalDeviceShaderFloat16Int8Features half{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES};
        VkPhysicalDevice16BitStorageFeatures storage{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES};
        VkPhysicalDeviceSubgroupSizeControlFeatures sg{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES};
        VkPhysicalDeviceSynchronization2Features sync{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES};
        VkPhysicalDeviceVulkanMemoryModelFeatures mm{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};features.pNext=&cm;cm.pNext=&half;half.pNext=&storage;storage.pNext=&sg;sg.pNext=&sync;sync.pNext=&mm;features_fn(phy,&features);
        if(!cm.cooperativeMatrix||!half.shaderFloat16||!storage.storageBuffer16BitAccess||!sg.subgroupSizeControl||!sg.computeFullSubgroups||!sync.synchronization2||!mm.vulkanMemoryModel)throw std::runtime_error("required FP16/SG32/coop/basicVMM support missing");
        auto getmem=reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(gipa(instance,"vkGetPhysicalDeviceMemoryProperties"));getmem(phy,&b->memory);
        if(b->direct_images){
            auto fmt_fn=reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(gipa(instance,"vkGetPhysicalDeviceFormatProperties"));
            if(!fmt_fn)throw std::runtime_error("vkGetPhysicalDeviceFormatProperties missing");
            VkFormatProperties fp{};fmt_fn(phy,VK_FORMAT_R32G32B32A32_SFLOAT,&fp);
            constexpr VkFormatFeatureFlags req=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT|VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|VK_FORMAT_FEATURE_TRANSFER_SRC_BIT;
            if((fp.optimalTilingFeatures&req)!=req)throw std::runtime_error("R32G32B32A32_SFLOAT optimal tiling missing linear sampled+storage+transfer_src features");
        }
        failure=-8;init_resources(b);last_error.clear();*out=b;return 0;
    } catch(const std::exception& e) {last_error=e.what();nrvk_backend_release(b);return failure;}
}
extern "C" int nrvk_backend_init(VkInstance instance,VkDevice device,VkPhysicalDevice phy,VkQueue queue,uint32_t family,const NRVK_Config* cfg,NRVK_Backend** out){return nrvk_backend_init_geometry(instance,device,phy,queue,family,cfg,{1280,720},{1280,720},out);}

static bool crop_valid(const PortNetworkBridgeImage& x,uint32_t bx,uint32_t by,NRSize size) {
    return x.image && x.layout==VK_IMAGE_LAYOUT_GENERAL && x.valid_rect.offset.x>=0 && x.valid_rect.offset.y>=0 &&
        bx>=uint32_t(x.valid_rect.offset.x)&&by>=uint32_t(x.valid_rect.offset.y)&&
        uint64_t(bx)+size.w<=uint64_t(x.valid_rect.offset.x)+x.valid_rect.extent.width&&
        uint64_t(by)+size.h<=uint64_t(x.valid_rect.offset.y)+x.valid_rect.extent.height&&
        uint64_t(x.valid_rect.offset.x)+x.valid_rect.extent.width<=x.extent.width&&
        uint64_t(x.valid_rect.offset.y)+x.valid_rect.extent.height<=x.extent.height;
}
static bool frame_supported(NRVK_Backend* b,const PortNetworkBridgeFrameIO& io) {
    const auto& p=*io.v3.params;
    // output_width/height describe the later SR target, not the NR replacement.
    // MVLowRes is native render resolution relative to that SR target.
    NRSize render{p.render_width,p.render_height};
    if(p.abi_size!=sizeof(p)||!render.w||!render.h||render!=b->geometry.render||nr_network_size(render,io.nrb_controls.input_height)!=b->geometry.network||p.output_width<render.w||p.output_height<render.h||
       (!p.low_resolution_motion&&(p.output_width!=render.w||p.output_height!=render.h))||
       p.hdr_input||p.auto_exposure||p.pre_exposure!=1.0f||p.exposure_scale!=1.0f||p.motion_jittered||p.jitter_x!=0.0f||p.jitter_y!=0.0f||
       p.motion_scale_origin<NRB_MV_DLSS_NGX||p.motion_scale_origin>NRB_MV_XESS_TO_NGX)return false;
    uint32_t bx[]={p.color_base_x,p.motion_base_x,p.depth_base_x,p.output_base_x};uint32_t by[]={p.color_base_y,p.motion_base_y,p.depth_base_y,p.output_base_y};
    for(unsigned i=0;i<4;++i){unsigned index=i==3?4:i;const auto& x=io.images[index];
        if(i==2&&!x.image)continue; // No depth: original have_depth=false branch.
        if(!crop_valid(x,bx[i],by[i],render)||x.queue_family!=b->family||!(x.usage&(i==3?VK_IMAGE_USAGE_STORAGE_BIT:VK_IMAGE_USAGE_SAMPLED_BIT)))return false;}
    auto c=io.images[0].format,m=io.images[1].format,d=io.images[2].format;
    return (c==VK_FORMAT_R16G16B16A16_SFLOAT||c==VK_FORMAT_R32G32B32A32_SFLOAT)&&
        (m==VK_FORMAT_R16G16_SFLOAT||m==VK_FORMAT_R32G32_SFLOAT)&&(!io.images[2].image||d==VK_FORMAT_R32_SFLOAT||d==VK_FORMAT_D32_SFLOAT)&&
        (io.images[4].format==VK_FORMAT_R16G16B16A16_SFLOAT||io.images[4].format==VK_FORMAT_R32G32B32A32_SFLOAT)&&io.nrb_controls.abi_size==sizeof(NRB_Controls)&&
        io.model_controls[9]==float(b->geometry.network.w)&&io.model_controls[10]==float(b->geometry.network.h);
}
extern "C" void nrvk_backend_set_timestamp_query(NRVK_Backend* b,VkQueryPool pool,uint32_t base_query) { if(!b)return; b->ts_query_pool=pool; b->ts_base_query=base_query; }
extern "C" int nrvk_backend_frame(NRVK_Backend* b,VkCommandBuffer cb,const NRVK_BackendFrameIO* base) {
    if(!b||!cb||!base||!base->params){last_error="frame context/cb/params missing";return -1;}
    if(base->abi_size!=sizeof(PortNetworkBridgeFrameIO)){last_error="v3 lacks actual image metadata/frame_id/control_epoch/controls20: use independent PortNetworkBridgeFrameIO tail";return -6;}
    if(base->io_view_count!=4||!base->io_views||!base->io_views[0]||!base->io_views[1]||!base->out_view){last_error="color/motion/output views missing";return -1;}
    const auto& io=*reinterpret_cast<const PortNetworkBridgeFrameIO*>(base);
    if(!frame_supported(b,io)){last_error="requires matching R/N geometry, float inputs/RGBA16F or32F output, GENERAL crops, normalized LDR proxy(exposure1,jitter0,non-jittered native MV), known NGX motion origin";return -6;}
    if(io.images[2].image&&!base->io_views[2]){last_error="actual depth image requires its sampled view";return -1;}
    if(b->record_pending || (b->last_network_fence && b->vkGetFenceStatus(b->device,b->last_network_fence)!=VK_SUCCESS)){last_error="prior single-context network not completed or record not submitted";return -7;}
    const bool have_depth=io.images[2].image!=VK_NULL_HANDLE;
    const auto& g=b->geometry;const bool low=g.render!=g.network;
    VkDescriptorImageInfo images[4]={{b->sampler,base->io_views[0],VK_IMAGE_LAYOUT_GENERAL},{b->sampler,base->io_views[1],VK_IMAGE_LAYOUT_GENERAL},{b->sampler,have_depth?base->io_views[2]:base->io_views[0],VK_IMAGE_LAYOUT_GENERAL},{VK_NULL_HANDLE,base->out_view,VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet writes[6]{};
    const unsigned image_count=b->direct_images?6:low?5:4;
    for(unsigned i=0;i<image_count;++i){auto& w=writes[i];w.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;w.descriptorCount=1;
        if(b->direct_images){
            w.dstSet=i<3?b->plan.passes.front().set:b->plan.passes.back().set;
            w.dstBinding=i<3?i+8:i+7;
            w.descriptorType=i==5?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w.pImageInfo=&images[i<3?i:i==5?3:i-3];
        }else{
        w.dstSet=i<3?(low?b->low_gather_set:b->gather_set):(low?b->low_scatter_set:b->scatter_set);
        w.dstBinding=i<3?i:i-2;
        w.descriptorType=i==3?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo=&images[i==4?0:i];
        }
    }
    b->vkUpdateDescriptorSets(b->device,image_count,writes,0,nullptr);
    bind_production_history(b);
    auto write_ts=[&](VkPipelineStageFlagBits stage,uint32_t offset){ if(b->ts_query_pool!=VK_NULL_HANDLE&&b->vkCmdWriteTimestamp) b->vkCmdWriteTimestamp(cb,stage,b->ts_query_pool,b->ts_base_query+offset); };
    write_ts(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,1);
    // Global compute execution dependency preserves pool alias WAR ordering
    // across submissions. WB's producer wait/acquire precedes this segment.
    barrier(b,cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
    float controls[28];memcpy(controls,io.model_controls,sizeof(io.model_controls));
    const auto& p=*base->params;
    // NRB scales are already current->previous source pixels, including route
    // sign/unit normalization. Apply them once; origin is provenance, no flip.
    controls[11]=have_depth?1.0f:0.0f;controls[12]=p.depth_inverted?1.0f:0.0f;
    controls[13]=io.nrb_controls.history==NRB_HISTORY_ZERO_MOTION?0.0f:p.motion_scale_x/float(g.network.w);
    controls[14]=io.nrb_controls.history==NRB_HISTORY_ZERO_MOTION?0.0f:p.motion_scale_y/float(g.network.h);
    controls[15]=controls[16]=1.0f;controls[17]=controls[18]=0.0f;
    const bool history=b->history_committed&&!p.reset_history&&io.nrb_controls.history!=NRB_HISTORY_RESET&&io.control_epoch==b->committed_epoch&&io.frame_id==b->committed_frame+1;
    if(!history)controls[8]=0.0f;
    if(b->direct_images){
        const uint32_t bases[]={p.color_base_x,p.color_base_y,p.motion_base_x,p.motion_base_y,p.depth_base_x,p.depth_base_y,p.output_base_x,p.output_base_y};
        memcpy(controls+20,bases,sizeof(bases));
    }
    for(auto& h:b->plan.history){
        b->vkCmdUpdateBuffer(cb,b->plan.buffers[h.destination].handle,h.controlsOffset,b->direct_images?112:80,controls);}
    barrier(b,cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
    write_ts(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,2);
    // Frozen IO-buffer offsets from the ioport contract. These are layout
    // constants, not indices into the unrelated first-pass push constants:
    // color 0, motion 7,372,820 floats, depth 9,216,020 floats; each writes
    // 921,600 pixels of RGBA32F / RG16F / R32F. Post uses the same offsets.
    const auto* f=b->filter_axes;
    if(!b->direct_images){
    uint32_t gather_push[]={p.color_base_x,p.color_base_y,p.motion_base_x,p.motion_base_y,p.depth_base_x,p.depth_base_y,g.network.w,g.network.h,0,g.motion,g.depth,have_depth?1u:0u,0,g.motion,g.depth,0,g.render.w,g.render.h,0,0,f[0].offset,f[0].taps,f[1].offset,f[1].taps,f[2].offset,f[2].taps,f[3].offset,f[3].taps};
    const auto& gather=low?b->low_gather:b->gather;const auto gather_set=low?b->low_gather_set:b->gather_set;
    b->vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,gather.handle);b->vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,gather.layout,0,1,&gather_set,0,nullptr);
    if(low){
        b->vkCmdPushConstants(cb,gather.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(gather_push),gather_push);b->vkCmdDispatch(cb,(g.render.w*g.network.h+255)/256,1,1);
        barrier(b,cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);gather_push[15]=1;
    }
    b->vkCmdPushConstants(cb,gather.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,low?sizeof(gather_push):64,gather_push);b->vkCmdDispatch(cb,uint32_t((g.network.pixels()+255)/256),1,1);
    barrier(b,cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
    }
    write_ts(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,3);
    for(size_t i=0;i<b->plan.passes.size();++i){auto& pass=b->plan.passes[i];bool clearing=false;
        for(auto index:b->clear_buffers[i]){const auto& x=b->plan.buffers[index];
            // Union only the adjacent pass-end/clear-start global dependencies.
            if(!clearing)barrier(b,cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT|(i?VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT:0),
                VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT|(i?VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT:0));
            clearing=true;b->vkCmdFillBuffer(cb,x.handle,0,VK_WHOLE_SIZE,0);
        }
        if(i&&!clearing)barrier(b,cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        if(clearing)barrier(b,cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
        auto& pipe=(b->direct_images&&i+1==b->plan.passes.size()&&io.images[4].format==VK_FORMAT_R16G16B16A16_SFLOAT)?b->image_tail16:b->pipelines[pass.pipeline];b->vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,pipe.handle);b->vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,pipe.layout,0,1,&pass.set,0,nullptr);
        std::vector<uint32_t> dynamic_push;
        const bool first=i==0,last=i+1==b->plan.passes.size();
        if(first||last){
            dynamic_push=pass.push;
            if(!b->direct_images){
                const auto& h=b->plan.history.front();
                dynamic_push[25]=uint32_t((b->history_bank?h.sourceOffset:h.destinationOffset)/4);
                if(last)dynamic_push[29]=uint32_t((b->history_bank?h.destinationOffset:h.sourceOffset)/4);
            }
            if(first){dynamic_push[22]=io.noise_seed;dynamic_push[23]&=~4u;}
        }
        const auto& push=(first||last)?dynamic_push:pass.push;
        if(!push.empty())b->vkCmdPushConstants(cb,pipe.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,uint32_t(push.size()*4),push.data());b->vkCmdDispatch(cb,pass.gx,pass.gy,pass.gz);
    }
    // Preserve the final network-to-scatter dependency and timestamp boundary.
    barrier(b,cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
    write_ts(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,4);
    if(low){
        const Pipeline& scatter=io.images[4].format==VK_FORMAT_R32G32B32A32_SFLOAT?b->low_scatter32:b->low_scatter;
        uint32_t push[]={g.network.w,g.network.h,g.render.w,g.render.h,p.color_base_x,p.color_base_y,p.output_base_x,p.output_base_y,0,0,0,0,f[4].offset,f[4].taps,f[5].offset,f[5].taps};
        b->vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,scatter.handle);b->vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,scatter.layout,0,1,&b->low_scatter_set,0,nullptr);
        b->vkCmdPushConstants(cb,scatter.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(push),push);b->vkCmdDispatch(cb,(g.render.w*g.network.h+255)/256,1,1);
        barrier(b,cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);push[8]=1;
        b->vkCmdPushConstants(cb,scatter.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(push),push);b->vkCmdDispatch(cb,uint32_t((g.render.pixels()+255)/256),1,1);
    }else if(!b->direct_images){
        const Pipeline& scatter=io.images[4].format==VK_FORMAT_R32G32B32A32_SFLOAT?b->scatter32:b->scatter;
        uint32_t scatter_push[]={p.output_base_x,p.output_base_y,g.network.w,g.network.h};b->vkCmdBindPipeline(cb,VK_PIPELINE_BIND_POINT_COMPUTE,scatter.handle);b->vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,scatter.layout,0,1,&b->scatter_set,0,nullptr);
        b->vkCmdPushConstants(cb,scatter.layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(scatter_push),scatter_push);b->vkCmdDispatch(cb,uint32_t((g.network.pixels()+255)/256),1,1);
    }
    barrier(b,cb,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);
    write_ts(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,5);
    b->record_pending=true;b->pending_frame=io.frame_id;b->pending_epoch=io.control_epoch;last_error.clear();return 0;
}
extern "C" int port_network_bridge_backend_submit_result(NRVK_Backend* b,VkFence fence,VkResult result) {
    if(!b||!b->record_pending||(result==VK_SUCCESS&&!fence)){last_error="submit_result requires recorded frame and actual completion fence";return -1;}
    b->record_pending=false;
    if(result==VK_SUCCESS){b->history_bank^=1;b->history_committed=true;b->committed_frame=b->pending_frame;b->committed_epoch=b->pending_epoch;b->last_network_fence=fence;}
    return 0;
}
extern "C" void nrvk_backend_release(NRVK_Backend* b) {
    if(!b)return;
    // Caller serializes queue access and resolves/discards unsubmitted CBs.
    // Full queue completion is explicit here; external device/queue stay alive.
    if(b->vkQueueWaitIdle && b->vkQueueWaitIdle(b->queue)!=VK_SUCCESS) {
        last_error="release queue completion failed; context retained, external device owner must resolve completion";
        return;
    }
    if(b->descriptors)b->vkDestroyDescriptorPool(b->device,b->descriptors,nullptr);
    auto free_pipe=[&](Pipeline& p){if(p.handle)b->vkDestroyPipeline(b->device,p.handle,nullptr);if(p.layout)b->vkDestroyPipelineLayout(b->device,p.layout,nullptr);if(p.descriptors)b->vkDestroyDescriptorSetLayout(b->device,p.descriptors,nullptr);};
    for(auto& p:b->pipelines)free_pipe(p);free_pipe(b->gather);free_pipe(b->scatter);free_pipe(b->scatter32);free_pipe(b->image_tail16);
    free_pipe(b->low_gather);free_pipe(b->low_scatter);free_pipe(b->low_scatter32);
    if(b->resample.handle)b->vkDestroyBuffer(b->device,b->resample.handle,nullptr);if(b->resample.memory)b->vkFreeMemory(b->device,b->resample.memory,nullptr);
    if(b->filter_tables.handle)b->vkDestroyBuffer(b->device,b->filter_tables.handle,nullptr);if(b->filter_tables.memory)b->vkFreeMemory(b->device,b->filter_tables.memory,nullptr);
    if(b->sampler)b->vkDestroySampler(b->device,b->sampler,nullptr);
    if(b->history_sampler)b->vkDestroySampler(b->device,b->history_sampler,nullptr);
    for(unsigned i=0;i<2;++i){
        if(b->history_views[i])b->vkDestroyImageView(b->device,b->history_views[i],nullptr);
        if(b->history_images[i])b->vkDestroyImage(b->device,b->history_images[i],nullptr);
        if(b->history_memory[i])b->vkFreeMemory(b->device,b->history_memory[i],nullptr);
    }
    if(b->mapped)b->vkUnmapMemory(b->device,b->staging.memory);
    if(b->staging.handle)b->vkDestroyBuffer(b->device,b->staging.handle,nullptr);if(b->staging.memory)b->vkFreeMemory(b->device,b->staging.memory,nullptr);
    for(auto& x:b->plan.buffers){if(x.handle)b->vkDestroyBuffer(b->device,x.handle,nullptr);if(x.memory&&x.ownsMemory)b->vkFreeMemory(b->device,x.memory,nullptr);}
    for(auto mem:b->pool_memory)b->vkFreeMemory(b->device,mem,nullptr);
    if(b->startup_fence)b->vkDestroyFence(b->device,b->startup_fence,nullptr);
    if(b->startup_pool)b->vkDestroyCommandPool(b->device,b->startup_pool,nullptr);
    if(b->loader)FreeLibrary(b->loader);delete b;
}
