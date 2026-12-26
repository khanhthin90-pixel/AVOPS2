#include "gs_vulkan.hpp"
#ifndef AVOPS2_HAS_VULKAN
namespace ps2 {
std::shared_ptr<GsVulkan> GsVulkan::create(std::string& msg) { msg = "built without Vulkan (install the Vulkan SDK and rebuild)"; return nullptr; }
}
#else
#include "gs_raster_spv.h"   // generated from gs_raster.comp: gs_raster_spv[]
#include <vulkan/vulkan.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
namespace ps2 {
namespace {
constexpr VkDeviceSize VRAM_BYTES = 4 * 1024 * 1024;
constexpr u32 BATCH_BINS = 24576;   // primitive-tile pairs (256 pixel tests each) per submission
constexpr u32 MAX_PRIMS = 4096, MAX_TILES = 1u << 16, MAX_BINS = 1u << 20, MAX_PALS = 1u << 20, MAX_LINES = 1u << 20;
struct Tile { u32 x, y, first, count; };

struct Buffer { VkBuffer b{}; VkDeviceMemory m{}; void* map{}; bool coherent = true; };

// Primitives that share frame and depth buffers and do not read what another one of them writes: one dispatch
struct Pass {
    std::vector<u32> list;      // primitive indices in order
    GsPages in, out, colour, zbuf, shadow;
    u64 layout = 0;
    bool feedback = false;
};

class Backend final : public GsVulkan {
public:
    ~Backend() override {
        if (dev) {
            vkDeviceWaitIdle(dev);
            for (Buffer* x : {&vram_, &shadow, &staging, &prim_b, &tile_b, &bin_b, &pal_b, &line_b}) {
                if (x->b) vkDestroyBuffer(dev, x->b, nullptr);
                if (x->m) vkFreeMemory(dev, x->m, nullptr);
            }
            vkDestroyFence(dev, fence, nullptr);
            vkDestroyCommandPool(dev, cpool, nullptr);
            vkDestroyPipeline(dev, pipe, nullptr);
            vkDestroyPipelineLayout(dev, layout_, nullptr);
            vkDestroyDescriptorPool(dev, dpool, nullptr);
            vkDestroyDescriptorSetLayout(dev, slayout, nullptr);
            vkDestroyDevice(dev, nullptr);
        }
        if (inst) vkDestroyInstance(inst, nullptr);
    }

