#pragma once

#include <string>
#include <vector>

namespace ariamist {
void BindDeviceShare();
#if ARIAMIST_DESKTOP
std::vector<std::string> LocalAddresses();
#endif
} // namespace ariamist
