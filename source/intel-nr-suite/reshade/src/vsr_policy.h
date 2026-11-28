#pragma once
#include <cstdint>
namespace optihost
{
constexpr bool VsrIsUpscale(uint32_t inputWidth, uint32_t inputHeight, uint32_t outputWidth, uint32_t outputHeight)
{
    return inputWidth != 0 && inputHeight != 0 && inputWidth <= outputWidth && inputHeight <= outputHeight &&
           (inputWidth < outputWidth || inputHeight < outputHeight);
}
}
