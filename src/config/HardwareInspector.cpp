#include "HardwareInspector.hpp"

namespace f1_pulse::config
{
auto effective_ram(std::optional<uint64_t>, std::span<const CgroupMemoryReading>) -> Result<uint64_t>
{
    return std::unexpected(ConfigError{ConfigCode::NotImplemented});
}

auto inspect_hardware() -> HardwareInfo
{
    return {};
}
} // namespace f1_pulse::config
