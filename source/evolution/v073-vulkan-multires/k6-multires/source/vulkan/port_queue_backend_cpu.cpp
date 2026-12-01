// Exercise the actual frame implementation through CPU command spies.
// No VkInstance/Device, Vulkan loader, queue submission, or GPU is created.
#include "port_network_bridge_backend.cpp"
#include <iostream>
#define REQUIRE(x) do {if(!(x))throw std::runtime_error(#x);}while(0)
static uint32_t dispatches=0,fills=0,copies=0,updates=0,dependencies=0,network_index=0,expected_total_dispatches=0;
static VkResult fence_status=VK_SUCCESS;
static uint32_t expected_seed=0;
static bool expected_depth=false;
static bool expected_history=false;
static NRVK_Backend* context;
static VkPipeline bound_pipeline;
static bool use_half_output=false;
static VkDescriptorSet bound_set;
static void VKAPI_CALL spy_bind(VkCommandBuffer,VkPipelineBindPoint,VkPipeline pipeline) {bound_pipeline=pipeline;}
static void VKAPI_CALL spy_sets(VkCommandBuffer,VkPipelineBindPoint,VkPipelineLayout,uint32_t first,uint32_t count,const VkDescriptorSet* sets,uint32_t,const uint32_t*) {
    REQUIRE(first==0&&count==1);
    bound_set=*sets;
}
static void VKAPI_CALL spy_push(VkCommandBuffer,VkPipelineLayout,VkShaderStageFlags,uint32_t,uint32_t size,const void* data) {
    const auto& g=context->geometry;bool low=g.render!=g.network;uint32_t pre_count=context->direct_images?0:low?2:1;
    if(dispatches<pre_count){
        REQUIRE(size==(low?112:64));
        const auto* p=static_cast<const uint32_t*>(data);
        REQUIRE(p[6]==g.network.w&&p[7]==g.network.h);
        REQUIRE(p[8]==0&&p[9]==g.motion&&p[10]==g.depth);
        REQUIRE(p[11]==uint32_t(expected_depth));
        REQUIRE(p[12]==0&&p[13]==g.motion&&p[14]==g.depth&&p[15]==dispatches);
        if(low)REQUIRE(p[16]==g.render.w&&p[17]==g.render.h);
        return;
    }
    if(dispatches>=pre_count+context->plan.passes.size()){REQUIRE(size==(low?64:16));return;}
    auto push=context->plan.passes[network_index].push;
    const auto& h=context->plan.history.front();
    if(!context->direct_images&&(network_index==0||network_index+1==context->plan.passes.size()))push[25]=uint32_t((context->history_bank?h.sourceOffset:h.destinationOffset)/4);
    if(!context->direct_images&&network_index+1==context->plan.passes.size())push[29]=uint32_t((context->history_bank?h.destinationOffset:h.sourceOffset)/4);
    if(network_index==0){push[22]=expected_seed;push[23]&=~4u;}
    REQUIRE(size==push.size()*4&&memcmp(push.data(),data,size)==0);
}
static void VKAPI_CALL spy_dispatch(VkCommandBuffer,uint32_t x,uint32_t y,uint32_t z) {
    const auto& g=context->geometry;bool low=g.render!=g.network;uint32_t pre_count=context->direct_images?0:low?2:1;
    if(dispatches<pre_count){uint64_t area=low&&dispatches==0?uint64_t(g.render.w)*g.network.h:g.network.pixels();REQUIRE(x==(area+255)/256&&y==1&&z==1);}
    else if(dispatches>=pre_count+context->plan.passes.size()){uint64_t area=low&&dispatches==expected_total_dispatches-2?uint64_t(g.render.w)*g.network.h:g.render.pixels();REQUIRE(x==(area+255)/256&&y==1&&z==1);}
    else {
        auto& p=context->plan.passes[network_index++];
        REQUIRE(x==p.gx&&y==p.gy&&z==p.gz);
        if(context->direct_images) {
            const auto pipeline=use_half_output&&network_index==context->plan.passes.size()
                ?context->image_tail16.handle:context->pipelines[p.pipeline].handle;
            REQUIRE(bound_pipeline==pipeline&&bound_set==p.set);
        }
    }
    ++dispatches;
}
static void VKAPI_CALL spy_fill(VkCommandBuffer,VkBuffer,VkDeviceSize offset,VkDeviceSize size,uint32_t value) {REQUIRE(offset==0&&size==VK_WHOLE_SIZE&&value==0);++fills;}
static void VKAPI_CALL spy_copy(VkCommandBuffer,VkBuffer,VkBuffer,uint32_t n,const VkBufferCopy* r) {auto& g=context->geometry;REQUIRE(n==1&&r->size==g.network.pixels()*16&&r->srcOffset==g.network.pixels()*16&&r->dstOffset==uint64_t(g.history)*4);++copies;}
static void VKAPI_CALL spy_update(VkCommandBuffer,VkBuffer,VkDeviceSize offset,VkDeviceSize size,const void* data) {
    auto& g=context->geometry;const auto& h=context->plan.history.front();
    REQUIRE(offset==(context->direct_images?0:uint64_t(g.controls)*4));
    REQUIRE(offset==h.controlsOffset&&size==(context->direct_images?112:80));
    auto controls=static_cast<const float*>(data);
    REQUIRE(controls[8]==float(expected_history));++updates;
    REQUIRE(controls[9]==g.network.w&&controls[10]==g.network.h);
    REQUIRE(controls[11]==float(expected_depth)&&controls[12]==0&&controls[13]==1.0f/float(g.network.w)&&controls[14]==1.0f/float(g.network.h));
}
static void VKAPI_CALL spy_barrier(VkCommandBuffer,VkPipelineStageFlags,VkPipelineStageFlags,VkDependencyFlags,uint32_t n,const VkMemoryBarrier*,uint32_t,const VkBufferMemoryBarrier*,uint32_t,const VkImageMemoryBarrier*) {REQUIRE(n==1);++dependencies;}
static void VKAPI_CALL spy_descriptors(VkDevice,uint32_t n,const VkWriteDescriptorSet* w,uint32_t,const VkCopyDescriptorSet*) {
    auto& g=context->geometry;
    if(n==3){
        if(context->direct_images){
            const unsigned old_idx=context->history_bank?1u:0u,next_idx=context->history_bank?0u:1u;
            REQUIRE(context->history_sampler&&context->history_views[0]&&context->history_views[1]);
            REQUIRE(context->history_views[old_idx]!=context->history_views[next_idx]);
            for(unsigned i=0;i<3;++i){
                REQUIRE(w[i].dstSet==(i?context->plan.passes.back().set:context->plan.passes.front().set));
                REQUIRE(w[i].dstBinding==(i?i+7:6));
                REQUIRE(w[i].descriptorType==(i==2?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER));
                REQUIRE(w[i].pImageInfo->imageView==context->history_views[i==2?next_idx:old_idx]);
                REQUIRE(w[i].pImageInfo->imageLayout==VK_IMAGE_LAYOUT_GENERAL);
                REQUIRE(w[i].pImageInfo->sampler==(i==2?VK_NULL_HANDLE:context->history_sampler));
            }
            return;
        }
        const auto& h=context->plan.history.front();auto old=context->history_bank?h.source:h.destination,next=context->history_bank?h.destination:h.source;
        REQUIRE(old!=next&&context->plan.buffers[old].handle!=context->plan.buffers[next].handle);
        for(unsigned i=0;i<3;++i){const auto& x=context->plan.buffers[i==2?next:old];REQUIRE(w[i].dstBinding==(i?i+7:6)&&w[i].pBufferInfo->buffer==x.handle&&w[i].pBufferInfo->offset==0&&w[i].pBufferInfo->range==x.bytes);}
        return;
    }
    if(context->direct_images) {
        REQUIRE(n==6);
        for(unsigned i=0;i<n;++i)
            REQUIRE(w[i].dstBinding==(i<3?i+8:i+7)&&
                    w[i].descriptorType==(i==5?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER));
        return;
    }
    REQUIRE(n==(g.render!=g.network?5:4));
    for(unsigned i=0;i<n;++i){REQUIRE(w[i].descriptorType==(i==3?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER));REQUIRE(w[i].dstBinding==(i<3?i:i-2));}
    if(n==5)REQUIRE(w[4].pImageInfo->imageView==w[0].pImageInfo->imageView);
}
static VkResult VKAPI_CALL spy_fence(VkDevice,VkFence) {return fence_status;}
// Recreate the frozen production route through its last step, before the candidate rewrite.
static bool route_frozen(Plan& plan,const NRGeometry& geometry,const char* manifest_dir) {
    reshape_plan(plan,geometry);
    share_production_inputs(plan,geometry);
    route_production_history(plan,geometry,manifest_dir);
    route_window_union(plan,manifest_dir);
    return !route_production_images(plan,geometry,manifest_dir).empty();
}

