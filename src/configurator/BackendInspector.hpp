#pragma once

#include "ConfigTypes.hpp"

struct ggml_backend_device;

namespace f1_pulse::config
{
struct RawDeviceReading
{
    DeviceKind kind;
    std::string name;
    std::optional<uint64_t> free_bytes;
    std::optional<uint64_t> total_bytes;
    bool free_is_trustworthy{};
};

auto normalize_device(const RawDeviceReading& reading) -> BackendDevice;
auto inspect_backends() -> BackendInfo;
// The registry owns the returned device. An empty result means full offload is unverified.
auto verified_full_gpu_device() -> ggml_backend_device*;
} // namespace f1_pulse::config
