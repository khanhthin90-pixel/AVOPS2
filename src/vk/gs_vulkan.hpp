// Vulkan compute rasterizer for GS primitives. GS memory stays authoritative on the CPU side: a flush
// uploads the pages a batch touches, draws it, and copies the written pages back. Gs decides when to flush.
#pragma once
#include "../ps2.hpp"
#include <memory>
#include <string>
namespace ps2 {
// One primitive, laid out as the std430 struct in gs_raster.comp
struct VkPrim {
    // No 64-bit types: Intel Xe integrated graphics (UHD of 11th gen and later, N305 included) has neither
    s32 erow[3];                  // edge functions at (x0, y0); vk_draw checks that they fit in 32 bits over the box
    u32 z0[2], zdx[2], zdy[2];    // depth at (x0, y0) and per pixel, 32.32 fixed point (low, high word)
    u32 fb, z, width, fbmsk, zmax, flags, atst, aref, afail, ztst, blend, fix, fogcol, tpsm, tbase, twidth, tfx, ta0, ta1, paloff;
    s32 wu[4], wv[4];          // lo, hi, mask, set
    s32 x0, x1, y0, y1;        // inclusive, already clipped to the scissor
    s32 esx[3], esy[3], ebias[3];
    float inv, s[3], t[3], q[3];
    u32 col[3], flat;
    float fog[3];
    u32 sz; float av, dv; s32 ay; u32 line;
};
static_assert(sizeof(VkPrim) == 288, "VkPrim must match the shader");
enum : u32 {
    VKP_SPRITE = 1u << 0, VKP_F16 = 1u << 1, VKP_Z16 = 1u << 2, VKP_FS = 1u << 3, VKP_ZS = 1u << 4, VKP_FZ = 1u << 5,
    VKP_GOURAUD = 1u << 6, VKP_TME = 1u << 7, VKP_ABE = 1u << 8, VKP_PABE = 1u << 9, VKP_FBA = 1u << 10,
    VKP_CLAMP = 1u << 11, VKP_ATE = 1u << 12, VKP_DATE = 1u << 13, VKP_DATM = 1u << 14, VKP_ZTEST = 1u << 15,
    VKP_ZWRITE = 1u << 16, VKP_TCC = 1u << 17, VKP_LINEAR = 1u << 18, VKP_AEM = 1u << 19, VKP_UV = 1u << 20,
    VKP_FOG = 1u << 21, VKP_F24 = 1u << 22, VKP_FEEDBACK = 1u << 23,
    VKP_AA = 1u << 24, VKP_LINE = 1u << 25, VKP_XMAJOR = 1u << 26,   // LINE: points and pieces of lines, stepped on the CPU
};
class GsVulkan {
public:
    // nullptr and the reason in msg when there is no usable device (or the build has no Vulkan); else msg = device name
    static std::shared_ptr<GsVulkan> create(std::string& msg);
    virtual ~GsVulkan() = default;
    // frame / depth: pages the primitive may write; in: pages its texture is read from. layout: equal values mean
    // the same frame and depth buffers. line: per-column u of a sprite, or 7 words per step of a line piece. vram is used only if the batch must be flushed.
    virtual void add(u32* vram, VkPrim p, const u32* pal, u32 npal, const u32* line, u32 nline,
                     const GsPages& frame, const GsPages& depth, const GsPages& in, u64 layout) = 0;
    // Draws everything queued and waits for the GPU; vram is up to date on return
    virtual void flush(u32* vram) = 0;
    // The CPU is about to read these pages of vram (or write them, if cpu_writes): waits only as far as it must
    virtual void acquire(u32* vram, const GsPages& pages, bool cpu_writes) = 0;
    // Starts drawing what is queued without waiting for it
    virtual void kick(u32* vram) = 0;
    bool pending() const { return busy; }
    GsPages written, read;   // by the queued batch and those the GPU is still drawing
    u64 prims{}, batches{}, passes{}, cpu_prims{};
    double wait_seconds{};   // time the CPU was blocked waiting for the GPU
    bool failed{};           // the device was lost: stop using it
protected:
    bool busy = false;
};
}
