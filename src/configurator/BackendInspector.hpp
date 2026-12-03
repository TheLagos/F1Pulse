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
// The registry owns the returned device. Full offload requires a fresh budget that fits the estimate.
auto verified_full_gpu_device(uint64_t required) -> std::expected<ggml_backend_device*, GpuReason>;
} // namespace f1_pulse::config
