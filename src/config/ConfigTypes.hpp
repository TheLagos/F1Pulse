#pragma once

#include "ai/IAIEngine.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace f1_pulse::config
{
inline constexpr uint32_t MinContext = 1024;
inline constexpr uint32_t MaxContext = 4096;
inline constexpr uint32_t MaxThreads = 8;

enum class DeviceKind
{
    Cpu,
    DedicatedGpu,
    SharedGpu,
    Other,
};

struct HardwareInfo
{
    std::optional<std::string> cpu_name{};
    std::optional<uint32_t> logical_cores{};
    std::optional<uint32_t> effective_logical_cores{};
    std::optional<uint32_t> effective_physical_cores{};
    std::optional<uint64_t> host_total_ram{};
    std::optional<uint64_t> host_available_ram{};
    std::optional<uint64_t> process_memory_limit{};
    std::optional<uint64_t> process_memory_usage{};
    std::optional<uint64_t> effective_available_ram{};
};

struct BackendDevice
{
    DeviceKind kind{DeviceKind::Other};
    std::string name;
    std::optional<uint64_t> free_bytes{};
    std::optional<uint64_t> total_bytes{};
};

struct BackendInfo
{
    std::vector<BackendDevice> devices;
};

struct ModelInfo
{
    std::filesystem::path path;
    uint64_t file_bytes{};
    uint32_t version{};
    std::string architecture;
    std::optional<uint32_t> training_context{};
    std::optional<uint32_t> layer_count{};
    std::optional<uint32_t> file_type{};
};

enum class GpuMode
{
    Cpu,
    FullGpu,
};

struct UserPreferences
{
    std::optional<uint32_t> context{};
    std::optional<uint32_t> threads{};
    std::optional<GpuMode> gpu_mode{};
};

struct MemoryBudget
{
    uint64_t available{};
    uint64_t reserve{};
    uint64_t budget{};
};

enum class GpuReason
{
    Fits,
    NoAccelerator,
    UnknownVram,
    SharedMemory,
    MultipleDevices,
    InsufficientVram,
    UnverifiedAccelerator,
};

struct ResourceAssessment
{
    MemoryBudget ram;
    uint64_t required{};
    std::optional<MemoryBudget> vram{};
    GpuReason gpu_reason{GpuReason::NoAccelerator};
};

struct ConfigurationResult
{
    ai::EngineConfig config;
    GpuMode mode{GpuMode::Cpu};
    ResourceAssessment resources;
    bool topology_unknown{};
};

enum class ConfigCode
{
    NotImplemented,
    InvalidPath,
    InvalidModel,
    UnsupportedModel,
    UnknownResources,
    InsufficientResources,
    ArithmeticOverflow,
    InvalidOverride,
};

struct ConfigError
{
    ConfigCode code;
    std::string message{};
    std::optional<MemoryBudget> memory{};
    std::optional<uint64_t> required{};
    std::optional<uint64_t> shortfall{};
};

template <typename T> using Result = std::expected<T, ConfigError>;
} // namespace f1_pulse::config
