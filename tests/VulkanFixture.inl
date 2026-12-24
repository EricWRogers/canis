// Allocate real runtime-owned images on the adapter selected by the player.
// Read a final image only at teardown. The production path never maps pixels.
namespace Fake
{
XrGraphicsBindingVulkanKHR binding{};
struct Allocation
{
    VkImage image{};
    VkDeviceMemory memory{};
};
std::map<XrSwapchain, Allocation> allocations;
void Success(VkResult result)
{
    Require(result == VK_SUCCESS, "Vulkan fixture failed");
}
uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags flags)
{
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(binding.physicalDevice, &props);
    for (unsigned i = 0; i < props.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & flags) == flags)
            return i;
    throw std::runtime_error("Missing Vulkan memory type");
}
void Allocate(XrSwapchain chain, const XrSwapchainCreateInfo &info)
{
    auto &a = allocations[chain];
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = VkFormat(info.format);
    image.extent = {info.width, info.height, 1};
    image.mipLevels = image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    Success(vkCreateImage(binding.device, &image, nullptr, &a.image));
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(binding.device, a.image, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = MemoryType(req.memoryTypeBits, 0);
    Success(vkAllocateMemory(binding.device, &alloc, nullptr, &a.memory));
    Success(vkBindImageMemory(binding.device, a.image, a.memory, 0));
}
void Verify(XrSwapchain chain)
{
    const auto a = allocations.at(chain);
    auto device = binding.device;
    VkQueue queue{};
    vkGetDeviceQueue(device, binding.queueFamilyIndex, binding.queueIndex, &queue);
    if (projections)
    {
        auto &eye = chains.at(chain);
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = eye.width * eye.height * 4;
        info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VkBuffer buffer{};
        Success(vkCreateBuffer(device, &info, nullptr, &buffer));
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, buffer, &req);
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = MemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                   VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkDeviceMemory memory{};
        Success(vkAllocateMemory(device, &alloc, nullptr, &memory));
        Success(vkBindBufferMemory(device, buffer, memory, 0));
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.queueFamilyIndex = binding.queueFamilyIndex;
        VkCommandPool pool{};
        Success(vkCreateCommandPool(device, &poolInfo, nullptr, &pool));
        VkCommandBufferAllocateInfo cmdInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cmdInfo.commandPool = pool;
        cmdInfo.commandBufferCount = 1;
        VkCommandBuffer cmd{};
        Success(vkAllocateCommandBuffers(device, &cmdInfo, &cmd));
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        Success(vkBeginCommandBuffer(cmd, &begin));
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = a.image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &barrier);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {unsigned(eye.width), unsigned(eye.height), 1};
        vkCmdCopyImageToBuffer(cmd, a.image, barrier.newLayout, buffer, 1, &copy);
        Success(vkEndCommandBuffer(cmd));
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        Success(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
        Success(vkQueueWaitIdle(queue));
        void *mapped{};
        Success(vkMapMemory(device, memory, 0, info.size, 0, &mapped));
        auto *pixels = static_cast<uint32_t *>(mapped);
        Require(std::any_of(pixels, pixels + info.size / 4, [&](auto p) { return p != pixels[0]; }),
                "Blank Vulkan eye");
        std::cerr << "XR fixture verified Vulkan eye pixels\n";
        vkUnmapMemory(device, memory);
        vkDestroyCommandPool(device, pool, nullptr);
        vkDestroyBuffer(device, buffer, nullptr);
        vkFreeMemory(device, memory, nullptr);
    }
    vkDestroyImage(device, a.image, nullptr);
    vkFreeMemory(device, a.memory, nullptr);
    allocations.erase(chain);
}
} // namespace Fake
XRAPI_ATTR XrResult XRAPI_CALL VkRequirements(XrInstance, XrSystemId, XrGraphicsRequirementsVulkanKHR *r)
{
    r->minApiVersionSupported = XR_MAKE_VERSION(1, 0, 0);
    r->maxApiVersionSupported = XR_MAKE_VERSION(1, 2, 0);
    return XR_SUCCESS;
}
// Reproduce the Linux SteamVR requirements even without a connected headset.
static XrResult VkNames(const char *required, uint32_t n, uint32_t *size, char *p)
{
    if (std::getenv("CANIS_TEST_XR_MISSING_EXTENSION")) required = "VK_CANIS_not_enabled";
    *size = uint32_t(std::strlen(required) + 1);
    if (n && n < *size) return XR_ERROR_SIZE_INSUFFICIENT;
    if (n) std::memcpy(p, required, *size);
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL VkInstanceNames(XrInstance, XrSystemId, uint32_t n, uint32_t *size, char *p)
{
    return VkNames("VK_KHR_external_memory_capabilities VK_KHR_get_physical_device_properties2 "
                   "VK_KHR_external_fence_capabilities VK_KHR_surface VK_KHR_external_semaphore_capabilities",
                   n, size, p);
}
XRAPI_ATTR XrResult XRAPI_CALL VkDeviceNames(XrInstance, XrSystemId, uint32_t n, uint32_t *size, char *p)
{
    return VkNames("VK_KHR_external_memory VK_KHR_external_semaphore VK_KHR_timeline_semaphore "
                   "VK_KHR_dedicated_allocation VK_KHR_get_memory_requirements2 VK_KHR_external_memory_fd "
                   "VK_KHR_external_semaphore_fd VK_KHR_image_format_list", n, size, p);
}
XRAPI_ATTR XrResult XRAPI_CALL VkAdapter(XrInstance, XrSystemId, VkInstance instance, VkPhysicalDevice *p)
{
    uint32_t n = 1;
    auto result = vkEnumeratePhysicalDevices(instance, &n, p);
    return (result == VK_SUCCESS || result == VK_INCOMPLETE) && n ? XR_SUCCESS
                                                                  : XR_ERROR_GRAPHICS_DEVICE_INVALID;
}
