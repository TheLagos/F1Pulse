#include "BackendInspector.hpp"

namespace f1_pulse::config
{
auto normalize_device(const RawDeviceReading&) -> BackendDevice
{
    return {};
}

auto inspect_backends() -> BackendInfo
{
    return {};
}
} // namespace f1_pulse::config
