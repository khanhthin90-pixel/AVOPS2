// Can this GPU run the vector units? Measures (1) the round trip of one tiny compute job, which every VU program
// call would pay, and (2) how fast a VU-like program runs on one GPU thread. Compare (2) with "bench 0" (VU1).
#include <cstdint>
#include "vu_probe_spv.h"
#include <vulkan/vulkan.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#define OK(x) do { if ((x) != VK_SUCCESS) { std::printf("Vulkan error at line %d\n", __LINE__); std::exit(1); } } while (0)

int main() {
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ic.pApplicationInfo = &app;
    VkInstance inst; OK(vkCreateInstance(&ic, nullptr, &inst));
    uint32_t n = 0; vkEnumeratePhysicalDevices(inst, &n, nullptr);
    if (!n) { std::printf("no Vulkan device\n"); return 1; }
    std::vector<VkPhysicalDevice> all(n); vkEnumeratePhysicalDevices(inst, &n, all.data());
    VkPhysicalDevice phys = all[0];
    VkPhysicalDeviceProperties props;
    for (auto d : all) { vkGetPhysicalDeviceProperties(d, &props); if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) { phys = d; break; } }
    vkGetPhysicalDeviceProperties(phys, &props);
    std::printf("device: %s\n", props.deviceName);
    uint32_t q = 0, family = 0; vkGetPhysicalDeviceQueueFamilyProperties(phys, &q, nullptr);
    std::vector<VkQueueFamilyProperties> fam(q); vkGetPhysicalDeviceQueueFamilyProperties(phys, &q, fam.data());
    while (family < q && !(fam[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) family++;
    const float prio = 1;
    VkDeviceQueueCreateInfo qc{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qc.queueFamilyIndex = family; qc.queueCount = 1; qc.pQueuePriorities = &prio;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; dc.queueCreateInfoCount = 1; dc.pQueueCreateInfos = &qc;
    VkDevice dev; OK(vkCreateDevice(phys, &dc, nullptr, &dev));
    VkQueue queue; vkGetDeviceQueue(dev, family, 0, &queue);

    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    auto buffer = [&](VkDeviceSize size, VkBuffer& b) {
        VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bc.size = size; bc.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        OK(vkCreateBuffer(dev, &bc, nullptr, &b));
        VkMemoryRequirements r; vkGetBufferMemoryRequirements(dev, b, &r);
        const VkMemoryPropertyFlags need = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        uint32_t t = 0;
        while (t < mp.memoryTypeCount && !((r.memoryTypeBits >> t & 1) && (mp.memoryTypes[t].propertyFlags & need) == need)) t++;
        VkMemoryAllocateInfo ma{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size, t};
        VkDeviceMemory m; OK(vkAllocateMemory(dev, &ma, nullptr, &m)); OK(vkBindBufferMemory(dev, b, m, 0));
        void* map; OK(vkMapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, &map));
        return map;
    };
    constexpr uint32_t LENGTH = 64, MANY = 1024;
    VkBuffer code_b, out_b;
    auto* code = (uint32_t*)buffer(LENGTH * 16, code_b); buffer(MANY * 16, out_b);
    for (uint32_t i = 0, r = 1; i < LENGTH; i++) {   // a fixed mix of operations and registers
        code[i * 4] = i % 6;
        for (int k = 1; k < 4; k++) { r = r * 1103515245 + 12345; code[i * 4 + k] = 1 + (r >> 16) % 31; }
    }

    VkDescriptorSetLayoutBinding binds[2] = {{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                                             {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo sl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; sl.bindingCount = 2; sl.pBindings = binds;
    VkDescriptorSetLayout slayout; OK(vkCreateDescriptorSetLayout(dev, &sl, nullptr, &slayout));
    VkPushConstantRange pc{VK_SHADER_STAGE_COMPUTE_BIT, 0, 12};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pl.setLayoutCount = 1; pl.pSetLayouts = &slayout; pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &pc;
    VkPipelineLayout layout; OK(vkCreatePipelineLayout(dev, &pl, nullptr, &layout));
    VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; sm.codeSize = sizeof vu_probe_spv; sm.pCode = vu_probe_spv;
    VkShaderModule mod; OK(vkCreateShaderModule(dev, &sm, nullptr, &mod));
    VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cp.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", nullptr}; cp.layout = layout;
    VkPipeline pipe; OK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cp, nullptr, &pipe));
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; dp.maxSets = 1; dp.poolSizeCount = 1; dp.pPoolSizes = &ps;
    VkDescriptorPool dpool; OK(vkCreateDescriptorPool(dev, &dp, nullptr, &dpool));
    VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; da.descriptorPool = dpool; da.descriptorSetCount = 1; da.pSetLayouts = &slayout;
    VkDescriptorSet set; OK(vkAllocateDescriptorSets(dev, &da, &set));
    VkDescriptorBufferInfo bi[2] = {{code_b, 0, VK_WHOLE_SIZE}, {out_b, 0, VK_WHOLE_SIZE}};
    VkWriteDescriptorSet wr[2]{};
    for (uint32_t i = 0; i < 2; i++) wr[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, i, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bi[i], nullptr};
    vkUpdateDescriptorSets(dev, 2, wr, 0, nullptr);
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pi.queueFamilyIndex = family;
    VkCommandPool pool; OK(vkCreateCommandPool(dev, &pi, nullptr, &pool));
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ai.commandPool = pool; ai.commandBufferCount = 1;
    VkCommandBuffer cmd; OK(vkAllocateCommandBuffers(dev, &ai, &cmd));
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; VkFence fence; OK(vkCreateFence(dev, &fi, nullptr, &fence));

    // Average seconds per submit-and-wait of one job
    auto run = [&](uint32_t lanes, uint32_t pairs, int times) {
        OK(vkResetCommandPool(dev, pool, 0));
        VkCommandBufferBeginInfo bg{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; OK(vkBeginCommandBuffer(cmd, &bg));
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
        const uint32_t push[3] = {lanes, pairs, LENGTH};
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 12, push);
        vkCmdDispatch(cmd, (lanes + 63) / 64, 1, 1);
        OK(vkEndCommandBuffer(cmd));
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < times; i++) {
            OK(vkResetFences(dev, 1, &fence)); OK(vkQueueSubmit(queue, 1, &si, fence));
            OK(vkWaitForFences(dev, 1, &fence, VK_TRUE, 10'000'000'000ull));
        }
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() / times;
    };
    run(1, 1, 100);   // warm up
    const double trip = run(1, 1, 2000);
    std::printf("round trip of one tiny job:   %8.1f us\n", trip * 1e6);
    const double one = run(1, 100000, 5) - trip, many = run(MANY, 10000, 5) - trip;
    std::printf("one program at a time:        %8.1f M pairs/s\n", 0.1 / one);
    std::printf("%u independent programs:    %8.1f M pairs/s in total\n", MANY, MANY * 0.01 / many);
    std::printf("waiting alone, per frame:  500 calls %.1f ms, 2000 calls %.1f ms (60 fps allows 16.7 ms)\n", trip * 500e3, trip * 2000e3);
    return 0;
}
