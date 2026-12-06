#pragma once

#include "configurator/ConfigTypes.hpp"

namespace f1_pulse::config::test
{
inline constexpr uint64_t GiB = 1024ULL * 1024 * 1024;

struct ConfigFixture
{
    ModelInfo model{.path = "model.gguf",
                    .file_bytes = 5 * GiB,
                    .version = 3,
                    .architecture = "llama",
                    .training_context = 8192,
                    .layer_count = {},
                    .file_type = {}};
    HardwareInfo hardware;
    BackendInfo backend;

    ConfigFixture()
    {
        hardware.effective_available_ram = 16 * GiB;
        hardware.effective_logical_cores = 12;
        hardware.effective_physical_cores = 6;
        backend.devices.push_back({DeviceKind::DedicatedGpu, "GPU", 12 * GiB, 16 * GiB});
    }
};
} // namespace f1_pulse::config::test
