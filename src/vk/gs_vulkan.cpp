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
constexpr u32 MAX_PRIMS = 4096, MAX_TILES = 1u << 16, MAX_BINS = 1u << 16, MAX_PALS = 1u << 18, MAX_LINES = 1u << 18;
// Batches the GPU may hold while the CPU carries on. A queue with this many bins is submitted if the GPU has
// nothing else to do, so that it is not idle while the CPU fills a whole batch.
constexpr u32 SLOTS = 3, EARLY_BINS = 8192;
struct Tile { u32 x, y, first, count; };
// Shader variants: each bit of the index keeps one group of features (FEAT in gs_raster.comp)
constexpr u32 SHAPE_TRI = 1u << 27;
constexpr u32 GROUPS[4] = {
    VKP_TME | VKP_TCC | VKP_AEM | VKP_UV | VKP_FEEDBACK,
    VKP_LINEAR,
    SHAPE_TRI,
    VKP_F16 | VKP_Z16 | VKP_F24 | VKP_DATE | VKP_AA | VKP_FOG | VKP_LINE,
};
constexpr u32 VARIANTS = 16;

struct Buffer { VkBuffer b{}; VkDeviceMemory m{}; void* map{}; bool coherent = true; };

// What one submitted batch owns until the GPU is done with it
struct Slot {
    VkCommandBuffer cmd{}; VkFence fence{}; VkDescriptorSet set{};
    Buffer staging, prim_b, tile_b, bin_b, pal_b, line_b;
    GsPages written, read;
};

// Primitives that share frame and depth buffers and do not read what another one of them writes: one dispatch
struct Pass {
    std::vector<u32> list;      // primitive indices in order
    GsPages in, out, colour, zbuf, shadow;
    u64 layout = 0;
    bool feedback = false;
    u32 feat = 0;              // union of the primitives' flags, plus SHAPE_TRI
};

