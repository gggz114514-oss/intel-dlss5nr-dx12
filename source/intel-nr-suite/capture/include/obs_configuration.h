#pragma once
#include "capture_settings.h"
#include <string>

namespace optihost {
struct ObsWindowIdentity {
    std::wstring title, windowClass, executable;
};
std::string BuildObsScene(const ObsWindowIdentity&, const ObsInputPlan&);
bool WriteObsConfiguration(const std::wstring& obsRoot, const ObsWindowIdentity&,
                           const ObsInputPlan&, unsigned fps, unsigned adapterIndex);
}
