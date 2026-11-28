#include "host_modules.h"
#include "guidance_contract.h"
#include "magpie_shaders.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdio>

using Microsoft::WRL::ComPtr;
namespace
{
bool Compile(const char* source, size_t length, const char* entry)
{
    ComPtr<ID3DBlob> shader, errors;
    const auto result = D3DCompile(source, length, entry, nullptr, nullptr, entry,
        "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &shader, &errors);
    if (FAILED(result))
    {
        if (errors) std::fwrite(errors->GetBufferPointer(), 1, errors->GetBufferSize(), stderr);
        return false;
    }
    std::printf("%s original HLSL CPU compile: PASS (%zu bytes)\n", entry, shader->GetBufferSize());
    return true;
}
}

int main()
{
    using namespace optihost::guidance;
    int color = 0, otherColor = 0;
    const Identity a{42, 1280, 720, &color};
    if (!IsCoherent(a, a) || IsCoherent(a, {43, 1280, 720, &color}) ||
        IsCoherent(a, {42, 2560, 1440, &color}) ||
        IsCoherent(a, {42, 1280, 720, &otherColor}) || IsCoherent({}, {})) return 1;
    // This is the SDK's scene-history rule: older upper bits alone are not a cut.
    if (SceneChanged(0) || SceneChanged(0x10) || !SceneChanged(1) || !SceneChanged(8)) return 2;
    auto module = optihost::CreateGuidanceModule();
    if (!module || !module->RequiresCompletion()) return 3;
    optihost::Frame frame{};
    if (module->Complete(frame, nullptr, 0)) return 4; // A stale/unproduced frame is never complete.
    std::puts("frame identity, stale-frame rejection and SDK SCD history contract: PASS");
    if (!Compile(PREPARE_INPUT_HLSL, sizeof(PREPARE_INPUT_HLSL), "Prepare") ||
        !Compile(DENSIFY_HLSL, sizeof(DENSIFY_HLSL), "Densify")) return 5;
    std::puts("No D3D device, model, GPU dispatch, capture, game, or shared lock was opened.");
    return 0;
}
