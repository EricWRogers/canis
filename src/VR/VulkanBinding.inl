// Imported images remain owned by OpenXR. Use the exact queue on which
// wgpu submits, so xrReleaseSwapchainImage observes the render submission.
extern "C" bool canis_vulkan_device(WGPUDevice, uint64_t *, const char *, const char *);
extern "C" WGPUTexture canis_import_eye(WGPUDevice, uint64_t, uint32_t, uint32_t, bool);

template <class T> T XrFunction(XrInstance instance, const char *name)
{
    PFN_xrVoidFunction function{};
    Check(xrGetInstanceProcAddr(instance, name, &function), name);
    if (!function)
        throw std::runtime_error(name);
    return reinterpret_cast<T>(function);
}

XrGraphicsBindingVulkanKHR VulkanBinding(XrInstance instance, XrSystemId system)
{
    XrGraphicsRequirementsVulkanKHR limits{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
    auto requirements =
        XrFunction<PFN_xrGetVulkanGraphicsRequirementsKHR>(instance, "xrGetVulkanGraphicsRequirementsKHR");
    Check(requirements(instance, system, &limits), "Vulkan graphics requirements");
    auto extensions = [&](const char *name) {
        auto get = XrFunction<PFN_xrGetVulkanInstanceExtensionsKHR>(instance, name);
        uint32_t size{};
        Check(get(instance, system, 0, &size, nullptr), name);
        std::vector<char> names(size + 1);
        if (size)
            Check(get(instance, system, size, &size, names.data()), name);
        return names;
    };
    auto instanceNames = extensions("xrGetVulkanInstanceExtensionsKHR");
    auto deviceNames = extensions("xrGetVulkanDeviceExtensionsKHR");
    uint64_t handles[6]{};
    if (!canis_vulkan_device(WebGPU::editorDevice(), handles, instanceNames.data(), deviceNames.data()))
        throw std::runtime_error("WebGPU device lacks required OpenXR Vulkan extensions");
    const auto api = XR_MAKE_VERSION(VK_API_VERSION_MAJOR(handles[5]), VK_API_VERSION_MINOR(handles[5]), 0);
    if (api < limits.minApiVersionSupported || api > limits.maxApiVersionSupported)
        throw std::runtime_error("WebGPU Vulkan version outside OpenXR runtime range");
    XrGraphicsBindingVulkanKHR binding{XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR};
    binding.instance = reinterpret_cast<VkInstance>(handles[0]);
    binding.physicalDevice = reinterpret_cast<VkPhysicalDevice>(handles[1]);
    binding.device = reinterpret_cast<VkDevice>(handles[2]);
    binding.queueFamilyIndex = uint32_t(handles[3]);
    binding.queueIndex = uint32_t(handles[4]);
    VkPhysicalDevice expected{};
    auto get = XrFunction<PFN_xrGetVulkanGraphicsDeviceKHR>(instance, "xrGetVulkanGraphicsDeviceKHR");
    Check(get(instance, system, binding.instance, &expected), "OpenXR Vulkan adapter");
    if (expected != binding.physicalDevice)
        throw std::runtime_error("OpenXR and WebGPU selected different GPUs");
    return binding;
}
