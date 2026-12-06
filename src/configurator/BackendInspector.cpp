#include "BackendInspector.hpp"
#include "BackendInspectorDetail.hpp"
#include "ResourceBudget.hpp"

#include "ggml-backend.h"

#include <algorithm>
#include <exception>
#include <string_view>

#ifdef F1_CONFIG_VULKAN
#include <vulkan/vulkan.h>

#include <cstdio>
#include <limits>
#include <memory>
#include <type_traits>
#endif

namespace f1_pulse::config
{
namespace
{
#ifdef F1_CONFIG_VULKAN
struct VulkanEvidence
{
    std::string pci_id;
    bool dedicated;
    std::optional<uint64_t> free_bytes;
};

auto has_extension(const std::vector<VkExtensionProperties>& extensions, std::string_view name) -> bool
{
    return std::ranges::any_of(extensions, [name](const auto& ext) { return name == ext.extensionName; });
}

auto vulkan_free_bytes(VkPhysicalDevice device) -> std::optional<uint64_t>
{
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{};
    budget.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
    VkPhysicalDeviceMemoryProperties2 properties{};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
    properties.pNext = &budget;
    vkGetPhysicalDeviceMemoryProperties2(device, &properties);
    std::optional<uint64_t> free;
    for (uint32_t i = 0; i < properties.memoryProperties.memoryHeapCount; ++i)
    {
        const auto& heap = properties.memoryProperties.memoryHeaps[i];
        if ((heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) == 0)
        {
            continue;
        }
        const auto cap = std::min(heap.size, budget.heapBudget[i]);
        const auto usage = budget.heapUsage[i];
        const auto remaining = cap > usage ? cap - usage : 0;
        if (remaining > std::numeric_limits<uint64_t>::max() - free.value_or(0))
        {
            return {};
        }
        free = free.value_or(0) + remaining;
    }
    return free;
}

auto inspect_vulkan_devices() -> std::vector<VulkanEvidence>
{
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo create{};
    create.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    create.pApplicationInfo = &app;
    VkInstance handle{};
    if (vkCreateInstance(&create, nullptr, &handle) != VK_SUCCESS)
    {
        return {};
    }
    const auto destroy = [](VkInstance instance) { vkDestroyInstance(instance, nullptr); };
    const std::unique_ptr<std::remove_pointer_t<VkInstance>, decltype(destroy)> instance(handle, destroy);
    uint32_t count{};
    if (vkEnumeratePhysicalDevices(instance.get(), &count, nullptr) != VK_SUCCESS || count == 0)
    {
        return {};
    }
    std::vector<VkPhysicalDevice> physical(count);
    if (vkEnumeratePhysicalDevices(instance.get(), &count, physical.data()) != VK_SUCCESS)
    {
        return {};
    }
    physical.resize(count);
    std::vector<VulkanEvidence> evidence;
    for (const auto device : physical)
    {
        uint32_t extension_count{};
        if (vkEnumerateDeviceExtensionProperties(device, nullptr, &extension_count, nullptr) != VK_SUCCESS ||
            extension_count == 0)
        {
            continue;
        }
        std::vector<VkExtensionProperties> extensions(extension_count);
        if (vkEnumerateDeviceExtensionProperties(device, nullptr, &extension_count, extensions.data()) != VK_SUCCESS)
        {
            continue;
        }
        extensions.resize(extension_count);
        if (!has_extension(extensions, VK_EXT_PCI_BUS_INFO_EXTENSION_NAME))
        {
            continue;
        }
        VkPhysicalDevicePCIBusInfoPropertiesEXT pci{};
        pci.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT;
        VkPhysicalDeviceProperties2 properties{};
        properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        properties.pNext = &pci;
        vkGetPhysicalDeviceProperties2(device, &properties);
        char id[32]{};
        std::snprintf(id, sizeof(id), "%04x:%02x:%02x.%x", pci.pciDomain, pci.pciBus, pci.pciDevice, pci.pciFunction);
        const auto dedicated = properties.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
        const auto free = dedicated && has_extension(extensions, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME)
                              ? vulkan_free_bytes(device)
                              : std::nullopt;
        evidence.push_back({id, dedicated, free});
    }
    return evidence;
}
#endif

struct Inventory
{
    BackendInfo facts;
    std::vector<ggml_backend_dev_t> handles;
};

auto collect_devices() -> Inventory
{
    try
    {
        Inventory inventory;
#ifdef F1_CONFIG_VULKAN
        std::optional<std::vector<VulkanEvidence>> vulkan;
#endif
        for (std::size_t i = 0, count = ggml_backend_dev_count(); i < count; ++i)
        {
            const auto device = ggml_backend_dev_get(i);
            if (device == nullptr)
            {
                inventory.facts.devices.push_back({DeviceKind::Other, "Unknown device"});
                inventory.handles.push_back(nullptr);
                continue;
            }
            const auto type = ggml_backend_dev_type(device);
            const auto* name = ggml_backend_dev_name(device);
            RawDeviceReading reading{DeviceKind::Other, name == nullptr ? "Unknown device" : name, {}, {}};
#ifdef F1_CONFIG_VULKAN
            const auto registry = type == GGML_BACKEND_DEVICE_TYPE_GPU ? ggml_backend_dev_backend_reg(device) : nullptr;
#endif
            if (type == GGML_BACKEND_DEVICE_TYPE_CPU)
            {
                reading.kind = DeviceKind::Cpu;
            }
            else if (type == GGML_BACKEND_DEVICE_TYPE_IGPU)
            {
                reading.kind = DeviceKind::SharedGpu;
            }
#ifdef F1_CONFIG_VULKAN
            else if (registry != nullptr && std::string_view(ggml_backend_reg_name(registry)) == "Vulkan")
            {
                if (!vulkan)
                {
                    vulkan = inspect_vulkan_devices();
                }
                ggml_backend_dev_props properties{};
                ggml_backend_dev_get_props(device, &properties);
                reading.total_bytes = properties.memory_total;
                // The pin may report heap size as free VRAM and label a non-integrated fallback device GPU.
                if (const auto* id = properties.device_id; id != nullptr)
                {
                    const auto matches_id = [id](const VulkanEvidence& entry) { return entry.pci_id == id; };
                    const auto evidence = std::ranges::find_if(*vulkan, matches_id);
                    if (evidence != vulkan->end() && evidence->dedicated &&
                        std::ranges::count_if(*vulkan, matches_id) == 1)
                    {
                        // The pinned Vulkan host buffer allocates on device 0 of this registry.
                        const auto host_buffer_device =
                            ggml_backend_reg_dev_count(registry) != 0 ? ggml_backend_reg_dev_get(registry, 0) : nullptr;
                        reading.kind = detail::classify_dedicated_vulkan_device(device, host_buffer_device);
                        if (reading.kind == DeviceKind::DedicatedGpu && evidence->free_bytes &&
                            properties.memory_free <= properties.memory_total)
                        {
                            reading.free_bytes = std::min<uint64_t>(*evidence->free_bytes, properties.memory_free);
                            reading.free_is_trustworthy = true;
                        }
                    }
                }
            }
#endif
            inventory.facts.devices.push_back(normalize_device(reading));
            inventory.handles.push_back(device);
        }
        return inventory;
    }
    catch (const std::exception&)
    {
        return {{{{DeviceKind::Other, "Backend inventory unavailable"}}}, {}};
    }
}
} // namespace

auto normalize_device(const RawDeviceReading& reading) -> BackendDevice
{
    const auto total = reading.total_bytes.value_or(0) == 0 ? std::nullopt : reading.total_bytes;
    const auto free = reading.kind == DeviceKind::DedicatedGpu && reading.free_is_trustworthy && total &&
                              reading.free_bytes && *reading.free_bytes <= *total
                          ? reading.free_bytes
                          : std::nullopt;
    return {reading.kind, reading.name, free, total};
}

auto inspect_backends() -> BackendInfo
{
    return collect_devices().facts;
}

auto verified_full_gpu_device(uint64_t required) -> std::expected<ggml_backend_device*, GpuReason>
{
    const auto inventory = collect_devices();
    const auto gpu = assess_gpu_budget(inventory.facts, required);
    if (!gpu.device_index)
    {
        return std::unexpected(gpu.device_index.error());
    }
    return inventory.handles[*gpu.device_index];
}
} // namespace f1_pulse::config
