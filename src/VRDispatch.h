#pragma once

#include <cstdint>
#include <functional>
#include <mutex>

namespace CCA::VRDispatch
{
void Install(std::uint32_t skseVersion, std::recursive_mutex &stateLock);
// AE and VR without RaceMenu use the original SKSE task path.
bool Queue(std::function<void()> operation);
void Cancel();
} // namespace CCA::VRDispatch
