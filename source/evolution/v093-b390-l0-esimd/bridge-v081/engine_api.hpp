#pragma once
#include <windows.h>
#include <cstdint>
#include <cstddef>

class Engine;
struct EngineFrame {
    const float* color;
    const float* motion;
    const float* depth;
    float* output;
    unsigned pitch;
    unsigned seed;
    bool keep_alpha;
    float controls[20];
    bool io16;
};
Engine* engine_open(LUID luid,const char* manifest,int ordinal);
void engine_close(Engine*);
void engine_configure(Engine&,unsigned width,unsigned height,unsigned padded_width,unsigned padded_height);
void* engine_import(Engine&,HANDLE,std::size_t bytes);
double engine_execute(Engine&,const EngineFrame&);
bool engine_attach_fences(Engine&,HANDLE prepared_fence,HANDLE network_done_fence);
void engine_submit_gpu_sync(Engine&,const EngineFrame&,uint64_t fence_value,unsigned slot);
double engine_read_slot_ms(Engine&,unsigned slot);
void engine_drain(Engine&);
const char* engine_profile(const Engine&);
const char* engine_build_id(const Engine&);
unsigned engine_plan_check(const char* manifest,unsigned width,unsigned height);