struct ExpectedRoute {
    size_t ordinal;
    const char* before;
    const char* after;
    uint32_t x, y, before_z, after_z;
};
static constexpr ExpectedRoute expected_routes[] {
    {18, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 6, 4, 4},
    {19, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 6, 1, 2},
    {21, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 7, 4, 4},
    {22, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 7, 1, 2},
    {24, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 6, 4, 4},
    {25, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 6, 1, 2},
    {27, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 7, 4, 4},
    {28, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 7, 1, 2},
    {30, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 6, 4, 4},
    {31, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 6, 1, 2},
    {33, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 7, 4, 4},
    {34, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 7, 1, 2},
    {36, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 6, 4, 4},
    {37, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 6, 1, 2},
    {39, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 7, 4, 4},
    {41, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {43, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 3, 16, 16},
    {45, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {47, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 4, 16, 16},
    {49, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {51, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 3, 16, 16},
    {53, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {55, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 4, 16, 16},
    {57, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {59, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 3, 16, 16},
    {61, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {63, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 4, 16, 16},
    {65, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {67, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 3, 16, 16},
    {69, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {71, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 4, 16, 16},
    {115, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {117, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 3, 16, 16},
    {119, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {121, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 4, 16, 16},
    {123, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {125, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 3, 16, 16},
    {127, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {129, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 4, 16, 16},
    {131, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {133, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 3, 16, 16},
    {135, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {137, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 4, 16, 16},
    {139, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {141, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 3, 16, 16},
    {143, "8d7d03250f7f7f779bcde2971a7c2bd7b7753e59b059150a9ec7dc4f84109e53__production-f09-p2-m16-reuse.spv", "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv", 66, 2, 1, 1},
    {145, "7a1319889095424aff2ac25d6916c529beea016ad5b138d9c5f90584b7a12e9d__production-f10-l2-q8.spv", "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv", 6, 4, 16, 16},
    {150, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 6, 4, 4},
    {151, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 6, 1, 2},
    {153, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 7, 4, 4},
    {154, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 7, 1, 2},
    {156, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 6, 4, 4},
    {157, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 6, 1, 2},
    {159, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 7, 4, 4},
    {160, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 7, 1, 2},
    {162, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 6, 4, 4},
    {163, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 6, 1, 2},
    {165, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 7, 4, 4},
    {166, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 7, 1, 2},
    {168, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 6, 4, 4},
    {169, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 6, 1, 2},
    {171, "f0f97fdb02e7fa12f6b184023d1f2ae47388e86bcc2fd92fd931d9c9636ef41c__production-f05-236aad961967.spv", "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv", 11, 7, 4, 4},
    {172, "eccc7bc21a0ed9a50729856d363679dba909b75b773958efe5f109854914b62b__production-f06-8f592cf9576f.spv", "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv", 11, 7, 1, 2},
};

static void check_combo_routes(const Plan& before, const Plan& after, bool selected, bool exact_720 = true) {
    REQUIRE(after.passes.size()==before.passes.size());
    size_t rewrites=0, z_changes=0;
    for(size_t i=0;i<before.passes.size();++i) {
        const auto& a=before.passes[i];
        const auto& b=after.passes[i];
        REQUIRE(a.name==b.name&&a.row==b.row&&a.subgroup==b.subgroup&&a.shared==b.shared);
        REQUIRE(a.gx==b.gx&&a.gy==b.gy);
        REQUIRE(a.push==b.push&&a.bindings.size()==b.bindings.size());
        for(size_t j=0;j<a.bindings.size();++j) {
            const auto& x=a.bindings[j];
            const auto& y=b.bindings[j];
            REQUIRE(x.binding==y.binding&&x.resource==y.resource&&x.offset==y.offset&&x.bytes==y.bytes);
        }
        if(!selected || rewrites==std::size(expected_routes) || i!=expected_routes[rewrites].ordinal) {
            REQUIRE(a.spv==b.spv&&a.gz==b.gz);
            continue;
        }
        const auto& expected=expected_routes[rewrites++];
        const auto shader=std::filesystem::path(a.spv);
        REQUIRE(shader.filename()==expected.before&&shader.parent_path()/expected.after==std::filesystem::path(b.spv));
        if(exact_720) REQUIRE(a.gx==expected.x&&a.gy==expected.y);
        REQUIRE(a.gz==expected.before_z&&b.gz==expected.after_z);
        z_changes += a.gz!=b.gz;
    }
    REQUIRE(rewrites==(selected?63:0)&&z_changes==(selected?15:0));
}


static void check_expand_routes(const Plan& parent, const Plan& candidate, bool selected) {
    REQUIRE(parent.passes.size()==candidate.passes.size());
    REQUIRE(!selected||candidate.passes.size()==193);
    constexpr size_t target[]{74, 79, 84, 89, 94, 99, 104, 109};
    size_t count=0;
    for(size_t i=0;i<parent.passes.size();++i) {
        const auto& a=parent.passes[i];
        const auto& b=candidate.passes[i];
        REQUIRE(a.name==b.name&&a.row==b.row&&a.subgroup==b.subgroup&&a.shared==b.shared);
        REQUIRE(a.gz==b.gz&&a.push==b.push&&a.bindings.size()==b.bindings.size());
        for(size_t j=0;j<a.bindings.size();++j) {
            const auto& x=a.bindings[j];
            const auto& y=b.bindings[j];
            REQUIRE(x.binding==y.binding&&x.resource==y.resource&&x.offset==y.offset&&x.bytes==y.bytes);
        }
        if(selected&&count<std::size(target)&&i==target[count]) {
            const auto path=std::filesystem::path(a.spv);
            const uint32_t live=a.push.at(0);
            REQUIRE(path.filename()=="85584519e2c55e0249536834ce3107d058387c93cbbf218d9c01c4a25dce2ca3__vit-complete-expand.spv");
            REQUIRE(a.gx==(live+31u)/32u&&a.gy==32&&a.gz==1&&a.subgroup==32);
            if(live%32u==0u) {
                REQUIRE(path.parent_path()/ "6261ca3cede6669088181ae9d3ae304e46e113091afbf92b94f4306c00d879a6__wave4-k2-vit-expand.spv"==std::filesystem::path(b.spv));
                REQUIRE(b.gx==(live+63u)/64u&&b.gy==32);
            } else if(live%16u==0u) {
                REQUIRE(path.parent_path()/ "90178722b89bdaf3ee516eee48e7e98c3f9a64f7c8fafcc628dddbc5c3d621b7__wave4-k2-vit-expand-tail.spv"==std::filesystem::path(b.spv));
                REQUIRE(b.gx==(live+63u)/64u&&b.gy==32);
            } else {
                REQUIRE(a.spv==b.spv&&a.gx==b.gx&&a.gy==b.gy);
            }
            ++count;
        } else {
            REQUIRE(a.spv==b.spv&&a.gx==b.gx&&a.gy==b.gy);
        }
    }
    REQUIRE(count==(selected?8:0));
}

static void check_k4_routes(const Plan& parent, const Plan& candidate, bool selected, bool direct_selected = true) {
    REQUIRE(parent.passes.size()==candidate.passes.size());
    REQUIRE(!selected||candidate.passes.size()==193);
    constexpr size_t contract[]{75, 80, 85, 90, 95, 100, 105, 110};
    constexpr size_t f02[]{1, 2, 3, 189, 190, 191};
    size_t c_count=0, f_count=0;
    const size_t tail_wres = candidate.passes.at(192).bindings.at(0).resource;
    const bool tail_active = selected && direct_selected;
    for(size_t i=0;i<parent.passes.size();++i) {
        const auto& a=parent.passes[i];
        const auto& b=candidate.passes[i];
        REQUIRE(a.name==b.name&&a.row==b.row&&a.subgroup==b.subgroup&&a.shared==b.shared);
        REQUIRE(a.gx==b.gx&&a.gy==b.gy&&a.gz==b.gz&&a.push==b.push&&a.bindings.size()==b.bindings.size());
        const bool is_contract = selected && c_count < std::size(contract) && i == contract[c_count];
        const bool is_f02 = selected && f_count < std::size(f02) && i == f02[f_count];
        const bool is_tail = tail_active && i == 192;
        for(size_t j=0;j<a.bindings.size();++j) {
            const auto& x=a.bindings[j];
            const auto& y=b.bindings[j];
            REQUIRE(x.binding==y.binding&&x.resource==y.resource&&x.offset==y.offset);
            if(tail_active && y.resource==tail_wres) {
                REQUIRE(x.bytes==35456 && y.bytes==36480);
            } else {
                REQUIRE(x.bytes==y.bytes);
            }
            if(!((is_f02 && j==0) || (tail_active && y.resource==tail_wres)))
                REQUIRE(parent.buffers[x.resource].path==candidate.buffers[y.resource].path);
        }
        if(is_contract) {
            const auto path=std::filesystem::path(a.spv);
            REQUIRE(path.filename()=="fac83b05e652a5281bee1e1812277d3dd741bd88af8d05eeecb0728ea9385bdd__vit-complete-contract.spv");
            REQUIRE(path.parent_path()/ "bfa12e05a408c3f1f65a651e0ca46d009738d309ad9685fc29fd644d6875e44a__vit-contract-local256-k64-prefetch.spv"==std::filesystem::path(b.spv));
            ++c_count;
        } else if(is_f02) {
            const auto path=std::filesystem::path(a.spv);
            REQUIRE(path.filename()=="4e2fe9c74d75a27b98ee2571be2b9696e646feb88359ee9ed5c0afc7708c10cb__f02-4c034a532ce6.spv");
            REQUIRE(path.parent_path()/ "d0d040bf18f9450acde7c33d89736d678ec32832ebf5420264fcc8934cb5f0db__k3-f02-all48-lcol.spv"==std::filesystem::path(b.spv));
            const auto wa=std::filesystem::path(parent.buffers[a.bindings[0].resource].path);
            const auto wb=std::filesystem::path(candidate.buffers[b.bindings[0].resource].path);
            const char* exp_orig=nullptr;
            const char* exp_pack=nullptr;
            switch(i) {
            case 1: exp_orig = "6d9e9c3ab473381568b14b7f7754b83c8de39135363d5dc784fe7347e88ccec1__swin_1_weights.fp16.bin"; exp_pack = "5b6dd0015783d55216b69c609f11404004fa3273b9e5ce1d7e76e437ad68b6d7__swin_1_weights_k3_all48_lcol.fp16.bin"; break;
            case 2: exp_orig = "f65c6517f2ac3a819dde69b6f17f02d6a10d941952fe359c37bf5101196af16c__swin_2_weights.fp16.bin"; exp_pack = "fe78e536a32154b752392afd0ccbcc94d124b758a8aa58169524aa3919e69f70__swin_2_weights_k3_all48_lcol.fp16.bin"; break;
            case 3: exp_orig = "6d4031fb05465c01d75b76648646bd19c94597c06616d208170bf9a752474289__swin_3_weights.fp16.bin"; exp_pack = "56825e7df550109e06485a4c7e05ad2d521862705604e54eaa1189588e7a2389__swin_3_weights_k3_all48_lcol.fp16.bin"; break;
            case 189: exp_orig = "ca05454198fe26a5dc12845ee6b476d942a31d5a805999c2a00239b5a1c9b63b__swin_67_weights.fp16.bin"; exp_pack = "ae25be99b8d50cfbee6265d38ba917253ba93713412ad37663789aee7a6e36ae__swin_67_weights_k3_all48_lcol.fp16.bin"; break;
            case 190: exp_orig = "2e21fee98f459f7097f9d1e38fb78012bb2310e571c0c721b55821b049c1323a__swin_68_weights.fp16.bin"; exp_pack = "b2022b151747f289a08f6e457a08d9b1417819584975a191e252cf8beecc11a1__swin_68_weights_k3_all48_lcol.fp16.bin"; break;
            case 191: exp_orig = "7a67e7fe6b65857d86f8cf3fb39d9d1f65fe9b85c02f17255fa7c2561cd17a70__swin_69_weights.fp16.bin"; exp_pack = "f1e67c9388dae08040daa796ba11312786d6e133c40b5d2327fe8bc0fc58cf45__swin_69_weights_k3_all48_lcol.fp16.bin"; break;
            default: REQUIRE(false);
            }
            REQUIRE(wa.filename()==exp_orig);
            REQUIRE(wa.parent_path()/exp_pack==wb);
            ++f_count;
        } else if(is_tail) {
            const auto path=std::filesystem::path(a.spv);
            REQUIRE(path.filename()=="4dfb8003feee55d3ebccbc81b8755d7e50b93b17ed0f3a91acdc16a2bd8b2dba__host-image-tail-f1-h0.spv");
            REQUIRE(path.parent_path()/ "24f12cb37ecc65ee832daf5c4e86334f9490229d55fa980e9ff0b68c6414cc62__k4-host-image-tail-f1-h0.spv"==std::filesystem::path(b.spv));
            REQUIRE(std::filesystem::path(candidate.buffers[tail_wres].path).filename()=="30d41093e99ed24e214cb39bea50bacdba2c49decfc26ad3a154c00f4d70c8f8__ioport_70_ioport_pack_tail_mma.fp16.bin");
            REQUIRE(candidate.buffers[tail_wres].bytes==36480);
        } else {
            REQUIRE(a.spv==b.spv);
        }
    }
    REQUIRE(c_count==(selected?8:0));
    REQUIRE(f_count==(selected?6:0));
}

static void check_k5_routes(const Plan& parent_k4, const Plan& candidate, bool selected, bool direct_selected = true, bool single_reflection_safe = true) {
    REQUIRE(parent_k4.passes.size()==candidate.passes.size());
    REQUIRE(!selected||candidate.passes.size()==193);
    auto contains = [](const auto& arr, size_t v) {
        return std::find(std::begin(arr), std::end(arr), v) != std::end(arr);
    };
    constexpr size_t c64_ords[]{5, 6, 7, 184, 185, 186, 187};
    constexpr size_t f05_1a_ords[]{39, 150};
    constexpr size_t f04_1b_ords[]{17, 20, 23, 26, 29, 32, 35, 152, 155, 158, 161, 164, 167, 170};
    constexpr size_t f05_1b_ords[]{18, 21, 24, 27, 30, 33, 36, 153, 156, 159, 162, 165, 168, 171};
    constexpr size_t f06_1b_ords[]{19, 22, 25, 28, 31, 34, 37, 154, 157, 160, 163, 166, 169, 172};
    constexpr size_t splitl0_ords[]{41, 45, 49, 53, 57, 61, 65, 69, 115, 119, 123, 127, 131, 135, 139, 143};
    constexpr size_t splitl2_ords[]{43, 47, 51, 55, 59, 63, 67, 71, 117, 121, 125, 129, 133, 137, 141, 145};

    size_t modified_count = 0;
    size_t c64_cnt = 0, f05_1a_cnt = 0, f04_1b_cnt = 0, f05_1b_cnt = 0, f06_1b_cnt = 0, sl0_cnt = 0, sl2_cnt = 0, f3a_cnt = 0;

    for(size_t i=0;i<parent_k4.passes.size();++i) {
        const auto& a=parent_k4.passes[i];
        const auto& b=candidate.passes[i];
        REQUIRE(a.name==b.name&&a.row==b.row&&a.subgroup==b.subgroup&&a.shared==b.shared);
        REQUIRE(a.gx==b.gx&&a.gz==b.gz&&a.push==b.push&&a.bindings.size()==b.bindings.size());
        for(size_t j=0;j<a.bindings.size();++j) {
            const auto& x=a.bindings[j];
            const auto& y=b.bindings[j];
            REQUIRE(x.binding==y.binding&&x.resource==y.resource&&x.offset==y.offset&&x.bytes==y.bytes);
            REQUIRE(parent_k4.buffers[x.resource].path==candidate.buffers[y.resource].path);
        }

        const auto pa = std::filesystem::path(a.spv);
        const auto pb = std::filesystem::path(b.spv);
        const bool expect_front3a = selected && direct_selected && single_reflection_safe;
        if(expect_front3a && i == 0) {
            REQUIRE(a.gy == b.gy);
            REQUIRE(pa.filename() == "94e55dcdd597cfb2928bb83fd85d6e5e7306c5d59856996046d933a6324b863e__host-image-front.spv");
            REQUIRE(pa.parent_path() / "badc0a0cfdeda47b5d8920466f6a74a32822862f6bf467d7adaf34e8b29c8244__k4-wave3-front-3a.spv" == pb);
            ++f3a_cnt; ++modified_count;
        } else if(selected && contains(c64_ords, i)) {
            REQUIRE(a.gy == b.gy);
            REQUIRE(pa.filename() == "eaae07202d0e4ca946a31b235c3f733a5b9c63ef6d9277ae66b046535c2ab20c__c64-complete-window.spv");
            REQUIRE(pa.parent_path() / "a71fb9a60c26eaddd1668bfff58ed06aba77ac6dff12876552afd2487b43547a__wave3-c64-subbar528.spv" == pb);
            ++c64_cnt; ++modified_count;
        } else if(selected && contains(f05_1a_ords, i)) {
            REQUIRE(a.gy == b.gy);
            REQUIRE(pa.filename() == "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv");
            REQUIRE(pa.parent_path() / "2bef181cc864dc60d3147a0af895247e8281b30f38be822cccb8a4f90ae912a1__wave3-1a-production-f05-236aad961967.spv" == pb);
            ++f05_1a_cnt; ++modified_count;
        } else if(selected && contains(f04_1b_ords, i)) {
            REQUIRE(a.gy == b.gy);
            REQUIRE(pa.filename() == "2ff362800c1c984439551259b54185b942b8a4f8133c6d5c5e073fbffbbb83e1__production-f04-dc5f1634de7e.spv");
            REQUIRE(pa.parent_path() / "7a6f38a107ec74c43d6c06c5d4648e3c28641a3bcb0c1f738363696e20c44322__wave3-1b-production-f04-dc5f1634de7e.spv" == pb);
            ++f04_1b_cnt; ++modified_count;
        } else if(selected && contains(f05_1b_ords, i)) {
            REQUIRE(a.gy == b.gy);
            REQUIRE(pa.filename() == "16919f344a5a78c2cbdc9bb2f7a6f4336242b2987bb1a3893c7979fa3957d307__wave2-p1-1-production-f05-236aad961967.spv");
            REQUIRE(pa.parent_path() / "812249f89f8eb2f7446a071db70b5684e2524022643e4c67e8ef2da96ed6321e__wave3-1b-production-f05-236aad961967.spv" == pb);
            ++f05_1b_cnt; ++modified_count;
        } else if(selected && contains(f06_1b_ords, i)) {
            REQUIRE(a.gy == b.gy && b.gz == 2);
            REQUIRE(pa.filename() == "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv");
            REQUIRE(pa.parent_path() / "08cd39c3db28d4e2f1d1883b75e3056c649c9e1e1f26df1989eced9220b37fe0__wave3-1b-production-f06-8f592cf9576f.spv" == pb);
            ++f06_1b_cnt; ++modified_count;
        } else if(selected && contains(splitl0_ords, i)) {
            const uint32_t expected_gx = (a.push.at(0) * a.push.at(1) + 15u) / 16u;
            REQUIRE(a.gx == expected_gx && a.gy == 2 && b.gx == expected_gx && b.gy == 8 && b.gz == 1);
            REQUIRE(pa.filename() == "ebe31177134944b727729e3ca7417468d6e2555ed342e10f2c93ccc10ccd894c__wave1-production-f09-p2-m16-reuse.spv");
            REQUIRE(pa.parent_path() / "6734339a40967a70d89b05e7cc2bea1f77f7045e14942ba7cccf7519a8873db0__wave3-production-f09-p2-m16-splitl0-unbind.spv" == pb);
            ++sl0_cnt; ++modified_count;
        } else if(selected && contains(splitl2_ords, i)) {
            REQUIRE(a.gy == b.gy);
            REQUIRE(pa.filename() == "3aeffc4251b179a1e452d0c66fd1ff440c57520e946e021f84b0ab3943be8f18__wave1-production-f10-l2-q8.spv");
            REQUIRE(pa.parent_path() / "2aeeffc01bb68611cbf3891ba0f47d0479bc9f15a84230716a76b6ab0e59e234__wave3-splitl2-4b-procnorm-v2.spv" == pb);
            ++sl2_cnt; ++modified_count;
        } else {
            REQUIRE(a.gy == b.gy);
            REQUIRE(a.spv == b.spv);
            if(selected && i == 38) {
                REQUIRE(pb.filename() == "2ff362800c1c984439551259b54185b942b8a4f8133c6d5c5e073fbffbbb83e1__production-f04-dc5f1634de7e.spv");
            } else if(selected && i == 151) {
                REQUIRE(pb.filename() == "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv");
                REQUIRE(b.gz == 2);
            }
        }
    }
    REQUIRE(f3a_cnt == ((selected && direct_selected && single_reflection_safe) ? 1 : 0));
    REQUIRE(c64_cnt == (selected ? 7 : 0));
    REQUIRE(f05_1a_cnt == (selected ? 2 : 0));
    REQUIRE(f04_1b_cnt == (selected ? 14 : 0));
    REQUIRE(f05_1b_cnt == (selected ? 14 : 0));
    REQUIRE(f06_1b_cnt == (selected ? 14 : 0));
    REQUIRE(sl0_cnt == (selected ? 16 : 0));
    REQUIRE(sl2_cnt == (selected ? 16 : 0));
    REQUIRE(modified_count == (selected ? (83 + ((direct_selected && single_reflection_safe) ? 1 : 0)) : 0));
}

static void check_k6_routes(const Plan& parent_k5, const Plan& candidate, bool selected) {
    REQUIRE(parent_k5.passes.size()==candidate.passes.size());
    REQUIRE(!selected||candidate.passes.size()==193);
    auto contains = [](const auto& arr, size_t v) {
        return std::find(std::begin(arr), std::end(arr), v) != std::end(arr);
    };
    constexpr size_t c64_ords[]{5, 6, 7, 184, 185, 186, 187};
    constexpr size_t f05_2b_ords[]{18, 21, 24, 27, 30, 33, 36, 153, 156, 159, 162, 165, 168, 171};
    constexpr size_t f04_ml_ords[]{17, 20, 23, 26, 29, 32, 35, 152, 155, 158, 161, 164, 167, 170};

    size_t modified_count = 0;
    size_t c64_cnt = 0, f05_cnt = 0, f04_cnt = 0;

    for(size_t i=0;i<parent_k5.passes.size();++i) {
        const auto& a=parent_k5.passes[i];
        const auto& b=candidate.passes[i];
        REQUIRE(a.name==b.name&&a.row==b.row&&a.subgroup==b.subgroup&&a.shared==b.shared);
        REQUIRE(a.gx==b.gx&&a.gy==b.gy&&a.gz==b.gz&&a.push==b.push&&a.bindings.size()==b.bindings.size());
        for(size_t j=0;j<a.bindings.size();++j) {
            const auto& x=a.bindings[j];
            const auto& y=b.bindings[j];
            REQUIRE(x.binding==y.binding&&x.resource==y.resource&&x.offset==y.offset&&x.bytes==y.bytes);
            REQUIRE(parent_k5.buffers[x.resource].path==candidate.buffers[y.resource].path);
        }

        const auto pa = std::filesystem::path(a.spv);
        const auto pb = std::filesystem::path(b.spv);
        if(selected && contains(c64_ords, i)) {
            REQUIRE(pa.filename() == "a71fb9a60c26eaddd1668bfff58ed06aba77ac6dff12876552afd2487b43547a__wave3-c64-subbar528.spv");
            REQUIRE(pa.parent_path() / "3555c8ff67905eae1e464b2d1062e85e610df98b4b393fe1013c159709a7ff7f__wave5-c64-qhoist.spv" == pb);
            ++c64_cnt; ++modified_count;
        } else if(selected && contains(f05_2b_ords, i)) {
            REQUIRE(b.gz == 4);
            REQUIRE(pa.filename() == "812249f89f8eb2f7446a071db70b5684e2524022643e4c67e8ef2da96ed6321e__wave3-1b-production-f05-236aad961967.spv");
            REQUIRE(pa.parent_path() / "516df4e5e19a78cd909bcd539957e7878baabb5a0df0ac117ea808d8c3f8c926__wave5-2b-production-f05-236aad961967.spv" == pb);
            ++f05_cnt; ++modified_count;
        } else if(selected && contains(f04_ml_ords, i)) {
            REQUIRE(b.gz == 4);
            REQUIRE(pa.filename() == "7a6f38a107ec74c43d6c06c5d4648e3c28641a3bcb0c1f738363696e20c44322__wave3-1b-production-f04-dc5f1634de7e.spv");
            REQUIRE(pa.parent_path() / "1a0e6dcf21454e52d944bee1b6c85f22ba89023e6a4029129014bdf99f97bdb7__wave5-production-f04-mlocal-dc5f1634de7e.spv" == pb);
            ++f04_cnt; ++modified_count;
        } else {
            REQUIRE(a.spv == b.spv);
            if(selected && i == 38) {
                REQUIRE(pb.filename() == "2ff362800c1c984439551259b54185b942b8a4f8133c6d5c5e073fbffbbb83e1__production-f04-dc5f1634de7e.spv");
            } else if(selected && (i == 39 || i == 150)) {
                REQUIRE(pb.filename() == "2bef181cc864dc60d3147a0af895247e8281b30f38be822cccb8a4f90ae912a1__wave3-1a-production-f05-236aad961967.spv");
            } else if(selected && i == 151) {
                REQUIRE(pb.filename() == "d6fb2560560074d1da9b82661832c28cf7c6352604f07b32ad46c6d43b612c12__wave1-production-f06-8f592cf9576f.spv");
                REQUIRE(b.gz == 2);
            }
        }
    }
    REQUIRE(c64_cnt == (selected ? 7 : 0));
    REQUIRE(f05_cnt == (selected ? 14 : 0));
    REQUIRE(f04_cnt == (selected ? 14 : 0));
    REQUIRE(modified_count == (selected ? 35 : 0));
}

int main(int argc,char** argv) {
    try {
        REQUIRE(argc==3);REQUIRE(_putenv_s("NR_DIAGNOSTIC_DEBUG","0")==0);
        REQUIRE(nrvk_backend_probe(argv[1])==0);
        HMODULE own_dll=LoadLibraryA(argv[2]);REQUIRE(own_dll);
        for(const char* name:{"nrvk_backend_probe","nrvk_backend_init","nrvk_backend_frame","nrvk_backend_release"})REQUIRE(GetProcAddress(own_dll,name));
        auto dll_probe=reinterpret_cast<decltype(&nrvk_backend_probe)>(GetProcAddress(own_dll,"nrvk_backend_probe"));REQUIRE(dll_probe(argv[1])==0);FreeLibrary(own_dll);
        NRVK_Config cfg{};NRVK_Backend* empty=nullptr;
        REQUIRE(nrvk_backend_init(VK_NULL_HANDLE,VK_NULL_HANDLE,VK_NULL_HANDLE,VK_NULL_HANDLE,0,&cfg,&empty)==-1);
        REQUIRE(nrvk_backend_frame(nullptr,VK_NULL_HANDLE,nullptr)==-1);nrvk_backend_release(nullptr);
        NRVK_Backend b;context=&b;b.plan=read_plan((std::filesystem::path(argv[1])/"port_network_runtime.txt").string());b.pipelines.resize(1);const auto original=b.plan;reshape_plan(b.plan,b.geometry);share_production_inputs(b.plan,b.geometry);route_production_history(b.plan,b.geometry,argv[1]);route_window_union(b.plan,argv[1]);init_clear_passes(&b);
        bool found_pre=false,found_post=false;
        for(size_t i=0;i<b.plan.buffers.size();++i) {
            if(b.plan.buffers[i].name=="ioport_0_ioport_images"){b.pre=i;found_pre=true;}
            if(b.plan.buffers[i].name==kPostImageName){b.post=i;found_post=true;}
        }
        REQUIRE(found_pre&&found_post);REQUIRE(b.plan.history.size()==1&&b.plan.buffers[b.post].production_unused);b.plan.buffers[b.pre].handle=(VkBuffer)101;
        b.output=b.plan.outputs.front().resource;b.plan.buffers[b.output].handle=(VkBuffer)102;
        REQUIRE(b.plan.buffers.size()==kPlanBuffers);
        REQUIRE(b.plan.passes.size()==193);
        REQUIRE(b.plan.buffers[b.pre].bytes==52936784);
        REQUIRE(b.plan.buffers[b.post].bytes==40550480);
        REQUIRE(b.plan.buffers[b.output].bytes==29491200);
        expected_total_dispatches=uint32_t(b.plan.passes.size())+2;
        b.vkCmdBindPipeline=spy_bind;b.vkCmdBindDescriptorSets=spy_sets;b.vkCmdPushConstants=spy_push;b.vkCmdDispatch=spy_dispatch;
        b.vkCmdFillBuffer=spy_fill;b.vkCmdCopyBuffer=spy_copy;b.vkCmdUpdateBuffer=spy_update;b.vkCmdPipelineBarrier=spy_barrier;
        b.vkUpdateDescriptorSets=spy_descriptors;b.vkGetFenceStatus=spy_fence;
        NRVK_FrameParams params{};params.abi_size=sizeof(params);params.render_width=1280;params.render_height=720;params.output_width=2560;params.output_height=1440;params.low_resolution_motion=1;params.pre_exposure=params.exposure_scale=1;
        params.motion_scale_x=params.motion_scale_y=1;params.motion_scale_origin=NRB_MV_DLSS_NGX;
        VkImageView views[4]={(VkImageView)1,(VkImageView)2,(VkImageView)3,VK_NULL_HANDLE};
        PortNetworkBridgeFrameIO io{};io.v3={sizeof(io),4,views,(VkImageView)4,&params};io.nrb_controls.abi_size=sizeof(NRB_Controls);io.nrb_controls.input_height=720;io.model_controls[8]=1;io.model_controls[9]=1280;io.model_controls[10]=720;
        for(unsigned i=0;i<5;++i){io.images[i].image=(VkImage)(uintptr_t)(i+1);io.images[i].extent={1280,720};io.images[i].valid_rect={{0,0},{1280,720}};io.images[i].layout=VK_IMAGE_LAYOUT_GENERAL;io.images[i].usage=i==4?VK_IMAGE_USAGE_STORAGE_BIT:VK_IMAGE_USAGE_SAMPLED_BIT;}
        io.images[0].format=VK_FORMAT_R32G32B32A32_SFLOAT;io.images[1].format=VK_FORMAT_R32G32_SFLOAT;io.images[2].format=VK_FORMAT_R32_SFLOAT;io.images[4].format=VK_FORMAT_R16G16B16A16_SFLOAT;
        views[2]=VK_NULL_HANDLE;io.images[2].image=VK_NULL_HANDLE;io.images[4].format=VK_FORMAT_R32G32B32A32_SFLOAT;
        VkCommandBuffer cb=(VkCommandBuffer)1;
        NRVK_BackendFrameIO v3=io.v3;v3.abi_size=sizeof(v3);REQUIRE(nrvk_backend_frame(&b,cb,&v3)==-6&&dispatches==0);
        const uint32_t clear_count=uint32_t(std::count_if(b.plan.buffers.begin(),b.plan.buffers.end(),[](const Buffer& x){return !x.resident&&x.clearFirst;}));
        REQUIRE(nrvk_backend_frame(&b,cb,&io.v3)==0);REQUIRE(dispatches==expected_total_dispatches&&network_index==b.plan.passes.size()&&fills==clear_count&&copies==0&&updates==1);
        NRVK_Backend direct=b;
        direct.geometry=nr_geometry({1280,720},{1280,720},{2560,1440});
        auto frozen_direct=original;
        REQUIRE(route_frozen(frozen_direct,direct.geometry,argv[1]));
        route_production_plan(&direct,original,argv[1]);
        REQUIRE(direct.direct_images&&direct.plan.passes.size()==193);
        auto combo_direct=frozen_direct;
        route_combo4(combo_direct,direct.geometry,true);
        check_combo_routes(frozen_direct,combo_direct,true);
        auto expand_direct=combo_direct;
        route_expand(expand_direct,direct.geometry,true);
        check_expand_routes(combo_direct,expand_direct,true);
        auto k4_direct=expand_direct;
        std::string tail16_tmp=(std::filesystem::path(k4_direct.passes.at(192).spv).parent_path()/"10b0daf462ba26c4c8ab9abaa83a94b03cf3dcad635d8cec48e1603369cdb45a__host-image-tail-f1-h1.spv").string();
        route_k4(k4_direct,direct.geometry,true,tail16_tmp);
        check_k4_routes(expand_direct,k4_direct,true);
        auto k5_direct=k4_direct;
        route_k5(k5_direct,direct.geometry,true);
        check_k5_routes(k4_direct,k5_direct,true);
        check_k6_routes(k5_direct,direct.plan,true);
        // Each shader and descriptor set gets a distinct handle for the recorder.
        std::map<std::string,size_t> pipeline_by_shader;
        direct.pipelines.clear();
        for(size_t i=0;i<direct.plan.passes.size();++i) {
            auto& pass=direct.plan.passes[i];
            const auto [entry,inserted]=pipeline_by_shader.try_emplace(pass.spv,direct.pipelines.size());
            pass.pipeline=entry->second;
            if(inserted) {
                direct.pipelines.emplace_back();
                direct.pipelines.back().handle=(VkPipeline)(uintptr_t)(pass.pipeline+1);
            }
            pass.set=(VkDescriptorSet)(uintptr_t)(i+1);
        }
        const auto& direct_history=direct.plan.history.front();
        REQUIRE(direct.plan.buffers[direct_history.destination].bytes==128);
        REQUIRE(direct.plan.buffers[direct_history.source].production_unused);
        REQUIRE(std::none_of(direct.plan.passes.front().bindings.begin(),direct.plan.passes.front().bindings.end(),[](const Binding& x){return x.binding==6;}));
        REQUIRE(std::none_of(direct.plan.passes.back().bindings.begin(),direct.plan.passes.back().bindings.end(),[](const Binding& x){return x.binding==7||x.binding==8||x.binding==9;}));
        for(const auto& pass:direct.plan.passes)for(const auto& bind:pass.bindings)REQUIRE(bind.resource!=direct_history.source);
        direct.plan.buffers[direct_history.destination].handle=(VkBuffer)103;
        direct.history_sampler=(VkSampler)201;
        direct.history_views[0]=(VkImageView)202;
        direct.history_views[1]=(VkImageView)203;
        direct.record_pending=false;
        init_clear_passes(&direct);
        unsigned planar_dispatches=dispatches,planar_fills=fills,planar_updates=updates,planar_dependencies=dependencies;
        dispatches=fills=updates=dependencies=network_index=0;
        const auto planar_total=expected_total_dispatches;
        expected_total_dispatches=193;
        context=&direct;
        REQUIRE(nrvk_backend_frame(&direct,cb,&io.v3)==0);
        REQUIRE(dispatches==193&&network_index==193&&updates==1);
        REQUIRE(std::filesystem::path(direct.image_tail16_spv).filename()==
                    "9d188d72edcce7730d5640d0294c5cfc4d8a08448d4a4a6789ee15aa1e8d9e86__k4-host-image-tail-f1-h1.spv");
        REQUIRE(port_network_bridge_backend_submit_result(&direct,(VkFence)1,VK_SUCCESS)==0&&direct.history_bank==1);
        direct.image_tail16.handle=(VkPipeline)1001;
        dispatches=fills=updates=dependencies=network_index=0;
        io.frame_id=1;io.noise_seed=1;expected_seed=1;expected_history=true;
        io.images[4].format=VK_FORMAT_R16G16B16A16_SFLOAT;
        use_half_output=true;
        REQUIRE(nrvk_backend_frame(&direct,cb,&io.v3)==0);
        REQUIRE(dispatches==193&&network_index==193&&updates==1);
        io.frame_id=0;io.noise_seed=0;expected_seed=0;expected_history=false;
        io.images[4].format=VK_FORMAT_R32G32B32A32_SFLOAT;
        use_half_output=false;
        std::cout<<"WAVE3_TAIL_PASS actual recorder RGBA16F uses frozen f1-h1\n";
        context=&b;
        expected_total_dispatches=planar_total;
        dispatches=planar_dispatches;fills=planar_fills;updates=planar_updates;dependencies=planar_dependencies;network_index=193;

        const auto check_fallback=[&](const NRGeometry& geometry,bool diagnostic,bool direct_expected) {
            REQUIRE(_putenv_s("NR_DIAGNOSTIC_DEBUG",diagnostic?"1":"0")==0);
            auto frozen=original;
            REQUIRE(route_frozen(frozen,geometry,argv[1])==direct_expected);
            const bool k6_active = !diagnostic;
            const bool single_reflection_safe = geometry.padded.w <= 2u * geometry.network.w - 1u && geometry.padded.h <= 2u * geometry.network.h - 1u;
            const bool exact_720 = (geometry.network == NRSize{1280,720});
            NRVK_Backend fallback;
            fallback.geometry=geometry;
            route_production_plan(&fallback,original,argv[1]);
            REQUIRE(fallback.direct_images==direct_expected);
            if (!k6_active) {
                check_combo_routes(frozen,fallback.plan,false,exact_720);
                check_expand_routes(frozen,fallback.plan,false);
                check_k4_routes(frozen,fallback.plan,false,false);
                check_k5_routes(frozen,fallback.plan,false,false,false);
                check_k6_routes(frozen,fallback.plan,false);
            } else {
                auto combo_step = frozen;
                route_combo4(combo_step, geometry, direct_expected);
                check_combo_routes(frozen, combo_step, true, exact_720);
                auto expand_step = combo_step;
                route_expand(expand_step, geometry, direct_expected);
                check_expand_routes(combo_step, expand_step, true);
                auto k4_step = expand_step;
                std::string tail16_tmp = direct_expected ? (std::filesystem::path(k4_step.passes.at(192).spv).parent_path() / "10b0daf462ba26c4c8ab9abaa83a94b03cf3dcad635d8cec48e1603369cdb45a__host-image-tail-f1-h1.spv").string() : std::string{};
                route_k4(k4_step, geometry, direct_expected, tail16_tmp);
                check_k4_routes(expand_step, k4_step, true, direct_expected);
                auto k5_step = k4_step;
                route_k5(k5_step, geometry, direct_expected);
                check_k5_routes(k4_step, k5_step, true, direct_expected, single_reflection_safe);
                check_k6_routes(k5_step, fallback.plan, true);
            }
        };
        check_fallback(b.geometry,true,false);
        check_fallback(nr_geometry({1280,720},{640,360},{2560,1440}),false,false);
        check_fallback(nr_geometry({1920,1080},{1280,720},{1920,1080}),false,false);
        check_fallback(nr_geometry({1920,1080},{1920,1080},{1920,1080}),false,true);
        check_fallback(nr_geometry({1720,720},{1720,720},{1720,720}),false,true);
        check_fallback(nr_geometry({160,160},{160,160},{160,160}),false,true);
        REQUIRE(_putenv_s("NR_DIAGNOSTIC_DEBUG","0")==0);
        std::cout<<"K4_ROUTE_PASS Front sampler2D + 6 f02 all48 LCOL + 8 Contract local256 + Tail MMA+History (36480B)\n";
        std::cout<<"K5_ROUTE_PASS 84 Wave3 (1 Front3A + 7 C64 + 44 Track1[2x1A+42x1B] + 16 SplitL0(gy=8) + 16 SplitL2-4B) + 15 K4 = 99 modified vs K2; boundary 38,39,150,151 intact\n";
        std::cout<<"K6_ROUTE_PASS 35 Wave5 (7 W5-1 C64 + 14 W5-2B f05 + 14 W5-3 f04 mlocal) over K5 = 99 modified vs K2; boundary 38,39,150,151 intact\n";
        std::cout<<"WAVE4_ROUTE_PASS eight replacements vs COMBO4, both RGBA formats recorded 193; all push and bindings checked; four fallback routes identical\n";

        uint32_t deps0=dependencies;REQUIRE(nrvk_backend_frame(&b,cb,&io.v3)==-7&&dispatches==expected_total_dispatches);
        REQUIRE(port_network_bridge_backend_submit_result(&b,VK_NULL_HANDLE,VK_SUCCESS)==-1&&b.record_pending&&b.history_bank==0);
        REQUIRE(port_network_bridge_backend_submit_result(&b,(VkFence)1,VK_SUCCESS)==0&&b.history_bank==1);
        io.frame_id=1;io.noise_seed=1;expected_seed=1;fence_status=VK_NOT_READY;REQUIRE(nrvk_backend_frame(&b,cb,&io.v3)==-7&&dispatches==expected_total_dispatches);
        fence_status=VK_SUCCESS;dispatches=fills=copies=updates=dependencies=network_index=0;
        views[2]=(VkImageView)3;io.images[2].image=(VkImage)3;expected_depth=true;
        expected_history=true;
        REQUIRE(nrvk_backend_frame(&b,cb,&io.v3)==0);REQUIRE(dispatches==expected_total_dispatches&&network_index==b.plan.passes.size()&&fills==clear_count&&copies==0&&updates==1&&dependencies==deps0);
        REQUIRE(port_network_bridge_backend_submit_result(&b,VK_NULL_HANDLE,VK_ERROR_DEVICE_LOST)==0);REQUIRE(b.committed_frame==0&&b.history_bank==1&&!b.record_pending);
        for(const auto& test:std::vector<std::pair<NRSize,uint32_t>>{{{1280,720},360},{{1920,1080},480},{{1707,960},540},{{2560,1440},720},{{1114,626},0},{{3840,2160},0}}){
            NRSize render=test.first,network=nr_network_size(render,test.second);b.geometry=nr_geometry(render,network,render);b.plan=original;reshape_plan(b.plan,b.geometry);share_production_inputs(b.plan,b.geometry);route_production_history(b.plan,b.geometry,argv[1]);route_window_union(b.plan,argv[1]);init_clear_passes(&b);
            b.plan.buffers[b.pre].handle=(VkBuffer)101;b.plan.buffers[b.output].handle=(VkBuffer)102;b.history_bank=0;
            b.resample.handle=(VkBuffer)1;b.resample.bytes=uint64_t(render.w)*network.h*24;b.history_committed=false;b.last_network_fence=VK_NULL_HANDLE;
            params.render_width=render.w;params.render_height=render.h;params.output_width=render.w;params.output_height=render.h;params.reset_history=0;
            io.nrb_controls.input_height=test.second;io.model_controls[9]=float(network.w);io.model_controls[10]=float(network.h);io.frame_id=100;io.control_epoch=9;
            for(auto& im:io.images){im.extent={render.w,render.h};im.valid_rect={{0,0},{render.w,render.h}};}
            expected_total_dispatches=uint32_t(b.plan.passes.size())+(network==render?2:4);
            dispatches=fills=copies=updates=dependencies=network_index=0;expected_history=false;
            REQUIRE(nrvk_backend_frame(&b,cb,&io.v3)==0&&dispatches==expected_total_dispatches&&network_index==b.plan.passes.size()&&copies==0);
            REQUIRE(port_network_bridge_backend_submit_result(&b,(VkFence)1,VK_SUCCESS)==0);
            ++io.frame_id;dispatches=fills=copies=updates=dependencies=network_index=0;expected_history=true;
            REQUIRE(nrvk_backend_frame(&b,cb,&io.v3)==0&&copies==0);REQUIRE(port_network_bridge_backend_submit_result(&b,(VkFence)1,VK_SUCCESS)==0);
            // Epoch changes and frame gaps invalidate reads while still committing
            // the freshly written alternate bank only after a successful submit.
            ++io.control_epoch;io.frame_id+=3;dispatches=fills=copies=updates=dependencies=network_index=0;expected_history=false;unsigned old_bank=b.history_bank;
            REQUIRE(nrvk_backend_frame(&b,cb,&io.v3)==0&&copies==0&&b.history_bank==old_bank);
            REQUIRE(port_network_bridge_backend_submit_result(&b,(VkFence)1,VK_SUCCESS)==0&&b.history_bank==(old_bank^1));
            ++io.frame_id;params.reset_history=1;dispatches=fills=copies=updates=dependencies=network_index=0;expected_history=false;
            REQUIRE(nrvk_backend_frame(&b,cb,&io.v3)==0&&copies==0);REQUIRE(port_network_bridge_backend_submit_result(&b,(VkFence)1,VK_SUCCESS)==0);
        }
        std::cout<<"CPU_SHARED_PASS production F21 prefix=pre; post omitted; old/new disjoint; zero history copies; one controls update; only successful submit flips role; epoch/gap/reset invalidation; direct private plan preserved\n";
        std::cout<<"CPU_ENTRY_PASS probe/hash/basicVMM frozen;"<<expected_total_dispatches<<" dispatches=2 bridge+"<<b.plan.passes.size()<<" network, "<<clear_count<<" fills, "<<deps0<<" memory dependencies/frame; SR2560x1440 with native720 MVLowRes; optional depth controls11; RGBA32F NR; previous-fence gating; submit failure preserves committed history; Vulkan loader/GPU not used\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<" last_error="<<port_network_bridge_backend_last_error()<<"\n";return 1;}
}
