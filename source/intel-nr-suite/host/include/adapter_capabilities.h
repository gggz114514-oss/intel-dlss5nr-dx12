#pragma once

#include <windows.h>

namespace optihost
{
void LogIntelAdapterCapabilities(LUID adapterLuid, void (*log)(const char*, ...));
}