class Backend final : public GsVulkan {
public:
    ~Backend() override {
        if (dev) {
            vkDeviceWaitIdle(dev);
            auto drop = [&](Buffer& x) {
                if (x.b) vkDestroyBuffer(dev, x.b, nullptr);
                if (x.m) vkFreeMemory(dev, x.m, nullptr);
            };
            drop(vram_); drop(shadow);
            for (Slot& s : slots) {
                for (Buffer* x : {&s.staging, &s.prim_b, &s.tile_b, &s.bin_b, &s.pal_b, &s.line_b}) drop(*x);
                vkDestroyFence(dev, s.fence, nullptr);
            }
            vkDestroyCommandPool(dev, cpool, nullptr);
            for (VkPipeline q : pipes) vkDestroyPipeline(dev, q, nullptr);
            vkDestroyShaderModule(dev, mod, nullptr);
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
        int best = -1; u32 family = 0; bool integrated = false;
        for (auto d : all) {
            VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(d, &p);
            if (p.apiVersion < VK_API_VERSION_1_1) continue;
            const int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
            u32 q = 0; vkGetPhysicalDeviceQueueFamilyProperties(d, &q, nullptr);
            std::vector<VkQueueFamilyProperties> fam(q); vkGetPhysicalDeviceQueueFamilyProperties(d, &q, fam.data());
            for (u32 i = 0; i < q; i++)
                if (fam[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
                    if (score > best) { best = score; integrated = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU; phys = d; family = i; msg = p.deviceName; }
                    break;
                }
        }
        if (best < 0) return bad("no Vulkan 1.1 device with a compute queue");
        const float prio = 1;
        VkDeviceQueueCreateInfo qc{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qc.queueFamilyIndex = family; qc.queueCount = 1; qc.pQueuePriorities = &prio;
        VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dc.queueCreateInfoCount = 1; dc.pQueueCreateInfos = &qc;
        // AVOPS2_VK_SIMD=8/16/32 forces the shader's SIMD width (Intel picks one itself), to find the fastest on a machine
        VkPhysicalDeviceSubgroupSizeControlFeaturesEXT sized{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES_EXT};
        const char* const extension = VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME;
        if (const char* want_simd = std::getenv("AVOPS2_VK_SIMD")) {
            const u32 width = (u32)std::atoi(want_simd);
            u32 count_ext = 0; vkEnumerateDeviceExtensionProperties(phys, nullptr, &count_ext, nullptr);
            std::vector<VkExtensionProperties> ext(count_ext); vkEnumerateDeviceExtensionProperties(phys, nullptr, &count_ext, ext.data());
            bool has = false;
            for (const auto& e : ext) has |= !std::strcmp(e.extensionName, extension);
            if (has && width) {
                VkPhysicalDeviceSubgroupSizeControlPropertiesEXT range{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES_EXT};
                VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &range};
                vkGetPhysicalDeviceProperties2(phys, &props);
                VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &sized};
                vkGetPhysicalDeviceFeatures2(phys, &features);
                if (sized.subgroupSizeControl && (range.requiredSubgroupSizeStages & VK_SHADER_STAGE_COMPUTE_BIT) &&
                    width >= range.minSubgroupSize && width <= range.maxSubgroupSize && !(width & (width - 1)) &&
                    128 <= width * range.maxComputeWorkgroupSubgroups) simd = width;
            }
            if (simd) {
                sized.computeFullSubgroups = VK_FALSE;
                dc.pNext = &sized; dc.enabledExtensionCount = 1; dc.ppEnabledExtensionNames = &extension;
                msg += " (SIMD" + std::to_string(simd) + ")";
            } else msg += std::string(" (khong ep duoc SIMD ") + want_simd + ")";
        }
        if (vkCreateDevice(phys, &dc, nullptr, &dev)) return bad("vkCreateDevice failed");
        vkGetDeviceQueue(dev, family, 0, &queue);

        const VkMemoryPropertyFlags local = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        const VkBufferUsageFlags store = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, src = VK_BUFFER_USAGE_TRANSFER_SRC_BIT, dst = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        // An integrated GPU shares system memory: map its VRAM buffer and skip the two staging copies of every batch.
        // AVOPS2_VK_UMA=0 / 1 forces the choice (to compare on a given machine).
        const char* want_uma = std::getenv("AVOPS2_VK_UMA");
        if (want_uma ? std::strcmp(want_uma, "0") != 0 : integrated) {
            uma = make(vram_, VRAM_BYTES, store | src | dst, local | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            if (!uma && vram_.b) { vkDestroyBuffer(dev, vram_.b, nullptr); if (vram_.m) vkFreeMemory(dev, vram_.m, nullptr); vram_ = Buffer{}; }
        }
        const char* want_async = std::getenv("AVOPS2_VK_ASYNC");
        async = !want_async || std::strcmp(want_async, "0") != 0;
        if (uma) msg += " (zero-copy)";
        if (async) msg += " (async)";
        if ((!uma && !make(vram_, VRAM_BYTES, store | src | dst, local, 0)) || !make(shadow, VRAM_BYTES, store | dst, local, 0))
            return bad("out of Vulkan memory");
        // With direct mapping the CPU writes pages while the GPU works on others: only safe to keep simple when coherent
        if (uma && !vram_.coherent) async = false;
        for (Slot& s : slots)
            if (!make(s.staging, VRAM_BYTES, src | dst, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, VK_MEMORY_PROPERTY_HOST_CACHED_BIT) ||
                !host(s.prim_b, MAX_PRIMS * sizeof(VkPrim)) || !host(s.tile_b, MAX_TILES * sizeof(Tile)) || !host(s.bin_b, MAX_BINS * 4) ||
                !host(s.pal_b, MAX_PALS * 4) || !host(s.line_b, MAX_LINES * 4)) return bad("out of Vulkan memory");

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
        if (vkCreateShaderModule(dev, &sm, nullptr, &mod)) return bad("shader module failed");
        // Only the all-features variant is built now; the others on first use, so start-up stays short
        const VkResult made = make_pipeline(VARIANTS - 1);
        if (made) return bad("compute pipeline failed");

        const VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 7 * SLOTS};
        VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dp.maxSets = SLOTS; dp.poolSizeCount = 1; dp.pPoolSizes = &ps;
        if (vkCreateDescriptorPool(dev, &dp, nullptr, &dpool)) return bad("descriptor pool failed");
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; pi.queueFamilyIndex = family;
        if (vkCreateCommandPool(dev, &pi, nullptr, &cpool)) return bad("command pool failed");
        for (Slot& s : slots) {
            VkDescriptorSetAllocateInfo da{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            da.descriptorPool = dpool; da.descriptorSetCount = 1; da.pSetLayouts = &slayout;
            if (vkAllocateDescriptorSets(dev, &da, &s.set)) return bad("descriptor set failed");
            const Buffer* bound[7] = {&vram_, &shadow, &s.prim_b, &s.tile_b, &s.bin_b, &s.pal_b, &s.line_b};
            VkDescriptorBufferInfo bi[7]; VkWriteDescriptorSet wr[7]{};
            for (u32 i = 0; i < 7; i++) {
                bi[i] = {bound[i]->b, 0, VK_WHOLE_SIZE};
                wr[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, s.set, i, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bi[i], nullptr};
            }
            vkUpdateDescriptorSets(dev, 7, wr, 0, nullptr);
            VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            ai.commandPool = cpool; ai.commandBufferCount = 1;
            VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            if (vkAllocateCommandBuffers(dev, &ai, &s.cmd) || vkCreateFence(dev, &fi, nullptr, &s.fence)) return bad("command buffer failed");
        }
        return true;
    }

    void add(u32* vram, VkPrim p, const u32* pal, u32 npal, const u32* line, u32 nline,
             const GsPages& frame, const GsPages& depth, const GsPages& in, u64 layout) override {
        const u32 tx0 = (u32)p.x0 >> 4, tx1 = (u32)p.x1 >> 4, ty0 = (u32)p.y0 >> 4, ty1 = (u32)p.y1 >> 4;
        const u32 cover = (tx1 - tx0 + 1) * (ty1 - ty0 + 1);
        const bool same_pal = npal && npal == last_npal && !std::memcmp(pals.data() + last_pal, pal, npal * 4);
        if (prims_.size() >= MAX_PRIMS || (bins_total && bins_total + cover > BATCH_BINS) || bins_total + cover > MAX_BINS || tiles_total + cover > MAX_TILES ||
            pals.size() + (same_pal ? 0 : npal) > MAX_PALS || lines.size() + nline > MAX_LINES) kick(vram);
        else if (async && bins_total >= next_check) {
            next_check = bins_total + 1024;
            if (!count || vkGetFenceStatus(dev, slots[(head + count - 1) % SLOTS].fence) == VK_SUCCESS) kick(vram);
        }

        GsPages out = frame; out.merge(depth);
        const bool feedback = p.flags & VKP_FEEDBACK;
        // Tiles of one dispatch run at the same time, so a new one (with a barrier) starts whenever order matters
        Pass* at = passes_.empty() ? nullptr : &passes_.back();
        if (!at || feedback || at->feedback || at->layout != layout || in.hits(at->out) || out.hits(at->in) ||
            frame.hits(at->zbuf) || depth.hits(at->colour)) {
            passes_.emplace_back(); at = &passes_.back(); at->layout = layout; at->feedback = feedback;
            if (feedback) at->shadow = in;
        }
        at->feat |= p.flags | (p.flags & (VKP_SPRITE | VKP_LINE) ? 0 : SHAPE_TRI);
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
        q_written.merge(out); q_read.merge(in);
        written.merge(out); read.merge(in); busy = true; prims++;
    }

    void flush(u32* vram) override {
        if (!busy) return;
        kick(vram);
        while (count) retire(vram);
    }

    void acquire(u32* vram, const GsPages& pages, bool cpu_writes) override {
        if (!busy) return;
        if (!async) {
            if (pages.hits(written) || (cpu_writes && pages.hits(read))) flush(vram);
            return;
        }
        // A queued batch copies its pages when it is submitted: do that before the CPU changes them
        if (pages.hits(q_written) || (cpu_writes && pages.hits(q_read))) kick(vram);
        while (count && pages.hits(flying_writes(0))) retire(vram);
    }

    void kick(u32* vram) override {
        if (prims_.empty()) return;
        if (count == SLOTS) retire(vram);
        if (!failed) {
            Slot& s = slots[(head + count) % SLOTS];
            if (submit(vram, s)) { s.written = q_written; s.read = q_read; count++; }
            else fail("submit");
        }
        if (std::getenv("AVOPS2_VK_TRACE"))
            std::fprintf(stderr, "[vk] batch %llu: %zu prims %zu passes %u bins, %u in flight\n", (unsigned long long)batches, prims_.size(), passes_.size(), bins_total, count);
        batches++; passes += passes_.size();
        passes_.clear(); prims_.clear(); pals.clear(); lines.clear(); last_npal = 0; bins_total = tiles_total = 0; next_check = EARLY_BINS;
        q_written = GsPages{}; q_read = GsPages{};
        refresh();
        if (!async) while (count) retire(vram);
    }

private:
    // Pages written by the batches in flight, leaving out the oldest `skip`
    GsPages flying_writes(u32 skip) const {
        GsPages p;
        for (u32 k = skip; k < count; k++) p.merge(slots[(head + k) % SLOTS].written);
        return p;
    }
    void refresh() {
        written = q_written; read = q_read;
        for (u32 k = 0; k < count; k++) { written.merge(slots[(head + k) % SLOTS].written); read.merge(slots[(head + k) % SLOTS].read); }
        busy = !prims_.empty() || count;
    }
    void fail(const char* what) {
        std::fprintf(stderr, "[GS Vulkan] %s failed; CPU takes over\n", what);
        failed = true; vkDeviceWaitIdle(dev); count = 0;
    }
    // Waits for the oldest batch in flight and copies what it drew back into vram
    void retire(u32* vram) {
        Slot& s = slots[head];
        const auto t0 = std::chrono::steady_clock::now();
        const VkResult done = vkWaitForFences(dev, 1, &s.fence, VK_TRUE, 60'000'000'000ull);
        wait_seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (done) { fail("wait"); refresh(); return; }
        // Pages a later batch writes again are left to it: the GPU may be writing them right now
        const GsPages later = flying_writes(1);
        GsPages mine = s.written;
        for (int i = 0; i < 8; i++) mine.bit[i] &= ~later.bit[i];
        const Buffer& shared = uma ? vram_ : s.staging;
        flush_range(shared, true);
        for (const auto& r : regions(mine)) std::memcpy((u8*)vram + r.srcOffset, (const u8*)shared.map + r.srcOffset, r.size);
        head = (head + 1) % SLOTS; count--;
        refresh();
    }

    // Variant v keeps the feature groups whose bit is set in v
    VkResult make_pipeline(u32 v) {
        u32 feat = ~0u;
        for (u32 g = 0; g < 4; g++) if (!(v >> g & 1)) feat &= ~GROUPS[g];
        const VkSpecializationMapEntry entry{0, 0, 4};
        const VkSpecializationInfo spec{1, &entry, 4, &feat};
        VkComputePipelineCreateInfo cp{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cp.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", &spec};
        cp.layout = layout_;
        const VkPipelineShaderStageRequiredSubgroupSizeCreateInfoEXT width{
            VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO_EXT, nullptr, simd};
        if (simd) cp.stage.pNext = &width;
        return vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cp, nullptr, &pipes[v]);
    }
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
        const VkCommandBuffer cmd = slots[(head + count) % SLOTS].cmd;   // the one being recorded
        const VkMemoryBarrier m{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, wrote, reads};
        vkCmdPipelineBarrier(cmd, from, to, 0, 1, &m, 0, nullptr, 0, nullptr);
    }
    void flush_range(const Buffer& b, bool invalidate) {
        if (b.coherent) return;
        const VkMappedMemoryRange r{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, b.m, 0, VK_WHOLE_SIZE};
        if (invalidate) vkInvalidateMappedMemoryRanges(dev, 1, &r); else vkFlushMappedMemoryRanges(dev, 1, &r);
    }

    // Bins one pass into tiles; returns the number of tiles
    u32 bin(const Pass& pass, Slot& s, u32& ntile, u32& nbin) {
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
        Tile* tiles = (Tile*)s.tile_b.map; u32* bins = (u32*)s.bin_b.map;
        for (u32 key : used) {
            auto& c = cells[key];
            tiles[ntile++] = {key % SIDE, key / SIDE, nbin, (u32)c.size()};
            std::memcpy(bins + nbin, c.data(), c.size() * 4);
            nbin += (u32)c.size();
            c.clear();
        }
        return (u32)used.size();
    }

    bool submit(u32* vram, Slot& s) {
        const VkCommandBuffer cmd = s.cmd;
        std::memcpy(s.prim_b.map, prims_.data(), prims_.size() * sizeof(VkPrim));
        if (!pals.empty()) std::memcpy(s.pal_b.map, pals.data(), pals.size() * 4);
        if (!lines.empty()) std::memcpy(s.line_b.map, lines.data(), lines.size() * 4);
        // Upload what the batch touches. Pages an unfinished batch writes are newer on the GPU: leave them. A page the
        // CPU may not write now (an unfinished batch reads it) goes through staging and is copied by the GPU in order.
        GsPages busy_w, busy_r, direct, staged;
        for (u32 k = 0; k < count; k++) { busy_w.merge(slots[(head + k) % SLOTS].written); busy_r.merge(slots[(head + k) % SLOTS].read); }
        for (int i = 0; i < 8; i++) {
            const u64 up = (q_written.bit[i] | q_read.bit[i]) & ~busy_w.bit[i];
            staged.bit[i] = uma ? up & busy_r.bit[i] : up;
            direct.bit[i] = up & ~staged.bit[i];
        }
        const auto in = regions(staged), out = regions(q_written);
        for (const auto& r : in) std::memcpy((u8*)s.staging.map + r.srcOffset, (const u8*)vram + r.srcOffset, r.size);
        if (!in.empty()) flush_range(s.staging, false);
        for (const auto& r : regions(direct)) std::memcpy((u8*)vram_.map + r.srcOffset, (const u8*)vram + r.srcOffset, r.size);
        if (uma) flush_range(vram_, false);

        VkCommandBufferBeginInfo bg{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bg.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(cmd, &bg)) return false;
        const VkPipelineStageFlags work = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        const VkAccessFlags writes = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        const VkAccessFlags access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier(work, writes, work, access);   // batches submitted earlier may still be running
        if (!in.empty()) {
            vkCmdCopyBuffer(cmd, s.staging.b, vram_.b, (u32)in.size(), in.data());
            barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, work, access);
        }
        VkPipeline bound = VK_NULL_HANDLE;
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &s.set, 0, nullptr);
        u32 ntile = 0, nbin = 0;
        for (size_t k = 0; k < passes_.size(); k++) {
            const Pass& pass = passes_[k];
            // Between passes only what the next one does has to wait: its dispatch, and for feedback the copy first.
            // Integrated Intel GPUs flush caches on every barrier, and a transfer stage that is not used costs more.
            if (k) barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                           VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | (pass.feedback ? VK_PIPELINE_STAGE_TRANSFER_BIT : 0),
                           VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                           (pass.feedback ? VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT : 0));
            if (pass.feedback) {   // the texture as it is now, before the draw writes over it
                const auto r = regions(pass.shadow);
                vkCmdCopyBuffer(cmd, vram_.b, shadow.b, (u32)r.size(), r.data());
                barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
            }
            const u32 base = ntile, n = bin(pass, s, ntile, nbin);
            if (!n) continue;
            u32 v = 0;
            for (u32 g = 0; g < 4; g++) if (pass.feat & GROUPS[g]) v |= 1u << g;
            if (!pipes[v] && make_pipeline(v) != VK_SUCCESS) { pipes[v] = VK_NULL_HANDLE; v = VARIANTS - 1; }
            if (bound != pipes[v]) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, bound = pipes[v]);
            vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &base);
            vkCmdDispatch(cmd, n, 1, 1);
        }
        if (uma) barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
        else {
            barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            vkCmdCopyBuffer(cmd, vram_.b, s.staging.b, (u32)out.size(), out.data());
            barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
        }
        if (vkEndCommandBuffer(cmd)) return false;
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1; si.pCommandBuffers = &cmd;
        return !vkResetFences(dev, 1, &s.fence) && !vkQueueSubmit(queue, 1, &si, s.fence);
    }

    VkInstance inst{}; VkPhysicalDevice phys{}; VkDevice dev{}; VkQueue queue{};
    VkDescriptorSetLayout slayout{}; VkPipelineLayout layout_{}; VkShaderModule mod{}; VkPipeline pipes[VARIANTS]{}; bool uma = false; VkDescriptorPool dpool{};
    VkCommandPool cpool{};
    Buffer vram_, shadow;
    Slot slots[SLOTS];
    u32 head = 0, count = 0, next_check = EARLY_BINS;   // oldest batch in flight, how many are
    GsPages q_written, q_read;                          // of the batch being queued
    bool async = true;
    u32 simd = 0;   // forced SIMD width, 0 = the driver chooses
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
