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
};
Engine* engine_open(LUID luid,const char* manifest,int ordinal);
void engine_close(Engine*);
void engine_configure(Engine&,unsigned width,unsigned height,unsigned padded_width,unsigned padded_height);
void* engine_import(Engine&,HANDLE,std::size_t bytes);
double engine_execute(Engine&,const EngineFrame&);
void engine_drain(Engine&);
unsigned engine_plan_check(const char* manifest,unsigned width,unsigned height);