    bool init(std::string& msg) {
        auto bad = [&](const char* what) { msg = what; return false; };
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "AVOPS2"; app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ic.pApplicationInfo = &app;
        if (vkCreateInstance(&ic, nullptr, &inst)) return bad("no Vulkan 1.1 driver");
        u32 n = 0; vkEnumeratePhysicalDevices(inst, &n, nullptr);
        std::vector<VkPhysicalDevice> all(n); vkEnumeratePhysicalDevices(inst, &n, all.data());
        int best = -1; u32 family = 0;
        for (auto d : all) {
            VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(d, &p);
            if (p.apiVersion < VK_API_VERSION_1_1) continue;
            const int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
            u32 q = 0; vkGetPhysicalDeviceQueueFamilyProperties(d, &q, nullptr);
            std::vector<VkQueueFamilyProperties> fam(q); vkGetPhysicalDeviceQueueFamilyProperties(d, &q, fam.data());
            for (u32 i = 0; i < q; i++)
                if (fam[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
                    if (score > best) { best = score; phys = d; family = i; msg = p.deviceName; }
                    break;
                }
        }
        if (best < 0) return bad("no Vulkan 1.1 device with a compute queue");
        const float prio = 1;
        VkDeviceQueueCreateInfo qc{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qc.queueFamilyIndex = family; qc.queueCount = 1; qc.pQueuePriorities = &prio;
        VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dc.queueCreateInfoCount = 1; dc.pQueueCreateInfos = &qc;
        if (vkCreateDevice(phys, &dc, nullptr, &dev)) return bad("vkCreateDevice failed");
        vkGetDeviceQueue(dev, family, 0, &queue);

        const VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        const VkBufferUsageFlags store = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, src = VK_BUFFER_USAGE_TRANSFER_SRC_BIT, dst = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (!make(vram_, VRAM_BYTES, store | src | dst, local, 0) || !make(shadow, VRAM_BYTES, store | dst, local, 0) ||
            !make(staging, VRAM_BYTES, src | dst, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, VK_MEMORY_PROPERTY_HOST_CACHED_BIT) ||
            !host(prim_b, MAX_PRIMS * sizeof(VkPrim)) || !host(tile_b, MAX_TILES * sizeof(Tile)) || !host(bin_b, MAX_BINS * 4) ||
            !host(pal_b, MAX_PALS * 4) || !host(line_b, MAX_LINES * 4)) return bad("out of Vulkan memory");

        const Buffer* bound[7] = {&vram_, &shadow, &prim_b, &tile_b, &bin_b, &pal_b, &line_b};
        VkDescriptorSetLayoutBinding b[7]{};
        for (u32 i = 0; i < 7; i++) b[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo sl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        sl.bindingCount = 7; sl.pBindings = b;
        if (vkCreateDescriptorSetLayout(dev, &sl, nullptr, &slayout)) return bad("descriptor layout failed");
        const VkPushConstantRange pc{VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount = 1; pl.pSetLayouts = &slayout; pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &pc;
        if (vkCreatePipelineLayout(dev, &pl, nullptr, &layout_)) return bad("pipeline layout failed");
        VkShaderModuleCreateInfo sm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        sm.codeSize = sizeof gs_raster_spv; sm.pCode = gs_raster_spv;
        VkShaderModule mod{};
        if (vkCreateShaderModule(dev, &sm, nullptr, &mod)) return bad("shader module failed");
        VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cp.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", nullptr};
        cp.layout = layout_;
        const VkResult made = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cp, nullptr, &pipe);
        vkDestroyShaderModule(dev, mod, nullptr);
        if (made) return bad("compute pipeline failed");

        const VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 7};
        VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dp.maxSets = 1; dp.poolSizeCount = 1; dp.pPoolSizes = &ps;
        if (vkCreateDescriptorPool(dev, &dp, nullptr, &dpool)) return bad("descriptor pool failed");
        VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        da.descriptorPool = dpool; da.descriptorSetCount = 1; da.pSetLayouts = &slayout;
        if (vkAllocateDescriptorSets(dev, &da, &set)) return bad("descriptor set failed");
        VkDescriptorBufferInfo bi[7]; VkWriteDescriptorSet wr[7]{};
        for (u32 i = 0; i < 7; i++) {
            bi[i] = {bound[i]->b, 0, VK_WHOLE_SIZE};
            wr[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, i, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bi[i], nullptr};
        }
        vkUpdateDescriptorSets(dev, 7, wr, 0, nullptr);
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; pi.queueFamilyIndex = family;
        if (vkCreateCommandPool(dev, &pi, nullptr, &cpool)) return bad("command pool failed");
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = cpool; ai.commandBufferCount = 1;
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (vkAllocateCommandBuffers(dev, &ai, &cmd) || vkCreateFence(dev, &fi, nullptr, &fence)) return bad("command buffer failed");
        return true;
    }

    void add(u32* vram, VkPrim p, const u32* pal, u32 npal, const u32* line, u32 nline,
             const GsPages& frame, const GsPages& depth, const GsPages& in, u64 layout) override {
        const u32 tx0 = (u32)p.x0 >> 4, tx1 = (u32)p.x1 >> 4, ty0 = (u32)p.y0 >> 4, ty1 = (u32)p.y1 >> 4;
        const u32 cover = (tx1 - tx0 + 1) * (ty1 - ty0 + 1);
        const bool same_pal = npal && npal == last_npal && !std::memcmp(pals.data() + last_pal, pal, npal * 4);
        if (prims_.size() >= MAX_PRIMS || (bins_total && bins_total + cover > BATCH_BINS) || bins_total + cover > MAX_BINS || tiles_total + cover > MAX_TILES ||
            pals.size() + (same_pal ? 0 : npal) > MAX_PALS || lines.size() + nline > MAX_LINES) flush(vram);

        GsPages out = frame; out.merge(depth);
        const bool feedback = p.flags & VKP_FEEDBACK;
        // Tiles of one dispatch run at the same time, so a new one (with a barrier) starts whenever order matters
        Pass* at = passes_.empty() ? nullptr : &passes_.back();
        if (!at || feedback || at->feedback || at->layout != layout || in.hits(at->out) || out.hits(at->in) ||
            frame.hits(at->zbuf) || depth.hits(at->colour)) {
            passes_.emplace_back(); at = &passes_.back(); at->layout = layout; at->feedback = feedback;
            if (feedback) at->shadow = in;
        }
        at->in.merge(in); at->out.merge(out); at->colour.merge(frame); at->zbuf.merge(depth);

        if (npal) {
            if (!(pals.size() && npal == last_npal && !std::memcmp(pals.data() + last_pal, pal, npal * 4))) {
                last_pal = (u32)pals.size(); last_npal = npal;
                pals.insert(pals.end(), pal, pal + npal);
            }
            p.paloff = last_pal;
        }
        if (nline) { p.line = (u32)lines.size(); lines.insert(lines.end(), line, line + nline); }
        at->list.push_back((u32)prims_.size());
        prims_.push_back(p);
        bins_total += cover; tiles_total += cover;   // upper bounds of what binning will produce
        written.merge(out); read.merge(in); busy = true; prims++;
    }

    void flush(u32* vram) override {
        if (!busy) return;
        const auto t0 = std::chrono::steady_clock::now();
        if (!failed && !submit(vram)) {
            failed = true;
            std::fprintf(stderr, "[GS Vulkan] submit failed after %.2f s (%zu primitives, %zu passes); CPU takes over\n",
                         std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), prims_.size(), passes_.size());
        }
        if (std::getenv("AVOPS2_VK_TRACE"))
            std::fprintf(stderr, "[vk] batch %llu: %zu prims %zu passes %u bins %.3f s\n", (unsigned long long)batches, prims_.size(), passes_.size(), bins_total,
                         std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        gpu_seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        batches++; passes += passes_.size();
        passes_.clear(); prims_.clear(); pals.clear(); lines.clear(); last_npal = 0; bins_total = tiles_total = 0;
        written = GsPages{}; read = GsPages{}; busy = false;
    }

private:
    bool make(Buffer& o, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags need, VkMemoryPropertyFlags prefer) {
        VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bc.size = size; bc.usage = usage;
        if (vkCreateBuffer(dev, &bc, nullptr, &o.b)) return false;
        VkMemoryRequirements r; vkGetBufferMemoryRequirements(dev, o.b, &r);
        VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(phys, &mp);
        for (VkMemoryPropertyFlags flags : {need | prefer, need})
            for (u32 i = 0; i < mp.memoryTypeCount; i++) {
                const VkMemoryPropertyFlags has = mp.memoryTypes[i].propertyFlags;
                if (!(r.memoryTypeBits >> i & 1) || (has & flags) != flags) continue;
                VkMemoryAllocateInfo ma{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size, i};
                if (vkAllocateMemory(dev, &ma, nullptr, &o.m)) continue;
                o.coherent = has & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
                if (vkBindBufferMemory(dev, o.b, o.m, 0)) return false;
                return !(need & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) || !vkMapMemory(dev, o.m, 0, VK_WHOLE_SIZE, 0, &o.map);
            }
        return false;
    }
    bool host(Buffer& o, VkDeviceSize size) {
        return make(o, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0);
    }
    static std::vector<VkBufferCopy> regions(const GsPages& p) {   // neighbouring pages in one copy
        std::vector<VkBufferCopy> r;
        for (u32 i = 0; i < 512; i++) {
            if (!p.has(i)) continue;
            if (!r.empty() && r.back().srcOffset + r.back().size == i * 8192u) r.back().size += 8192;
            else r.push_back({i * 8192u, i * 8192u, 8192});
        }
        return r;
    }
    void barrier(VkPipelineStageFlags from, VkAccessFlags wrote, VkPipelineStageFlags to, VkAccessFlags reads) {
        const VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, wrote, reads};
        vkCmdPipelineBarrier(cmd, from, to, 0, 1, &m, 0, nullptr, 0, nullptr);
    }
    void flush_range(const Buffer& b, bool invalidate) {
        if (b.coherent) return;
        const VkMappedMemoryRange r{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, b.m, 0, VK_WHOLE_SIZE};
        if (invalidate) vkInvalidateMappedMemoryRanges(dev, 1, &r); else vkFlushMappedMemoryRanges(dev, 1, &r);
    }

    // Bins one pass into tiles; returns the number of tiles
    u32 bin(const Pass& pass, u32& ntile, u32& nbin) {
        static constexpr u32 SIDE = 128;   // 2048 / 16
        if (cells.empty()) cells.resize(SIDE * SIDE);
        used.clear();
        for (u32 i : pass.list) {
            const VkPrim& p = prims_[i];
            for (u32 ty = (u32)p.y0 >> 4; ty <= (u32)p.y1 >> 4; ty++)
                for (u32 tx = (u32)p.x0 >> 4; tx <= (u32)p.x1 >> 4; tx++) {
                    if (!(p.flags & (VKP_SPRITE | VKP_LINE))) {   // skip tiles that lie outside one of the edges
                        bool outside = false;
                        const s64 dx0 = (s64)tx * 16 - p.x0, dy0 = (s64)ty * 16 - p.y0;
                        for (int k = 0; k < 3 && !outside; k++)
                            outside = p.erow[k] + p.esx[k] * (dx0 + (p.esx[k] > 0 ? 15 : 0)) + p.esy[k] * (dy0 + (p.esy[k] > 0 ? 15 : 0)) + p.ebias[k] < 0;
                        if (outside) continue;
                    }
                    auto& c = cells[ty * SIDE + tx];
                    if (c.empty()) used.push_back(ty * SIDE + tx);
                    c.push_back(i);
                }
        }
        Tile* tiles = (Tile*)tile_b.map; u32* bins = (u32*)bin_b.map;
        for (u32 key : used) {
            auto& c = cells[key];
            tiles[ntile++] = {key % SIDE, key / SIDE, nbin, (u32)c.size()};
            std::memcpy(bins + nbin, c.data(), c.size() * 4);
            nbin += (u32)c.size();
            c.clear();
        }
        return (u32)used.size();
    }

    bool submit(u32* vram) {
        std::memcpy(prim_b.map, prims_.data(), prims_.size() * sizeof(VkPrim));
        if (!pals.empty()) std::memcpy(pal_b.map, pals.data(), pals.size() * 4);
        if (!lines.empty()) std::memcpy(line_b.map, lines.data(), lines.size() * 4);
        GsPages up = written; up.merge(read);
        const auto in = regions(up), out = regions(written);
        for (const auto& r : in) std::memcpy((u8*)staging.map + r.srcOffset, (const u8*)vram + r.srcOffset, r.size);
        flush_range(staging, false);

        VkCommandBufferBeginInfo bg{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bg.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(cmd, &bg)) return false;
        vkCmdCopyBuffer(cmd, staging.b, vram_.b, (u32)in.size(), in.data());
        barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &set, 0, nullptr);
        u32 ntile = 0, nbin = 0;
        for (size_t k = 0; k < passes_.size(); k++) {
            const Pass& pass = passes_[k];
            const VkPipelineStageFlags work = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
            if (k) barrier(work, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, work,
                           VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
            if (pass.feedback) {   // the texture as it is now, before the draw writes over it
                const auto r = regions(pass.shadow);
                vkCmdCopyBuffer(cmd, vram_.b, shadow.b, (u32)r.size(), r.data());
                barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
            }
            const u32 base = ntile, n = bin(pass, ntile, nbin);
            if (!n) continue;
            vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &base);
            vkCmdDispatch(cmd, n, 1, 1);
        }
        barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        vkCmdCopyBuffer(cmd, vram_.b, staging.b, (u32)out.size(), out.data());
        barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
        if (vkEndCommandBuffer(cmd)) return false;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
        if (vkResetFences(dev, 1, &fence) || vkQueueSubmit(queue, 1, &si, fence) ||
            vkWaitForFences(dev, 1, &fence, VK_TRUE, 60'000'000'000ull)) return false;
        flush_range(staging, true);
        for (const auto& r : out) std::memcpy((u8*)vram + r.srcOffset, (const u8*)staging.map + r.srcOffset, r.size);
        return true;
    }

    VkInstance inst{}; VkPhysicalDevice phys{}; VkDevice dev{}; VkQueue queue{};
    VkDescriptorSetLayout slayout{}; VkPipelineLayout layout_{}; VkPipeline pipe{}; VkDescriptorPool dpool{}; VkDescriptorSet set{};
    VkCommandPool cpool{}; VkCommandBuffer cmd{}; VkFence fence{};
    Buffer vram_, shadow, staging, prim_b, tile_b, bin_b, pal_b, line_b;
    std::vector<VkPrim> prims_; std::vector<u32> pals, used; std::vector<u32> lines;
    std::vector<std::vector<u32>> cells;
    std::vector<Pass> passes_;
    u32 last_pal = 0, last_npal = 0, bins_total = 0, tiles_total = 0;
};
}
std::shared_ptr<GsVulkan> GsVulkan::create(std::string& msg) {
    auto b = std::make_shared<Backend>();
    if (!b->init(msg)) return nullptr;
    return b;
}
}
#endif
