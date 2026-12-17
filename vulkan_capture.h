// Headless ParaLLEl-RDP frontend for this core's v1 negotiation and v5 image interface.
// One synchronous frame in flight. No surface, swapchain, window, or Vulkan SDK required.
#include <libretro_vulkan.h>
#include <mutex>

namespace vkhost {
static retro_hw_render_callback hw{};
static retro_hw_render_context_negotiation_interface_vulkan negotiation{};
static retro_hw_render_interface_vulkan api{};
static retro_vulkan_image image{};
static HMODULE loader;
static mutex queueMutex;
static VkCommandPool pool;
static VkCommandBuffer command;
static VkBuffer buffer;
static VkDeviceMemory memory;
static void *mapped;
static constexpr unsigned capacity = 2048*2048*4;

static void check(VkResult result) {
    require(result==VK_SUCCESS, "Vulkan error " + to_string(result));
}
template<class F> F proc(const char *name) {
    auto fn = (F)GetProcAddress(loader,name);
    require(fn!=nullptr, string("Missing Vulkan loader entry: ")+name);
    return fn;
}
#define VK(fn) proc<PFN_vk##fn>("vk" #fn)

static bool environment(unsigned cmd, void *data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER:
        *(unsigned*)data = RETRO_HW_CONTEXT_VULKAN; return true;
    case RETRO_ENVIRONMENT_SET_HW_RENDER:
        hw = *(retro_hw_render_callback*)data;
        return hw.context_type == RETRO_HW_CONTEXT_VULKAN;
    case RETRO_ENVIRONMENT_SET_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE:
        if (((retro_hw_render_context_negotiation_interface*)data)->interface_type !=
            RETRO_HW_RENDER_CONTEXT_NEGOTIATION_INTERFACE_VULKAN) return false;
        negotiation = *(retro_hw_render_context_negotiation_interface_vulkan*)data;
        return true;
    case RETRO_ENVIRONMENT_GET_HW_RENDER_INTERFACE:
        *(const retro_hw_render_interface_vulkan**)data = api.device ? &api : nullptr;
        return api.device != nullptr;
    default: return false;
    }
}

static void start() {
    require(hw.context_type==RETRO_HW_CONTEXT_VULKAN && hw.context_reset &&
            negotiation.create_device && negotiation.get_application_info, "Core did not negotiate Vulkan");
    loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    require(loader != nullptr, "Vulkan loader unavailable");
    api.interface_type = RETRO_HW_RENDER_INTERFACE_VULKAN;
    api.interface_version = RETRO_HW_RENDER_INTERFACE_VULKAN_VERSION;
    api.get_instance_proc_addr = VK(GetInstanceProcAddr);
    api.get_device_proc_addr = VK(GetDeviceProcAddr);
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = negotiation.get_application_info();
    check(VK(CreateInstance)(&ci,nullptr,&api.instance));
    retro_vulkan_context ctx{};
    VkPhysicalDeviceFeatures features{};
    require(negotiation.create_device(&ctx,api.instance,nullptr,VK_NULL_HANDLE,api.get_instance_proc_addr,
                                      nullptr,0,nullptr,0,&features), "Core Vulkan device creation failed");
    api.gpu = ctx.gpu;
    api.device = ctx.device;
    api.queue = ctx.queue;
    api.queue_index = ctx.queue_family_index;
    api.get_sync_index = [](void*){ return 0u; };
    api.get_sync_index_mask = [](void*){ return 1u; };
    api.wait_sync_index = [](void*){}; // readFrame completes all transfers before returning
    api.lock_queue = [](void*){ queueMutex.lock(); };
    api.unlock_queue = [](void*){ queueMutex.unlock(); };
    api.set_image = [](void*, const retro_vulkan_image *src, uint32_t n, const VkSemaphore*, uint32_t family){
        require(src && !n && (family==VK_QUEUE_FAMILY_IGNORED || family==api.queue_index),
                "Unsupported Vulkan image synchronization");
        image = *src;
    };
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.queueFamilyIndex = api.queue_index;
    check(VK(CreateCommandPool)(api.device,&pi,nullptr,&pool));
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = pool;
    ai.commandBufferCount = 1;
    check(VK(AllocateCommandBuffers)(api.device,&ai,&command));
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = capacity;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    check(VK(CreateBuffer)(api.device,&bi,nullptr,&buffer));
    VkMemoryRequirements req;
    VK(GetBufferMemoryRequirements)(api.device,buffer,&req);
    VkPhysicalDeviceMemoryProperties props;
    VK(GetPhysicalDeviceMemoryProperties)(api.gpu,&props);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    const unsigned flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    unsigned i = 0;
    for (; i<props.memoryTypeCount; ++i)
        if ((req.memoryTypeBits & (1u<<i)) && (props.memoryTypes[i].propertyFlags & flags)==flags) break;
    require(i<props.memoryTypeCount, "No coherent staging memory");
    alloc.memoryTypeIndex = i;
    check(VK(AllocateMemory)(api.device,&alloc,nullptr,&memory));
    check(VK(BindBufferMemory)(api.device,buffer,memory,0));
    check(VK(MapMemory)(api.device,memory,0,capacity,0,&mapped));
    hw.context_reset();
}

static void readFrame() {
    require(image.create_info.image && image.create_info.format==VK_FORMAT_R8G8B8A8_UNORM &&
            image.image_layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && pixels.size()*4<=capacity,
            "Unsupported ParaLLEl-RDP scanout");
    check(VK(ResetCommandPool)(api.device,pool,0));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(VK(BeginCommandBuffer)(command,&begin));
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.image = image.create_info.image;
    b.subresourceRange = image.create_info.subresourceRange;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.oldLayout = image.image_layout;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    VK(CmdPipelineBarrier)(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                           0,0,nullptr,0,nullptr,1,&b);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    copy.imageExtent = {width,height,1};
    VK(CmdCopyImageToBuffer)(command,b.image,b.newLayout,buffer,1,&copy);
    swap(b.oldLayout,b.newLayout);
    b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    VK(CmdPipelineBarrier)(command,VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,1,&b);
    check(VK(EndCommandBuffer)(command));
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    {
        lock_guard<mutex> lock(queueMutex);
        check(VK(QueueSubmit)(api.queue,1,&submit,VK_NULL_HANDLE));
        check(VK(QueueWaitIdle)(api.queue));
    }
    auto rgba = (const uint32_t*)mapped;
    for (size_t i=0;i<pixels.size();++i) {
        uint32_t v = rgba[i];
        pixels[i] = (v&0xff00) | ((v&255)<<16) | ((v>>16)&255);
    }
}
static void stop() {
    check(VK(DeviceWaitIdle)(api.device));
    if (hw.context_destroy) hw.context_destroy();
    if (negotiation.destroy_device) negotiation.destroy_device();
    VK(UnmapMemory)(api.device,memory);
    VK(DestroyBuffer)(api.device,buffer,nullptr);
    VK(FreeMemory)(api.device,memory,nullptr);
    VK(DestroyCommandPool)(api.device,pool,nullptr);
    VK(DestroyDevice)(api.device,nullptr);
    VK(DestroyInstance)(api.instance,nullptr);
    FreeLibrary(loader);
}
#undef VK
}
