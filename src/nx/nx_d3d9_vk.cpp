// nx_d3d9_vk.cpp -- T5Jool's native Vulkan renderer: the engine's Direct3D 9 calls straight to Vulkan.
//
// The third renderer next to DXVK and the OpenGL ES layer (nx_d3d9_null.cpp), selected with T5_RENDERER=vk. It
// implements only what this engine asks of D3D9, the same subset the OpenGL ES layer does, and leans on the same
// shader translator (nx_d3d9_shader.cpp, in its Vulkan dialect) with glslang turning its GLSL into SPIR-V.
//
// How the D3D9 model meets Vulkan here:
//
//   * State is recorded as the engine sets it and acted on at the draw: a pipeline per combination of shaders,
//     vertex layout, fixed-function state and render pass formats, kept in a cache that is saved to disk.
//   * Render passes begin lazily, at the first draw after a change of target. A Clear of the whole target before
//     that becomes the pass's load operation, which is what a tiler (Mali, Adreno) wants.
//   * Buffers live in host-visible memory and Lock hands out the mapped bytes. A lock that would overwrite bytes
//     the GPU may still read (DISCARD, or no flag while in use) moves the buffer to new memory instead.
//   * Textures keep a CPU copy, as in the OpenGL ES layer, and go up to the GPU in a command buffer that runs
//     before the frame's own. DXT goes up as BC when the GPU has it (Adreno), decoded to RGBA8 when not (Mali).
//   * Every target is drawn with D3D9's top-row-first rows: the vertex shader flips y, and Vulkan's framebuffer
//     origin is the top left like D3D9's, so viewports, scissors and clear rectangles are D3D9's own numbers.
//   * Two frames in flight. Present blits the back buffer into the swap chain image.
//
// Every facade call holds one lock (NxVkLock, in the generated thunks): the engine creates and locks resources
// from its streaming threads while the render thread draws.
#include <stdarg.h>
#include <d3d9.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <dlfcn.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <pthread.h>
#include <cstdlib>
#include <condition_variable>
#include <thread>
#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "nx_d3d9_shader.h"

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#ifdef __ANDROID__
#include <android/native_window.h>
#include <vulkan/vulkan_android.h>
ANativeWindow *t5gl_NativeWindow(void);   // t5_user32.cpp (C++ linkage, as nx_gl_platform.h has it)
extern std::atomic<int> g_t5WindowGeneration;   // t5_user32.cpp: counts the app coming back to the foreground
#endif

#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>
#if __has_include(<glslang/SPIRV/GlslangToSpv.h>)
#include <glslang/SPIRV/GlslangToSpv.h>
#else
#include <SPIRV/GlslangToSpv.h>
#endif

#ifndef D3DERR_NOTFOUND
#define D3DERR_NOTFOUND ((HRESULT)0x88760866)
#endif
enum { NXVK_BLEND_BOTHSRCALPHA = 12, NXVK_BLEND_BOTHINVSRCALPHA = 13, NXVK_QUERY_TIMESTAMPFREQ = 11 };

#define VKLOG(...) do { printf("[t5-vk] " __VA_ARGS__); fflush(stdout); } while (0)

namespace t5vk {

// ===========================================================================
// Lock
// ===========================================================================
static std::recursive_mutex s_vkMutex;
struct NxVkLock {
    NxVkLock() { s_vkMutex.lock(); }
    ~NxVkLock() { s_vkMutex.unlock(); }
};

// ===========================================================================
// Vulkan entry points, loaded at run time (the custom driver path hands over its own vkGetInstanceProcAddr)
// ===========================================================================
#define NXVK_GLOBAL(X) X(vkCreateInstance) X(vkEnumerateInstanceExtensionProperties)
#define NXVK_INSTANCE(X) \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) \
    X(vkGetPhysicalDeviceFeatures) X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceFormatProperties) X(vkCreateDevice) \
    X(vkGetDeviceProcAddr) X(vkEnumerateDeviceExtensionProperties) X(vkDestroySurfaceKHR) \
    X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR) X(vkGetPhysicalDeviceSurfacePresentModesKHR) \
    X(vkGetPhysicalDeviceFeatures2)
#define NXVK_DEVICE(X) \
    X(vkGetDeviceQueue) X(vkDeviceWaitIdle) X(vkDestroyDevice) X(vkAllocateMemory) X(vkFreeMemory) \
    X(vkMapMemory) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) \
    X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkBindImageMemory) \
    X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateSampler) X(vkDestroySampler) \
    X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreatePipelineCache) X(vkGetPipelineCacheData) \
    X(vkDestroyPipelineCache) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) X(vkCreatePipelineLayout) \
    X(vkCreateDescriptorSetLayout) X(vkCreateDescriptorPool) X(vkResetDescriptorPool) \
    X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCreateRenderPass) X(vkDestroyRenderPass) \
    X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCreateCommandPool) X(vkResetCommandPool) \
    X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCreateFence) \
    X(vkWaitForFences) X(vkGetFenceStatus) X(vkResetFences) X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkQueueSubmit) \
    X(vkQueueWaitIdle) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) \
    X(vkCmdBindDescriptorSets) X(vkCmdBindVertexBuffers) X(vkCmdBindIndexBuffer) X(vkCmdDraw) \
    X(vkCmdDrawIndexed) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdSetDepthBias) \
    X(vkCmdSetBlendConstants) X(vkCmdSetStencilCompareMask) X(vkCmdSetStencilWriteMask) \
    X(vkCmdSetStencilReference) X(vkCmdPushConstants) X(vkCmdPipelineBarrier) X(vkCmdCopyBufferToImage) \
    X(vkCmdCopyImageToBuffer) X(vkCmdBlitImage) X(vkCmdCopyImage) X(vkCmdClearAttachments) \
    X(vkCmdClearColorImage) X(vkCmdClearDepthStencilImage) X(vkCreateQueryPool) X(vkCmdResetQueryPool) \
    X(vkCmdWriteTimestamp) X(vkGetQueryPoolResults) X(vkCmdBeginQuery) X(vkCmdEndQuery)
#define NXVK_SWAPCHAIN(X) \
    X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR) X(vkGetSwapchainImagesKHR) X(vkAcquireNextImageKHR) \
    X(vkQueuePresentKHR)

#define NXVK_DECLARE(name) static PFN_##name name;
static PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;
NXVK_GLOBAL(NXVK_DECLARE)
NXVK_INSTANCE(NXVK_DECLARE)
NXVK_DEVICE(NXVK_DECLARE)
NXVK_SWAPCHAIN(NXVK_DECLARE)
#ifdef __ANDROID__
static PFN_vkCreateAndroidSurfaceKHR vkCreateAndroidSurfaceKHR;
#endif
#undef NXVK_DECLARE

// ===========================================================================
// Command stream: the vkCmd* calls recorded by a second thread
// ===========================================================================
// DXVK records its Vulkan commands on a thread of its own while the game's render thread goes on; here the
// render thread did both, and split-screen (6000 draws a frame) was held by the CPU. With the stream on, the
// vkCmd* pointers lead to functions that copy their arguments into a ring, and a worker makes the real calls in
// the same order. vkQueueSubmit, vkResetCommandPool and the waits drain the ring first. T5_VK_CSTHREAD=0 turns
// it off.
static struct NxVkReal {
#define NXVK_REAL_DECL(name) PFN_##name name;
    NXVK_REAL_DECL(vkCmdBeginRenderPass) NXVK_REAL_DECL(vkCmdEndRenderPass) NXVK_REAL_DECL(vkCmdBindPipeline)
    NXVK_REAL_DECL(vkCmdBindDescriptorSets) NXVK_REAL_DECL(vkCmdBindVertexBuffers)
    NXVK_REAL_DECL(vkCmdBindIndexBuffer) NXVK_REAL_DECL(vkCmdDraw) NXVK_REAL_DECL(vkCmdDrawIndexed)
    NXVK_REAL_DECL(vkCmdSetViewport) NXVK_REAL_DECL(vkCmdSetScissor) NXVK_REAL_DECL(vkCmdSetDepthBias)
    NXVK_REAL_DECL(vkCmdSetBlendConstants) NXVK_REAL_DECL(vkCmdSetStencilCompareMask)
    NXVK_REAL_DECL(vkCmdSetStencilWriteMask) NXVK_REAL_DECL(vkCmdSetStencilReference)
    NXVK_REAL_DECL(vkCmdPushConstants) NXVK_REAL_DECL(vkCmdPipelineBarrier) NXVK_REAL_DECL(vkCmdCopyBufferToImage)
    NXVK_REAL_DECL(vkCmdCopyImageToBuffer) NXVK_REAL_DECL(vkCmdBlitImage) NXVK_REAL_DECL(vkCmdCopyImage)
    NXVK_REAL_DECL(vkCmdClearAttachments) NXVK_REAL_DECL(vkCmdClearColorImage)
    NXVK_REAL_DECL(vkCmdClearDepthStencilImage) NXVK_REAL_DECL(vkCmdResetQueryPool)
    NXVK_REAL_DECL(vkCmdWriteTimestamp) NXVK_REAL_DECL(vkCmdBeginQuery) NXVK_REAL_DECL(vkCmdEndQuery)
    NXVK_REAL_DECL(vkBeginCommandBuffer) NXVK_REAL_DECL(vkEndCommandBuffer) NXVK_REAL_DECL(vkQueueSubmit)
    NXVK_REAL_DECL(vkResetCommandPool) NXVK_REAL_DECL(vkQueueWaitIdle) NXVK_REAL_DECL(vkDeviceWaitIdle)
#undef NXVK_REAL_DECL
} s_real;

struct NxVkCsHdr {
    void (*run)(void *);
    uint32_t size;
    uint32_t wrap;
};
enum : uint32_t { NXVK_CS_BYTES = 8u << 20 };
static uint8_t *s_csRing;
static uint64_t s_csWrite;                      // the render thread's
static std::atomic<uint64_t> s_csPublished{0};  // written up to here
static std::atomic<uint64_t> s_csRead{0};       // run up to here
static std::atomic<bool> s_csSleeping{false}, s_csQuit{false};
static std::mutex s_csMutex;
static std::condition_variable s_csWake, s_csIdle;
static std::thread s_csThread;
static bool s_csOn;

static inline uint32_t nxVkCsAlign(size_t n) { return (uint32_t)((n + 15) & ~(size_t)15); }

static void nxVkCsWorker(void)
{
#ifdef __linux__
    pthread_setname_np(pthread_self(), "t5vk-cs");
#endif
    uint64_t r = s_csRead.load(std::memory_order_relaxed);
    for (;;) {
        uint64_t w = s_csPublished.load(std::memory_order_acquire);
        if (r == w) {
            // a short spin: the next command usually follows within microseconds
            for (int i = 0; i < 2000 && r == w; ++i) {
#if defined(__aarch64__)
                __asm__ __volatile__("yield");
#elif defined(__x86_64__) || defined(__i386__)
                __builtin_ia32_pause();
#endif
                w = s_csPublished.load(std::memory_order_acquire);
            }
        }
        if (r == w) {
            std::unique_lock<std::mutex> lk(s_csMutex);
            s_csIdle.notify_all();
            s_csSleeping.store(true, std::memory_order_seq_cst);
            // (with a timeout as well: a wake-up lost to a race costs 2 ms, never a hang)
            s_csWake.wait_for(lk, std::chrono::milliseconds(2), [&] {
                return s_csQuit.load() || s_csPublished.load(std::memory_order_seq_cst) != r;
            });
            s_csSleeping.store(false, std::memory_order_relaxed);
            if (s_csQuit.load() && s_csPublished.load(std::memory_order_acquire) == r)
                return;
            continue;
        }
        while (r != w) {
            NxVkCsHdr *h = (NxVkCsHdr *)(s_csRing + (r % NXVK_CS_BYTES));
            if (!h->wrap)
                h->run((uint8_t *)h + nxVkCsAlign(sizeof(NxVkCsHdr)));
            r += h->size;
            s_csRead.store(r, std::memory_order_release);
        }
    }
}

static void nxVkCsWakeWorker(void)
{
    if (s_csSleeping.load(std::memory_order_seq_cst)) {
        std::lock_guard<std::mutex> lk(s_csMutex);
        s_csWake.notify_one();
    }
}

// Waits until the worker has made every call recorded so far.
static void nxVkCsDrain(void)
{
    if (!s_csOn)
        return;
    if (s_csRead.load(std::memory_order_acquire) == s_csWrite)
        return;
    nxVkCsWakeWorker();
    for (int i = 0; i < 4000; ++i)
        if (s_csRead.load(std::memory_order_acquire) == s_csWrite)
            return;
    std::unique_lock<std::mutex> lk(s_csMutex);
    s_csWake.notify_one();
    s_csIdle.wait_for(lk, std::chrono::milliseconds(50), [] {
        return s_csRead.load(std::memory_order_acquire) == s_csWrite;
    });
    while (s_csRead.load(std::memory_order_acquire) != s_csWrite) {
        s_csWake.notify_one();
        s_csIdle.wait_for(lk, std::chrono::milliseconds(2));
    }
}

static uint8_t *nxVkCsReserve(uint32_t need)
{
    uint32_t at = (uint32_t)(s_csWrite % NXVK_CS_BYTES);
    const uint32_t tail = NXVK_CS_BYTES - at;
    const uint32_t pad = tail < need ? tail : 0;
    // room: what is written and not yet run, the padding to the start, and this command
    while (s_csWrite + pad + need - s_csRead.load(std::memory_order_acquire) > NXVK_CS_BYTES) {
        s_csPublished.store(s_csWrite, std::memory_order_release);
        nxVkCsWakeWorker();
        std::this_thread::yield();
    }
    if (pad) {
        NxVkCsHdr *h = (NxVkCsHdr *)(s_csRing + at);
        h->run = nullptr;
        h->size = pad;
        h->wrap = 1;
        s_csWrite += pad;
        at = 0;
    }
    return s_csRing + at;
}

template <class F> static void nxVkCsPush(F &&f)
{
    using T = typename std::decay<F>::type;
    const uint32_t head = nxVkCsAlign(sizeof(NxVkCsHdr)), need = head + nxVkCsAlign(sizeof(T));
    uint8_t *p = nxVkCsReserve(need);
    NxVkCsHdr *h = (NxVkCsHdr *)p;
    h->run = [](void *o) {
        T *t = (T *)o;
        (*t)();
        t->~T();
    };
    h->size = need;
    h->wrap = 0;
    new (p + head) T(std::forward<F>(f));
    s_csWrite += need;
    s_csPublished.store(s_csWrite, std::memory_order_seq_cst);
    nxVkCsWakeWorker();
}

template <class T> static std::vector<T> nxVkCsCopy(const T *p, uint32_t n)
{
    return p && n ? std::vector<T>(p, p + n) : std::vector<T>();
}

// The recorders, one per vkCmd* the backend uses
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdBeginRenderPass(VkCommandBuffer cb, const VkRenderPassBeginInfo *bi,
                                                            VkSubpassContents c)
{
    VkRenderPassBeginInfo info = *bi;
    std::vector<VkClearValue> clears = nxVkCsCopy(bi->pClearValues, bi->clearValueCount);
    nxVkCsPush([=]() mutable {
        info.pClearValues = clears.empty() ? nullptr : clears.data();
        s_real.vkCmdBeginRenderPass(cb, &info, c);
    });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdEndRenderPass(VkCommandBuffer cb)
{
    nxVkCsPush([=] { s_real.vkCmdEndRenderPass(cb); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdBindPipeline(VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipeline p)
{
    nxVkCsPush([=] { s_real.vkCmdBindPipeline(cb, bp, p); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdBindDescriptorSets(VkCommandBuffer cb, VkPipelineBindPoint bp,
                                                               VkPipelineLayout layout, uint32_t first, uint32_t n,
                                                               const VkDescriptorSet *sets, uint32_t nd,
                                                               const uint32_t *offs)
{
    if (n <= 4 && nd <= 4) {
        struct {
            VkDescriptorSet s[4];
            uint32_t o[4];
        } a = {};
        memcpy(a.s, sets, n * sizeof(VkDescriptorSet));
        if (nd)
            memcpy(a.o, offs, nd * sizeof(uint32_t));
        nxVkCsPush([=] { s_real.vkCmdBindDescriptorSets(cb, bp, layout, first, n, a.s, nd, nd ? a.o : nullptr); });
        return;
    }
    std::vector<VkDescriptorSet> s = nxVkCsCopy(sets, n);
    std::vector<uint32_t> o = nxVkCsCopy(offs, nd);
    nxVkCsPush([=] { s_real.vkCmdBindDescriptorSets(cb, bp, layout, first, n, s.data(), nd, nd ? o.data() : nullptr); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdBindVertexBuffers(VkCommandBuffer cb, uint32_t first, uint32_t n,
                                                              const VkBuffer *bufs, const VkDeviceSize *offs)
{
    if (n <= 2) {
        struct {
            VkBuffer b[2];
            VkDeviceSize o[2];
        } a = {};
        memcpy(a.b, bufs, n * sizeof(VkBuffer));
        memcpy(a.o, offs, n * sizeof(VkDeviceSize));
        nxVkCsPush([=] { s_real.vkCmdBindVertexBuffers(cb, first, n, a.b, a.o); });
        return;
    }
    std::vector<VkBuffer> b = nxVkCsCopy(bufs, n);
    std::vector<VkDeviceSize> o = nxVkCsCopy(offs, n);
    nxVkCsPush([=] { s_real.vkCmdBindVertexBuffers(cb, first, n, b.data(), o.data()); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdBindIndexBuffer(VkCommandBuffer cb, VkBuffer b, VkDeviceSize off,
                                                            VkIndexType t)
{
    nxVkCsPush([=] { s_real.vkCmdBindIndexBuffer(cb, b, off, t); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdDraw(VkCommandBuffer cb, uint32_t vc, uint32_t ic, uint32_t fv,
                                                 uint32_t fi)
{
    nxVkCsPush([=] { s_real.vkCmdDraw(cb, vc, ic, fv, fi); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdDrawIndexed(VkCommandBuffer cb, uint32_t ic, uint32_t inst, uint32_t fi,
                                                        int32_t vo, uint32_t finst)
{
    nxVkCsPush([=] { s_real.vkCmdDrawIndexed(cb, ic, inst, fi, vo, finst); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdSetViewport(VkCommandBuffer cb, uint32_t first, uint32_t n,
                                                        const VkViewport *v)
{
    if (n == 1) {
        const VkViewport one = *v;
        nxVkCsPush([=] { s_real.vkCmdSetViewport(cb, first, 1, &one); });
        return;
    }
    std::vector<VkViewport> a = nxVkCsCopy(v, n);
    nxVkCsPush([=] { s_real.vkCmdSetViewport(cb, first, n, a.data()); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdSetScissor(VkCommandBuffer cb, uint32_t first, uint32_t n,
                                                       const VkRect2D *r)
{
    if (n == 1) {
        const VkRect2D one = *r;
        nxVkCsPush([=] { s_real.vkCmdSetScissor(cb, first, 1, &one); });
        return;
    }
    std::vector<VkRect2D> a = nxVkCsCopy(r, n);
    nxVkCsPush([=] { s_real.vkCmdSetScissor(cb, first, n, a.data()); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdSetDepthBias(VkCommandBuffer cb, float c, float cl, float s)
{
    nxVkCsPush([=] { s_real.vkCmdSetDepthBias(cb, c, cl, s); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdSetBlendConstants(VkCommandBuffer cb, const float c[4])
{
    struct {
        float v[4];
    } a;
    memcpy(a.v, c, sizeof(a.v));
    nxVkCsPush([=] { s_real.vkCmdSetBlendConstants(cb, a.v); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdSetStencilCompareMask(VkCommandBuffer cb, VkStencilFaceFlags f, uint32_t v)
{
    nxVkCsPush([=] { s_real.vkCmdSetStencilCompareMask(cb, f, v); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdSetStencilWriteMask(VkCommandBuffer cb, VkStencilFaceFlags f, uint32_t v)
{
    nxVkCsPush([=] { s_real.vkCmdSetStencilWriteMask(cb, f, v); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdSetStencilReference(VkCommandBuffer cb, VkStencilFaceFlags f, uint32_t v)
{
    nxVkCsPush([=] { s_real.vkCmdSetStencilReference(cb, f, v); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdPushConstants(VkCommandBuffer cb, VkPipelineLayout layout,
                                                          VkShaderStageFlags st, uint32_t off, uint32_t size,
                                                          const void *data)
{
    if (size <= 128) {
        struct {
            uint8_t b[128];
        } a;
        memcpy(a.b, data, size);
        nxVkCsPush([=] { s_real.vkCmdPushConstants(cb, layout, st, off, size, a.b); });
        return;
    }
    std::vector<uint8_t> a((const uint8_t *)data, (const uint8_t *)data + size);
    nxVkCsPush([=] { s_real.vkCmdPushConstants(cb, layout, st, off, size, a.data()); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdPipelineBarrier(VkCommandBuffer cb, VkPipelineStageFlags src,
                                                            VkPipelineStageFlags dst, VkDependencyFlags dep,
                                                            uint32_t nm, const VkMemoryBarrier *m, uint32_t nb,
                                                            const VkBufferMemoryBarrier *b, uint32_t ni,
                                                            const VkImageMemoryBarrier *i)
{
    std::vector<VkMemoryBarrier> vm = nxVkCsCopy(m, nm);
    std::vector<VkBufferMemoryBarrier> vb = nxVkCsCopy(b, nb);
    std::vector<VkImageMemoryBarrier> vi = nxVkCsCopy(i, ni);
    nxVkCsPush([=] {
        s_real.vkCmdPipelineBarrier(cb, src, dst, dep, nm, vm.empty() ? nullptr : vm.data(), nb,
                                    vb.empty() ? nullptr : vb.data(), ni, vi.empty() ? nullptr : vi.data());
    });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdCopyBufferToImage(VkCommandBuffer cb, VkBuffer b, VkImage img,
                                                              VkImageLayout l, uint32_t n, const VkBufferImageCopy *r)
{
    std::vector<VkBufferImageCopy> v = nxVkCsCopy(r, n);
    nxVkCsPush([=] { s_real.vkCmdCopyBufferToImage(cb, b, img, l, n, v.data()); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage img, VkImageLayout l,
                                                              VkBuffer b, uint32_t n, const VkBufferImageCopy *r)
{
    std::vector<VkBufferImageCopy> v = nxVkCsCopy(r, n);
    nxVkCsPush([=] { s_real.vkCmdCopyImageToBuffer(cb, img, l, b, n, v.data()); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdBlitImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d,
                                                      VkImageLayout dl, uint32_t n, const VkImageBlit *r,
                                                      VkFilter f)
{
    std::vector<VkImageBlit> v = nxVkCsCopy(r, n);
    nxVkCsPush([=] { s_real.vkCmdBlitImage(cb, s, sl, d, dl, n, v.data(), f); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdCopyImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d,
                                                      VkImageLayout dl, uint32_t n, const VkImageCopy *r)
{
    std::vector<VkImageCopy> v = nxVkCsCopy(r, n);
    nxVkCsPush([=] { s_real.vkCmdCopyImage(cb, s, sl, d, dl, n, v.data()); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdClearAttachments(VkCommandBuffer cb, uint32_t na,
                                                             const VkClearAttachment *a, uint32_t nr,
                                                             const VkClearRect *r)
{
    std::vector<VkClearAttachment> va = nxVkCsCopy(a, na);
    std::vector<VkClearRect> vr = nxVkCsCopy(r, nr);
    nxVkCsPush([=] { s_real.vkCmdClearAttachments(cb, na, va.data(), nr, vr.data()); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdClearColorImage(VkCommandBuffer cb, VkImage img, VkImageLayout l,
                                                            const VkClearColorValue *c, uint32_t n,
                                                            const VkImageSubresourceRange *r)
{
    const VkClearColorValue col = *c;
    std::vector<VkImageSubresourceRange> v = nxVkCsCopy(r, n);
    nxVkCsPush([=] { s_real.vkCmdClearColorImage(cb, img, l, &col, n, v.data()); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdClearDepthStencilImage(VkCommandBuffer cb, VkImage img, VkImageLayout l,
                                                                   const VkClearDepthStencilValue *c, uint32_t n,
                                                                   const VkImageSubresourceRange *r)
{
    const VkClearDepthStencilValue val = *c;
    std::vector<VkImageSubresourceRange> v = nxVkCsCopy(r, n);
    nxVkCsPush([=] { s_real.vkCmdClearDepthStencilImage(cb, img, l, &val, n, v.data()); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdResetQueryPool(VkCommandBuffer cb, VkQueryPool p, uint32_t f, uint32_t n)
{
    nxVkCsPush([=] { s_real.vkCmdResetQueryPool(cb, p, f, n); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdWriteTimestamp(VkCommandBuffer cb, VkPipelineStageFlagBits st,
                                                           VkQueryPool p, uint32_t q)
{
    nxVkCsPush([=] { s_real.vkCmdWriteTimestamp(cb, st, p, q); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdBeginQuery(VkCommandBuffer cb, VkQueryPool p, uint32_t q,
                                                       VkQueryControlFlags f)
{
    nxVkCsPush([=] { s_real.vkCmdBeginQuery(cb, p, q, f); });
}
static VKAPI_ATTR void VKAPI_CALL nxCs_vkCmdEndQuery(VkCommandBuffer cb, VkQueryPool p, uint32_t q)
{
    nxVkCsPush([=] { s_real.vkCmdEndQuery(cb, p, q); });
}
static VKAPI_ATTR VkResult VKAPI_CALL nxCs_vkBeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo *bi)
{
    VkCommandBufferBeginInfo info = *bi;
    info.pInheritanceInfo = nullptr;   // primary command buffers only
    nxVkCsPush([=] { s_real.vkBeginCommandBuffer(cb, &info); });
    return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL nxCs_vkEndCommandBuffer(VkCommandBuffer cb)
{
    nxVkCsPush([=] { s_real.vkEndCommandBuffer(cb); });
    return VK_SUCCESS;
}
// The calls that need every recorded command made first
static VKAPI_ATTR VkResult VKAPI_CALL nxCs_vkQueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo *si, VkFence f)
{
    nxVkCsDrain();
    return s_real.vkQueueSubmit(q, n, si, f);
}
static VKAPI_ATTR VkResult VKAPI_CALL nxCs_vkResetCommandPool(VkDevice d, VkCommandPool p, VkCommandPoolResetFlags f)
{
    nxVkCsDrain();
    return s_real.vkResetCommandPool(d, p, f);
}
static VKAPI_ATTR VkResult VKAPI_CALL nxCs_vkQueueWaitIdle(VkQueue q)
{
    nxVkCsDrain();
    return s_real.vkQueueWaitIdle(q);
}
static VKAPI_ATTR VkResult VKAPI_CALL nxCs_vkDeviceWaitIdle(VkDevice d)
{
    nxVkCsDrain();
    return s_real.vkDeviceWaitIdle(d);
}

static void nxVkCsStop(void)
{
    if (!s_csOn)
        return;
    nxVkCsDrain();
    {
        std::lock_guard<std::mutex> lk(s_csMutex);
        s_csQuit.store(true);
        s_csWake.notify_all();
    }
    if (s_csThread.joinable())
        s_csThread.join();
    s_csOn = false;
}

// After the device's functions are loaded: point the vkCmd* functions at the recorders.
static void nxVkCsStart(void)
{
    const char *e = getenv("T5_VK_CSTHREAD");
    if (e && e[0] == '0') {
        VKLOG("command stream thread off (T5_VK_CSTHREAD=0)\n");
        return;
    }
    // One more busy thread helps a CPU with cores to spare and costs one without: with fewer than six cores
    // (four-core phones) the engine's own threads already fill them, and the 0.23 thread made frames slower.
    // T5_VK_CSTHREAD=1 turns it on anyway.
    const long cores = sysconf(_SC_NPROCESSORS_CONF);
    if (!(e && e[0] == '1') && cores > 0 && cores < 6) {
        VKLOG("command stream thread off: %ld CPU cores (T5_VK_CSTHREAD=1 turns it on)\n", cores);
        return;
    }
    void *ring = nullptr;
    if (posix_memalign(&ring, 64, NXVK_CS_BYTES) != 0 || !ring)
        return;
    s_csRing = (uint8_t *)ring;
#define NXVK_CS_HOOK(name)          \
    s_real.name = name;             \
    name = (PFN_##name)nxCs_##name;
    NXVK_CS_HOOK(vkCmdBeginRenderPass) NXVK_CS_HOOK(vkCmdEndRenderPass) NXVK_CS_HOOK(vkCmdBindPipeline)
    NXVK_CS_HOOK(vkCmdBindDescriptorSets) NXVK_CS_HOOK(vkCmdBindVertexBuffers) NXVK_CS_HOOK(vkCmdBindIndexBuffer)
    NXVK_CS_HOOK(vkCmdDraw) NXVK_CS_HOOK(vkCmdDrawIndexed) NXVK_CS_HOOK(vkCmdSetViewport)
    NXVK_CS_HOOK(vkCmdSetScissor) NXVK_CS_HOOK(vkCmdSetDepthBias) NXVK_CS_HOOK(vkCmdSetBlendConstants)
    NXVK_CS_HOOK(vkCmdSetStencilCompareMask) NXVK_CS_HOOK(vkCmdSetStencilWriteMask)
    NXVK_CS_HOOK(vkCmdSetStencilReference) NXVK_CS_HOOK(vkCmdPushConstants) NXVK_CS_HOOK(vkCmdPipelineBarrier)
    NXVK_CS_HOOK(vkCmdCopyBufferToImage) NXVK_CS_HOOK(vkCmdCopyImageToBuffer) NXVK_CS_HOOK(vkCmdBlitImage)
    NXVK_CS_HOOK(vkCmdCopyImage) NXVK_CS_HOOK(vkCmdClearAttachments) NXVK_CS_HOOK(vkCmdClearColorImage)
    NXVK_CS_HOOK(vkCmdClearDepthStencilImage) NXVK_CS_HOOK(vkCmdResetQueryPool) NXVK_CS_HOOK(vkCmdWriteTimestamp)
    NXVK_CS_HOOK(vkCmdBeginQuery) NXVK_CS_HOOK(vkCmdEndQuery) NXVK_CS_HOOK(vkBeginCommandBuffer)
    NXVK_CS_HOOK(vkEndCommandBuffer) NXVK_CS_HOOK(vkQueueSubmit) NXVK_CS_HOOK(vkResetCommandPool)
    NXVK_CS_HOOK(vkQueueWaitIdle) NXVK_CS_HOOK(vkDeviceWaitIdle)
#undef NXVK_CS_HOOK
    s_csOn = true;
    s_csThread = std::thread(nxVkCsWorker);
    VKLOG("command stream thread on: Vulkan commands are recorded on a thread of their own\n");
}

// ===========================================================================
// Device-wide state
// ===========================================================================
enum { NXVK_FRAMES = 2, NXVK_SAMPLERS = 16, NXVK_VS_SAMPLERS = 4, NXVK_STREAMS = 8, NXVK_RS = 256,
       NXVK_SAMP_STATES = 14, NXVK_CONST_ROWS = 256, NXVK_VTX_SAMPLER0 = 257, NXVK_NULL_BINDING = 15,
       NXVK_CONST_RANGE = NXVK_CONST_ROWS * 16, NXVK_PUSH_BYTES = 24 };

static VkInstance s_instance;
static VkPhysicalDevice s_phys;
static VkPhysicalDeviceProperties s_props;
static VkPhysicalDeviceMemoryProperties s_memProps;
static VkPhysicalDeviceFeatures s_featuresOn;
static VkDevice s_dev;
static VkQueue s_queue;
static uint32_t s_queueFamily;
static VkSurfaceKHR s_surface;
static bool s_hasSwapchainExt;
static bool s_headless;            // no window (the desktop test harness): frames end without a present
#ifdef __ANDROID__
// The window the surface was made for. Android takes the window away when the app goes to the background and
// gives a new one when it comes back: the old surface then presents nowhere (a black screen after coming back
// from the recent apps), so the surface and its swap chain are made again for the new window.
static ANativeWindow *s_surfaceWindow;
static int s_surfaceGeneration;
static bool s_surfaceLost;
#endif
static VkPipelineCache s_pipeCache;
static VkPipelineLayout s_pipeLayout;
static VkDescriptorSetLayout s_setLayoutConst, s_setLayoutTex;
static VkDescriptorPool s_constPool;
static VkSampler s_cmpSampler;     // the shadow-map comparison sampler, immutable in set 1   // set 0 of every ring chunk, for the device's lifetime
static bool s_vkFailed;            // initialisation failed: every call becomes a no-op
static std::string s_cacheDir;

// ===========================================================================
// Memory: arenas of large allocations, carved with a first-fit free list
// ===========================================================================
struct NxVkArena;
struct NxVkBlock {
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkBuffer buf = VK_NULL_HANDLE;     // buffer arenas: one buffer over the whole block
    uint8_t *map = nullptr;
    VkDeviceSize size = 0;
    std::map<VkDeviceSize, VkDeviceSize> free;   // offset -> length
};
struct NxVkArena {
    uint32_t memType = ~0u;
    VkBufferUsageFlags usage = 0;      // 0: an image arena
    VkDeviceSize blockSize = 0;
    std::vector<NxVkBlock *> blocks;
};
struct NxVkAlloc {
    NxVkArena *arena = nullptr;
    uint32_t block = 0;
    VkDeviceSize off = 0, size = 0;
    VkBuffer buffer() const { return arena ? arena->blocks[block]->buf : VK_NULL_HANDLE; }
    VkDeviceMemory memory() const { return arena ? arena->blocks[block]->mem : VK_NULL_HANDLE; }
    uint8_t *ptr() const { return arena && arena->blocks[block]->map ? arena->blocks[block]->map + off : nullptr; }
    explicit operator bool() const { return arena != nullptr; }
};

static uint64_t s_bytesBuffers, s_bytesImages;

static uint32_t nxVkMemType(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags prefer)
{
    for (uint32_t i = 0; i < s_memProps.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (s_memProps.memoryTypes[i].propertyFlags & (want | prefer)) == (want | prefer))
            return i;
    for (uint32_t i = 0; i < s_memProps.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (s_memProps.memoryTypes[i].propertyFlags & want) == want)
            return i;
    return ~0u;
}

static NxVkBlock *nxVkNewBlock(NxVkArena *a, VkDeviceSize size)
{
    NxVkBlock *b = new NxVkBlock;
    b->size = size;
    if (a->usage) {
        VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        bi.size = size;
        bi.usage = a->usage;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(s_dev, &bi, nullptr, &b->buf) != VK_SUCCESS) { delete b; return nullptr; }
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(s_dev, b->buf, &req);
        if (a->memType == ~0u)
            a->memType = nxVkMemType(req.memoryTypeBits,
                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        size = req.size;
    }
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = size;
    ai.memoryTypeIndex = a->memType;
    if (a->memType == ~0u || vkAllocateMemory(s_dev, &ai, nullptr, &b->mem) != VK_SUCCESS) {
        if (b->buf) vkDestroyBuffer(s_dev, b->buf, nullptr);
        VKLOG("out of memory: a block of %llu bytes (memory type %u)\n", (unsigned long long)size, a->memType);
        delete b;
        return nullptr;
    }
    if (b->buf)
        vkBindBufferMemory(s_dev, b->buf, b->mem, 0);
    if (s_memProps.memoryTypes[a->memType].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
        vkMapMemory(s_dev, b->mem, 0, VK_WHOLE_SIZE, 0, (void **)&b->map);
    b->free[0] = b->size;
    (a->usage ? s_bytesBuffers : s_bytesImages) += size;
    return b;
}

static bool nxVkArenaAlloc(NxVkArena *a, VkDeviceSize size, VkDeviceSize align, NxVkAlloc *out)
{
    if (!size) size = 16;
    if (align < 16) align = 16;
    for (int pass = 0; pass < 2; ++pass) {
        for (uint32_t bi = 0; bi < a->blocks.size(); ++bi) {
            NxVkBlock *b = a->blocks[bi];
            for (auto it = b->free.begin(); it != b->free.end(); ++it) {
                VkDeviceSize start = (it->first + align - 1) & ~(align - 1);
                VkDeviceSize end = it->first + it->second;
                if (start + size > end)
                    continue;
                VkDeviceSize off = it->first, len = it->second;
                b->free.erase(it);
                if (start > off) b->free[off] = start - off;
                if (start + size < off + len) b->free[start + size] = off + len - (start + size);
                out->arena = a;
                out->block = bi;
                out->off = start;
                out->size = size;
                return true;
            }
        }
        if (pass)
            break;
        VkDeviceSize bs = a->blockSize;
        if (size + align > bs)
            bs = (size + align + 0xFFFF) & ~(VkDeviceSize)0xFFFF;
        NxVkBlock *nb = nxVkNewBlock(a, bs);
        if (!nb)
            return false;
        a->blocks.push_back(nb);
    }
    return false;
}

static void nxVkArenaFree(const NxVkAlloc &al)
{
    if (!al.arena)
        return;
    NxVkBlock *b = al.arena->blocks[al.block];
    VkDeviceSize off = al.off, len = al.size;
    auto next = b->free.lower_bound(off);
    if (next != b->free.end() && off + len == next->first) {
        len += next->second;
        next = b->free.erase(next);
    }
    if (next != b->free.begin()) {
        auto prev = std::prev(next);
        if (prev->first + prev->second == off) {
            prev->second += len;
            return;
        }
    }
    b->free[off] = len;
}

static NxVkArena s_bufArena;                         // vertex and index buffers
static std::map<uint32_t, NxVkArena> s_imgArenas;    // images, by memory type

// ===========================================================================
// Frames, deferred destruction
// ===========================================================================
struct NxVkRingChunk {
    NxVkAlloc mem;              // its own block (one chunk, one buffer)
    VkDeviceSize used = 0;
    VkDescriptorSet constSet = VK_NULL_HANDLE;
};
struct NxVkFrame {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE, upload = VK_NULL_HANDLE;
    bool uploadBegun = false;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE, rendered = VK_NULL_HANDLE;
    uint64_t serial = 0;
    std::vector<NxVkRingChunk *> chunks;
    unsigned chunkCur = 0;
    std::vector<VkDescriptorPool> texPools;
    unsigned texPoolCur = 0;
    // Texture sets made this frame, by what they hold: a material drawn again (the other split-screen view, the
    // depth prepass, a second light) takes the same set instead of a new one.
    struct TexSetEntry {
        VkDescriptorSet set;
        unsigned mask;
        std::vector<std::pair<VkImageView, VkSampler>> slots;
    };
    std::unordered_map<uint64_t, TexSetEntry> texSetCache;
    bool timed = false;        // its two timestamps were written
    std::vector<struct NxVkQuery *> queries;   // occlusion queries recorded in it, read before its slots reset
    // queries issued again before this frame finished: their old slots, read into their result all the same
    std::vector<std::pair<struct NxVkQuery *, std::vector<uint32_t>>> occOld;
    uint32_t occUsed = 0;                      // occlusion pool slots it has used
};
static NxVkFrame s_frames[NXVK_FRAMES];
static unsigned s_frameIdx;
static uint64_t s_serial = 1;          // the frame being recorded
static uint64_t s_completed = 0;       // every frame up to this one has finished on the GPU
static std::vector<std::pair<uint64_t, std::function<void()>>> s_garbage;
static NxVkArena s_ringArena;          // one block per ring chunk

static NxVkFrame &nxVkCur() { return s_frames[s_frameIdx]; }

// GPU time of a frame: a timestamp where its command buffer starts and one where it ends (the overlay's GPU line).
static VkQueryPool s_timePool;
// Occlusion queries (sun, coronas, flares): a pool of NXVK_OCC_SLOTS slots per frame in flight. They used to
// report nothing visible, which kept the sun flare and the light coronas hidden on this renderer.
enum { NXVK_OCC_SLOTS = 512 };
static VkQueryPool s_occPool;
static bool s_occPrecise;
static struct NxVkQuery *s_occActive;   // the occlusion query between its BEGIN and END
static bool s_occOpen;                  // a pool slot of it is open in the current render pass
static double s_gpuLastMs;
static unsigned s_frameDraws, s_framePasses, s_lastDraws, s_lastPasses;
static VkCommandBuffer nxVkCmd() { return nxVkCur().cmd; }

// Destroyed once every frame that may still use it is done.
static void nxVkDefer(uint64_t lastUse, std::function<void()> fn)
{
    if (!s_dev)
        return;
    if (lastUse <= s_completed) {
        fn();
        return;
    }
    s_garbage.emplace_back(lastUse, std::move(fn));
}

static void nxVkCollect(void)
{
    size_t keep = 0;
    for (size_t i = 0; i < s_garbage.size(); ++i) {
        if (s_garbage[i].first <= s_completed) {
            s_garbage[i].second();
        } else {
            // Not onto itself: a std::function moved into itself comes out empty, and calling it later aborts.
            if (keep != i)
                s_garbage[keep] = std::move(s_garbage[i]);
            ++keep;
        }
    }
    s_garbage.resize(keep);
}

// Per-frame upload memory: constants, staging for textures, DrawPrimitiveUP vertices.
struct NxVkRingSlice {
    VkBuffer buf;
    VkDeviceSize off;
    uint8_t *ptr;
    NxVkRingChunk *chunk;
};
static const VkDeviceSize kRingChunk = 8u << 20;

static NxVkRingChunk *nxVkNewChunk(VkDeviceSize size)
{
    NxVkRingChunk *c = new NxVkRingChunk;
    if (!nxVkArenaAlloc(&s_ringArena, size, 256, &c->mem)) {
        delete c;
        return nullptr;
    }
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = s_constPool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &s_setLayoutConst;
    if (vkAllocateDescriptorSets(s_dev, &ai, &c->constSet) == VK_SUCCESS) {
        VkDescriptorBufferInfo bi[2] = {};
        for (int i = 0; i < 2; ++i) {
            bi[i].buffer = c->mem.buffer();
            bi[i].offset = c->mem.off;
            bi[i].range = NXVK_CONST_RANGE;
        }
        VkWriteDescriptorSet w[2] = {};
        for (int i = 0; i < 2; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = c->constSet;
            w[i].dstBinding = (uint32_t)i;
            w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
            w[i].pBufferInfo = &bi[i];
        }
        vkUpdateDescriptorSets(s_dev, 2, w, 0, nullptr);
    }
    return c;
}

// `tail`: bytes past the slice that must still lie in the chunk (a dynamic uniform buffer reads its whole range).
static bool nxVkRingAlloc(VkDeviceSize size, VkDeviceSize align, VkDeviceSize tail, NxVkRingSlice *out)
{
    NxVkFrame &f = nxVkCur();
    for (;;) {
        if (f.chunkCur < f.chunks.size()) {
            NxVkRingChunk *c = f.chunks[f.chunkCur];
            VkDeviceSize base = c->mem.off;
            VkDeviceSize start = (base + c->used + align - 1) & ~(align - 1);
            if (start + std::max(size, tail) <= base + c->mem.size) {
                c->used = start + size - base;
                out->buf = c->mem.buffer();
                out->off = start;
                out->ptr = c->mem.ptr() + (start - base);
                out->chunk = c;
                return true;
            }
            ++f.chunkCur;
            continue;
        }
        NxVkRingChunk *c = nxVkNewChunk(std::max(kRingChunk, size + tail + align));
        if (!c)
            return false;
        f.chunks.push_back(c);
    }
}

// ===========================================================================
// Formats
// ===========================================================================
enum : unsigned char { CONV_NONE, CONV_DXT1, CONV_DXT3, CONV_DXT5, CONV_A4R4G4B4, CONV_X4R4G4B4 };
struct NxVkFmt {
    VkFormat fmt;
    VkComponentMapping swz;
    unsigned char conv;        // CPU conversion to R8G8B8A8 before the upload
    bool depth, stencil;
    bool clampOut;             // a 16-bit unorm target held as half floats (no renderable UNORM16)
    bool intz;                 // D3D9's INTZ: a depth buffer read as its depth in every channel, not compared
    bool nullRt;               // the NULL render target: a depth-only pass, no colour image at all
};
#define SW_ID { VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY }
#define SW(r, g, b, a) { VK_COMPONENT_SWIZZLE_##r, VK_COMPONENT_SWIZZLE_##g, VK_COMPONENT_SWIZZLE_##b, VK_COMPONENT_SWIZZLE_##a }

static bool s_hasBC;
static VkFormat s_fmtD24S8 = VK_FORMAT_D24_UNORM_S8_UINT, s_fmtD24X8 = VK_FORMAT_X8_D24_UNORM_PACK32;
static bool s_unorm16Target;

static bool nxVkFormatFeature(VkFormat f, VkFormatFeatureFlags want)
{
    VkFormatProperties p;
    vkGetPhysicalDeviceFormatProperties(s_phys, f, &p);
    return (p.optimalTilingFeatures & want) == want;
}

static bool nxVkIsDXT(D3DFORMAT f)
{
    return f == D3DFMT_DXT1 || f == D3DFMT_DXT2 || f == D3DFMT_DXT3 || f == D3DFMT_DXT4 || f == D3DFMT_DXT5;
}

static bool nxVkFormat(D3DFORMAT f, NxVkFmt *o)
{
    *o = NxVkFmt{ VK_FORMAT_UNDEFINED, SW_ID, CONV_NONE, false, false, false, false, false };
    auto set = [o](VkFormat vf, VkComponentMapping s = SW_ID) { o->fmt = vf; o->swz = s; return true; };
    switch ((DWORD)f) {
    case D3DFMT_DXT1: if (s_hasBC) return set(VK_FORMAT_BC1_RGBA_UNORM_BLOCK);
                      o->conv = CONV_DXT1; return set(VK_FORMAT_R8G8B8A8_UNORM);
    case D3DFMT_DXT2:
    case D3DFMT_DXT3: if (s_hasBC) return set(VK_FORMAT_BC2_UNORM_BLOCK);
                      o->conv = CONV_DXT3; return set(VK_FORMAT_R8G8B8A8_UNORM);
    case D3DFMT_DXT4:
    case D3DFMT_DXT5: if (s_hasBC) return set(VK_FORMAT_BC3_UNORM_BLOCK);
                      o->conv = CONV_DXT5; return set(VK_FORMAT_R8G8B8A8_UNORM);
    case D3DFMT_A8R8G8B8: return set(VK_FORMAT_B8G8R8A8_UNORM);
    case D3DFMT_X8R8G8B8: return set(VK_FORMAT_B8G8R8A8_UNORM, SW(IDENTITY, IDENTITY, IDENTITY, ONE));
    case D3DFMT_A8B8G8R8: return set(VK_FORMAT_R8G8B8A8_UNORM);
    case D3DFMT_X8B8G8R8: return set(VK_FORMAT_R8G8B8A8_UNORM, SW(IDENTITY, IDENTITY, IDENTITY, ONE));
    case D3DFMT_A2R10G10B10: return set(VK_FORMAT_A2R10G10B10_UNORM_PACK32);
    case D3DFMT_A2B10G10R10: return set(VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    case D3DFMT_R5G6B5: return set(VK_FORMAT_R5G6B5_UNORM_PACK16);
    case D3DFMT_A1R5G5B5: return set(VK_FORMAT_A1R5G5B5_UNORM_PACK16);
    case D3DFMT_X1R5G5B5: return set(VK_FORMAT_A1R5G5B5_UNORM_PACK16, SW(IDENTITY, IDENTITY, IDENTITY, ONE));
    case D3DFMT_A4R4G4B4: o->conv = CONV_A4R4G4B4; return set(VK_FORMAT_R8G8B8A8_UNORM);
    case D3DFMT_X4R4G4B4: o->conv = CONV_X4R4G4B4; return set(VK_FORMAT_R8G8B8A8_UNORM);
    // A8 as (1,1,1,a), as the OpenGL ES layer has it: the font and the HUD multiply it by their vertex colour.
    case D3DFMT_A8: return set(VK_FORMAT_R8_UNORM, SW(ONE, ONE, ONE, R));
    case D3DFMT_L8: return set(VK_FORMAT_R8_UNORM, SW(R, R, R, ONE));
    case D3DFMT_A8L8: return set(VK_FORMAT_R8G8_UNORM, SW(R, R, R, G));
    case D3DFMT_L16: return set(VK_FORMAT_R16_UNORM, SW(R, R, R, ONE));
    case D3DFMT_V8U8: return set(VK_FORMAT_R8G8_SNORM, SW(R, G, ONE, ONE));
    case D3DFMT_Q8W8V8U8: return set(VK_FORMAT_R8G8B8A8_SNORM);
    // D3D9 reads the channels a format lacks as 1.
    case D3DFMT_G16R16: return set(VK_FORMAT_R16G16_UNORM, SW(R, G, ONE, ONE));
    case D3DFMT_A16B16G16R16:
        if (s_unorm16Target) return set(VK_FORMAT_R16G16B16A16_UNORM);
        o->clampOut = true;
        return set(VK_FORMAT_R16G16B16A16_SFLOAT);
    case D3DFMT_R16F: return set(VK_FORMAT_R16_SFLOAT, SW(R, ONE, ONE, ONE));
    case D3DFMT_G16R16F: return set(VK_FORMAT_R16G16_SFLOAT, SW(R, G, ONE, ONE));
    case D3DFMT_A16B16G16R16F: return set(VK_FORMAT_R16G16B16A16_SFLOAT);
    case D3DFMT_R32F: return set(VK_FORMAT_R32_SFLOAT, SW(R, ONE, ONE, ONE));
    case D3DFMT_G32R32F: return set(VK_FORMAT_R32G32_SFLOAT, SW(R, G, ONE, ONE));
    case D3DFMT_A32B32G32R32F: return set(VK_FORMAT_R32G32B32A32_SFLOAT);
    case D3DFMT_D16:
    case D3DFMT_D16_LOCKABLE: o->depth = true; return set(VK_FORMAT_D16_UNORM, SW(R, R, R, ONE));
    case D3DFMT_D24S8:
    case D3DFMT_D24FS8:
    case D3DFMT_D24X4S4:
    case D3DFMT_D15S1: o->depth = o->stencil = true; return set(s_fmtD24S8, SW(R, R, R, ONE));
    case D3DFMT_D24X8: o->depth = true; return set(s_fmtD24X8, SW(R, R, R, ONE));
    case D3DFMT_D32:
    case D3DFMT_D32F_LOCKABLE: o->depth = true; return set(VK_FORMAT_D32_SFLOAT, SW(R, R, R, ONE));
    // T5Jool: INTZ, as DXVK offers it: the engine's floatz is then the scene's depth, copied in with RESZ
    // (SetRenderState(D3DRS_POINTSIZE, RESZ_CODE)), the same path DXVK runs.
    case 0x5A544E49u: o->depth = o->stencil = o->intz = true; return set(s_fmtD24S8, SW(R, R, R, R));
    // The NULL format, as DXVK offers it: the shadow maps are drawn with no colour target. Without it the engine
    // gave them an R5G6B5 colour target of their own size (1024x2048 for the sun), loaded, shaded and stored
    // every frame for nothing: more than 2000 draws of fragment work and two big images of memory traffic.
    case 0x4C4C554Eu: o->nullRt = true; return set(VK_FORMAT_UNDEFINED);
    default: return false;
    }
}

static UINT nxVkBytesPerPixel(D3DFORMAT fmt)
{
    switch ((DWORD)fmt) {
    case D3DFMT_A8: case D3DFMT_L8: case D3DFMT_P8: return 1;
    case D3DFMT_R5G6B5: case D3DFMT_X1R5G5B5: case D3DFMT_A1R5G5B5: case D3DFMT_A4R4G4B4: case D3DFMT_X4R4G4B4:
    case D3DFMT_A8L8: case D3DFMT_V8U8: case D3DFMT_L16: case D3DFMT_D16: case D3DFMT_D16_LOCKABLE:
    case D3DFMT_D15S1: case D3DFMT_R16F: case D3DFMT_INDEX16: return 2;
    case D3DFMT_R8G8B8: return 3;
    case D3DFMT_A16B16G16R16: case D3DFMT_A16B16G16R16F: case D3DFMT_G32R32F: case D3DFMT_Q16W16V16U16: return 8;
    case D3DFMT_A32B32G32R32F: return 16;
    default: return 4;
    }
}

static void nxVkLevelLayout(D3DFORMAT fmt, UINT w, UINT h, UINT *pitch, UINT *size)
{
    if (nxVkIsDXT(fmt)) {
        UINT bw = (w + 3) / 4, bh = (h + 3) / 4, bs = fmt == D3DFMT_DXT1 ? 8 : 16;
        *pitch = bw * bs;
        *size = bw * bh * bs;
    } else {
        *pitch = w * nxVkBytesPerPixel(fmt);
        *size = *pitch * h;
    }
}

static UINT nxVkMip(UINT d, UINT l) { d >>= l; return d ? d : 1; }

static UINT nxVkCountLevels(UINT w, UINT h, UINT levels)
{
    if (levels) return levels;
    UINT n = 1;
    while (w > 1 || h > 1) { w = w > 1 ? w >> 1 : 1; h = h > 1 ? h >> 1 : 1; ++n; }
    return n;
}

// --- CPU conversion to RGBA8 (DXT on a GPU without BC, the 4-bit packings) ---
static inline void nxVkRgb565(unsigned c, BYTE *out)
{
    out[0] = (BYTE)(((c >> 11) & 31) * 255 / 31);
    out[1] = (BYTE)(((c >> 5) & 63) * 255 / 63);
    out[2] = (BYTE)((c & 31) * 255 / 31);
}

static void nxVkDecodeColorBlock(const BYTE *b, BYTE out[16][4], bool dxt1Alpha)
{
    unsigned c0 = b[0] | (b[1] << 8), c1 = b[2] | (b[3] << 8);
    BYTE pal[4][4];
    nxVkRgb565(c0, pal[0]);
    nxVkRgb565(c1, pal[1]);
    pal[0][3] = pal[1][3] = 255;
    if (c0 > c1 || !dxt1Alpha) {
        for (int i = 0; i < 3; ++i) {
            pal[2][i] = (BYTE)((2 * pal[0][i] + pal[1][i]) / 3);
            pal[3][i] = (BYTE)((pal[0][i] + 2 * pal[1][i]) / 3);
        }
        pal[2][3] = pal[3][3] = 255;
    } else {
        for (int i = 0; i < 3; ++i) {
            pal[2][i] = (BYTE)((pal[0][i] + pal[1][i]) / 2);
            pal[3][i] = 0;
        }
        pal[2][3] = 255;
        pal[3][3] = 0;
    }
    unsigned idx = b[4] | (b[5] << 8) | (b[6] << 16) | ((unsigned)b[7] << 24);
    for (int p = 0; p < 16; ++p)
        memcpy(out[p], pal[(idx >> (2 * p)) & 3], 4);
}

static void nxVkDecodeDxtBlock(unsigned char conv, const BYTE *b, BYTE out[16][4])
{
    if (conv == CONV_DXT1) {
        nxVkDecodeColorBlock(b, out, true);
        return;
    }
    nxVkDecodeColorBlock(b + 8, out, false);
    if (conv == CONV_DXT3) {
        for (int p = 0; p < 16; ++p)
            out[p][3] = (BYTE)(((b[p >> 1] >> ((p & 1) * 4)) & 15) * 17);
        return;
    }
    unsigned a0 = b[0], a1 = b[1];
    unsigned pal[8] = { a0, a1 };
    if (a0 > a1)
        for (int i = 1; i < 7; ++i) pal[i + 1] = ((7 - i) * a0 + i * a1) / 7;
    else {
        for (int i = 1; i < 5; ++i) pal[i + 1] = ((5 - i) * a0 + i * a1) / 5;
        pal[6] = 0;
        pal[7] = 255;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) bits |= (uint64_t)b[2 + i] << (8 * i);
    for (int p = 0; p < 16; ++p) out[p][3] = (BYTE)pal[(bits >> (3 * p)) & 7];
}

static void nxVkConvert(unsigned char conv, const BYTE *src, UINT pitch, UINT w, UINT h, BYTE *dst)
{
    if (conv >= CONV_DXT1 && conv <= CONV_DXT5) {
        const UINT bb = conv == CONV_DXT1 ? 8 : 16;
        for (UINT by = 0; by < (h + 3) / 4; ++by)
            for (UINT bx = 0; bx < (w + 3) / 4; ++bx) {
                BYTE px[16][4];
                nxVkDecodeDxtBlock(conv, src + by * pitch + bx * bb, px);
                for (UINT y = 0; y < 4 && by * 4 + y < h; ++y)
                    for (UINT x = 0; x < 4 && bx * 4 + x < w; ++x)
                        memcpy(dst + ((by * 4 + y) * w + bx * 4 + x) * 4, px[y * 4 + x], 4);
            }
        return;
    }
    for (UINT y = 0; y < h; ++y) {
        const BYTE *row = src + y * pitch;
        BYTE *o = dst + y * w * 4;
        for (UINT x = 0; x < w; ++x, o += 4) {
            unsigned c = row[x * 2] | (row[x * 2 + 1] << 8);
            o[0] = (BYTE)(((c >> 8) & 15) * 17);
            o[1] = (BYTE)(((c >> 4) & 15) * 17);
            o[2] = (BYTE)((c & 15) * 17);
            o[3] = conv == CONV_A4R4G4B4 ? (BYTE)(((c >> 12) & 15) * 17) : 255;
        }
    }
}

// ===========================================================================
// Objects
// ===========================================================================
enum NxVkKind { K_D3D = 1, K_DEVICE, K_SWAPCHAIN, K_TEXTURE, K_SURFACE, K_VB, K_IB, K_VDECL, K_VS, K_PS, K_QUERY };
enum { NXVK_TEX_MAGIC = 0x4E56544Bu };   // 'NVTK'

struct NxVkObj {
    LONG refs;
    int kind;
};

struct NxVkSurface;
struct NxVkTexture {
    NxVkObj obj;
    unsigned magic;
    D3DRESOURCETYPE rtype;
    D3DFORMAT format;
    NxVkFmt vf;
    bool supported;
    UINT width, height, depth, levels, faces;
    DWORD usage;               // D3DUSAGE_RENDERTARGET / D3DUSAGE_DEPTHSTENCIL
    VkImage image;
    NxVkAlloc mem;
    VkImageView view;          // the sampled view, all levels
    std::vector<VkImageView> attach;   // [face * levels + level], made on first use as a target
    VkImageLayout layout;
    void **bits;               // CPU copy per [face * levels + level]; null for targets until locked
    std::vector<unsigned char> dirty;
    bool anyDirty;
    NxVkSurface **surfaces;
    uint64_t lastUse;
    bool internal;             // the storage of a standalone surface, not handed to the engine
    NxVkTexture *slice0;       // a volume read through a 2D sampler: its first slice as a 2D texture
    uint64_t gen, sliceGen;    // CPU writes so far, and the one slice0 holds
};

struct NxVkSurface {
    NxVkObj obj;
    D3DFORMAT format;
    UINT width, height, pitch;
    NxVkTexture *owner;        // the image it is a level of (a standalone target owns a private texture)
    UINT face, level;
    bool ownsTexture;
    void *bits;                // an offscreen plain surface: memory only
    DWORD usage;
};

struct NxVkBuffer {
    NxVkObj obj;
    UINT length;
    DWORD usage;
    D3DFORMAT format;          // index buffers
    NxVkAlloc mem;
    uint64_t lastUse;
    unsigned moves;
};

struct NxVkDecl {
    NxVkObj obj;
    D3DVERTEXELEMENT9 el[32];
    UINT count;
    uint32_t id;
};

struct NxVkShader {
    NxVkObj obj;
    char *glsl;
    NxShaderInfo info;
    uint64_t hash;
    uint32_t id;
    unsigned rows;             // constant registers it reads: 0 .. rows-1
    VkShaderModule module;
    bool failed;
};

struct NxVkQuery {
    NxVkObj obj;
    D3DQUERYTYPE type;
    // Occlusion: the samples of every pool slot it used (a new slot each time a render pass ends with it
    // open), the frame that recorded them, and their sum once read.
    std::vector<uint32_t> slots;
    uint64_t serial = 0;
    unsigned frame = 0;
    uint32_t result = 0;
    int state = 0;   // 0 never issued, 1 begun, 2 ended and pending, 3 result read
    bool counted = false;   // it has a result from an earlier issue
};
static unsigned s_occFlushWaits;   // GetData(FLUSH) on a query of the frame being recorded: a wait for the GPU

// Opens a pool slot for the active occlusion query, inside the current render pass.
static void nxVkOccOpen(void)
{
    NxVkFrame &f = nxVkCur();
    if (!s_occActive || s_occOpen || !s_occPool || f.occUsed >= NXVK_OCC_SLOTS)
        return;
    const uint32_t slot = s_frameIdx * NXVK_OCC_SLOTS + f.occUsed++;
    vkCmdBeginQuery(nxVkCmd(), s_occPool, slot, s_occPrecise ? VK_QUERY_CONTROL_PRECISE_BIT : 0);
    s_occActive->slots.push_back(slot);
    s_occOpen = true;
}

static void nxVkOccClose(void)
{
    if (s_occOpen) {
        vkCmdEndQuery(nxVkCmd(), s_occPool, s_occActive->slots.back());
        s_occOpen = false;
    }
}

// The query's frame has finished on the GPU: add up its slots.
static void nxVkOccRead(NxVkQuery *q)
{
    uint64_t sum = 0;
    for (uint32_t slot : q->slots) {
        uint32_t n = 0;
        if (vkGetQueryPoolResults(s_dev, s_occPool, slot, 1, sizeof(n), &n, sizeof(n), VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS)
            sum += n;
    }
    q->result = (uint32_t)std::min<uint64_t>(sum, 0xFFFFFFFFu);
    q->counted = true;
    q->slots.clear();
    q->state = 3;
}

// Before a frame slot is recorded again: read what its queries counted, then reset its pool slots.
static void nxVkOccFrameBegin(NxVkFrame &f)
{
    for (NxVkQuery *q : f.queries)
        if (q->state == 2 && q->frame == (unsigned)(&f - s_frames))
            nxVkOccRead(q);
    f.queries.clear();
    for (auto &old : f.occOld) {
        uint64_t sum = 0;
        for (uint32_t slot : old.second) {
            uint32_t n = 0;
            if (vkGetQueryPoolResults(s_dev, s_occPool, slot, 1, sizeof(n), &n, sizeof(n), VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS)
                sum += n;
        }
        old.first->result = (uint32_t)std::min<uint64_t>(sum, 0xFFFFFFFFu);
        old.first->counted = true;
    }
    f.occOld.clear();
    if (s_occPool && f.occUsed)
        vkCmdResetQueryPool(f.cmd, s_occPool, (uint32_t)(&f - s_frames) * NXVK_OCC_SLOTS, NXVK_OCC_SLOTS);
    f.occUsed = 0;
}

static void nxVkOccForget(NxVkQuery *q, bool destroyed = false)
{
    if (s_occActive == q) {
        nxVkOccClose();
        s_occActive = nullptr;
    }
    for (NxVkFrame &f : s_frames) {
        f.queries.erase(std::remove(f.queries.begin(), f.queries.end(), q), f.queries.end());
        if (destroyed)
            f.occOld.erase(std::remove_if(f.occOld.begin(), f.occOld.end(),
                                          [q](const std::pair<NxVkQuery *, std::vector<uint32_t>> &o) { return o.first == q; }),
                           f.occOld.end());
    }
}

struct NxVkSwapChainObj { NxVkObj obj; };
struct NxVkDevice {
    NxVkObj obj;
    D3DPRESENT_PARAMETERS pp;
    NxVkSwapChainObj swapChain;
    NxVkSurface *backBuffer;
    NxVkSurface *depthStencil;
};
struct NxVkD3D { NxVkObj obj; };

static NxVkD3D s_d3d;
static NxVkDevice s_device;
static uint32_t s_nextId = 1;

template <typename T> static T *nxVkNew(int kind)
{
    T *o = (T *)calloc(1, sizeof(T));
    o->obj.refs = 1;
    o->obj.kind = kind;
    return o;
}

// ===========================================================================
// Recorded D3D9 state
// ===========================================================================
static DWORD s_rs[NXVK_RS];
static DWORD s_samp[NXVK_SAMPLERS + NXVK_VS_SAMPLERS][NXVK_SAMP_STATES];
static NxVkTexture *s_tex[NXVK_SAMPLERS + NXVK_VS_SAMPLERS];
static NxVkSurface *s_rt, *s_ds;
static D3DVIEWPORT9 s_vp;
static RECT s_scissor;
static NxVkDecl *s_decl;
static NxVkShader *s_vs, *s_ps;
static NxVkBuffer *s_stream[NXVK_STREAMS];
static UINT s_streamOff[NXVK_STREAMS], s_streamStride[NXVK_STREAMS];
static NxVkBuffer *s_ib;
static float s_vsConst[NXVK_CONST_ROWS][4], s_psConst[NXVK_CONST_ROWS][4];
static uint64_t s_vsConstVer = 1, s_psConstVer = 1;

static void nxVkInitStates(void)
{
    memset(s_rs, 0, sizeof(s_rs));
    s_rs[D3DRS_ALPHABLENDENABLE] = FALSE;
    s_rs[D3DRS_SRCBLEND] = D3DBLEND_ONE;
    s_rs[D3DRS_DESTBLEND] = D3DBLEND_ZERO;
    s_rs[D3DRS_BLENDOP] = D3DBLENDOP_ADD;
    s_rs[D3DRS_SRCBLENDALPHA] = D3DBLEND_ONE;
    s_rs[D3DRS_DESTBLENDALPHA] = D3DBLEND_ZERO;
    s_rs[D3DRS_BLENDOPALPHA] = D3DBLENDOP_ADD;
    s_rs[D3DRS_BLENDFACTOR] = 0xFFFFFFFFu;
    s_rs[D3DRS_COLORWRITEENABLE] = 0xF;
    s_rs[D3DRS_ZENABLE] = D3DZB_TRUE;
    s_rs[D3DRS_ZWRITEENABLE] = TRUE;
    s_rs[D3DRS_ZFUNC] = D3DCMP_LESSEQUAL;
    s_rs[D3DRS_STENCILFAIL] = s_rs[D3DRS_STENCILZFAIL] = s_rs[D3DRS_STENCILPASS] = D3DSTENCILOP_KEEP;
    s_rs[D3DRS_STENCILFUNC] = D3DCMP_ALWAYS;
    s_rs[D3DRS_STENCILMASK] = s_rs[D3DRS_STENCILWRITEMASK] = 0xFFFFFFFFu;
    s_rs[D3DRS_CCW_STENCILFAIL] = s_rs[D3DRS_CCW_STENCILZFAIL] = s_rs[D3DRS_CCW_STENCILPASS] = D3DSTENCILOP_KEEP;
    s_rs[D3DRS_CCW_STENCILFUNC] = D3DCMP_ALWAYS;
    s_rs[D3DRS_CULLMODE] = D3DCULL_CCW;
    s_rs[D3DRS_FILLMODE] = D3DFILL_SOLID;
    s_rs[D3DRS_ALPHAFUNC] = D3DCMP_ALWAYS;
    for (auto &ss : s_samp) {
        memset(ss, 0, sizeof(ss));
        ss[D3DSAMP_ADDRESSU] = ss[D3DSAMP_ADDRESSV] = ss[D3DSAMP_ADDRESSW] = D3DTADDRESS_WRAP;
        ss[D3DSAMP_MAGFILTER] = ss[D3DSAMP_MINFILTER] = D3DTEXF_POINT;
        ss[D3DSAMP_MIPFILTER] = D3DTEXF_NONE;
        ss[D3DSAMP_MAXANISOTROPY] = 1;
    }
}

// ===========================================================================
// Statistics (every 600 frames, and T5_VK_STATS=1 every 60)
// ===========================================================================
static struct {
    unsigned draws, passes, pipelines, uploads, setAllocs, setReuses, skipped, barriers, frames;
    double cpuMs, waitMs;
} s_stat;
static unsigned s_totalPipelines, s_presents;
// Where the render thread's time goes, measured over the last 60 frames of each report (clock reads cost)
static bool s_profOn;
static unsigned s_profFrames;
static double s_profDrawMs, s_profFrameMs, s_profLastPresent;
// Time inside the device's calls by kind; what the frame has besides is the engine's own (or a wait on it)
enum { NXVK_P_PRESENT, NXVK_P_DRAW, NXVK_P_TARGET, NXVK_P_LOCK, NXVK_P_QUERY, NXVK_P_STATE, NXVK_P_COUNT };
static double s_profMs[NXVK_P_COUNT];
static std::thread::id s_profThread;
static int s_profDepth;
struct NxVkProf {
    int b;
    double t0;
    explicit NxVkProf(int bucket) : b(-1), t0(0.0)
    {
        if (!s_profOn || s_profDepth || std::this_thread::get_id() != s_profThread)
            return;
        b = bucket;
        ++s_profDepth;
        t0 = nxVkNowMs_();
    }
    ~NxVkProf()
    {
        if (b < 0)
            return;
        --s_profDepth;
        s_profMs[b] += nxVkNowMs_() - t0;
    }
    static double nxVkNowMs_(void)
    {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
    }
};
#define NXVK_PROF(bucket) NxVkProf nxVkProf_(bucket)

static double nxVkNowMs(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

// ===========================================================================
// Images: creation, layouts
// ===========================================================================
static void nxVkBarrierImage(VkCommandBuffer cb, VkImage img, VkImageAspectFlags aspect,
                             VkImageLayout from, VkImageLayout to)
{
    auto info = [](VkImageLayout l, bool src, VkPipelineStageFlags *stage, VkAccessFlags *access) {
        switch (l) {
        case VK_IMAGE_LAYOUT_UNDEFINED:
            *stage = src ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            *access = 0;
            break;
        case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
            *stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            *access = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
            break;
        case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
            *stage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
            *access = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
            break;
        case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
            *stage = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            *access = src ? 0 : VK_ACCESS_SHADER_READ_BIT;
            break;
        case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
            *stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            *access = src ? 0 : VK_ACCESS_TRANSFER_READ_BIT;
            break;
        case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
            *stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
            *access = VK_ACCESS_TRANSFER_WRITE_BIT;
            break;
        case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
            *stage = src ? VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
            *access = 0;
            break;
        default:
            *stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            *access = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
            break;
        }
    };
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    VkPipelineStageFlags ss, ds;
    info(from, true, &ss, &b.srcAccessMask);
    info(to, false, &ds, &b.dstAccessMask);
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = { aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS };
    vkCmdPipelineBarrier(cb, ss, ds, 0, 0, nullptr, 0, nullptr, 1, &b);
    ++s_stat.barriers;
}

static VkImageAspectFlags nxVkAspect(const NxVkTexture *t)
{
    if (!t->vf.depth)
        return VK_IMAGE_ASPECT_COLOR_BIT;
    return VK_IMAGE_ASPECT_DEPTH_BIT | (t->vf.stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
}

static bool nxVkCreateImage(NxVkTexture *t)
{
    const bool target = t->usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL);
    VkFormatFeatureFlags need = target ? (t->vf.depth ? VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT
                                                      : VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)
                                       : VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if (!nxVkFormatFeature(t->vf.fmt, need)) {
        // A format this GPU cannot use that way: the nearest one it can, for targets (where the engine's choice
        // is about range, not layout), and nothing for textures, whose bytes would be misread.
        VkFormat alt = VK_FORMAT_UNDEFINED;
        if (target && !t->vf.depth)
            alt = VK_FORMAT_R16G16B16A16_SFLOAT;
        if (alt == VK_FORMAT_UNDEFINED || !nxVkFormatFeature(alt, need))
            return false;
        static unsigned s_alts;
        if (++s_alts <= 8)
            VKLOG("target format %d not usable here: %d instead\n", (int)t->vf.fmt, (int)alt);
        t->vf.fmt = alt;
    }
    VkImageCreateInfo ci = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    ci.imageType = t->rtype == D3DRTYPE_VOLUMETEXTURE ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    ci.format = t->vf.fmt;
    ci.extent = { t->width, t->height, t->depth };
    ci.mipLevels = t->levels;
    ci.arrayLayers = t->faces;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (target)
        ci.usage |= t->vf.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (t->faces == 6)
        ci.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (t->vf.depth && !nxVkFormatFeature(t->vf.fmt, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
        ci.usage &= ~VK_IMAGE_USAGE_SAMPLED_BIT;
    if (vkCreateImage(s_dev, &ci, nullptr, &t->image) != VK_SUCCESS)
        return false;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(s_dev, t->image, &req);
    uint32_t type = nxVkMemType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    if (type == ~0u)
        type = nxVkMemType(req.memoryTypeBits, 0, 0);
    NxVkArena &a = s_imgArenas[type];
    a.memType = type;
    a.blockSize = 64u << 20;
    if (!nxVkArenaAlloc(&a, req.size, req.alignment, &t->mem)) {
        vkDestroyImage(s_dev, t->image, nullptr);
        t->image = VK_NULL_HANDLE;
        return false;
    }
    vkBindImageMemory(s_dev, t->image, t->mem.memory(), t->mem.off);
    if (ci.usage & VK_IMAGE_USAGE_SAMPLED_BIT) {
        VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        vi.image = t->image;
        vi.viewType = t->rtype == D3DRTYPE_VOLUMETEXTURE ? VK_IMAGE_VIEW_TYPE_3D
                    : t->faces == 6 ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D;
        vi.format = t->vf.fmt;
        vi.components = t->vf.swz;
        vi.subresourceRange = { (VkImageAspectFlags)(t->vf.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT),
                                0, t->levels, 0, t->faces };
        vkCreateImageView(s_dev, &vi, nullptr, &t->view);
    }
    t->attach.assign(t->faces * t->levels, VK_NULL_HANDLE);
    t->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    return true;
}

static VkImageView nxVkAttachView(NxVkTexture *t, UINT face, UINT level)
{
    UINT i = face * t->levels + level;
    if (i >= t->attach.size())
        return VK_NULL_HANDLE;
    if (!t->attach[i]) {
        VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        vi.image = t->image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = t->vf.fmt;
        vi.subresourceRange = { nxVkAspect(t), level, 1, face, 1 };
        vkCreateImageView(s_dev, &vi, nullptr, &t->attach[i]);
    }
    return t->attach[i];
}

// Bring the whole image to `to` in the frame's command buffer (outside a render pass).
static void nxVkTransition(NxVkTexture *t, VkImageLayout to)
{
    if (t->layout == to)
        return;
    nxVkBarrierImage(nxVkCmd(), t->image, nxVkAspect(t), t->layout, to);
    t->layout = to;
}

// ===========================================================================
// Render passes and framebuffers
// ===========================================================================
struct NxVkRpKey {
    VkFormat color, depth;
    uint8_t loadC, loadD, loadS;
    bool operator==(const NxVkRpKey &o) const { return !memcmp(this, &o, sizeof(*this)); }
};
struct NxVkRpHash { size_t operator()(const NxVkRpKey &k) const { return k.color * 31u + k.depth * 7u + k.loadC * 3u + k.loadD * 5u + k.loadS; } };
static std::unordered_map<NxVkRpKey, VkRenderPass, NxVkRpHash> s_renderPasses;

static VkRenderPass nxVkRenderPass(VkFormat color, VkFormat depth, bool stencil,
                                   VkAttachmentLoadOp lc, VkAttachmentLoadOp ld, VkAttachmentLoadOp ls)
{
    NxVkRpKey k;
    memset(&k, 0, sizeof(k));
    k.color = color;
    k.depth = depth;
    k.loadC = (uint8_t)lc;
    k.loadD = (uint8_t)ld;
    k.loadS = (uint8_t)ls;
    auto it = s_renderPasses.find(k);
    if (it != s_renderPasses.end())
        return it->second;
    VkAttachmentDescription at[2] = {};
    VkAttachmentReference cref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference dref = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    uint32_t n = 0;
    const bool hasColor = color != VK_FORMAT_UNDEFINED;   // undefined: a NULL render target, depth only
    if (hasColor) {
        at[n].format = color;
        at[n].samples = VK_SAMPLE_COUNT_1_BIT;
        at[n].loadOp = lc;
        at[n].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        at[n].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        at[n].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        at[n].initialLayout = at[n].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        ++n;
    }
    if (depth != VK_FORMAT_UNDEFINED) {
        dref.attachment = n;
        at[n].format = depth;
        at[n].samples = VK_SAMPLE_COUNT_1_BIT;
        at[n].loadOp = ld;
        at[n].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        at[n].stencilLoadOp = stencil ? ls : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        at[n].stencilStoreOp = stencil ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        at[n].initialLayout = at[n].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        ++n;
    }
    VkSubpassDescription sp = {};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = hasColor ? 1 : 0;
    sp.pColorAttachments = hasColor ? &cref : nullptr;
    sp.pDepthStencilAttachment = depth != VK_FORMAT_UNDEFINED ? &dref : nullptr;
    // One pass after another on the same attachments: the writes of the first before the loads of the next.
    const VkPipelineStageFlags att = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
        | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkAccessFlags acc = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT
        | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    VkSubpassDependency dep[2] = {};
    dep[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dep[0].dstSubpass = 0;
    dep[0].srcStageMask = dep[0].dstStageMask = att;
    dep[0].srcAccessMask = dep[0].dstAccessMask = acc;
    dep[1].srcSubpass = 0;
    dep[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dep[1].srcStageMask = dep[1].dstStageMask = att;
    dep[1].srcAccessMask = dep[1].dstAccessMask = acc;
    VkRenderPassCreateInfo ci = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    ci.attachmentCount = n;
    ci.pAttachments = at;
    ci.subpassCount = 1;
    ci.pSubpasses = &sp;
    ci.dependencyCount = 2;
    ci.pDependencies = dep;
    VkRenderPass rp = VK_NULL_HANDLE;
    vkCreateRenderPass(s_dev, &ci, nullptr, &rp);
    s_renderPasses[k] = rp;
    return rp;
}

struct NxVkFbKey {
    VkImageView c, d;
    uint32_t w, h;
    VkRenderPass rp;
    bool operator==(const NxVkFbKey &o) const { return !memcmp(this, &o, sizeof(*this)); }
};
struct NxVkFbHash {
    size_t operator()(const NxVkFbKey &k) const
    { return std::hash<uint64_t>()((uint64_t)k.c ^ ((uint64_t)k.d << 1) ^ ((uint64_t)k.w << 32) ^ k.h); }
};
static std::unordered_map<NxVkFbKey, VkFramebuffer, NxVkFbHash> s_framebuffers;

static void nxVkForgetView(VkImageView v, uint64_t lastUse)
{
    for (auto it = s_framebuffers.begin(); it != s_framebuffers.end();) {
        if (it->first.c == v || it->first.d == v) {
            VkFramebuffer fb = it->second;
            nxVkDefer(lastUse, [fb] { vkDestroyFramebuffer(s_dev, fb, nullptr); });
            it = s_framebuffers.erase(it);
        } else {
            ++it;
        }
    }
}

// The pass being recorded, and what the next one will clear on load.
static struct {
    bool active;
    NxVkSurface *rt, *ds;
    uint32_t w, h;
    VkRenderPass rp;           // its LOAD/LOAD variant: what pipelines are made against
    bool clearC, clearD, clearS;
    VkClearValue cc, cd;
} s_pass;

// The current target's formats, for the pipeline key and for making pipelines.
static VkFormat nxVkRtFormat(void) { return s_rt && s_rt->owner ? s_rt->owner->vf.fmt : VK_FORMAT_UNDEFINED; }
static VkFormat nxVkDsFormat(void)
{
    if (!s_ds || !s_ds->owner || !s_rt)
        return VK_FORMAT_UNDEFINED;
    return s_ds->owner->vf.fmt;
}
static bool nxVkDsStencil(void) { return s_ds && s_ds->owner && s_ds->owner->vf.stencil; }

// ---------------------------------------------------------------------------
// Frame capture (T5_VK_CAPTURE=<seconds>): one frame, that many seconds after start, written to the logs
// folder: the colour target of every render pass as cap-NN-WxH.ppm (as the pass left it), cap-index.txt (per
// pass: size, format, draws, the shaders) and the GLSL of every shader the frame used. For bugs like a bloom
// that lands in the wrong place, to find the pass that goes wrong.
// ---------------------------------------------------------------------------
// Hitch log: pipelines made on the render thread in the current frame, and the time they took.
static double s_frameSyncPipeMs, s_hitchWaitMs;
static unsigned s_frameSyncPipes, s_hitchUploads, s_hitchQueued;
extern "C" const char *T5_LogsDir(void) __attribute__((weak));
extern "C" float T5_GpuBusy(void) __attribute__((weak));
struct NxVkCapPass {
    NxVkAlloc mem;
    uint32_t w, h;
    VkFormat fmt;
    unsigned draws;
    std::vector<uint64_t> shaders;   // vs, ps pairs
};
static double s_capAtMs = -1.0, s_startMs;
static int s_capState;               // 0 waiting, 1 this frame, 2 done
static std::vector<NxVkCapPass> s_capPasses;
static std::map<uint64_t, std::string> s_capGlsl;
static unsigned s_capDraws;
static std::vector<uint64_t> s_capShaders;

static void nxVkCapInit(void)
{
    s_startMs = nxVkNowMs();
    if (const char *e = getenv("T5_VK_CAPTURE"))
        if (atof(e) > 0.0)
            s_capAtMs = atof(e) * 1000.0;
}

// The Jool Menu's "Capture frame": a capture that many milliseconds from now (again and again; each overwrites the last).
extern "C" void T5_VkCaptureSoon(int ms)
{
    if (s_capState == 1)
        return;
    s_capAtMs = nxVkNowMs() - s_startMs + (ms > 0 ? ms : 0);
    s_capState = 0;
    VKLOG("frame capture requested, in %d ms\n", ms);
}

static std::string s_capDrawLog;   // one line per draw of the captured frame: shaders, textures, vertex layout

static float nxVkHalf(uint16_t h);
static NxVkTexture *s_dummy2d, *s_dummyCube, *s_dummy3d;

// One vertex element as text, read from the stream's mapped memory.
static void nxVkCapElement(std::string &o, const uint8_t *p, BYTE type)
{
    char b[160];
    b[0] = 0;
    switch (type) {
    case D3DDECLTYPE_FLOAT1: case D3DDECLTYPE_FLOAT2: case D3DDECLTYPE_FLOAT3: case D3DDECLTYPE_FLOAT4: {
        const float *f = (const float *)p;
        const int n = type - D3DDECLTYPE_FLOAT1 + 1;
        snprintf(b, sizeof(b), "(%g %g %g %g)", f[0], n > 1 ? f[1] : 0.f, n > 2 ? f[2] : 0.f, n > 3 ? f[3] : 1.f);
        break;
    }
    case D3DDECLTYPE_FLOAT16_2: case D3DDECLTYPE_FLOAT16_4: {
        const uint16_t *h = (const uint16_t *)p;
        const bool four = type == D3DDECLTYPE_FLOAT16_4;
        snprintf(b, sizeof(b), "(h %g %g %g %g)", nxVkHalf(h[0]), nxVkHalf(h[1]), four ? nxVkHalf(h[2]) : 0.f,
                 four ? nxVkHalf(h[3]) : 1.f);
        break;
    }
    case D3DDECLTYPE_SHORT2: case D3DDECLTYPE_SHORT2N: case D3DDECLTYPE_USHORT2N:
    case D3DDECLTYPE_SHORT4: case D3DDECLTYPE_SHORT4N: case D3DDECLTYPE_USHORT4N: {
        const int16_t *h = (const int16_t *)p;
        const bool four = type == D3DDECLTYPE_SHORT4 || type == D3DDECLTYPE_SHORT4N || type == D3DDECLTYPE_USHORT4N;
        snprintf(b, sizeof(b), "(s %d %d %d %d)", h[0], h[1], four ? h[2] : 0, four ? h[3] : 0);
        break;
    }
    default:
        snprintf(b, sizeof(b), "(x %02x %02x %02x %02x)", p[0], p[1], p[2], p[3]);
        break;
    }
    o += b;
}

static void nxVkCapDraw(NxVkTexture **use, unsigned mask)
{
    if (s_capState != 1)
        return;
    ++s_capDraws;
    if (s_capDrawLog.size() < (4u << 20)) {
        char b[256];
        snprintf(b, sizeof(b), "pass %zu draw %u: %016llx/%016llx", s_capPasses.size(), s_capDraws,
                 (unsigned long long)s_vs->hash, (unsigned long long)s_ps->hash);
        std::string o = b;
        for (unsigned slot = 0; slot < NXVK_SAMPLERS + NXVK_VS_SAMPLERS; ++slot) {
            if (!(mask & (1u << slot)))
                continue;
            NxVkTexture *t = use[slot];
            const char *what = t == s_dummy2d || t == s_dummyCube || t == s_dummy3d ? " DUMMY"
                             : t->vf.intz ? " intz" : t->vf.depth ? " depth" : "";
            snprintf(b, sizeof(b), " | s%u %ux%ux%u fmt%d%s%s", slot, t->width, t->height, t->depth, (int)t->vf.fmt,
                     t->rtype == D3DRTYPE_VOLUMETEXTURE ? " vol" : t->faces == 6 ? " cube" : "", what);
            o += b;
            snprintf(b, sizeof(b), " f%lu/%lu", (unsigned long)s_samp[slot][D3DSAMP_MINFILTER],
                     (unsigned long)s_samp[slot][D3DSAMP_MAGFILTER]);
            o += b;
            if (slot < NXVK_SAMPLERS && s_tex[slot] && s_tex[slot] != t) {
                NxVkTexture *e = s_tex[slot];
                snprintf(b, sizeof(b), " (engine bound %ux%ux%u%s)", e->width, e->height, e->depth,
                         e->rtype == D3DRTYPE_VOLUMETEXTURE ? " vol" : e->faces == 6 ? " cube" : "");
                o += b;
            }
        }
        o += "\n   decl:";
        for (UINT i = 0; i < s_decl->count; ++i) {
            const D3DVERTEXELEMENT9 &e = s_decl->el[i];
            snprintf(b, sizeof(b), " [st%u+%u t%u u%u.%u]", e.Stream, e.Offset, e.Type, e.Usage, e.UsageIndex);
            o += b;
        }
        // The first vertices of each texcoord element, to see whether they vary.
        for (UINT i = 0; i < s_decl->count; ++i) {
            const D3DVERTEXELEMENT9 &e = s_decl->el[i];
            if (e.Usage != D3DDECLUSAGE_TEXCOORD || e.Stream >= NXVK_STREAMS)
                continue;
            NxVkBuffer *vb = s_stream[e.Stream];
            const uint8_t *base = vb && vb->mem ? vb->mem.ptr() : nullptr;
            const UINT stride = s_streamStride[e.Stream];
            if (!base)
                continue;
            snprintf(b, sizeof(b), "\n   tc%u st%u stride %u:", e.UsageIndex, e.Stream, stride);
            o += b;
            for (UINT v = 0; v < 4; ++v) {
                const VkDeviceSize at = s_streamOff[e.Stream] + (VkDeviceSize)v * 7 * stride + e.Offset;
                if (at + 16 > vb->length)
                    break;
                o += " ";
                nxVkCapElement(o, base + at, e.Type);
                if (!stride)
                    break;
            }
        }
        // T5_CAP_CONSTS=<hash prefixes, comma separated>: the constants those pixel shaders' draws read, both stages.
        static const std::string want = [] { const char *e = getenv("T5_CAP_CONSTS"); return std::string(e ? e : ""); }();
        if (!want.empty()) {
            char hex[17];
            snprintf(hex, sizeof(hex), "%016llx", (unsigned long long)s_ps->hash);
            bool match = false;
            for (size_t at = 0; at < want.size() && !match;) {
                size_t end = want.find(',', at);
                if (end == std::string::npos) end = want.size();
                if (end > at && !strncmp(hex, want.c_str() + at, end - at)) match = true;
                at = end + 1;
            }
            for (int stage = 0; match && stage < 2; ++stage) {
                const NxVkShader *sh = stage ? s_ps : s_vs;
                const float (*c)[4] = stage ? s_psConst : s_vsConst;
                for (int r = 0; r < 256 && r < NXVK_CONST_ROWS; ++r)
                    if (sh->info.constMask[r >> 5] & (1u << (r & 31))) {
                        snprintf(b, sizeof(b), "\n   %s[%d] = %g %g %g %g", stage ? "psc" : "vsc", r, c[r][0], c[r][1], c[r][2], c[r][3]);
                        o += b;
                    }
            }
        }
        s_capDrawLog += o + "\n";
    }
    const uint64_t pair[2] = { s_vs->hash, s_ps->hash };
    bool have = false;
    for (size_t i = 0; i + 1 < s_capShaders.size(); i += 2)
        if (s_capShaders[i] == pair[0] && s_capShaders[i + 1] == pair[1])
            have = true;
    if (!have && s_capShaders.size() < 64) {
        s_capShaders.push_back(pair[0]);
        s_capShaders.push_back(pair[1]);
    }
    if (!s_capGlsl.count(pair[0])) s_capGlsl[pair[0]] = s_vs->glsl;
    if (!s_capGlsl.count(pair[1])) s_capGlsl[pair[1]] = s_ps->glsl;
}

// After a pass ends: its colour target into host memory.
static void nxVkCapPassEnd(NxVkSurface *rt)
{
    if (s_capState != 1 || !rt || !rt->owner || !rt->owner->image || s_capPasses.size() >= 80)
        return;
    NxVkTexture *t = rt->owner;
    VkDeviceSize bpp = t->vf.fmt == VK_FORMAT_R16G16B16A16_SFLOAT || t->vf.fmt == VK_FORMAT_R16G16B16A16_UNORM ? 8
                     : t->vf.fmt == VK_FORMAT_R32G32B32A32_SFLOAT ? 16 : 4;
    NxVkCapPass cp;
    cp.w = rt->width;
    cp.h = rt->height;
    cp.fmt = t->vf.fmt;
    cp.draws = s_capDraws;
    cp.shaders = s_capShaders;
    s_capDraws = 0;
    s_capShaders.clear();
    if (!nxVkArenaAlloc(&s_bufArena, (VkDeviceSize)cp.w * cp.h * bpp, 256, &cp.mem))
        return;
    nxVkTransition(t, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy r = {};
    r.bufferOffset = cp.mem.off;
    r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, rt->level, rt->face, 1 };
    r.imageExtent = { cp.w, cp.h, 1 };
    vkCmdCopyImageToBuffer(nxVkCmd(), t->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, cp.mem.buffer(), 1, &r);
    t->lastUse = s_serial;
    s_capPasses.push_back(cp);
}

static float nxVkHalf(uint16_t h)
{
    const uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? m / 1024.0f / 16384.0f : e == 31 ? 65504.0f : (1.0f + m / 1024.0f) * powf(2.0f, (float)e - 15.0f);
    return s ? -v : v;
}

static void nxVkCapWrite(void)
{
    const char *dir = T5_LogsDir ? T5_LogsDir() : ".";
    char path[700];
    snprintf(path, sizeof(path), "%s/cap-draws.txt", dir);
    if (FILE *f = fopen(path, "w")) {
        fwrite(s_capDrawLog.data(), 1, s_capDrawLog.size(), f);
        fclose(f);
    }
    s_capDrawLog.clear();
    s_capDrawLog.shrink_to_fit();
    snprintf(path, sizeof(path), "%s/cap-index.txt", dir);
    FILE *idx = fopen(path, "w");
    for (size_t n = 0; n < s_capPasses.size(); ++n) {
        NxVkCapPass &cp = s_capPasses[n];
        const uint8_t *src = cp.mem.ptr();
        const uint32_t step = cp.w > 640 ? (cp.w + 639) / 640 : 1;
        const uint32_t ow = cp.w / step, oh = cp.h / step;
        std::vector<float> px((size_t)ow * oh * 3);
        float lo = 1e30f, hi = -1e30f;
        for (uint32_t y = 0; y < oh; ++y)
            for (uint32_t x = 0; x < ow; ++x) {
                const size_t i = ((size_t)y * step * cp.w + (size_t)x * step);
                float c[3] = { 0, 0, 0 };
                switch (cp.fmt) {
                case VK_FORMAT_B8G8R8A8_UNORM: c[0] = src[i * 4 + 2] / 255.f; c[1] = src[i * 4 + 1] / 255.f; c[2] = src[i * 4] / 255.f; break;
                case VK_FORMAT_R8G8B8A8_UNORM: c[0] = src[i * 4] / 255.f; c[1] = src[i * 4 + 1] / 255.f; c[2] = src[i * 4 + 2] / 255.f; break;
                case VK_FORMAT_R16G16B16A16_SFLOAT: {
                    const uint16_t *h = (const uint16_t *)(src + i * 8);
                    c[0] = nxVkHalf(h[0]); c[1] = nxVkHalf(h[1]); c[2] = nxVkHalf(h[2]);
                    break;
                }
                case VK_FORMAT_R16G16B16A16_UNORM: {
                    const uint16_t *h = (const uint16_t *)(src + i * 8);
                    c[0] = h[0] / 65535.f; c[1] = h[1] / 65535.f; c[2] = h[2] / 65535.f;
                    break;
                }
                case VK_FORMAT_R32_SFLOAT: c[0] = c[1] = c[2] = ((const float *)src)[i]; break;
                case VK_FORMAT_R16G16_SFLOAT: {
                    const uint16_t *h = (const uint16_t *)(src + i * 4);
                    c[0] = nxVkHalf(h[0]); c[1] = nxVkHalf(h[1]);
                    break;
                }
                default: break;
                }
                for (int k = 0; k < 3; ++k) {
                    px[((size_t)y * ow + x) * 3 + k] = c[k];
                    if (std::isfinite(c[k])) { lo = std::min(lo, c[k]); hi = std::max(hi, c[k]); }
                }
            }
        // 8-bit targets as they are; float targets stretched to their range (and the range in the index).
        const bool unit = cp.fmt == VK_FORMAT_B8G8R8A8_UNORM || cp.fmt == VK_FORMAT_R8G8B8A8_UNORM;
        const float a = unit ? 0.0f : std::min(lo, 0.0f), b = unit ? 1.0f : (hi > a ? hi : a + 1.0f);
        snprintf(path, sizeof(path), "%s/cap-%02zu-%ux%u.ppm", dir, n, cp.w, cp.h);
        if (FILE *f = fopen(path, "wb")) {
            fprintf(f, "P6\n%u %u\n255\n", ow, oh);
            for (float v : px) {
                if (!std::isfinite(v)) v = b;   // NaN and inf show as the brightest
                int q = (int)((v - a) / (b - a) * 255.0f + 0.5f);
                fputc(q < 0 ? 0 : q > 255 ? 255 : q, f);
            }
            fclose(f);
        }
        if (idx) {
            fprintf(idx, "%02zu %ux%u format %d, %u draws, range %g..%g, shaders:", n, cp.w, cp.h, (int)cp.fmt,
                    cp.draws, lo, hi);
            for (size_t i = 0; i + 1 < cp.shaders.size(); i += 2)
                fprintf(idx, " %016llx/%016llx", (unsigned long long)cp.shaders[i], (unsigned long long)cp.shaders[i + 1]);
            fprintf(idx, "\n");
        }
        nxVkArenaFree(cp.mem);
    }
    if (idx)
        fclose(idx);
    for (auto &g : s_capGlsl) {
        snprintf(path, sizeof(path), "%s/cap-%016llx.glsl", dir, (unsigned long long)g.first);
        if (FILE *f = fopen(path, "w")) {
            fputs(g.second.c_str(), f);
            fclose(f);
        }
    }
    VKLOG("captured a frame: %zu passes, %zu shaders, in %s\n", s_capPasses.size(), s_capGlsl.size(), dir);
    s_capPasses.clear();
    s_capGlsl.clear();
}

// The depth surface the next pass will use: D3D9 allows one larger than the target, never smaller, and Vulkan
// wants every attachment to cover the area.
static NxVkSurface *nxVkEffectiveDs(void)
{
    if (!s_ds || !s_ds->owner || !s_ds->owner->image || !s_rt)
        return nullptr;
    if (s_ds->width < s_rt->width || s_ds->height < s_rt->height)
        return nullptr;
    return s_ds;
}

static void nxVkBeginPass(void);

static void nxVkEndPass(void)
{
    if (!s_pass.active && (s_pass.clearC || s_pass.clearD || s_pass.clearS) && s_rt)
        nxVkBeginPass();   // a clear with no draw after it still has to happen
    if (s_pass.active) {
        nxVkOccClose();
        vkCmdEndRenderPass(nxVkCmd());
        s_pass.active = false;
        if (s_capState == 1)
            nxVkCapPassEnd(s_pass.rt);
    }
    s_pass.clearC = s_pass.clearD = s_pass.clearS = false;
}

static bool s_dynDirty = true;   // viewport, scissor and the rest are set again after a new pass begins

// The back buffer's first pass of a frame clears it to black unless the game clears it whole. D3D9 leaves it
// undefined after Present and the game only clears its views: in split-screen the strip around the two
// views (a very wide screen letterboxes them) kept whatever it last held, white on Mali.
static bool s_bbFresh = true;

// Split-screen diagnostics: what lands on the back buffer in a frame (the viewports draws use, the clears),
// logged every 600 frames and on the first frames after the number of viewports changes.
struct NxVkBbDiag {
    struct Rect { int x, y, w, h; unsigned n; };
    Rect vp[8];
    int nVp;
    char clears[512];
    int clearLen, nClears;
    bool blackCleared, wholeCleared;
    unsigned frame;
    int lastNVp, logLeft;
};
static NxVkBbDiag s_bbDiag = { {}, 0, {}, 0, 0, false, false, 0, -1, 3 };

static void nxVkBbDiagViewport(int x, int y, int w, int h)
{
    NxVkBbDiag &d = s_bbDiag;
    for (int i = 0; i < d.nVp; ++i)
        if (d.vp[i].x == x && d.vp[i].y == y && d.vp[i].w == w && d.vp[i].h == h) {
            ++d.vp[i].n;
            return;
        }
    if (d.nVp < 8)
        d.vp[d.nVp++] = { x, y, w, h, 1 };
}

static void nxVkBbDiagClear(DWORD flags, D3DCOLOR color, long x0, long y0, long x1, long y1, bool whole)
{
    NxVkBbDiag &d = s_bbDiag;
    ++d.nClears;
    if (whole && (flags & D3DCLEAR_TARGET))
        d.wholeCleared = true;
    if (d.clearLen < (int)sizeof(d.clears) - 64)
        d.clearLen += snprintf(d.clears + d.clearLen, sizeof(d.clears) - d.clearLen, " [%ld,%ld %ldx%ld%s%s #%08x]",
            x0, y0, x1 - x0, y1 - y0, (flags & D3DCLEAR_TARGET) ? " colour" : "", (flags & D3DCLEAR_ZBUFFER) ? " depth" : "",
            (unsigned)color);
}

static void nxVkBbDiagFrame(uint32_t bbW, uint32_t bbH, uint32_t scW, uint32_t scH)
{
    NxVkBbDiag &d = s_bbDiag;
    ++d.frame;
    if (d.nVp != d.lastNVp) {
        d.lastNVp = d.nVp;
        d.logLeft = 3;
    }
    if (d.logLeft > 0 || d.frame % 600 == 0) {
        if (d.logLeft > 0)
            --d.logLeft;
        char vps[384];
        int len = 0;
        vps[0] = 0;
        for (int i = 0; i < d.nVp && len < (int)sizeof(vps) - 48; ++i)
            len += snprintf(vps + len, sizeof(vps) - len, " [%d,%d %dx%d: %u draws]", d.vp[i].x, d.vp[i].y, d.vp[i].w,
                d.vp[i].h, d.vp[i].n);
        VKLOG("split: frame %u, back buffer %ux%u on a %ux%u screen; viewports%s; %d clears%s%s%s\n", d.frame, bbW, bbH,
            scW, scH, d.nVp ? vps : " none", d.nClears, d.nClears ? ":" : "", d.clears,
            d.wholeCleared ? "; cleared whole by the game" : d.blackCleared ? "; cleared black by T5Jool" : "; not cleared whole");
    }
    d.nVp = 0;
    d.clearLen = 0;
    d.clears[0] = 0;
    d.nClears = 0;
    d.blackCleared = d.wholeCleared = false;
}

static void nxVkBeginPass(void)
{
    if (s_pass.active || !s_rt || !s_rt->owner || (!s_rt->owner->image && !s_rt->owner->vf.nullRt))
        return;
    if (s_bbFresh && (void *)s_rt == (void *)s_device.backBuffer && !s_rt->owner->vf.nullRt) {
        s_bbFresh = false;
        if (!s_pass.clearC) {
            s_pass.clearC = true;
            s_pass.cc.color = { { 0.0f, 0.0f, 0.0f, 1.0f } };
            s_bbDiag.blackCleared = true;
        }
    }
    NxVkTexture *ct = s_rt->owner;
    NxVkSurface *dsS = nxVkEffectiveDs();
    NxVkTexture *dt = dsS ? dsS->owner : nullptr;
    const bool nullRt = ct->vf.nullRt;
    if (nullRt && !dt)
        return;   // a NULL target with no depth buffer: nothing to draw into
    uint32_t w = s_rt->width, h = s_rt->height;
    if (!nullRt)
        nxVkTransition(ct, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (dt)
        nxVkTransition(dt, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    const VkFormat df = dt ? dt->vf.fmt : VK_FORMAT_UNDEFINED;
    const bool st = dt && dt->vf.stencil;
    VkRenderPass rp = nxVkRenderPass(ct->vf.fmt, df, st,
        s_pass.clearC ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
        s_pass.clearD ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
        s_pass.clearS ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD);
    VkRenderPass rpLoad = nxVkRenderPass(ct->vf.fmt, df, st, VK_ATTACHMENT_LOAD_OP_LOAD,
                                         VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_LOAD);
    VkImageView cv = nullRt ? VK_NULL_HANDLE : nxVkAttachView(ct, s_rt->face, s_rt->level);
    VkImageView dv = dt ? nxVkAttachView(dt, s_ds->face, s_ds->level) : VK_NULL_HANDLE;
    NxVkFbKey fk;
    memset(&fk, 0, sizeof(fk));
    fk.c = cv;
    fk.d = dv;
    fk.w = w;
    fk.h = h;
    fk.rp = rpLoad;
    VkFramebuffer fb;
    auto it = s_framebuffers.find(fk);
    if (it != s_framebuffers.end()) {
        fb = it->second;
    } else {
        VkImageView views[2] = { cv, dv };
        VkFramebufferCreateInfo fi = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        fi.renderPass = rpLoad;
        fi.attachmentCount = nullRt ? 1 : dv ? 2 : 1;
        fi.pAttachments = nullRt ? views + 1 : views;
        fi.width = w;
        fi.height = h;
        fi.layers = 1;
        if (vkCreateFramebuffer(s_dev, &fi, nullptr, &fb) != VK_SUCCESS)
            return;
        s_framebuffers[fk] = fb;
    }
    VkClearValue cv2[2];
    cv2[0] = nullRt ? s_pass.cd : s_pass.cc;
    cv2[1] = s_pass.cd;
    VkRenderPassBeginInfo bi = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    bi.renderPass = rp;
    bi.framebuffer = fb;
    bi.renderArea = { { 0, 0 }, { w, h } };
    bi.clearValueCount = nullRt ? 1 : dv ? 2 : 1;
    bi.pClearValues = cv2;
    vkCmdBeginRenderPass(nxVkCmd(), &bi, VK_SUBPASS_CONTENTS_INLINE);
    nxVkOccOpen();
    ct->lastUse = s_serial;
    if (dt)
        dt->lastUse = s_serial;
    s_pass.active = true;
    s_pass.rt = s_rt;
    s_pass.ds = dt ? s_ds : nullptr;
    s_pass.w = w;
    s_pass.h = h;
    s_pass.rp = rpLoad;
    s_pass.clearC = s_pass.clearD = s_pass.clearS = false;
    s_dynDirty = true;
    ++s_stat.passes;
    ++s_framePasses;
}

// ===========================================================================
// Textures: upload from the CPU copy
// ===========================================================================
static std::unordered_set<NxVkTexture *> s_allTextures;

static VkCommandBuffer nxVkUploadCmd(void)
{
    NxVkFrame &f = nxVkCur();
    if (!f.uploadBegun) {
        VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(f.upload, &bi);
        f.uploadBegun = true;
    }
    return f.upload;
}

static void nxVkUploadTexture(NxVkTexture *t)
{
    if (!t->anyDirty || !t->image || !t->bits)
        return;
    VkCommandBuffer cb = nxVkUploadCmd();
    // Not a target: its layout is UNDEFINED before its first upload and SHADER_READ_ONLY after any.
    nxVkBarrierImage(cb, t->image, VK_IMAGE_ASPECT_COLOR_BIT,
                     t->layout == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_UNDEFINED
                                                            : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const bool first = t->layout == VK_IMAGE_LAYOUT_UNDEFINED;
    for (UINT f = 0; f < t->faces; ++f)
        for (UINT l = 0; l < t->levels; ++l) {
            UINT i = f * t->levels + l;
            if (!first && !t->dirty[i])
                continue;
            UINT w = nxVkMip(t->width, l), h = nxVkMip(t->height, l), d = nxVkMip(t->depth, l);
            UINT pitch, size;
            nxVkLevelLayout(t->format, w, h, &pitch, &size);
            VkDeviceSize bytes = t->vf.conv ? (VkDeviceSize)w * h * 4 * d : (VkDeviceSize)size * d;
            NxVkRingSlice sl;
            if (!nxVkRingAlloc(bytes, 16, 0, &sl))
                continue;
            if (t->vf.conv) {
                for (UINT z = 0; z < d; ++z)
                    nxVkConvert(t->vf.conv, (const BYTE *)t->bits[i] + (size_t)z * size, pitch, w, h,
                                sl.ptr + (size_t)z * w * h * 4);
            } else {
                memcpy(sl.ptr, t->bits[i], (size_t)bytes);
            }
            VkBufferImageCopy r = {};
            r.bufferOffset = sl.off;
            r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, l, f, 1 };
            r.imageExtent = { w, h, d };
            vkCmdCopyBufferToImage(cb, sl.buf, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
            t->dirty[i] = 0;
            ++s_stat.uploads;
            ++s_hitchUploads;
        }
    nxVkBarrierImage(cb, t->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    t->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    t->anyDirty = false;
}

static NxVkTexture *nxVkTextureCreate(D3DRESOURCETYPE rtype, D3DFORMAT fmt, UINT w, UINT h, UINT d, UINT levels,
                                      UINT faces, DWORD usage, bool internal)
{
    NxVkTexture *t = nxVkNew<NxVkTexture>(K_TEXTURE);
    new (&t->attach) std::vector<VkImageView>();
    new (&t->dirty) std::vector<unsigned char>();
    t->magic = NXVK_TEX_MAGIC;
    t->rtype = rtype;
    t->format = fmt;
    t->width = w ? w : 1;
    t->height = h ? h : 1;
    t->depth = d ? d : 1;
    t->levels = nxVkCountLevels(t->width, t->height, levels);
    t->faces = faces;
    t->usage = usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL);
    t->internal = internal;
    t->supported = nxVkFormat(fmt, &t->vf);
    if (t->vf.depth)
        t->usage |= D3DUSAGE_DEPTHSTENCIL;
    const UINT n = t->faces * t->levels;
    t->dirty.assign(n, 1);
    if (!t->usage) {
        t->bits = (void **)calloc(n, sizeof(void *));
        for (UINT f = 0; f < t->faces; ++f)
            for (UINT l = 0; l < t->levels; ++l) {
                UINT pitch, size;
                nxVkLevelLayout(fmt, nxVkMip(t->width, l), nxVkMip(t->height, l), &pitch, &size);
                t->bits[f * t->levels + l] = calloc(1, (size_t)(size ? size : 16) * nxVkMip(t->depth, l));
            }
        t->anyDirty = true;
    }
    if (t->supported && !t->vf.nullRt && !nxVkCreateImage(t)) {
        VKLOG("image %ux%u format %u (Vulkan %d) could not be made\n", t->width, t->height, (unsigned)fmt,
              (int)t->vf.fmt);
        t->supported = false;
    }
    if (!t->supported) {
        static unsigned s_unsupported;
        if (++s_unsupported <= 16)
            VKLOG("texture format %u (0x%x) not supported\n", (unsigned)fmt, (unsigned)fmt);
    }
    if (!internal)
        s_allTextures.insert(t);
    return t;
}

static void nxVkTextureDestroy(NxVkTexture *t)
{
    if (NxVkTexture *sl = t->slice0) {
        t->slice0 = nullptr;
        nxVkTextureDestroy(sl);
    }
    for (unsigned i = 0; i < NXVK_SAMPLERS + NXVK_VS_SAMPLERS; ++i)
        if (s_tex[i] == t)
            s_tex[i] = nullptr;
    s_allTextures.erase(t);
    if (s_pass.active && ((s_pass.rt && s_pass.rt->owner == t) || (s_pass.ds && s_pass.ds->owner == t)))
        nxVkEndPass();
    const uint64_t last = t->lastUse;
    for (VkImageView v : t->attach)
        if (v) {
            nxVkForgetView(v, last);
            nxVkDefer(last, [v] { vkDestroyImageView(s_dev, v, nullptr); });
        }
    if (t->view) {
        VkImageView v = t->view;
        nxVkDefer(last, [v] { vkDestroyImageView(s_dev, v, nullptr); });
    }
    if (t->image) {
        VkImage img = t->image;
        NxVkAlloc mem = t->mem;
        nxVkDefer(last, [img, mem] { vkDestroyImage(s_dev, img, nullptr); nxVkArenaFree(mem); });
    }
    const UINT n = t->faces * t->levels;
    if (t->bits) {
        for (UINT i = 0; i < n; ++i) free(t->bits[i]);
        free(t->bits);
    }
    if (t->surfaces) {
        for (UINT i = 0; i < n; ++i)
            if (t->surfaces[i]) {
                if (s_rt == t->surfaces[i]) s_rt = nullptr;
                if (s_ds == t->surfaces[i]) s_ds = nullptr;
                free(t->surfaces[i]);
            }
        free(t->surfaces);
    }
    t->magic = 0;
    t->attach.~vector();
    t->dirty.~vector();
    free(t);
}

static NxVkSurface *nxVkTextureSurface(NxVkTexture *t, UINT face, UINT level)
{
    const UINT n = t->faces * t->levels;
    if (!t->surfaces)
        t->surfaces = (NxVkSurface **)calloc(n, sizeof(NxVkSurface *));
    UINT i = face * t->levels + level;
    if (i >= n) i = n - 1;
    if (!t->surfaces[i]) {
        NxVkSurface *s = nxVkNew<NxVkSurface>(K_SURFACE);
        s->format = t->format;
        s->width = nxVkMip(t->width, level);
        s->height = nxVkMip(t->height, level);
        UINT size;
        nxVkLevelLayout(t->format, s->width, s->height, &s->pitch, &size);
        s->owner = t;
        s->face = i / t->levels;
        s->level = i % t->levels;
        s->usage = t->usage;
        s->obj.refs = 0;
        t->surfaces[i] = s;
    }
    ++t->obj.refs;   // a level surface's references are the texture's (as in D3D9, and nx_d3d9_null.cpp)
    return t->surfaces[i];
}

// A standalone surface: a render target, a depth surface, the back buffer (a private texture behind each), or an
// offscreen plain surface (memory the engine reads back into).
static NxVkSurface *nxVkSurfaceCreate(D3DFORMAT fmt, UINT w, UINT h, DWORD usage)
{
    NxVkSurface *s = nxVkNew<NxVkSurface>(K_SURFACE);
    s->format = fmt;
    s->width = w;
    s->height = h;
    s->usage = usage;
    UINT size;
    nxVkLevelLayout(fmt, w, h, &s->pitch, &size);
    if (usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) {
        s->owner = nxVkTextureCreate(D3DRTYPE_TEXTURE, fmt, w, h, 1, 1, 1, usage, true);
        s->ownsTexture = true;
    } else {
        s->bits = calloc(1, size ? size : 16);
    }
    return s;
}

static void nxVkSurfaceDestroy(NxVkSurface *s)
{
    if (s_rt == s) s_rt = nullptr;
    if (s_ds == s) s_ds = nullptr;
    if (s_pass.rt == s || s_pass.ds == s)
        nxVkEndPass();
    if (s->ownsTexture && s->owner)
        nxVkTextureDestroy(s->owner);
    free(s->bits);
    free(s);
}

// ===========================================================================
// Samplers
// ===========================================================================
struct NxVkSampKey {
    uint8_t minF, magF, mip, u, v, w, aniso, border, maxLevel, compareNearest;
    float bias;
    bool operator==(const NxVkSampKey &o) const { return !memcmp(this, &o, sizeof(*this)); }
};
struct NxVkSampHash {
    size_t operator()(const NxVkSampKey &k) const
    {
        size_t h = 1469598103934665603ull;
        const unsigned char *p = (const unsigned char *)&k;
        for (size_t i = 0; i < sizeof(k); ++i) h = (h ^ p[i]) * 1099511628211ull;
        return h;
    }
};
static std::unordered_map<NxVkSampKey, VkSampler, NxVkSampHash> s_samplers;

static VkSamplerAddressMode nxVkAddress(DWORD a)
{
    switch (a) {
    case D3DTADDRESS_MIRROR: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case D3DTADDRESS_CLAMP: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case D3DTADDRESS_BORDER: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    case D3DTADDRESS_MIRRORONCE: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    default: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    }
}

static VkSampler nxVkSampler(unsigned slot, bool depthTexture)
{
    const DWORD *ss = s_samp[slot];
    NxVkSampKey k;
    memset(&k, 0, sizeof(k));
    k.minF = (uint8_t)ss[D3DSAMP_MINFILTER];
    k.magF = (uint8_t)ss[D3DSAMP_MAGFILTER];
    k.mip = (uint8_t)ss[D3DSAMP_MIPFILTER];
    k.u = (uint8_t)ss[D3DSAMP_ADDRESSU];
    k.v = (uint8_t)ss[D3DSAMP_ADDRESSV];
    k.w = (uint8_t)ss[D3DSAMP_ADDRESSW];
    k.aniso = (uint8_t)std::min<DWORD>(ss[D3DSAMP_MAXANISOTROPY], 16);
    DWORD b = ss[D3DSAMP_BORDERCOLOR];
    k.border = b == 0 ? 0 : (b >> 24) < 0x80 ? 0 : ((b & 0xFFFFFF) > 0x7F7F7F ? 2 : 1);
    k.maxLevel = (uint8_t)std::min<DWORD>(ss[D3DSAMP_MAXMIPLEVEL], 15);
    memcpy(&k.bias, &ss[D3DSAMP_MIPMAPLODBIAS], sizeof(float));
    // A depth texture is read point-sampled: the pixel shader compares and filters it (nxShadow).
    k.compareNearest = depthTexture;
    if (depthTexture) {
        k.minF = k.magF = D3DTEXF_POINT;
        k.mip = D3DTEXF_NONE;
        k.u = k.v = k.w = D3DTADDRESS_CLAMP;
        k.aniso = 1;
    }
    auto it = s_samplers.find(k);
    if (it != s_samplers.end())
        return it->second;
    VkSamplerCreateInfo ci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    ci.magFilter = k.magF >= D3DTEXF_LINEAR ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    ci.minFilter = k.minF >= D3DTEXF_LINEAR ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    ci.mipmapMode = k.mip == D3DTEXF_LINEAR ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ci.addressModeU = nxVkAddress(k.u);
    ci.addressModeV = nxVkAddress(k.v);
    ci.addressModeW = nxVkAddress(k.w);
    ci.mipLodBias = std::max(-15.0f, std::min(15.0f, k.bias));
    const bool aniso = (k.minF == D3DTEXF_ANISOTROPIC || k.magF == D3DTEXF_ANISOTROPIC) && k.aniso > 1
                    && s_featuresOn.samplerAnisotropy;
    ci.anisotropyEnable = aniso ? VK_TRUE : VK_FALSE;
    ci.maxAnisotropy = aniso ? std::min((float)k.aniso, s_props.limits.maxSamplerAnisotropy) : 1.0f;
    ci.minLod = (float)k.maxLevel;
    ci.maxLod = k.mip == D3DTEXF_NONE ? (float)k.maxLevel : VK_LOD_CLAMP_NONE;
    ci.borderColor = k.border == 2 ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE
                   : k.border == 1 ? VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    VkSampler smp = VK_NULL_HANDLE;
    vkCreateSampler(s_dev, &ci, nullptr, &smp);
    s_samplers[k] = smp;
    return smp;
}

// What an unbound or unusable slot reads: opaque black, as an incomplete texture reads in the OpenGL ES layer.

// ===========================================================================
// Shaders: GLSL from the translator, SPIR-V from glslang, cached on disk
// ===========================================================================
static bool s_glslangReady;
static unsigned s_shaderFailures;

static uint64_t nxVkFnv(const void *data, size_t n, uint64_t h = 1469598103934665603ull)
{
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static std::mutex &s_spvMutex = *new std::mutex;
static std::unordered_map<uint64_t, std::vector<uint32_t>> &s_spvMemo = *new std::unordered_map<uint64_t, std::vector<uint32_t>>;   // by GLSL hash: one compile per run

// GLSL to SPIR-V, from the disk cache when it is there. Called from the pipeline workers.
static bool nxVkCompileSpirv(const char *glsl, uint64_t hash, bool pixel, std::vector<uint32_t> &spv)
{
    {
        std::lock_guard<std::mutex> g(s_spvMutex);
        auto it = s_spvMemo.find(hash);
        if (it != s_spvMemo.end()) {
            spv = it->second;
            return !spv.empty();
        }
        if (!s_glslangReady) {
            glslang::InitializeProcess();
            s_glslangReady = true;
        }
    }
    char path[640];
    snprintf(path, sizeof(path), "%s/%016llx.spv", s_cacheDir.c_str(), (unsigned long long)hash);
    bool ok = false;
    if (FILE *f = fopen(path, "rb")) {
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (n > 20 && (n % 4) == 0) {
            spv.resize((size_t)n / 4);
            ok = fread(spv.data(), 1, (size_t)n, f) == (size_t)n && spv[0] == 0x07230203u;
        }
        fclose(f);
    }
    if (!ok) {
        spv.clear();
        const EShLanguage stage = pixel ? EShLangFragment : EShLangVertex;
        glslang::TShader sh(stage);
        sh.setStrings(&glsl, 1);
        sh.setEnvInput(glslang::EShSourceGlsl, stage, glslang::EShClientVulkan, 100);
        sh.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
        sh.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
        const EShMessages msg = (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules);
        if (!sh.parse(GetDefaultResources(), 450, false, msg)) {
            std::lock_guard<std::mutex> g(s_spvMutex);
            if (++s_shaderFailures <= 8)
                VKLOG("%s shader %016llx does not compile:\n%s\n%s\n", pixel ? "pixel" : "vertex",
                      (unsigned long long)hash, sh.getInfoLog(), glsl);
        } else {
            glslang::TProgram prog;
            prog.addShader(&sh);
            if (prog.link(msg)) {
                glslang::SpvOptions opt;
                opt.disableOptimizer = true;
                glslang::GlslangToSpv(*prog.getIntermediate(stage), spv, &opt);
            }
        }
        if (!spv.empty()) {
            char tmp[700];
            snprintf(tmp, sizeof(tmp), "%s.%p.tmp", path, (void *)&spv);
            if (FILE *f = fopen(tmp, "wb")) {
                bool w = fwrite(spv.data(), 4, spv.size(), f) == spv.size();
                w = fclose(f) == 0 && w;
                if (w)
                    rename(tmp, path);
                else
                    remove(tmp);
            }
        }
    }
    std::lock_guard<std::mutex> g(s_spvMutex);
    s_spvMemo[hash] = spv;
    return !spv.empty();
}

// ===========================================================================
// Pipelines
// ===========================================================================
struct NxVkPipeKey {
    VkRenderPass rp;
    uint32_t vs, ps, decl;
    uint16_t stride[NXVK_STREAMS];
    uint8_t topo, cull, fill, zTest, zWrite, zFunc, stencil, twoSided;
    uint8_t sF, sZF, sP, sFn, bF, bZF, bP, bFn;
    uint8_t blend, srcC, dstC, opC, srcA, dstA, opA, mask, bias, noColor, pad[2];
    bool operator==(const NxVkPipeKey &o) const { return !memcmp(this, &o, sizeof(*this)); }
};
struct NxVkPipeHash { size_t operator()(const NxVkPipeKey &k) const { return (size_t)nxVkFnv(&k, sizeof(k)); } };
static std::unordered_map<NxVkPipeKey, VkPipeline, NxVkPipeHash> s_pipelines;

static VkFormat nxVkDeclFormat(BYTE type)
{
    switch (type) {
    case D3DDECLTYPE_FLOAT1: return VK_FORMAT_R32_SFLOAT;
    case D3DDECLTYPE_FLOAT2: return VK_FORMAT_R32G32_SFLOAT;
    case D3DDECLTYPE_FLOAT3: return VK_FORMAT_R32G32B32_SFLOAT;
    case D3DDECLTYPE_FLOAT4: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case D3DDECLTYPE_D3DCOLOR: return VK_FORMAT_B8G8R8A8_UNORM;
    case D3DDECLTYPE_UBYTE4: return VK_FORMAT_R8G8B8A8_USCALED;
    case D3DDECLTYPE_UBYTE4N: return VK_FORMAT_R8G8B8A8_UNORM;
    case D3DDECLTYPE_SHORT2: return VK_FORMAT_R16G16_SSCALED;
    case D3DDECLTYPE_SHORT4: return VK_FORMAT_R16G16B16A16_SSCALED;
    case D3DDECLTYPE_SHORT2N: return VK_FORMAT_R16G16_SNORM;
    case D3DDECLTYPE_SHORT4N: return VK_FORMAT_R16G16B16A16_SNORM;
    case D3DDECLTYPE_USHORT2N: return VK_FORMAT_R16G16_UNORM;
    case D3DDECLTYPE_USHORT4N: return VK_FORMAT_R16G16B16A16_UNORM;
    case D3DDECLTYPE_UDEC3: return VK_FORMAT_A2B10G10R10_USCALED_PACK32;
    case D3DDECLTYPE_DEC3N: return VK_FORMAT_A2B10G10R10_SNORM_PACK32;
    case D3DDECLTYPE_FLOAT16_2: return VK_FORMAT_R16G16_SFLOAT;
    case D3DDECLTYPE_FLOAT16_4: return VK_FORMAT_R16G16B16A16_SFLOAT;
    default: return VK_FORMAT_UNDEFINED;
    }
}

static VkBlendFactor nxVkBlend(DWORD b, bool alpha)
{
    switch (b) {
    case D3DBLEND_ZERO: return VK_BLEND_FACTOR_ZERO;
    case D3DBLEND_ONE: return VK_BLEND_FACTOR_ONE;
    case D3DBLEND_SRCCOLOR: return alpha ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_SRC_COLOR;
    case D3DBLEND_INVSRCCOLOR: return alpha ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case D3DBLEND_SRCALPHA: return VK_BLEND_FACTOR_SRC_ALPHA;
    case D3DBLEND_INVSRCALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case D3DBLEND_DESTALPHA: return VK_BLEND_FACTOR_DST_ALPHA;
    case D3DBLEND_INVDESTALPHA: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case D3DBLEND_DESTCOLOR: return alpha ? VK_BLEND_FACTOR_DST_ALPHA : VK_BLEND_FACTOR_DST_COLOR;
    case D3DBLEND_INVDESTCOLOR: return alpha ? VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case D3DBLEND_SRCALPHASAT: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    case D3DBLEND_BLENDFACTOR: return alpha ? VK_BLEND_FACTOR_CONSTANT_ALPHA : VK_BLEND_FACTOR_CONSTANT_COLOR;
    case D3DBLEND_INVBLENDFACTOR:
        return alpha ? VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    default: return VK_BLEND_FACTOR_ONE;
    }
}

static VkBlendOp nxVkBlendOp(DWORD op)
{
    switch (op) {
    case D3DBLENDOP_SUBTRACT: return VK_BLEND_OP_SUBTRACT;
    case D3DBLENDOP_REVSUBTRACT: return VK_BLEND_OP_REVERSE_SUBTRACT;
    case D3DBLENDOP_MIN: return VK_BLEND_OP_MIN;
    case D3DBLENDOP_MAX: return VK_BLEND_OP_MAX;
    default: return VK_BLEND_OP_ADD;
    }
}

static VkCompareOp nxVkCmp(DWORD f)
{
    switch (f) {
    case D3DCMP_NEVER: return VK_COMPARE_OP_NEVER;
    case D3DCMP_LESS: return VK_COMPARE_OP_LESS;
    case D3DCMP_EQUAL: return VK_COMPARE_OP_EQUAL;
    case D3DCMP_LESSEQUAL: return VK_COMPARE_OP_LESS_OR_EQUAL;
    case D3DCMP_GREATER: return VK_COMPARE_OP_GREATER;
    case D3DCMP_NOTEQUAL: return VK_COMPARE_OP_NOT_EQUAL;
    case D3DCMP_GREATEREQUAL: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    default: return VK_COMPARE_OP_ALWAYS;
    }
}

static VkStencilOp nxVkStencilOp(DWORD op)
{
    switch (op) {
    case D3DSTENCILOP_ZERO: return VK_STENCIL_OP_ZERO;
    case D3DSTENCILOP_REPLACE: return VK_STENCIL_OP_REPLACE;
    case D3DSTENCILOP_INCRSAT: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
    case D3DSTENCILOP_DECRSAT: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
    case D3DSTENCILOP_INVERT: return VK_STENCIL_OP_INVERT;
    case D3DSTENCILOP_INCR: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
    case D3DSTENCILOP_DECR: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
    default: return VK_STENCIL_OP_KEEP;
    }
}

static float nxVkRsFloat(DWORD v)
{
    float f;
    memcpy(&f, &v, sizeof(f));
    return f;
}

static void nxVkPipeKey(NxVkPipeKey *k, D3DPRIMITIVETYPE type)
{
    memset(k, 0, sizeof(*k));
    k->vs = s_vs->id;
    k->ps = s_ps->id;
    k->decl = s_decl->id;
    k->rp = s_pass.rp;
    k->noColor = s_pass.rt && s_pass.rt->owner && s_pass.rt->owner->vf.nullRt;
    for (UINT i = 0; i < s_decl->count; ++i) {
        const D3DVERTEXELEMENT9 &e = s_decl->el[i];
        if (e.Stream < NXVK_STREAMS)
            k->stride[e.Stream] = (uint16_t)s_streamStride[e.Stream];
    }
    k->topo = (uint8_t)type;
    k->cull = (uint8_t)s_rs[D3DRS_CULLMODE];
    k->fill = (uint8_t)s_rs[D3DRS_FILLMODE];
    const bool ds = s_pass.ds != nullptr;
    k->zTest = ds && s_rs[D3DRS_ZENABLE] != D3DZB_FALSE;
    k->zWrite = k->zTest && s_rs[D3DRS_ZWRITEENABLE];
    k->zFunc = k->zTest ? (uint8_t)s_rs[D3DRS_ZFUNC] : 0;
    k->stencil = ds && s_pass.ds->owner->vf.stencil && s_rs[D3DRS_STENCILENABLE];
    if (k->stencil) {
        k->twoSided = s_rs[D3DRS_TWOSIDEDSTENCILMODE] != 0;
        k->sF = (uint8_t)s_rs[D3DRS_STENCILFAIL];
        k->sZF = (uint8_t)s_rs[D3DRS_STENCILZFAIL];
        k->sP = (uint8_t)s_rs[D3DRS_STENCILPASS];
        k->sFn = (uint8_t)s_rs[D3DRS_STENCILFUNC];
        if (k->twoSided) {
            k->bF = (uint8_t)s_rs[D3DRS_CCW_STENCILFAIL];
            k->bZF = (uint8_t)s_rs[D3DRS_CCW_STENCILZFAIL];
            k->bP = (uint8_t)s_rs[D3DRS_CCW_STENCILPASS];
            k->bFn = (uint8_t)s_rs[D3DRS_CCW_STENCILFUNC];
        }
    }
    k->blend = s_rs[D3DRS_ALPHABLENDENABLE] != 0;
    if (k->blend) {
        k->srcC = (uint8_t)s_rs[D3DRS_SRCBLEND];
        k->dstC = (uint8_t)s_rs[D3DRS_DESTBLEND];
        k->opC = (uint8_t)s_rs[D3DRS_BLENDOP];
        if (s_rs[D3DRS_SEPARATEALPHABLENDENABLE]) {
            k->srcA = (uint8_t)s_rs[D3DRS_SRCBLENDALPHA];
            k->dstA = (uint8_t)s_rs[D3DRS_DESTBLENDALPHA];
            k->opA = (uint8_t)s_rs[D3DRS_BLENDOPALPHA];
        } else {
            k->srcA = k->srcC;
            k->dstA = k->dstC;
            k->opA = k->opC;
        }
    }
    k->mask = (uint8_t)(s_rs[D3DRS_COLORWRITEENABLE] & 0xF);
    k->bias = nxVkRsFloat(s_rs[D3DRS_DEPTHBIAS]) != 0.0f || nxVkRsFloat(s_rs[D3DRS_SLOPESCALEDEPTHBIAS]) != 0.0f;
}

struct NxVkPipeDesc {
    NxVkPipeKey key;
    std::string vsGlsl, psGlsl;
    uint64_t vsHash, psHash;
    unsigned inputMask;
    D3DVERTEXELEMENT9 el[32];
    UINT elCount;
    std::atomic<uint64_t> lastWanted{0};   // the last frame a draw asked for it (see nxVkPipeWorker)
};

// `cachedOnly`: only from the pipeline cache (VK_EXT_pipeline_creation_cache_control), *needCompile set when the
// driver would have to compile it.
// The vertex shader as linked to this pixel shader: an input the pixel shader reads and the vertex shader never
// writes is added as an output set to 0. Vulkan leaves such an input undefined: Adreno reads 0 there, Mali
// whatever the location held, and effects came out as streaks across the screen on a Mali-G720. *hash becomes
// the variant's own when anything was added (its SPIR-V is cached under it).
static std::string nxVkLinkVs(const std::string &vs, const std::string &ps, uint64_t *hash)
{
    static const char kIn[] = ") in vec4 v_";
    std::string decls, inits;
    for (size_t at = ps.find(kIn); at != std::string::npos; at = ps.find(kIn, at + 1)) {
        const size_t ls = ps.rfind("layout(location = ", at);
        const size_t ne = ps.find(';', at);
        if (ls == std::string::npos || ne == std::string::npos)
            continue;
        const std::string loc = ps.substr(ls + 18, at - (ls + 18));
        const std::string name = ps.substr(at + 10, ne - (at + 10));
        if (vs.find(") out vec4 " + name + ";") != std::string::npos)
            continue;
        decls += "layout(location = " + loc + ") out vec4 " + name + ";\n";
        inits += "  " + name + " = vec4(0.0);\n";
    }
    if (decls.empty())
        return vs;
    const size_t m = vs.find("void main() {\n");
    if (m == std::string::npos)
        return vs;
    std::string out = vs.substr(0, m) + decls + "void main() {\n" + inits + vs.substr(m + 14);
    uint64_t h = *hash ^ 0x9E3779B97F4A7C15ull;
    for (char ch : decls)
        h = (h ^ (unsigned char)ch) * 1099511628211ull;
    *hash = h;
    return out;
}

static VkPipeline nxVkBuildPipeline(const NxVkPipeDesc &d, bool cachedOnly = false, bool *needCompile = nullptr)
{
    const NxVkPipeKey &k = d.key;
    std::vector<uint32_t> vspv, pspv;
    uint64_t vsHash = d.vsHash;
    const std::string vsGlsl = nxVkLinkVs(d.vsGlsl, d.psGlsl, &vsHash);
    if (!nxVkCompileSpirv(vsGlsl.c_str(), vsHash, false, vspv) || !nxVkCompileSpirv(d.psGlsl.c_str(), d.psHash, true, pspv))
        return VK_NULL_HANDLE;
    VkShaderModule mods[2] = {};
    for (int i = 0; i < 2; ++i) {
        const std::vector<uint32_t> &code = i ? pspv : vspv;
        VkShaderModuleCreateInfo mi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
        mi.codeSize = code.size() * 4;
        mi.pCode = code.data();
        if (vkCreateShaderModule(s_dev, &mi, nullptr, &mods[i]) != VK_SUCCESS) {
            if (mods[0]) vkDestroyShaderModule(s_dev, mods[0], nullptr);
            return VK_NULL_HANDLE;
        }
    }
    VkPipelineShaderStageCreateInfo st[2] = {};
    st[0].sType = st[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = mods[0];
    st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = mods[1];
    st[1].pName = "main";

    // Vertex input: what the vertex shader reads, from the declaration; what the declaration lacks, from a
    // binding that repeats (0,0,0,1).
    VkVertexInputBindingDescription binds[NXVK_STREAMS + 1];
    VkVertexInputAttributeDescription attrs[32];
    uint32_t nb = 0, na = 0;
    bool streamUsed[NXVK_STREAMS] = {}, nullUsed = false;
    const unsigned want = d.inputMask;
    for (unsigned loc = 0; loc < 32; ++loc) {
        if (!(want & (1u << loc)))
            continue;
        const D3DVERTEXELEMENT9 *found = nullptr;
        for (UINT i = 0; i < d.elCount; ++i) {
            const D3DVERTEXELEMENT9 &e = d.el[i];
            if (e.Stream < NXVK_STREAMS && NX_ShaderAttribLocation(e.Usage, e.UsageIndex) == (int)loc
                && nxVkDeclFormat(e.Type) != VK_FORMAT_UNDEFINED) {
                found = &e;
                break;
            }
        }
        VkVertexInputAttributeDescription &a = attrs[na++];
        a.location = loc;
        if (found) {
            a.binding = found->Stream;
            a.format = nxVkDeclFormat(found->Type);
            {
                static std::unordered_set<int> s_checked;
                if (s_checked.insert((int)a.format).second) {
                    VkFormatProperties fp;
                    vkGetPhysicalDeviceFormatProperties(s_phys, a.format, &fp);
                    if (!(fp.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT))
                        VKLOG("vertex format %d (D3D9 type %u) not supported by this GPU\n", (int)a.format,
                              (unsigned)found->Type);
                }
            }
            a.offset = found->Offset;
            streamUsed[found->Stream] = true;
        } else {
            a.binding = NXVK_NULL_BINDING;
            a.format = VK_FORMAT_R32G32B32A32_SFLOAT;
            a.offset = 0;
            nullUsed = true;
        }
    }
    for (unsigned s = 0; s < NXVK_STREAMS; ++s)
        if (streamUsed[s])
            binds[nb++] = { s, k.stride[s], VK_VERTEX_INPUT_RATE_VERTEX };
    if (nullUsed)
        binds[nb++] = { NXVK_NULL_BINDING, 0, VK_VERTEX_INPUT_RATE_VERTEX };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    vi.vertexBindingDescriptionCount = nb;
    vi.pVertexBindingDescriptions = binds;
    vi.vertexAttributeDescriptionCount = na;
    vi.pVertexAttributeDescriptions = attrs;

    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    switch (k.topo) {
    case D3DPT_POINTLIST: ia.topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST; break;
    case D3DPT_LINELIST: ia.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST; break;
    case D3DPT_LINESTRIP: ia.topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP; break;
    case D3DPT_TRIANGLESTRIP: ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; break;
    case D3DPT_TRIANGLEFAN: ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN; break;
    default: ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; break;
    }

    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = vp.scissorCount = 1;

    // The vertex shader flips y, so a triangle keeps on screen the winding it has in D3D9: D3D9's CCW cull
    // removes the counter-clockwise ones, Vulkan's back faces under a clockwise front.
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = k.fill == D3DFILL_WIREFRAME && s_featuresOn.fillModeNonSolid ? VK_POLYGON_MODE_LINE
                   : VK_POLYGON_MODE_FILL;
    rs.cullMode = k.cull == D3DCULL_CCW ? VK_CULL_MODE_BACK_BIT : k.cull == D3DCULL_CW ? VK_CULL_MODE_FRONT_BIT
                : VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rs.depthBiasEnable = k.bias;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo dsi = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    dsi.depthTestEnable = k.zTest;
    dsi.depthWriteEnable = k.zWrite;
    dsi.depthCompareOp = k.zTest ? nxVkCmp(k.zFunc) : VK_COMPARE_OP_ALWAYS;
    dsi.stencilTestEnable = k.stencil;
    dsi.front.failOp = nxVkStencilOp(k.sF);
    dsi.front.depthFailOp = nxVkStencilOp(k.sZF);
    dsi.front.passOp = nxVkStencilOp(k.sP);
    dsi.front.compareOp = nxVkCmp(k.sFn);
    dsi.back = dsi.front;
    if (k.twoSided) {
        dsi.back.failOp = nxVkStencilOp(k.bF);
        dsi.back.depthFailOp = nxVkStencilOp(k.bZF);
        dsi.back.passOp = nxVkStencilOp(k.bP);
        dsi.back.compareOp = nxVkCmp(k.bFn);
    }
    dsi.maxDepthBounds = 1.0f;

    VkPipelineColorBlendAttachmentState cba = {};
    cba.blendEnable = k.blend;
    cba.srcColorBlendFactor = nxVkBlend(k.srcC, false);
    cba.dstColorBlendFactor = nxVkBlend(k.dstC, false);
    cba.colorBlendOp = nxVkBlendOp(k.opC);
    cba.srcAlphaBlendFactor = nxVkBlend(k.srcA, true);
    cba.dstAlphaBlendFactor = nxVkBlend(k.dstA, true);
    cba.alphaBlendOp = nxVkBlendOp(k.opA);
    // D3D9's BOTHSRCALPHA / BOTHINVSRCALPHA: one source factor that sets the destination's too.
    if (k.blend && k.srcC == NXVK_BLEND_BOTHSRCALPHA) {
        cba.srcColorBlendFactor = cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cba.dstColorBlendFactor = cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    } else if (k.blend && k.srcC == NXVK_BLEND_BOTHINVSRCALPHA) {
        cba.srcColorBlendFactor = cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cba.dstColorBlendFactor = cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    }
    cba.colorWriteMask = k.mask;   // D3D9's RED/GREEN/BLUE/ALPHA bits are Vulkan's R/G/B/A bits
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cb.attachmentCount = k.noColor ? 0 : 1;   // a NULL render target's pass has no colour attachment
    cb.pAttachments = &cba;

    const VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS,
                                   VK_DYNAMIC_STATE_BLEND_CONSTANTS, VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
                                   VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dy.dynamicStateCount = sizeof(dyn) / sizeof(dyn[0]);
    dy.pDynamicStates = dyn;

    VkGraphicsPipelineCreateInfo ci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    ci.stageCount = 2;
    ci.pStages = st;
    ci.pVertexInputState = &vi;
    ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vp;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    ci.pDepthStencilState = &dsi;
    ci.pColorBlendState = &cb;
    ci.pDynamicState = &dy;
    ci.layout = s_pipeLayout;
    ci.renderPass = k.rp;
    VkPipeline p = VK_NULL_HANDLE;
    if (cachedOnly)
        ci.flags |= VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT_EXT;
    VkResult r = vkCreateGraphicsPipelines(s_dev, s_pipeCache, 1, &ci, nullptr, &p);
    vkDestroyShaderModule(s_dev, mods[0], nullptr);
    vkDestroyShaderModule(s_dev, mods[1], nullptr);
    if (cachedOnly && r != VK_SUCCESS) {
        if (needCompile)
            *needCompile = true;
        return VK_NULL_HANDLE;
    }
    if (r != VK_SUCCESS) {
        static std::atomic<unsigned> s_pipeFail{0};
        if (++s_pipeFail <= 8)
            VKLOG("pipeline not made (%d): vs %016llx ps %016llx\n", (int)r, (unsigned long long)d.vsHash,
                  (unsigned long long)d.psHash);
        p = VK_NULL_HANDLE;
    }
    return p;
}

static void nxVkSavePipelineCache(void);
static std::atomic<bool> s_pipeSaving{false};

// --- Pipelines are made on worker threads (T5_VK_ASYNC=0: at the draw, as before). A draw whose pipeline is
// not ready yet is skipped, as DXVK's async option does: a few frames without an object the first time it is
// seen, instead of a 30 ms hitch for every new pipeline. The pipeline cache on disk makes them quick next time.
enum { NXVK_PIPE_PENDING = 1 };
// Never destroyed: the workers are detached and still wait on them while the process exits.
static std::mutex &s_jobMutex = *new std::mutex;
static std::condition_variable &s_jobCv = *new std::condition_variable;
static std::vector<NxVkPipeDesc *> &s_jobs = *new std::vector<NxVkPipeDesc *>;
static std::vector<std::pair<NxVkPipeKey, VkPipeline>> &s_jobDone = *new std::vector<std::pair<NxVkPipeKey, VkPipeline>>;
static std::atomic<unsigned> s_jobsInFlight{0};
// Queued descriptions by key, so a draw finding its pipeline still pending marks it wanted again (render thread).
static std::unordered_map<NxVkPipeKey, NxVkPipeDesc *, NxVkPipeHash> &s_jobByKey =
    *new std::unordered_map<NxVkPipeKey, NxVkPipeDesc *, NxVkPipeHash>;
static std::atomic<bool> s_jobsDoneHint{false};
static bool s_asyncPipes;
static bool s_pipeCacheDirty;
static bool s_cacheControl;        // VK_EXT_pipeline_creation_cache_control is on
static unsigned s_slowPipes, s_cachedPipes;

// The SPIR-V of a shader is at hand: compiled this run, or in the disk cache.
static bool nxVkSpirvKnown(uint64_t hash)
{
    {
        std::lock_guard<std::mutex> g(s_spvMutex);
        if (s_spvMemo.count(hash))
            return true;
    }
    char path[640];
    snprintf(path, sizeof(path), "%s/%016llx.spv", s_cacheDir.c_str(), (unsigned long long)hash);
    struct stat st;
    return stat(path, &st) == 0 && st.st_size > 20;
}

static void nxVkPipeWorker(void)
{
    for (;;) {
        NxVkPipeDesc *d;
        {
            std::unique_lock<std::mutex> l(s_jobMutex);
            s_jobCv.wait(l, [] { return !s_jobs.empty(); });
            // What is on screen now first: the one most recently asked for by a draw, the newest among equals. A
            // pipeline queued early (the sky at the start of a map) was buried under every newer one, and could
            // stay missing for many seconds on a slow CPU, longer than some players waited.
            size_t best = s_jobs.size() - 1;
            uint64_t bestFrame = s_jobs[best]->lastWanted.load(std::memory_order_relaxed);
            for (size_t i = s_jobs.size() - 1; i-- > 0;) {
                const uint64_t f = s_jobs[i]->lastWanted.load(std::memory_order_relaxed);
                if (f > bestFrame) {
                    bestFrame = f;
                    best = i;
                }
            }
            d = s_jobs[best];
            s_jobs.erase(s_jobs.begin() + best);
        }
        const double t0 = nxVkNowMs();
        VkPipeline p = nxVkBuildPipeline(*d);
        const double ms = nxVkNowMs() - t0;
        {
            std::lock_guard<std::mutex> l(s_jobMutex);
            s_jobDone.emplace_back(d->key, p);
            s_jobsDoneHint = true;
            if (ms > 30.0)
                ++s_slowPipes;
        }
        --s_jobsInFlight;
        delete d;
    }
}

// At exit, before glslang's tables are torn down under them: no new jobs, and the running ones finish.
static void nxVkStopWorkers(void)
{
    {
        std::lock_guard<std::mutex> l(s_jobMutex);
        s_jobsInFlight -= (unsigned)s_jobs.size();
        s_jobs.clear();
    }
    for (int i = 0; i < 400 && (s_jobsInFlight || s_pipeSaving); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (s_pipeCacheDirty)
        nxVkSavePipelineCache();
}

static void nxVkStartWorkers(void)
{
    {
        std::lock_guard<std::mutex> g(s_spvMutex);
        if (!s_glslangReady) {
            glslang::InitializeProcess();
            s_glslangReady = true;
        }
    }
    const char *e = getenv("T5_VK_ASYNC");
    s_asyncPipes = !(e && e[0] == '0');
    if (!s_asyncPipes)
        return;
    unsigned n = std::thread::hardware_concurrency();
    n = n >= 8 ? 3 : n >= 4 ? 2 : 1;
    for (unsigned i = 0; i < n; ++i)
        std::thread(nxVkPipeWorker).detach();
    atexit(nxVkStopWorkers);
    VKLOG("pipelines made on %u worker threads%s\n", n,
          s_cacheControl ? ", the ones already in the cache at once" : "");
}

// What the workers finished goes into the table (the render thread, under the device lock).
static void nxVkCollectPipelines(void)
{
    std::vector<std::pair<NxVkPipeKey, VkPipeline>> done;
    {
        std::lock_guard<std::mutex> l(s_jobMutex);
        done.swap(s_jobDone);
    }
    for (auto &d : done) {
        s_pipelines[d.first] = d.second;
        s_jobByKey.erase(d.first);
    }
    if (!done.empty())
        s_pipeCacheDirty = true;   // saved with the next statistics (nxVkSavePipelineCache)
}

static VkPipeline nxVkPipeline(const NxVkPipeKey &k)
{
    auto it = s_pipelines.find(k);
    if (it != s_pipelines.end()) {
        if (it->second == (VkPipeline)(uintptr_t)NXVK_PIPE_PENDING) {
            auto q = s_jobByKey.find(k);
            if (q != s_jobByKey.end())
                q->second->lastWanted.store(s_serial, std::memory_order_relaxed);
        }
        return it->second;
    }
    NxVkPipeDesc *d = new NxVkPipeDesc;
    d->key = k;
    d->vsGlsl = s_vs->glsl;
    d->psGlsl = s_ps->glsl;
    d->vsHash = s_vs->hash;
    d->psHash = s_ps->hash;
    d->inputMask = s_vs->info.inputMask;
    d->elCount = s_decl->count;
    memcpy(d->el, s_decl->el, sizeof(d->el));
    ++s_stat.pipelines;
    ++s_totalPipelines;
    s_pipeCacheDirty = true;
    if (!s_asyncPipes) {
        const double t0 = nxVkNowMs();
        VkPipeline p = nxVkBuildPipeline(*d);
        if (nxVkNowMs() - t0 > 30.0)
            ++s_slowPipes;
        delete d;
        s_pipelines[k] = p;
        return p;
    }
    // Already in the pipeline cache from an earlier run (and its SPIR-V on disk): made here and now, in well
    // under a millisecond, so nothing pops in on a second run.
    uint64_t linkedVs = d->vsHash;
    if (s_cacheControl)
        nxVkLinkVs(d->vsGlsl, d->psGlsl, &linkedVs);
    if (s_cacheControl && nxVkSpirvKnown(linkedVs) && nxVkSpirvKnown(d->psHash)) {
        bool needCompile = false;
        const double tSync = nxVkNowMs();
        VkPipeline p = nxVkBuildPipeline(*d, true, &needCompile);
        s_frameSyncPipeMs += nxVkNowMs() - tSync;
        ++s_frameSyncPipes;
        if (!needCompile) {
            delete d;
            s_pipelines[k] = p;
            ++s_cachedPipes;
            return p;
        }
    }
    s_pipelines[k] = (VkPipeline)(uintptr_t)NXVK_PIPE_PENDING;
    ++s_hitchQueued;
    d->lastWanted.store(s_serial, std::memory_order_relaxed);
    s_jobByKey[k] = d;
    ++s_jobsInFlight;
    {
        std::lock_guard<std::mutex> l(s_jobMutex);
        s_jobs.push_back(d);
    }
    s_jobCv.notify_one();
    return (VkPipeline)(uintptr_t)NXVK_PIPE_PENDING;
}


// The pipeline cache grows to tens of MB: written on the render thread it stalled the game for a moment every
// time new pipelines had been made (the small lags in play). It is written on a thread of its own now; the
// driver keeps the cache itself thread-safe (it is not created externally synchronized).
static void nxVkSavePipelineCacheAsync(void)
{
    bool idle = false;
    if (!s_pipeCache || s_cacheDir.empty() || !s_pipeSaving.compare_exchange_strong(idle, true))
        return;
    std::thread([] {
        nxVkSavePipelineCache();
        s_pipeSaving = false;
    }).detach();
}

static void nxVkSavePipelineCache(void)
{
    if (!s_pipeCache || s_cacheDir.empty())
        return;
    size_t n = 0;
    if (vkGetPipelineCacheData(s_dev, s_pipeCache, &n, nullptr) != VK_SUCCESS || !n)
        return;
    std::vector<char> data(n);
    if (vkGetPipelineCacheData(s_dev, s_pipeCache, &n, data.data()) != VK_SUCCESS)
        return;
    std::string path = s_cacheDir + "/pipelines.bin", tmp = path + ".tmp";
    if (FILE *f = fopen(tmp.c_str(), "wb")) {
        bool ok = fwrite(data.data(), 1, n, f) == n;
        ok = fclose(f) == 0 && ok;
        if (ok)
            rename(tmp.c_str(), path.c_str());
    }
}

// ===========================================================================
// Initialisation
// ===========================================================================
static bool nxVkLoadLoader(void)
{
    if (const char *hex = getenv("DXVK_ANDROID_GIPA")) {
        // A custom driver loaded by t5_android.cpp (libadrenotools or the driver itself)
        vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)(uintptr_t)strtoull(hex, nullptr, 16);
        if (vkGetInstanceProcAddr) {
            VKLOG("Vulkan through the custom driver's vkGetInstanceProcAddr\n");
            return true;
        }
    }
#ifdef __ANDROID__
    void *lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
#else
    void *lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!lib) lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
#endif
    if (!lib) {
        VKLOG("no Vulkan loader: %s\n", dlerror());
        return false;
    }
    vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
    return vkGetInstanceProcAddr != nullptr;
}

static void nxVkMakeDirs(const std::string &path)
{
    std::string cur;
    for (size_t i = 0; i < path.size(); ++i) {
        cur += path[i];
        if (path[i] == '/' && i)
            mkdir(cur.c_str(), 0777);
    }
    mkdir(path.c_str(), 0777);
}

static bool nxVkInitInstance(void)
{
    if (!nxVkLoadLoader())
        return false;
#define NXVK_LOAD_GLOBAL(name) name = (PFN_##name)vkGetInstanceProcAddr(nullptr, #name);
    NXVK_GLOBAL(NXVK_LOAD_GLOBAL)
#undef NXVK_LOAD_GLOBAL
    if (!vkCreateInstance)
        return false;
    uint32_t n = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> exts(n);
    vkEnumerateInstanceExtensionProperties(nullptr, &n, exts.data());
    auto has = [&](const char *name) {
        for (auto &e : exts) if (!strcmp(e.extensionName, name)) return true;
        return false;
    };
    std::vector<const char *> on;
    bool surfaceExt = has(VK_KHR_SURFACE_EXTENSION_NAME);
#ifdef __ANDROID__
    surfaceExt = surfaceExt && has(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
    if (surfaceExt) {
        on.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
        on.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
    }
#else
    surfaceExt = false;   // the desktop build is the test harness: headless
#endif
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.pApplicationName = "T5Jool";
    app.pEngineName = "T5Jool Vulkan";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ci = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    ci.pApplicationInfo = &app;
    ci.enabledExtensionCount = (uint32_t)on.size();
    ci.ppEnabledExtensionNames = on.data();
    VkResult r = vkCreateInstance(&ci, nullptr, &s_instance);
    if (r != VK_SUCCESS) {
        app.apiVersion = VK_API_VERSION_1_0;
        r = vkCreateInstance(&ci, nullptr, &s_instance);
    }
    if (r != VK_SUCCESS) {
        VKLOG("vkCreateInstance failed: %d\n", (int)r);
        return false;
    }
#define NXVK_LOAD_INSTANCE(name) name = (PFN_##name)vkGetInstanceProcAddr(s_instance, #name);
    NXVK_INSTANCE(NXVK_LOAD_INSTANCE)
#ifdef __ANDROID__
    NXVK_LOAD_INSTANCE(vkCreateAndroidSurfaceKHR)
#endif
#undef NXVK_LOAD_INSTANCE
    s_headless = !surfaceExt;
    return true;
}

static bool nxVkInitDevice(void)
{
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(s_instance, &n, nullptr);
    if (!n) {
        VKLOG("no Vulkan device\n");
        return false;
    }
    std::vector<VkPhysicalDevice> devs(n);
    vkEnumeratePhysicalDevices(s_instance, &n, devs.data());
    s_phys = devs[0];
    vkGetPhysicalDeviceProperties(s_phys, &s_props);
    vkGetPhysicalDeviceMemoryProperties(s_phys, &s_memProps);
    VkPhysicalDeviceFeatures have;
    vkGetPhysicalDeviceFeatures(s_phys, &have);
    VKLOG("device %s, Vulkan %u.%u.%u, driver 0x%x, vendor 0x%04x\n", s_props.deviceName,
          VK_VERSION_MAJOR(s_props.apiVersion), VK_VERSION_MINOR(s_props.apiVersion),
          VK_VERSION_PATCH(s_props.apiVersion), s_props.driverVersion, s_props.vendorID);

#ifdef __ANDROID__
    if (!s_headless) {
        ANativeWindow *win = t5gl_NativeWindow();
        if (win && vkCreateAndroidSurfaceKHR) {
            VkAndroidSurfaceCreateInfoKHR si = { VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR };
            si.window = win;
            if (vkCreateAndroidSurfaceKHR(s_instance, &si, nullptr, &s_surface) != VK_SUCCESS)
                s_surface = VK_NULL_HANDLE;
            s_surfaceWindow = win;
            s_surfaceGeneration = g_t5WindowGeneration.load();
        }
        if (!s_surface) {
            VKLOG("no window surface\n");
            return false;
        }
    }
#endif
    uint32_t qn = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(s_phys, &qn, nullptr);
    std::vector<VkQueueFamilyProperties> qf(qn);
    vkGetPhysicalDeviceQueueFamilyProperties(s_phys, &qn, qf.data());
    s_queueFamily = ~0u;
    for (uint32_t i = 0; i < qn; ++i) {
        if (!(qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
            continue;
        VkBool32 present = VK_TRUE;
        if (s_surface)
            vkGetPhysicalDeviceSurfaceSupportKHR(s_phys, i, s_surface, &present);
        if (present) {
            s_queueFamily = i;
            break;
        }
    }
    if (s_queueFamily == ~0u) {
        VKLOG("no graphics queue that presents\n");
        return false;
    }
    uint32_t en = 0;
    vkEnumerateDeviceExtensionProperties(s_phys, nullptr, &en, nullptr);
    std::vector<VkExtensionProperties> exts(en);
    vkEnumerateDeviceExtensionProperties(s_phys, nullptr, &en, exts.data());
    std::vector<const char *> on;
    for (auto &e : exts)
        if (!strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
            s_hasSwapchainExt = true;
    if (s_surface) {
        if (!s_hasSwapchainExt) {
            VKLOG("no VK_KHR_swapchain\n");
            return false;
        }
        on.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }
    bool hasCacheControl = false;
    for (auto &e : exts)
        if (!strcmp(e.extensionName, VK_EXT_PIPELINE_CREATION_CACHE_CONTROL_EXTENSION_NAME))
            hasCacheControl = true;
    VkPhysicalDevicePipelineCreationCacheControlFeaturesEXT cc = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES_EXT };
    if (hasCacheControl && vkGetPhysicalDeviceFeatures2) {
        VkPhysicalDeviceFeatures2 f2 = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
        f2.pNext = &cc;
        vkGetPhysicalDeviceFeatures2(s_phys, &f2);
        if (cc.pipelineCreationCacheControl) {
            on.push_back(VK_EXT_PIPELINE_CREATION_CACHE_CONTROL_EXTENSION_NAME);
            s_cacheControl = true;
        }
    }
    memset(&s_featuresOn, 0, sizeof(s_featuresOn));
    s_featuresOn.samplerAnisotropy = have.samplerAnisotropy;
    s_featuresOn.textureCompressionBC = have.textureCompressionBC;
    s_featuresOn.fillModeNonSolid = have.fillModeNonSolid;
    s_featuresOn.occlusionQueryPrecise = have.occlusionQueryPrecise;   // sample counts, not just visible or not
    s_featuresOn.independentBlend = VK_FALSE;
    if (getenv("T5_VK_NO_BC"))
        s_featuresOn.textureCompressionBC = VK_FALSE;
    const float prio = 1.0f;
    VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    qi.queueFamilyIndex = s_queueFamily;
    qi.queueCount = 1;
    qi.pQueuePriorities = &prio;
    VkDeviceCreateInfo ci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    ci.queueCreateInfoCount = 1;
    ci.pQueueCreateInfos = &qi;
    ci.enabledExtensionCount = (uint32_t)on.size();
    ci.ppEnabledExtensionNames = on.data();
    ci.pEnabledFeatures = &s_featuresOn;
    if (s_cacheControl) {
        cc.pNext = nullptr;
        cc.pipelineCreationCacheControl = VK_TRUE;
        ci.pNext = &cc;
    }
    VkResult r = vkCreateDevice(s_phys, &ci, nullptr, &s_dev);
    if (r != VK_SUCCESS) {
        VKLOG("vkCreateDevice failed: %d\n", (int)r);
        return false;
    }
#define NXVK_LOAD_DEVICE(name) name = (PFN_##name)vkGetDeviceProcAddr(s_dev, #name);
    NXVK_DEVICE(NXVK_LOAD_DEVICE)
    if (s_surface) {
        NXVK_SWAPCHAIN(NXVK_LOAD_DEVICE)
    }
#undef NXVK_LOAD_DEVICE
    vkGetDeviceQueue(s_dev, s_queueFamily, 0, &s_queue);
    nxVkCsStart();
    if (s_csOn)
        atexit(nxVkCsStop);

    s_hasBC = s_featuresOn.textureCompressionBC;
    if (!nxVkFormatFeature(VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT))
        s_fmtD24S8 = VK_FORMAT_D32_SFLOAT_S8_UINT;
    if (!nxVkFormatFeature(VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT))
        s_fmtD24X8 = s_fmtD24S8 == VK_FORMAT_D24_UNORM_S8_UINT ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_D32_SFLOAT;
    s_unorm16Target = nxVkFormatFeature(VK_FORMAT_R16G16B16A16_UNORM,
                                        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);
    VKLOG("BC textures %s, depth+stencil %s, 16-bit unorm targets %s, anisotropy %s\n",
          s_hasBC ? "yes" : "no (decoded to RGBA8)",
          s_fmtD24S8 == VK_FORMAT_D24_UNORM_S8_UINT ? "D24S8" : "D32S8", s_unorm16Target ? "yes" : "no (half floats)",
          s_featuresOn.samplerAnisotropy ? "yes" : "no");
    return true;
}

static bool nxVkInitLayouts(void)
{
    VkDescriptorSetLayoutBinding cb[2] = {};
    for (int i = 0; i < 2; ++i) {
        cb[i].binding = (uint32_t)i;
        cb[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        cb[i].descriptorCount = 1;
        cb[i].stageFlags = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
    }
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = 2;
    li.pBindings = cb;
    if (vkCreateDescriptorSetLayout(s_dev, &li, nullptr, &s_setLayoutConst) != VK_SUCCESS)
        return false;
    // Set 1: the image of slot N at binding N, its sampler at 32 + N (pixel slots 0-15, vertex slots 16-19),
    // and at 64 the comparison sampler shadow maps are read through (see the shader's nxShadow).
    {
        const bool lin = nxVkFormatFeature(s_fmtD24S8, VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT);
        VkSamplerCreateInfo ci = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        ci.magFilter = ci.minFilter = lin ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        ci.addressModeU = ci.addressModeV = ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        ci.compareEnable = VK_TRUE;
        ci.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;   // lit where the reference is not past the stored depth
        ci.maxLod = 0.0f;
        if (vkCreateSampler(s_dev, &ci, nullptr, &s_cmpSampler) != VK_SUCCESS)
            return false;
        VKLOG("shadow maps through a %s comparison sampler\n", lin ? "filtered" : "point");
    }
    VkDescriptorSetLayoutBinding tb[2 * (NXVK_SAMPLERS + NXVK_VS_SAMPLERS) + 1] = {};
    uint32_t nb = 0;
    for (unsigned i = 0; i < NXVK_SAMPLERS + NXVK_VS_SAMPLERS; ++i) {
        const VkShaderStageFlags st = i < NXVK_SAMPLERS ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        tb[nb++] = { i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, st, nullptr };
        tb[nb++] = { 32 + i, VK_DESCRIPTOR_TYPE_SAMPLER, 1, st, nullptr };
    }
    tb[nb++] = { 64, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, &s_cmpSampler };
    li.bindingCount = nb;
    li.pBindings = tb;
    if (vkCreateDescriptorSetLayout(s_dev, &li, nullptr, &s_setLayoutTex) != VK_SUCCESS)
        return false;
    VkDescriptorSetLayout sets[2] = { s_setLayoutConst, s_setLayoutTex };
    VkPushConstantRange pr = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, NXVK_PUSH_BYTES };
    VkPipelineLayoutCreateInfo pi = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pi.setLayoutCount = 2;
    pi.pSetLayouts = sets;
    pi.pushConstantRangeCount = 1;
    pi.pPushConstantRanges = &pr;
    if (vkCreatePipelineLayout(s_dev, &pi, nullptr, &s_pipeLayout) != VK_SUCCESS)
        return false;
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 2 * 1024 };
    VkDescriptorPoolCreateInfo dp = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    dp.maxSets = 1024;
    dp.poolSizeCount = 1;
    dp.pPoolSizes = &ps;
    if (vkCreateDescriptorPool(s_dev, &dp, nullptr, &s_constPool) != VK_SUCCESS)
        return false;

    // The pipeline cache, saved between runs
    VkPipelineCacheCreateInfo pc = { VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
    std::vector<char> data;
    if (FILE *f = fopen((s_cacheDir + "/pipelines.bin").c_str(), "rb")) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0) {
            data.resize((size_t)sz);
            if (fread(data.data(), 1, (size_t)sz, f) != (size_t)sz)
                data.clear();
        }
        fclose(f);
    }
    pc.initialDataSize = data.size();
    pc.pInitialData = data.empty() ? nullptr : data.data();
    if (vkCreatePipelineCache(s_dev, &pc, nullptr, &s_pipeCache) != VK_SUCCESS) {
        pc.initialDataSize = 0;
        pc.pInitialData = nullptr;
        vkCreatePipelineCache(s_dev, &pc, nullptr, &s_pipeCache);
    }
    VKLOG("pipeline cache: %zu bytes from %s\n", data.size(), s_cacheDir.c_str());
    return true;
}

static void nxVkBeginFrame(void);

static bool nxVkInitFrames(void)
{
    {
        uint32_t qn = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(s_phys, &qn, nullptr);
        std::vector<VkQueueFamilyProperties> qf(qn);
        vkGetPhysicalDeviceQueueFamilyProperties(s_phys, &qn, qf.data());
        if (s_queueFamily < qn && qf[s_queueFamily].timestampValidBits && s_props.limits.timestampPeriod > 0.0f) {
            VkQueryPoolCreateInfo qi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
            qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qi.queryCount = NXVK_FRAMES * 2;
            if (vkCreateQueryPool(s_dev, &qi, nullptr, &s_timePool) != VK_SUCCESS)
                s_timePool = VK_NULL_HANDLE;
        }
        if (!getenv("T5_VK_NOOCCLUSION")) {
            VkQueryPoolCreateInfo oi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
            oi.queryType = VK_QUERY_TYPE_OCCLUSION;
            oi.queryCount = NXVK_FRAMES * NXVK_OCC_SLOTS;
            if (vkCreateQueryPool(s_dev, &oi, nullptr, &s_occPool) != VK_SUCCESS)
                s_occPool = VK_NULL_HANDLE;
            s_occPrecise = s_featuresOn.occlusionQueryPrecise;
        }
    }
    s_bufArena.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT
                     | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    s_bufArena.blockSize = 32u << 20;
    s_ringArena.usage = s_bufArena.usage | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    s_ringArena.blockSize = kRingChunk;
    for (NxVkFrame &f : s_frames) {
        VkCommandPoolCreateInfo pi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pi.queueFamilyIndex = s_queueFamily;
        if (vkCreateCommandPool(s_dev, &pi, nullptr, &f.pool) != VK_SUCCESS)
            return false;
        VkCommandBufferAllocateInfo ai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        ai.commandPool = f.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 2;
        VkCommandBuffer cbs[2];
        if (vkAllocateCommandBuffers(s_dev, &ai, cbs) != VK_SUCCESS)
            return false;
        f.cmd = cbs[0];
        f.upload = cbs[1];
        VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        vkCreateFence(s_dev, &fi, nullptr, &f.fence);
        VkSemaphoreCreateInfo si = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        vkCreateSemaphore(s_dev, &si, nullptr, &f.acquired);
        vkCreateSemaphore(s_dev, &si, nullptr, &f.rendered);
    }
    return true;
}

// ===========================================================================
// Swap chain
// ===========================================================================
static VkSwapchainKHR s_swapchain;
static std::vector<VkImage> s_swapImages;
static std::vector<VkImageView> s_swapViews;   // for the overlay, drawn into the swap chain image
static VkFormat s_swapFormat;
static VkExtent2D s_swapExtent;
static bool s_swapImmediate;       // D3DPRESENT_FORCEIMMEDIATE asked for: no vsync
static bool s_swapBlitOk = true;

static bool nxVkCreateSwapchain(void)
{
    if (!s_surface)
        return false;
    VkSurfaceCapabilitiesKHR caps;
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(s_phys, s_surface, &caps) != VK_SUCCESS)
        return false;
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(s_phys, s_surface, &n, nullptr);
    std::vector<VkSurfaceFormatKHR> fmts(n);
    vkGetPhysicalDeviceSurfaceFormatsKHR(s_phys, s_surface, &n, fmts.data());
    VkSurfaceFormatKHR fmt = n ? fmts[0] : VkSurfaceFormatKHR{ VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
    for (auto &f : fmts)
        if ((f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM)
            && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            fmt = f;
            break;
        }
    uint32_t pm = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(s_phys, s_surface, &pm, nullptr);
    std::vector<VkPresentModeKHR> modes(pm);
    vkGetPhysicalDeviceSurfacePresentModesKHR(s_phys, s_surface, &pm, modes.data());
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    if (s_swapImmediate)
        for (VkPresentModeKHR m : { VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR })
            if (std::find(modes.begin(), modes.end(), m) != modes.end()) {
                mode = m;
                break;
            }
    VkExtent2D ext = caps.currentExtent;
#ifdef __ANDROID__
    if (ANativeWindow *win = t5gl_NativeWindow()) {
        ext.width = (uint32_t)ANativeWindow_getWidth(win);
        ext.height = (uint32_t)ANativeWindow_getHeight(win);
    }
#endif
    if (ext.width == 0xFFFFFFFFu || !ext.width) {
        ext.width = s_device.backBuffer ? s_device.backBuffer->width : 1280;
        ext.height = s_device.backBuffer ? s_device.backBuffer->height : 720;
    }
    ext.width = std::max(caps.minImageExtent.width, std::min(caps.maxImageExtent.width, ext.width));
    ext.height = std::max(caps.minImageExtent.height, std::min(caps.maxImageExtent.height, ext.height));
    uint32_t count = std::max(caps.minImageCount + 1, 3u);
    if (caps.maxImageCount && count > caps.maxImageCount)
        count = caps.maxImageCount;
    VkSwapchainCreateInfoKHR ci = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    ci.surface = s_surface;
    ci.minImageCount = count;
    ci.imageFormat = fmt.format;
    ci.imageColorSpace = fmt.colorSpace;
    ci.imageExtent = ext;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    s_swapBlitOk = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) != 0;
    if (!s_swapBlitOk)
        ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    // The compositor turns the picture for a rotated display (as with DXVK).
    ci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                    ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
    VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    for (VkCompositeAlphaFlagBitsKHR a : { VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
                                           VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR })
        if (caps.supportedCompositeAlpha & a) {
            alpha = a;
            break;
        }
    ci.compositeAlpha = alpha;
    ci.presentMode = mode;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = s_swapchain;
    VkSwapchainKHR sc = VK_NULL_HANDLE;
    VkResult r = vkCreateSwapchainKHR(s_dev, &ci, nullptr, &sc);
    if (s_swapchain)
        vkDestroySwapchainKHR(s_dev, s_swapchain, nullptr);
    s_swapchain = VK_NULL_HANDLE;
    if (r != VK_SUCCESS) {
        VKLOG("vkCreateSwapchainKHR failed: %d\n", (int)r);
        return false;
    }
    s_swapchain = sc;
    uint32_t in = 0;
    vkGetSwapchainImagesKHR(s_dev, sc, &in, nullptr);
    s_swapImages.resize(in);
    vkGetSwapchainImagesKHR(s_dev, sc, &in, s_swapImages.data());
    for (VkImageView v : s_swapViews) {
        nxVkForgetView(v, 0);
        vkDestroyImageView(s_dev, v, nullptr);
    }
    s_swapViews.assign(in, VK_NULL_HANDLE);
    for (uint32_t i = 0; i < in; ++i) {
        VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        vi.image = s_swapImages[i];
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = fmt.format;
        vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCreateImageView(s_dev, &vi, nullptr, &s_swapViews[i]);
    }
    s_swapFormat = fmt.format;
    s_swapExtent = ext;
    VKLOG("swap chain %ux%u, %u images, format %d, %s, transform %s%s\n", ext.width, ext.height, in, (int)fmt.format,
          mode == VK_PRESENT_MODE_FIFO_KHR ? "vsync" : mode == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : "immediate",
          ci.preTransform == VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR ? "identity" : "current",
          s_swapBlitOk ? "" : ", NO TRANSFER_DST: nothing will be shown");
    return true;
}

// ===========================================================================
// Frame begin / end
// ===========================================================================
static VkBuffer s_nullVb;          // (0,0,0,1) for the inputs a declaration does not feed
static NxVkAlloc s_nullVbMem;
static VkDescriptorSet s_texSet;   // the last texture set bound, and what it held
static VkDescriptorImageInfo s_texSetInfo[NXVK_SAMPLERS + NXVK_VS_SAMPLERS];
static unsigned s_texSetMask;
static VkPipeline s_boundPipe;
static NxVkRingChunk *s_constChunk;
static VkDeviceSize s_vsConstOff, s_psConstOff;
static uint64_t s_vsConstUp, s_psConstUp;   // the version each offset holds
static unsigned s_vsRowsUp, s_psRowsUp;
static bool s_constBound;
static uint32_t s_boundConstOff[2];
static NxVkRingChunk *s_boundConstChunk;
static unsigned char s_push[NXVK_PUSH_BYTES];
static bool s_pushValid;
static VkBuffer s_boundVb[NXVK_STREAMS + 1];
static VkDeviceSize s_boundVbOff[NXVK_STREAMS + 1];
static VkBuffer s_boundIb;
static VkDeviceSize s_boundIbOff;
static VkIndexType s_boundIbType;

static void nxVkForgetBindings(void)
{
    s_texSet = VK_NULL_HANDLE;
    s_texSetMask = 0;
    s_boundPipe = VK_NULL_HANDLE;
    s_constChunk = nullptr;
    s_boundConstChunk = nullptr;
    s_constBound = false;
    s_pushValid = false;
    memset(s_boundVb, 0, sizeof(s_boundVb));
    s_boundIb = VK_NULL_HANDLE;
    s_dynDirty = true;
}

static void nxVkBeginFrame(void)
{
    NxVkFrame &f = nxVkCur();
    const double t0 = nxVkNowMs();
    vkWaitForFences(s_dev, 1, &f.fence, VK_TRUE, UINT64_MAX);
    s_stat.waitMs += nxVkNowMs() - t0;
    s_hitchWaitMs += nxVkNowMs() - t0;
    if (f.serial > s_completed)
        s_completed = f.serial;
    if (f.timed && s_timePool) {
        uint64_t ts[2];
        if (vkGetQueryPoolResults(s_dev, s_timePool, s_frameIdx * 2, 2, sizeof(ts), ts, sizeof(uint64_t),
                                  VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && ts[1] > ts[0])
            s_gpuLastMs = (double)(ts[1] - ts[0]) * s_props.limits.timestampPeriod / 1e6;
        f.timed = false;
    }
    nxVkCollect();
    vkResetCommandPool(s_dev, f.pool, 0);
    for (NxVkRingChunk *c : f.chunks)
        c->used = 0;
    f.chunkCur = 0;
    for (VkDescriptorPool p : f.texPools)
        vkResetDescriptorPool(s_dev, p, 0);
    f.texPoolCur = 0;
    f.texSetCache.clear();
    f.uploadBegun = false;
    f.serial = s_serial;
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(f.cmd, &bi);
    nxVkOccFrameBegin(f);
    if (s_timePool) {
        vkCmdResetQueryPool(f.cmd, s_timePool, s_frameIdx * 2, 2);
        vkCmdWriteTimestamp(f.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s_timePool, s_frameIdx * 2);
    }
    nxVkForgetBindings();
}

// Ends the frame's command buffers and submits them. With `present`, the swap chain image acquired for it is
// waited for and signalled; without, the frame just runs (a readback, the headless harness).
static void nxVkSubmit(VkSemaphore wait, VkSemaphore signal)
{
    NxVkFrame &f = nxVkCur();
    nxVkEndPass();
    if (s_timePool) {
        vkCmdWriteTimestamp(f.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s_timePool, s_frameIdx * 2 + 1);
        f.timed = true;
    }
    vkEndCommandBuffer(f.cmd);
    VkCommandBuffer cbs[2];
    uint32_t n = 0;
    if (f.uploadBegun) {
        vkEndCommandBuffer(f.upload);
        cbs[n++] = f.upload;
    }
    cbs[n++] = f.cmd;
    VkPipelineStageFlags ws = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    si.waitSemaphoreCount = wait ? 1 : 0;
    si.pWaitSemaphores = &wait;
    si.pWaitDstStageMask = &ws;
    si.commandBufferCount = n;
    si.pCommandBuffers = cbs;
    si.signalSemaphoreCount = signal ? 1 : 0;
    si.pSignalSemaphores = &signal;
    vkResetFences(s_dev, 1, &f.fence);
    VkResult r = vkQueueSubmit(s_queue, 1, &si, f.fence);
    if (r != VK_SUCCESS) {
        static unsigned s_submitFail;
        if (++s_submitFail <= 8)
            VKLOG("vkQueueSubmit failed: %d\n", (int)r);
        if (r == VK_ERROR_DEVICE_LOST)
            s_vkFailed = true;
    }
    ++s_serial;
    s_frameIdx = (s_frameIdx + 1) % NXVK_FRAMES;
    nxVkBeginFrame();
}

// Submits what is recorded and waits for all of it: for a readback of a target.
static void nxVkFlushAndWait(void)
{
    nxVkSubmit(VK_NULL_HANDLE, VK_NULL_HANDLE);
    vkQueueWaitIdle(s_queue);
    s_completed = s_serial - 1;
    nxVkCollect();
}

// ===========================================================================
// Draw path
// ===========================================================================
static void *nxVkLevelBits(NxVkTexture *t, UINT face, UINT level);
static void nxVkMarkDirty(NxVkTexture *t, UINT face, UINT level);

// A volume texture bound to a sampler the shader declares 2D. D3D9 samples the volume anyway, at the
// coordinate's z, which these shaders leave at 0: the first slice. The model lighting is such a volume
// (256 x n x 4, refreshed every frame), read through a 2D sampler by the model shaders; as a dummy texture the
// arms and weapon in first person got a flat light, sunlit even in the shade. Vulkan can't sample a 3D image
// through a 2D view, so the first slice is kept as a 2D texture of its own, copied from the CPU copy.
static NxVkTexture *nxVkVolumeSlice(NxVkTexture *t, NxVkTexture *dummy)
{
    if (t->usage || !t->bits || !t->bits[0])
        return dummy;
    if (!t->slice0) {
        t->slice0 = nxVkTextureCreate(D3DRTYPE_TEXTURE, t->format, t->width, t->height, 1, 1, 1, 0, true);
        if (!t->slice0)
            return dummy;
        t->sliceGen = t->gen - 1;
        VKLOG("a %ux%ux%u volume read through a 2D sampler: its first slice kept as a 2D texture\n",
              t->width, t->height, t->depth);
    }
    NxVkTexture *s = t->slice0;
    if (!s->image || !s->view)
        return dummy;
    if (t->sliceGen != t->gen) {
        UINT pitch, size;
        nxVkLevelLayout(t->format, t->width, t->height, &pitch, &size);
        if (void *dst = nxVkLevelBits(s, 0, 0)) {
            memcpy(dst, t->bits[0], size);
            nxVkMarkDirty(s, 0, 0);
        }
        t->sliceGen = t->gen;
    }
    return s;
}

static NxVkTexture *nxVkSlotTexture(unsigned slot, int dim)
{
    NxVkTexture *t = s_tex[slot];
    NxVkTexture *dummy = dim == 3 ? s_dummyCube : dim == 4 ? s_dummy3d : s_dummy2d;
    if (!t || t->magic != NXVK_TEX_MAGIC || !t->image || !t->view)
        return dummy;
    const bool cube = t->faces == 6, vol = t->rtype == D3DRTYPE_VOLUMETEXTURE;
    if (vol && dim == 2)
        return nxVkVolumeSlice(t, dummy);
    if ((dim == 3) != cube || (dim == 4) != vol)
        return dummy;
    // Sampling what is being drawn into: D3D9 leaves it undefined, Vulkan forbids it.
    if (s_rt && s_rt->owner == t)
        return dummy;
    if (s_ds && s_ds->owner == t && s_pass.ds)
        return dummy;
    return t;
}

// Before the pass: every texture the draw samples up to date and readable. A target read as a texture needs a
// layout change, which ends the pass.
static void nxVkPrepareTextures(NxVkTexture **use, unsigned *mask)
{
    *mask = 0;
    for (int stage = 0; stage < 2; ++stage) {
        const NxVkShader *sh = stage ? s_vs : s_ps;
        unsigned sm = sh->info.samplerMask;
        for (unsigned i = 0; sm && i < 16; ++i, sm >>= 1) {
            if (!(sm & 1))
                continue;
            const unsigned slot = stage ? NXVK_SAMPLERS + i : i;
            if (stage && i >= NXVK_VS_SAMPLERS)
                continue;
            NxVkTexture *t = nxVkSlotTexture(slot, sh->info.samplerDim[i]);
            if (t->anyDirty)
                nxVkUploadTexture(t);
            if (t->layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
                if (s_pass.active)
                    nxVkEndPass();
                nxVkTransition(t, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
            t->lastUse = s_serial;
            use[slot] = t;
            *mask |= 1u << slot;
        }
    }
}

// A pool for a frame's texture sets (and the overlay's): every set takes a descriptor for each binding of its
// layout, written or not.
static VkDescriptorPool nxVkNewTexPool(void)
{
    const uint32_t sets = 2048, slots = NXVK_SAMPLERS + NXVK_VS_SAMPLERS;
    VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, sets * slots },
                                   { VK_DESCRIPTOR_TYPE_SAMPLER, sets * (slots + 1) },
                                   { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64 } };
    VkDescriptorPoolCreateInfo ci = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    ci.maxSets = sets;
    ci.poolSizeCount = 3;
    ci.pPoolSizes = ps;
    VkDescriptorPool p = VK_NULL_HANDLE;
    if (vkCreateDescriptorPool(s_dev, &ci, nullptr, &p) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    return p;
}

static void nxVkBindTextures(NxVkTexture **use, unsigned mask)
{
    VkDescriptorImageInfo info[NXVK_SAMPLERS + NXVK_VS_SAMPLERS];
    for (unsigned slot = 0; slot < NXVK_SAMPLERS + NXVK_VS_SAMPLERS; ++slot) {
        if (!(mask & (1u << slot)))
            continue;
        NxVkTexture *t = use[slot];
        info[slot].imageView = t->view;
        info[slot].sampler = nxVkSampler(slot, t->vf.depth);
        info[slot].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    if (s_texSet && (mask & ~s_texSetMask) == 0) {
        bool same = true;
        for (unsigned slot = 0; same && slot < NXVK_SAMPLERS + NXVK_VS_SAMPLERS; ++slot)
            if ((mask & (1u << slot))
                && (info[slot].imageView != s_texSetInfo[slot].imageView
                    || info[slot].sampler != s_texSetInfo[slot].sampler))
                same = false;
        if (same)
            return;
    }
    if (!mask)
        return;
    NxVkFrame &f = nxVkCur();
    // FNV-1a over the mask and each used slot's view and sampler; a hit is compared in full
    uint64_t key = 1469598103934665603ull ^ mask;
    for (unsigned slot = 0; slot < NXVK_SAMPLERS + NXVK_VS_SAMPLERS; ++slot) {
        if (!(mask & (1u << slot)))
            continue;
        key = (key ^ (uint64_t)(uintptr_t)info[slot].imageView) * 1099511628211ull;
        key = (key ^ (uint64_t)(uintptr_t)info[slot].sampler) * 1099511628211ull;
    }
    {
        auto it = f.texSetCache.find(key);
        bool hit = it != f.texSetCache.end() && it->second.mask == mask;
        if (hit) {
            size_t k = 0;
            for (unsigned slot = 0; hit && slot < NXVK_SAMPLERS + NXVK_VS_SAMPLERS; ++slot)
                if (mask & (1u << slot)) {
                    const auto &e = it->second.slots[k++];
                    hit = e.first == info[slot].imageView && e.second == info[slot].sampler;
                }
        }
        if (hit) {
            for (unsigned slot = 0; slot < NXVK_SAMPLERS + NXVK_VS_SAMPLERS; ++slot)
                if (mask & (1u << slot))
                    s_texSetInfo[slot] = info[slot];
            vkCmdBindDescriptorSets(nxVkCmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, s_pipeLayout, 1, 1, &it->second.set,
                                    0, nullptr);
            s_texSet = it->second.set;
            s_texSetMask = mask;
            ++s_stat.setReuses;
            return;
        }
    }
    VkDescriptorSet set = VK_NULL_HANDLE;
    for (;;) {
        if (f.texPoolCur == f.texPools.size()) {
            VkDescriptorPool p = nxVkNewTexPool();
            if (!p)
                return;
            f.texPools.push_back(p);
        }
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = f.texPools[f.texPoolCur];
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &s_setLayoutTex;
        if (vkAllocateDescriptorSets(s_dev, &ai, &set) == VK_SUCCESS)
            break;
        ++f.texPoolCur;
    }
    VkWriteDescriptorSet w[2 * (NXVK_SAMPLERS + NXVK_VS_SAMPLERS)];
    uint32_t n = 0;
    for (unsigned slot = 0; slot < NXVK_SAMPLERS + NXVK_VS_SAMPLERS; ++slot) {
        if (!(mask & (1u << slot)))
            continue;
        for (int part = 0; part < 2; ++part) {   // the image, then its sampler (32 bindings on)
            VkWriteDescriptorSet &x = w[n++];
            memset(&x, 0, sizeof(x));
            x.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            x.dstSet = set;
            x.dstBinding = part ? 32 + slot : slot;
            x.descriptorCount = 1;
            x.descriptorType = part ? VK_DESCRIPTOR_TYPE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            x.pImageInfo = &info[slot];   // each type reads only its own field
        }
        s_texSetInfo[slot] = info[slot];
    }
    vkUpdateDescriptorSets(s_dev, n, w, 0, nullptr);
    vkCmdBindDescriptorSets(nxVkCmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, s_pipeLayout, 1, 1, &set, 0, nullptr);
    s_texSet = set;
    s_texSetMask = mask;
    {
        NxVkFrame::TexSetEntry e;
        e.set = set;
        e.mask = mask;
        for (unsigned slot = 0; slot < NXVK_SAMPLERS + NXVK_VS_SAMPLERS; ++slot)
            if (mask & (1u << slot))
                e.slots.emplace_back(info[slot].imageView, info[slot].sampler);
        f.texSetCache[key] = std::move(e);   // a colliding key keeps the newer set
    }
    ++s_stat.setAllocs;
}

static bool nxVkBindConstants(void)
{
    const unsigned vr = std::max(1u, s_vs->rows), pr = std::max(1u, s_ps->rows);
    const VkDeviceSize align = std::max<VkDeviceSize>(16, s_props.limits.minUniformBufferOffsetAlignment);
    bool vsNew = !s_constChunk || s_vsConstUp != s_vsConstVer || vr > s_vsRowsUp;
    bool psNew = !s_constChunk || s_psConstUp != s_psConstVer || pr > s_psRowsUp;
    // Both files sit in one ring chunk, the one set 0 points at: moving to a new chunk moves both.
    for (int guard = 0; (vsNew || psNew) && guard < 4; ++guard) {
        NxVkRingSlice sl;
        if (vsNew) {
            if (!nxVkRingAlloc(vr * 16, align, NXVK_CONST_RANGE, &sl))
                return false;
            if (sl.chunk != s_constChunk) {
                s_constChunk = sl.chunk;
                psNew = true;
            }
            memcpy(sl.ptr, s_vsConst, vr * 16);
            s_vsConstOff = sl.off - sl.chunk->mem.off;
            s_vsConstUp = s_vsConstVer;
            s_vsRowsUp = vr;
            vsNew = false;
        }
        if (psNew) {
            if (!nxVkRingAlloc(pr * 16, align, NXVK_CONST_RANGE, &sl))
                return false;
            if (sl.chunk != s_constChunk) {
                s_constChunk = sl.chunk;
                vsNew = true;
            }
            memcpy(sl.ptr, s_psConst, pr * 16);
            s_psConstOff = sl.off - sl.chunk->mem.off;
            s_psConstUp = s_psConstVer;
            s_psRowsUp = pr;
            psNew = false;
        }
    }
    if (vsNew || psNew)
        return false;
    const uint32_t offs[2] = { (uint32_t)s_vsConstOff, (uint32_t)s_psConstOff };
    if (!s_constBound || s_boundConstChunk != s_constChunk || memcmp(offs, s_boundConstOff, sizeof(offs))) {
        vkCmdBindDescriptorSets(nxVkCmd(), VK_PIPELINE_BIND_POINT_GRAPHICS, s_pipeLayout, 0, 1,
                                &s_constChunk->constSet, 2, offs);
        memcpy(s_boundConstOff, offs, sizeof(offs));
        s_boundConstChunk = s_constChunk;
        s_constBound = true;
    }
    return true;
}

static void nxVkSetDynamic(void)
{
    VkCommandBuffer cb = nxVkCmd();
    static D3DVIEWPORT9 s_lastVp;
    static VkRect2D s_lastSc;
    static float s_lastBias[2];
    static DWORD s_lastStencil[3], s_lastFactor;
    const uint32_t W = s_pass.w, H = s_pass.h;
    D3DVIEWPORT9 vp = s_vp;
    if (vp.X >= W || vp.Y >= H || !vp.Width || !vp.Height) {
        vp.X = vp.Y = 0;
        vp.Width = W;
        vp.Height = H;
    }
    if ((void *)s_pass.rt == (void *)s_device.backBuffer)
        nxVkBbDiagViewport((int)vp.X, (int)vp.Y, (int)vp.Width, (int)vp.Height);
    if (s_dynDirty || memcmp(&vp, &s_lastVp, sizeof(vp))) {
        VkViewport v = { (float)vp.X, (float)vp.Y, (float)vp.Width, (float)vp.Height, vp.MinZ, vp.MaxZ };
        vkCmdSetViewport(cb, 0, 1, &v);
        s_lastVp = vp;
    }
    LONG x0 = 0, y0 = 0, x1 = (LONG)W, y1 = (LONG)H;
    if (s_rs[D3DRS_SCISSORTESTENABLE]) {
        x0 = std::max(x0, s_scissor.left);
        y0 = std::max(y0, s_scissor.top);
        x1 = std::min(x1, s_scissor.right);
        y1 = std::min(y1, s_scissor.bottom);
    }
    if (x1 < x0) x1 = x0;
    if (y1 < y0) y1 = y0;
    VkRect2D sc = { { (int32_t)x0, (int32_t)y0 }, { (uint32_t)(x1 - x0), (uint32_t)(y1 - y0) } };
    if (s_dynDirty || memcmp(&sc, &s_lastSc, sizeof(sc))) {
        vkCmdSetScissor(cb, 0, 1, &sc);
        s_lastSc = sc;
    }
    const float bias = nxVkRsFloat(s_rs[D3DRS_DEPTHBIAS]), slope = nxVkRsFloat(s_rs[D3DRS_SLOPESCALEDEPTHBIAS]);
    if (s_dynDirty || bias != s_lastBias[0] || slope != s_lastBias[1]) {
        // D3D9's constant bias is in depth units of [0,1]; Vulkan's in steps of the format's precision.
        const NxVkTexture *dt = s_pass.ds ? s_pass.ds->owner : nullptr;
        const float steps = dt && dt->vf.fmt == VK_FORMAT_D16_UNORM ? 65535.0f
                          : dt && (dt->vf.fmt == VK_FORMAT_D32_SFLOAT || dt->vf.fmt == VK_FORMAT_D32_SFLOAT_S8_UINT)
                          ? 8388608.0f : 16777215.0f;
        vkCmdSetDepthBias(cb, bias * steps, 0.0f, slope);
        s_lastBias[0] = bias;
        s_lastBias[1] = slope;
    }
    const DWORD st[3] = { s_rs[D3DRS_STENCILMASK] & 0xFF, s_rs[D3DRS_STENCILWRITEMASK] & 0xFF,
                          s_rs[D3DRS_STENCILREF] & 0xFF };
    if (s_dynDirty || memcmp(st, s_lastStencil, sizeof(st))) {
        vkCmdSetStencilCompareMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, st[0]);
        vkCmdSetStencilWriteMask(cb, VK_STENCIL_FACE_FRONT_AND_BACK, st[1]);
        vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_AND_BACK, st[2]);
        memcpy(s_lastStencil, st, sizeof(st));
    }
    const DWORD bf = s_rs[D3DRS_BLENDFACTOR];
    if (s_dynDirty || bf != s_lastFactor) {
        const float c[4] = { ((bf >> 16) & 0xFF) / 255.0f, ((bf >> 8) & 0xFF) / 255.0f, (bf & 0xFF) / 255.0f,
                             ((bf >> 24) & 0xFF) / 255.0f };
        vkCmdSetBlendConstants(cb, c);
        s_lastFactor = bf;
    }
    // The push constants: half pixel, alpha test, shadow samplers, the clamp of unorm targets held as floats.
    unsigned char push[NXVK_PUSH_BYTES];
    float hp[2] = { 1.0f / (float)vp.Width, -1.0f / (float)vp.Height };
    int32_t func = s_rs[D3DRS_ALPHATESTENABLE] ? (int32_t)s_rs[D3DRS_ALPHAFUNC] : 0;
    float ref = (float)(s_rs[D3DRS_ALPHAREF] & 0xFF) / 255.0f;
    int32_t shadow = 0;
    unsigned sm = s_ps->info.samplerMask;
    for (unsigned i = 0; sm && i < 16; ++i, sm >>= 1)
        if ((sm & 1) && s_tex[i] && s_tex[i]->magic == NXVK_TEX_MAGIC && s_tex[i]->vf.depth && !s_tex[i]->vf.intz)
            shadow |= 1 << i;
    int32_t clamp = s_pass.rt && s_pass.rt->owner && s_pass.rt->owner->vf.clampOut ? 1 : 0;
    memcpy(push, hp, 8);
    memcpy(push + 8, &func, 4);
    memcpy(push + 12, &ref, 4);
    memcpy(push + 16, &shadow, 4);
    memcpy(push + 20, &clamp, 4);
    if (!s_pushValid || memcmp(push, s_push, sizeof(push))) {
        vkCmdPushConstants(cb, s_pipeLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           NXVK_PUSH_BYTES, push);
        memcpy(s_push, push, sizeof(push));
        s_pushValid = true;
    }
    s_dynDirty = false;
}

static UINT nxVkIndexCount(D3DPRIMITIVETYPE type, UINT prims)
{
    switch (type) {
    case D3DPT_POINTLIST: return prims;
    case D3DPT_LINELIST: return prims * 2;
    case D3DPT_LINESTRIP: return prims + 1;
    case D3DPT_TRIANGLESTRIP:
    case D3DPT_TRIANGLEFAN: return prims + 2;
    default: return prims * 3;
    }
}

// Everything before the draw call itself. `upVb`: DrawPrimitiveUP's vertices, as stream 0.
static bool nxVkDrawSetupImpl(D3DPRIMITIVETYPE type, const NxVkRingSlice *upVb);
static bool nxVkDrawSetup(D3DPRIMITIVETYPE type, const NxVkRingSlice *upVb)
{
    if (!s_profOn)
        return nxVkDrawSetupImpl(type, upVb);
    const double t0 = nxVkNowMs();
    const bool r = nxVkDrawSetupImpl(type, upVb);
    s_profDrawMs += nxVkNowMs() - t0;
    return r;
}

static bool nxVkDrawSetupImpl(D3DPRIMITIVETYPE type, const NxVkRingSlice *upVb)
{
    if (s_jobsDoneHint.exchange(false))
        nxVkCollectPipelines();
    if (s_vkFailed || !s_vs || !s_ps || !s_decl || !s_rt || !s_rt->owner
        || (!s_rt->owner->image && !s_rt->owner->vf.nullRt)) {
        ++s_stat.skipped;
        return false;
    }
    if (type == D3DPT_POINTLIST) {   // the vertex shaders write no point size
        ++s_stat.skipped;
        return false;
    }
    if (!s_vs->glsl || !s_ps->glsl || s_vs->failed || s_ps->failed) {
        ++s_stat.skipped;
        return false;
    }
    if (s_pass.active && (s_pass.rt != s_rt || s_pass.ds != nxVkEffectiveDs()))
        nxVkEndPass();
    NxVkTexture *use[NXVK_SAMPLERS + NXVK_VS_SAMPLERS];
    unsigned mask;
    nxVkPrepareTextures(use, &mask);
    nxVkBeginPass();
    if (!s_pass.active) {
        ++s_stat.skipped;
        return false;
    }
    NxVkPipeKey k;
    nxVkPipeKey(&k, type);
    // Most draws keep the last draw's state: skip the map lookup then (the key is memset, padding included)
    static NxVkPipeKey s_lastKey;
    static VkPipeline s_lastPipe = VK_NULL_HANDLE;
    VkPipeline p;
    if (s_lastPipe && !memcmp(&k, &s_lastKey, sizeof(k))) {
        p = s_lastPipe;
    } else {
        p = nxVkPipeline(k);
        const bool real = p && p != (VkPipeline)(uintptr_t)NXVK_PIPE_PENDING;
        s_lastKey = k;
        s_lastPipe = real ? p : VK_NULL_HANDLE;
    }
    if (!p || p == (VkPipeline)(uintptr_t)NXVK_PIPE_PENDING) {
        ++s_stat.skipped;
        return false;
    }
    VkCommandBuffer cb = nxVkCmd();
    if (p != s_boundPipe) {
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
        s_boundPipe = p;
    }
    if (!nxVkBindConstants()) {
        ++s_stat.skipped;
        return false;
    }
    nxVkBindTextures(use, mask);
    nxVkSetDynamic();
    // Vertex streams the pipeline reads
    for (UINT i = 0; i < s_decl->count; ++i) {
        const D3DVERTEXELEMENT9 &e = s_decl->el[i];
        if (e.Stream >= NXVK_STREAMS)
            continue;
        VkBuffer b;
        VkDeviceSize off;
        if (upVb && e.Stream == 0) {
            b = upVb->buf;
            off = upVb->off;
        } else {
            NxVkBuffer *vb = s_stream[e.Stream];
            if (!vb || !vb->mem)
                continue;
            vb->lastUse = s_serial;
            b = vb->mem.buffer();
            off = vb->mem.off + s_streamOff[e.Stream];
        }
        if (s_boundVb[e.Stream] != b || s_boundVbOff[e.Stream] != off) {
            vkCmdBindVertexBuffers(cb, e.Stream, 1, &b, &off);
            s_boundVb[e.Stream] = b;
            s_boundVbOff[e.Stream] = off;
        }
    }
    if (s_boundVb[NXVK_NULL_BINDING] != s_nullVb) {
        VkDeviceSize off = s_nullVbMem.off;
        vkCmdBindVertexBuffers(cb, NXVK_NULL_BINDING, 1, &s_nullVb, &off);
        s_boundVb[NXVK_NULL_BINDING] = s_nullVb;
    }
    ++s_stat.draws;
    ++s_frameDraws;
    nxVkCapDraw(use, mask);
    return true;
}

// ===========================================================================
// Initialisation entry
// ===========================================================================
static bool nxVkInit(void)
{
    static bool tried, ok;
    if (tried)
        return ok;
    tried = true;
    const char *base = getenv("DXVK_STATE_CACHE_PATH");
    s_cacheDir = std::string(base && base[0] ? base : ".") + "/vk-native";
    nxVkMakeDirs(s_cacheDir);
    if (!nxVkInitInstance() || !nxVkInitDevice() || !nxVkInitLayouts() || !nxVkInitFrames()) {
        VKLOG("initialisation failed: nothing will be drawn\n");
        s_vkFailed = true;
        return false;
    }
    // The (0,0,0,1) stream for inputs no declaration feeds
    if (nxVkArenaAlloc(&s_bufArena, 16, 16, &s_nullVbMem)) {
        const float one[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        memcpy(s_nullVbMem.ptr(), one, sizeof(one));
        s_nullVb = s_nullVbMem.buffer();
    }
    s_frameIdx = 0;
    nxVkBeginFrame();
    // The dummies: opaque black, uploaded with the first frame
    s_dummy2d = nxVkTextureCreate(D3DRTYPE_TEXTURE, D3DFMT_A8R8G8B8, 1, 1, 1, 1, 1, 0, true);
    s_dummyCube = nxVkTextureCreate(D3DRTYPE_CUBETEXTURE, D3DFMT_A8R8G8B8, 1, 1, 1, 1, 6, 0, true);
    s_dummy3d = nxVkTextureCreate(D3DRTYPE_VOLUMETEXTURE, D3DFMT_A8R8G8B8, 1, 1, 1, 1, 1, 0, true);
    for (NxVkTexture *t : { s_dummy2d, s_dummyCube, s_dummy3d })
        for (UINT i = 0; i < t->faces * t->levels; ++i)
            ((BYTE *)t->bits[i])[3] = 0xFF;
    if (s_surface)
        nxVkCreateSwapchain();
    nxVkStartWorkers();
    nxVkCapInit();
    ok = true;
    return true;
}

// ===========================================================================
// The facade
// ===========================================================================
// A surface that is a level of a texture shares the texture's reference count: holding it keeps the texture,
// and the last release of either frees both. Counted apart, a device reset (which releases a target's surface
// and its texture in either order) wrote into freed memory -- the vid_restart crash of the OpenGL ES layer.
static NxVkObj *nxVkRefTarget(NxVkObj *o)
{
    if (o->kind == K_SURFACE) {
        NxVkSurface *s = (NxVkSurface *)o;
        if (s->owner && !s->ownsTexture)
            return &s->owner->obj;
    }
    return o;
}

ULONG IUnknown9Like::AddRef() { return (ULONG)++nxVkRefTarget((NxVkObj *)this)->refs; }

ULONG IUnknown9Like::Release()
{
    NxVkObj *o = nxVkRefTarget((NxVkObj *)this);
    LONG r = --o->refs;
    if (r > 0)
        return (ULONG)r;
    switch (o->kind) {
    case K_TEXTURE: {
        NxVkTexture *t = (NxVkTexture *)o;
        // Its surfaces are views and die with it, unless the engine still holds one.
        nxVkTextureDestroy(t);
        break;
    }
    case K_SURFACE: {
        NxVkSurface *s = (NxVkSurface *)o;   // standalone (a level's references went to its texture)
        nxVkSurfaceDestroy(s);
        break;
    }
    case K_VB:
    case K_IB: {
        NxVkBuffer *b = (NxVkBuffer *)o;
        for (auto &s : s_stream) if (s == b) s = nullptr;
        if (s_ib == b) s_ib = nullptr;
        NxVkAlloc m = b->mem;
        nxVkDefer(b->lastUse, [m] { nxVkArenaFree(m); });
        free(b);
        break;
    }
    case K_VDECL:
        if (s_decl == (NxVkDecl *)o) s_decl = nullptr;
        free(o);
        break;
    case K_VS:
    case K_PS: {
        NxVkShader *s = (NxVkShader *)o;
        if (s_vs == s) s_vs = nullptr;
        if (s_ps == s) s_ps = nullptr;
        // Pipelines made with it stay in the cache under its id, which is never handed out again.
        free(s->glsl);
        free(s);
        break;
    }
    case K_QUERY: {
        NxVkQuery *q = (NxVkQuery *)o;
        nxVkOccForget(q, true);
        q->~NxVkQuery();
        free(q);
        break;
    }
    default:   // the device, Direct3D, the swap chain: static
        o->refs = 1;
        break;
    }
    return 0;
}

DWORD IDirect3DResource9::SetPriority(DWORD) { return 0; }
void IDirect3DResource9::PreLoad() {}

UINT IDirect3D9::GetAdapterCount() { return 1; }
HRESULT IDirect3D9::GetAdapterIdentifier(UINT, DWORD, D3DADAPTER_IDENTIFIER9 *id)
{
    memset(id, 0, sizeof(*id));
    strcpy(id->Driver, "t5jool_vk");
    snprintf(id->Description, sizeof(id->Description), "T5Jool Vulkan (%s)", s_props.deviceName);
    strcpy(id->DeviceName, "\\\\.\\DISPLAY1");
    id->DriverVersion.QuadPart = 0x0001000000010000ll;
    return D3D_OK;
}
static const D3DDISPLAYMODE s_vkModes[] = { { 1280, 720, 60, D3DFMT_X8R8G8B8 }, { 1920, 1080, 60, D3DFMT_X8R8G8B8 },
                                            { 960, 540, 60, D3DFMT_X8R8G8B8 } };
UINT IDirect3D9::GetAdapterModeCount(UINT, D3DFORMAT) { return 3; }
HRESULT IDirect3D9::EnumAdapterModes(UINT, D3DFORMAT, UINT mode, D3DDISPLAYMODE *m)
{
    if (mode >= 3) return D3DERR_INVALIDCALL;
    *m = s_vkModes[mode];
    return D3D_OK;
}
HRESULT IDirect3D9::GetAdapterDisplayMode(UINT, D3DDISPLAYMODE *m)
{
    *m = s_vkModes[0];
    return D3D_OK;
}
HRESULT IDirect3D9::CheckDeviceFormat(UINT, D3DDEVTYPE, D3DFORMAT, DWORD, D3DRESOURCETYPE, D3DFORMAT f)
{
    switch ((DWORD)f) {
    case 0x4C4C554Eu:   // NULL: depth-only passes (T5_VK_NULLRT=0 for the engine's colour target instead)
        return getenv("T5_VK_NULLRT") && getenv("T5_VK_NULLRT")[0] == '0' ? D3DERR_NOTAVAILABLE : D3D_OK;
    case 0x41415353u: case 0x434F5441u:
        return D3DERR_NOTAVAILABLE;   // SSAA, ATOC: the engine takes its vanilla paths
    case 0x5A544E49u: case 0x5A534552u:
        return getenv("T5_VK_INTZ") && getenv("T5_VK_INTZ")[0] == '0' ? D3DERR_NOTAVAILABLE : D3D_OK;   // INTZ, RESZ
    default:
        return D3D_OK;
    }
}
HRESULT IDirect3D9::CheckDepthStencilMatch(UINT, D3DDEVTYPE, D3DFORMAT, D3DFORMAT, D3DFORMAT) { return D3D_OK; }
HRESULT IDirect3D9::CheckDeviceMultiSampleType(UINT, D3DDEVTYPE, D3DFORMAT, BOOL, D3DMULTISAMPLE_TYPE t, DWORD *q)
{
    if (q) *q = 1;
    return t == D3DMULTISAMPLE_NONE ? D3D_OK : D3DERR_NOTAVAILABLE;
}
HMONITOR IDirect3D9::GetAdapterMonitor(UINT) { return (HMONITOR)(uintptr_t)1; }

static void nxVkFillCaps(D3DCAPS9 *caps)
{
    memset(caps, 0, sizeof(*caps));
    caps->DeviceType = D3DDEVTYPE_HAL;
    // The same promises as the OpenGL ES layer's (nx_d3d9_null.cpp, nxFillCaps): r_caps.cpp treats a missing
    // bit among these as fatal, and reads POW2 and SQUAREONLY as restrictions.
    caps->Caps2 = D3DCAPS2_FULLSCREENGAMMA | 0x20000000;
    caps->Caps3 = 0x20 | 0x100;
    caps->DevCaps = 0x000C0000 | 0x8000 | 0x10400;
    caps->PrimitiveMiscCaps = 0x2 | 0x70 | 0x80 | 0x800 | 0x20000;
    caps->ZCmpCaps = 0xFF;
    caps->SrcBlendCaps = caps->DestBlendCaps = 0x3FFF;
    caps->AlphaCmpCaps = 0xFF;
    caps->DevCaps2 = 0x1;
    caps->RasterCaps = D3DPRASTERCAPS_SLOPESCALEDEPTHBIAS | D3DPRASTERCAPS_DEPTHBIAS | 0x1 | 0x10000 | 0x100;
    caps->TextureCaps = D3DPTEXTURECAPS_MIPCUBEMAP | 0x1 | 0x4 | 0x800 | 0x4000 | 0x2000 | 0x100000;
    caps->TextureFilterCaps = D3DPTFILTERCAPS_MINFANISOTROPIC | D3DPTFILTERCAPS_MAGFANISOTROPIC | 0x100 | 0x200
                            | 0x1000000 | 0x2000000 | 0x10000 | 0x20000;
    caps->CubeTextureFilterCaps = caps->VolumeTextureFilterCaps = caps->TextureFilterCaps;
    caps->TextureAddressCaps = caps->VolumeTextureAddressCaps = 0x3F;
    caps->MaxTextureWidth = caps->MaxTextureHeight = 8192;
    caps->MaxVolumeExtent = 2048;
    caps->MaxTextureRepeat = caps->MaxTextureAspectRatio = 8192;
    caps->MaxAnisotropy = 16;
    caps->StencilCaps = 0x1FF;
    caps->TextureOpCaps = 0x3FFFFFF;
    caps->MaxTextureBlendStages = caps->MaxSimultaneousTextures = 8;
    caps->MaxActiveLights = 8;
    caps->MaxUserClipPlanes = 6;
    caps->MaxPointSize = 256.0f;
    caps->MaxPrimitiveCount = caps->MaxVertexIndex = 0xFFFFF;
    caps->MaxStreams = 16;
    caps->MaxStreamStride = 508;
    caps->VertexShaderVersion = D3DVS_VERSION(3, 0);
    caps->MaxVertexShaderConst = 256;
    caps->PixelShaderVersion = D3DPS_VERSION(3, 0);
    caps->PixelShader1xMaxValue = 8.0f;
    caps->NumSimultaneousRTs = 4;
    caps->StretchRectFilterCaps = 0x03000300;
    caps->VS20Caps.Caps = 1;
    caps->VS20Caps.DynamicFlowControlDepth = 24;
    caps->VS20Caps.NumTemps = 32;
    caps->VS20Caps.StaticFlowControlDepth = 4;
    caps->PS20Caps.Caps = 0x1F;
    caps->PS20Caps.DynamicFlowControlDepth = 24;
    caps->PS20Caps.NumTemps = 32;
    caps->PS20Caps.StaticFlowControlDepth = 4;
    caps->PS20Caps.NumInstructionSlots = 512;
    caps->VertexTextureFilterCaps = caps->TextureFilterCaps;
    caps->MaxVShaderInstructionsExecuted = caps->MaxPShaderInstructionsExecuted = 65535;
    caps->MaxVertexShader30InstructionSlots = caps->MaxPixelShader30InstructionSlots = 32768;
    caps->DeclTypes = 0x3FF;
    caps->PresentationIntervals = 0x80000001;
}

HRESULT IDirect3D9::GetDeviceCaps(UINT, D3DDEVTYPE, D3DCAPS9 *caps)
{
    nxVkFillCaps(caps);
    return D3D_OK;
}

static void nxVkResetTargetState(UINT w, UINT h)
{
    s_rt = s_device.backBuffer;
    memset(&s_vp, 0, sizeof(s_vp));
    s_vp.Width = w;
    s_vp.Height = h;
    s_vp.MaxZ = 1.0f;
    s_scissor = { 0, 0, (LONG)w, (LONG)h };
}

HRESULT IDirect3D9::CreateDevice(UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS *pp, IDirect3DDevice9 **device)
{
    if (!nxVkInit())
        return D3DERR_NOTAVAILABLE;
    s_device.obj.refs = 1;
    s_device.obj.kind = K_DEVICE;
    s_device.swapChain.obj.refs = 1;
    s_device.swapChain.obj.kind = K_SWAPCHAIN;
    nxVkInitStates();
    UINT w = 1280, h = 720;
    D3DFORMAT bf = D3DFMT_X8R8G8B8;
    if (pp) {
        s_device.pp = *pp;
        if (pp->BackBufferWidth) w = pp->BackBufferWidth;
        if (pp->BackBufferHeight) h = pp->BackBufferHeight;
        if (pp->BackBufferFormat == D3DFMT_A8R8G8B8) bf = D3DFMT_A8R8G8B8;
        s_swapImmediate = pp->PresentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE;
    }
    s_device.backBuffer = nxVkSurfaceCreate(bf, w, h, D3DUSAGE_RENDERTARGET);
    if (pp && pp->EnableAutoDepthStencil)
        s_device.depthStencil = nxVkSurfaceCreate(pp->AutoDepthStencilFormat ? pp->AutoDepthStencilFormat
                                                                             : D3DFMT_D24S8, w, h, D3DUSAGE_DEPTHSTENCIL);
    nxVkResetTargetState(w, h);
    s_ds = s_device.depthStencil;
    VKLOG("device: back buffer %ux%u%s\n", w, h, s_headless ? " (headless)" : "");
    *device = (IDirect3DDevice9 *)&s_device;
    return D3D_OK;
}

HRESULT IDirect3DDevice9::TestCooperativeLevel() { return D3D_OK; }
UINT IDirect3DDevice9::GetAvailableTextureMem() { return 512u * 1024 * 1024; }
HRESULT IDirect3DDevice9::GetDeviceCaps(D3DCAPS9 *caps)
{
    nxVkFillCaps(caps);
    return D3D_OK;
}
HRESULT IDirect3DDevice9::GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS *p)
{
    memset(p, 0, sizeof(*p));
    p->DeviceType = D3DDEVTYPE_HAL;
    return D3D_OK;
}

HRESULT IDirect3DDevice9::Reset(D3DPRESENT_PARAMETERS *pp)
{
    nxVkEndPass();
    if (pp) {
        s_device.pp = *pp;
        s_swapImmediate = pp->PresentationInterval == D3DPRESENT_INTERVAL_IMMEDIATE;
    }
    UINT w = s_device.backBuffer ? s_device.backBuffer->width : 1280;
    UINT h = s_device.backBuffer ? s_device.backBuffer->height : 720;
    if (pp && pp->BackBufferWidth && pp->BackBufferHeight && (pp->BackBufferWidth != w || pp->BackBufferHeight != h)) {
        // A new resolution: a new back buffer (the engine has released every default-pool resource before this).
        D3DFORMAT bf = s_device.backBuffer ? s_device.backBuffer->format : D3DFMT_X8R8G8B8;
        if (s_device.backBuffer)
            nxVkSurfaceDestroy(s_device.backBuffer);
        w = pp->BackBufferWidth;
        h = pp->BackBufferHeight;
        s_device.backBuffer = nxVkSurfaceCreate(bf, w, h, D3DUSAGE_RENDERTARGET);
        VKLOG("reset: back buffer %ux%u\n", w, h);
    }
    nxVkResetTargetState(w, h);
    s_ds = (pp && pp->EnableAutoDepthStencil) ? s_device.depthStencil : nullptr;
    nxVkInitStates();
    return D3D_OK;
}

#ifdef __ANDROID__
// Whether there is a window to present to now, with the surface made again when Android gave a new one.
static bool nxVkWindowReady(void)
{
    if (s_headless || !s_surface)
        return s_surface != VK_NULL_HANDLE;
    ANativeWindow *win = t5gl_NativeWindow();
    if (!win) {   // in the background
        s_surfaceLost = true;
        return false;
    }
    const int gen = g_t5WindowGeneration.load();
    if (win == s_surfaceWindow && gen == s_surfaceGeneration && !s_surfaceLost)
        return true;
    vkDeviceWaitIdle(s_dev);
    if (s_swapchain) {
        vkDestroySwapchainKHR(s_dev, s_swapchain, nullptr);   // before its surface
        s_swapchain = VK_NULL_HANDLE;
    }
    vkDestroySurfaceKHR(s_instance, s_surface, nullptr);
    s_surface = VK_NULL_HANDLE;
    VkAndroidSurfaceCreateInfoKHR si = { VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR };
    si.window = win;
    if (vkCreateAndroidSurfaceKHR(s_instance, &si, nullptr, &s_surface) != VK_SUCCESS)
        s_surface = VK_NULL_HANDLE;
    s_surfaceWindow = win;
    s_surfaceGeneration = gen;
    s_surfaceLost = false;
    const bool ok = s_surface && nxVkCreateSwapchain();
    VKLOG("window surface %s for the new window\n", ok ? "made again" : "could not be made");
    return ok;
}
#endif

static HRESULT nxVkPresent(DWORD flags);

HRESULT IDirect3DDevice9::Present(const RECT *, const RECT *, HWND, const void *) { return nxVkPresent(0); }
HRESULT IDirect3DDevice9::GetSwapChain(UINT, IDirect3DSwapChain9 **sc)
{
    ++s_device.swapChain.obj.refs;
    *sc = (IDirect3DSwapChain9 *)&s_device.swapChain;
    return D3D_OK;
}
HRESULT IDirect3DDevice9::GetBackBuffer(UINT, UINT, D3DBACKBUFFER_TYPE, IDirect3DSurface9 **surface)
{
    ++s_device.backBuffer->obj.refs;
    *surface = (IDirect3DSurface9 *)s_device.backBuffer;
    return D3D_OK;
}
void IDirect3DDevice9::SetGammaRamp(UINT, DWORD, const D3DGAMMARAMP *) {}

HRESULT IDirect3DDevice9::CreateTexture(UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL,
                                        IDirect3DTexture9 **texture, HANDLE *)
{
    *texture = (IDirect3DTexture9 *)nxVkTextureCreate(D3DRTYPE_TEXTURE, format, w, h, 1, levels, 1, usage, false);
    return D3D_OK;
}
HRESULT IDirect3DDevice9::CreateVolumeTexture(UINT w, UINT h, UINT d, UINT levels, DWORD, D3DFORMAT format, D3DPOOL,
                                              IDirect3DVolumeTexture9 **texture, HANDLE *)
{
    *texture = (IDirect3DVolumeTexture9 *)nxVkTextureCreate(D3DRTYPE_VOLUMETEXTURE, format, w, h, d, levels, 1, 0,
                                                            false);
    return D3D_OK;
}
HRESULT IDirect3DDevice9::CreateCubeTexture(UINT edge, UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL,
                                            IDirect3DCubeTexture9 **texture, HANDLE *)
{
    *texture = (IDirect3DCubeTexture9 *)nxVkTextureCreate(D3DRTYPE_CUBETEXTURE, format, edge, edge, 1, levels, 6,
                                                          usage, false);
    return D3D_OK;
}

static NxVkBuffer *nxVkBufferCreate(int kind, UINT length, DWORD usage, D3DFORMAT format)
{
    NxVkBuffer *b = nxVkNew<NxVkBuffer>(kind);
    b->length = length;
    b->usage = usage;
    b->format = format;
    if (!nxVkArenaAlloc(&s_bufArena, length ? length : 16, 256, &b->mem))
        VKLOG("buffer of %u bytes: out of memory\n", length);
    else
        memset(b->mem.ptr(), 0, length ? length : 16);
    return b;
}

HRESULT IDirect3DDevice9::CreateVertexBuffer(UINT length, DWORD usage, DWORD, D3DPOOL, IDirect3DVertexBuffer9 **vb,
                                             HANDLE *)
{
    *vb = (IDirect3DVertexBuffer9 *)nxVkBufferCreate(K_VB, length, usage, D3DFMT_UNKNOWN);
    return D3D_OK;
}
HRESULT IDirect3DDevice9::CreateIndexBuffer(UINT length, DWORD usage, D3DFORMAT format, D3DPOOL,
                                            IDirect3DIndexBuffer9 **ib, HANDLE *)
{
    *ib = (IDirect3DIndexBuffer9 *)nxVkBufferCreate(K_IB, length, usage, format);
    return D3D_OK;
}
HRESULT IDirect3DDevice9::CreateRenderTarget(UINT w, UINT h, D3DFORMAT format, D3DMULTISAMPLE_TYPE, DWORD, BOOL,
                                             IDirect3DSurface9 **surface, HANDLE *)
{
    *surface = (IDirect3DSurface9 *)nxVkSurfaceCreate(format, w, h, D3DUSAGE_RENDERTARGET);
    return D3D_OK;
}
HRESULT IDirect3DDevice9::CreateDepthStencilSurface(UINT w, UINT h, D3DFORMAT format, D3DMULTISAMPLE_TYPE, DWORD,
                                                    BOOL, IDirect3DSurface9 **surface, HANDLE *)
{
    *surface = (IDirect3DSurface9 *)nxVkSurfaceCreate(format, w, h, D3DUSAGE_DEPTHSTENCIL);
    return D3D_OK;
}
HRESULT IDirect3DDevice9::CreateOffscreenPlainSurface(UINT w, UINT h, D3DFORMAT format, D3DPOOL,
                                                      IDirect3DSurface9 **surface, HANDLE *)
{
    *surface = (IDirect3DSurface9 *)nxVkSurfaceCreate(format, w, h, 0);
    return D3D_OK;
}
HRESULT IDirect3DDevice9::CreateVertexDeclaration(const D3DVERTEXELEMENT9 *el, IDirect3DVertexDeclaration9 **decl)
{
    NxVkDecl *d = nxVkNew<NxVkDecl>(K_VDECL);
    UINT n = 0;
    while (el && n < 31 && !(el[n].Stream == 0xFF && el[n].Type == D3DDECLTYPE_UNUSED)) {
        d->el[n] = el[n];
        ++n;
    }
    d->count = n;
    d->id = s_nextId++;
    *decl = (IDirect3DVertexDeclaration9 *)d;
    return D3D_OK;
}

static NxVkShader *nxVkShaderCreate(int kind, const DWORD *code)
{
    NxVkShader *s = nxVkNew<NxVkShader>(kind);
    s->id = s_nextId++;
    s->glsl = NX_TranslateD3D9ShaderVk(code, &s->info);
    static unsigned s_unknownLogged;
    if (s->info.unknownOps && s_unknownLogged < 16) {   // an instruction the translator skips: likely wrong output
        ++s_unknownLogged;
        VKLOG("%s shader with %u instructions not translated (first opcode %u)\n", kind == K_PS ? "pixel" : "vertex",
              s->info.unknownOps, s->info.firstUnknownOp);
    }
    if (s->glsl) {
        s->hash = nxVkFnv(s->glsl, strlen(s->glsl));
        int top = -1;
        for (int r = 255; r >= 0; --r)
            if (s->info.constMask[r >> 5] & (1u << (r & 31))) {
                top = r;
                break;
            }
        s->rows = (unsigned)(top + 1);
    }
    return s;
}

HRESULT IDirect3DDevice9::CreateVertexShader(const DWORD *code, IDirect3DVertexShader9 **shader)
{
    *shader = (IDirect3DVertexShader9 *)nxVkShaderCreate(K_VS, code);
    return D3D_OK;
}
HRESULT IDirect3DDevice9::CreatePixelShader(const DWORD *code, IDirect3DPixelShader9 **shader)
{
    *shader = (IDirect3DPixelShader9 *)nxVkShaderCreate(K_PS, code);
    return D3D_OK;
}
HRESULT IDirect3DDevice9::CreateQuery(D3DQUERYTYPE type, IDirect3DQuery9 **query)
{
    if (!query)
        return D3D_OK;
    NxVkQuery *q = nxVkNew<NxVkQuery>(K_QUERY);
    new (q) NxVkQuery();   // it holds a vector: constructed, not just zeroed
    q->obj.refs = 1;
    q->obj.kind = K_QUERY;
    q->type = type;
    *query = (IDirect3DQuery9 *)q;
    return D3D_OK;
}

HRESULT IDirect3DDevice9::UpdateSurface(IDirect3DSurface9 *, const RECT *, IDirect3DSurface9 *, const POINT *)
{
    return D3D_OK;
}
HRESULT IDirect3DDevice9::UpdateTexture(IDirect3DBaseTexture9 *, IDirect3DBaseTexture9 *) { return D3D_OK; }

// A target's pixels into an offscreen surface (screenshots): copied, then waited for.
HRESULT IDirect3DDevice9::GetRenderTargetData(IDirect3DSurface9 *rt, IDirect3DSurface9 *dst)
{
    NxVkSurface *src = (NxVkSurface *)rt, *d = (NxVkSurface *)dst;
    if (s_vkFailed || !src || !d || !d->bits || !src->owner || !src->owner->image || src->width != d->width
        || src->height != d->height || src->owner->vf.fmt != VK_FORMAT_B8G8R8A8_UNORM)
        return D3D_OK;
    nxVkEndPass();
    NxVkRingSlice sl;
    const VkDeviceSize bytes = (VkDeviceSize)d->width * d->height * 4;
    if (!nxVkRingAlloc(bytes, 16, 0, &sl))
        return D3D_OK;
    NxVkTexture *t = src->owner;
    nxVkTransition(t, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy r = {};
    r.bufferOffset = sl.off;
    r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, src->level, src->face, 1 };
    r.imageExtent = { d->width, d->height, 1 };
    vkCmdCopyImageToBuffer(nxVkCmd(), t->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sl.buf, 1, &r);
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(nxVkCmd(), VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr,
                         0, nullptr);
    t->lastUse = s_serial;
    uint8_t *ptr = sl.ptr;
    nxVkFlushAndWait();
    for (UINT y = 0; y < d->height; ++y)
        memcpy((BYTE *)d->bits + y * d->pitch, ptr + (size_t)y * d->width * 4, d->width * 4);
    return D3D_OK;
}

// Resolves and depth copies: a blit, or a copy where the sizes match (depth formats rarely blit).
HRESULT IDirect3DDevice9::StretchRect(IDirect3DSurface9 *srcS, const RECT *srcRect, IDirect3DSurface9 *dstS,
                                      const RECT *dstRect, D3DTEXTUREFILTERTYPE filter)
{
    NXVK_PROF(NXVK_P_TARGET);
    NxVkSurface *src = (NxVkSurface *)srcS, *dst = (NxVkSurface *)dstS;
    if (s_vkFailed || !src || !dst || !src->owner || !dst->owner || !src->owner->image || !dst->owner->image
        || src->owner == dst->owner)
        return D3D_OK;
    NxVkTexture *a = src->owner, *b = dst->owner;
    if (a->vf.depth != b->vf.depth)
        return D3D_OK;
    RECT s = { 0, 0, (LONG)src->width, (LONG)src->height }, d = { 0, 0, (LONG)dst->width, (LONG)dst->height };
    if (srcRect) s = *srcRect;
    if (dstRect) d = *dstRect;
    if (s.right <= s.left || s.bottom <= s.top || d.right <= d.left || d.bottom <= d.top)
        return D3D_OK;
    nxVkEndPass();
    nxVkTransition(a, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    nxVkTransition(b, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    const VkImageAspectFlags asp = nxVkAspect(a) & nxVkAspect(b);
    const bool sameSize = s.right - s.left == d.right - d.left && s.bottom - s.top == d.bottom - d.top;
    if (sameSize && a->vf.fmt == b->vf.fmt) {
        VkImageCopy c = {};
        c.srcSubresource = { asp, src->level, src->face, 1 };
        c.srcOffset = { s.left, s.top, 0 };
        c.dstSubresource = { asp, dst->level, dst->face, 1 };
        c.dstOffset = { d.left, d.top, 0 };
        c.extent = { (uint32_t)(s.right - s.left), (uint32_t)(s.bottom - s.top), 1 };
        vkCmdCopyImage(nxVkCmd(), a->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b->image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    } else if (!a->vf.depth) {
        VkImageBlit bl = {};
        bl.srcSubresource = { asp, src->level, src->face, 1 };
        bl.srcOffsets[0] = { s.left, s.top, 0 };
        bl.srcOffsets[1] = { s.right, s.bottom, 1 };
        bl.dstSubresource = { asp, dst->level, dst->face, 1 };
        bl.dstOffsets[0] = { d.left, d.top, 0 };
        bl.dstOffsets[1] = { d.right, d.bottom, 1 };
        vkCmdBlitImage(nxVkCmd(), a->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b->image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl,
                       filter == D3DTEXF_POINT ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
    }
    a->lastUse = b->lastUse = s_serial;
    return D3D_OK;
}

static void nxVkClearRects(DWORD flags, D3DCOLOR color, float z, DWORD stencil, const VkClearRect *rects, uint32_t n)
{
    VkClearAttachment at[2];
    uint32_t na = 0;
    if (flags & D3DCLEAR_TARGET) {
        at[na].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        at[na].colorAttachment = 0;
        at[na].clearValue.color = { { ((color >> 16) & 0xFF) / 255.0f, ((color >> 8) & 0xFF) / 255.0f,
                                      (color & 0xFF) / 255.0f, ((color >> 24) & 0xFF) / 255.0f } };
        ++na;
    }
    VkImageAspectFlags da = 0;
    if (s_pass.ds) {
        if (flags & D3DCLEAR_ZBUFFER) da |= VK_IMAGE_ASPECT_DEPTH_BIT;
        if ((flags & D3DCLEAR_STENCIL) && s_pass.ds->owner->vf.stencil) da |= VK_IMAGE_ASPECT_STENCIL_BIT;
    }
    if (da) {
        at[na].aspectMask = da;
        at[na].colorAttachment = 0;
        at[na].clearValue.depthStencil = { z, stencil & 0xFF };
        ++na;
    }
    if (na && n)
        vkCmdClearAttachments(nxVkCmd(), na, at, n, rects);
}

HRESULT IDirect3DDevice9::Clear(DWORD count, const D3DRECT *rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil)
{
    NXVK_PROF(NXVK_P_TARGET);
    if (s_vkFailed || !s_rt || !s_rt->owner || (!s_rt->owner->image && !s_rt->owner->vf.nullRt))
        return D3D_OK;
    if (s_rt->owner->vf.nullRt)
        flags &= ~(DWORD)D3DCLEAR_TARGET;   // nothing to clear on a NULL target: its depth buffer still is
    NxVkSurface *dsNow = nxVkEffectiveDs();
    if (s_pass.active && (s_pass.rt != s_rt || s_pass.ds != dsNow))
        nxVkEndPass();
    const LONG W = (LONG)s_rt->width, H = (LONG)s_rt->height;
    LONG vx0 = (LONG)s_vp.X, vy0 = (LONG)s_vp.Y, vx1 = vx0 + (LONG)s_vp.Width, vy1 = vy0 + (LONG)s_vp.Height;
    if (s_rs[D3DRS_SCISSORTESTENABLE]) {
        vx0 = std::max(vx0, s_scissor.left);
        vy0 = std::max(vy0, s_scissor.top);
        vx1 = std::min(vx1, s_scissor.right);
        vy1 = std::min(vy1, s_scissor.bottom);
    }
    vx0 = std::max(vx0, (LONG)0);
    vy0 = std::max(vy0, (LONG)0);
    vx1 = std::min(vx1, W);
    vy1 = std::min(vy1, H);
    const bool whole = !(rects && count) && vx0 == 0 && vy0 == 0 && vx1 == W && vy1 == H;
    if ((void *)s_rt == (void *)s_device.backBuffer)
        nxVkBbDiagClear(flags, color, vx0, vy0, vx1, vy1, whole);
    const bool dsFits = dsNow != nullptr;
    if (whole && !s_pass.active) {
        // Before anything is drawn: the clear becomes the next pass's load operation.
        if (flags & D3DCLEAR_TARGET) {
            s_pass.clearC = true;
            s_pass.cc.color = { { ((color >> 16) & 0xFF) / 255.0f, ((color >> 8) & 0xFF) / 255.0f,
                                  (color & 0xFF) / 255.0f, ((color >> 24) & 0xFF) / 255.0f } };
        }
        if (dsFits && (flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL))) {
            if (flags & D3DCLEAR_ZBUFFER) {
                s_pass.clearD = true;
                s_pass.cd.depthStencil.depth = z;
            }
            if ((flags & D3DCLEAR_STENCIL) && dsNow->owner->vf.stencil) {
                s_pass.clearS = true;
                s_pass.cd.depthStencil.stencil = stencil & 0xFF;
            }
        }
        return D3D_OK;
    }
    nxVkBeginPass();
    if (!s_pass.active)
        return D3D_OK;
    std::vector<VkClearRect> cr;
    DWORD pieces = (rects && count) ? count : 1;
    for (DWORD i = 0; i < pieces; ++i) {
        LONG x0 = vx0, y0 = vy0, x1 = vx1, y1 = vy1;
        if (rects && count) {
            x0 = std::max(x0, rects[i].x1);
            y0 = std::max(y0, rects[i].y1);
            x1 = std::min(x1, rects[i].x2);
            y1 = std::min(y1, rects[i].y2);
        }
        if (x1 <= x0 || y1 <= y0)
            continue;
        cr.push_back({ { { (int32_t)x0, (int32_t)y0 }, { (uint32_t)(x1 - x0), (uint32_t)(y1 - y0) } }, 0, 1 });
    }
    nxVkClearRects(flags, color, z, stencil, cr.data(), (uint32_t)cr.size());
    return D3D_OK;
}

HRESULT IDirect3DDevice9::ColorFill(IDirect3DSurface9 *surface, const RECT *rect, D3DCOLOR color)
{
    NxVkSurface *s = (NxVkSurface *)surface;
    if (s_vkFailed || !s || !s->owner || !s->owner->image || s->owner->vf.depth)
        return D3D_OK;
    nxVkEndPass();
    NxVkSurface *savedRt = s_rt, *savedDs = s_ds;
    D3DVIEWPORT9 savedVp = s_vp;
    DWORD savedScissor = s_rs[D3DRS_SCISSORTESTENABLE];
    s_rt = s;
    s_ds = nullptr;
    s_vp = { 0, 0, s->width, s->height, 0.0f, 1.0f };
    s_rs[D3DRS_SCISSORTESTENABLE] = FALSE;
    if (rect) {
        D3DRECT r = { rect->left, rect->top, rect->right, rect->bottom };
        Clear(1, &r, D3DCLEAR_TARGET, color, 1.0f, 0);
    } else {
        Clear(0, nullptr, D3DCLEAR_TARGET, color, 1.0f, 0);
    }
    nxVkEndPass();
    s_rt = savedRt;
    s_ds = savedDs;
    s_vp = savedVp;
    s_rs[D3DRS_SCISSORTESTENABLE] = savedScissor;
    return D3D_OK;
}

HRESULT IDirect3DDevice9::SetRenderTarget(DWORD index, IDirect3DSurface9 *rt)
{
    NXVK_PROF(NXVK_P_TARGET);
    if (index)
        return D3D_OK;   // one target, as in the OpenGL ES layer
    NxVkSurface *s = (NxVkSurface *)rt;
    if (!s)
        return D3DERR_INVALIDCALL;
    if (s != s_rt && (s_pass.active || s_pass.clearC || s_pass.clearD || s_pass.clearS))
        nxVkEndPass();
    s_rt = s;
    // D3D9 resets the viewport and scissor to the whole new target.
    memset(&s_vp, 0, sizeof(s_vp));
    s_vp.Width = s->width;
    s_vp.Height = s->height;
    s_vp.MaxZ = 1.0f;
    s_scissor = { 0, 0, (LONG)s->width, (LONG)s->height };
    return D3D_OK;
}
HRESULT IDirect3DDevice9::GetRenderTarget(DWORD index, IDirect3DSurface9 **rt)
{
    if (!rt)
        return D3DERR_INVALIDCALL;
    NxVkSurface *s = index ? nullptr : s_rt;
    *rt = (IDirect3DSurface9 *)s;
    if (!s)
        return D3DERR_NOTFOUND;
    ((IUnknown9Like *)s)->AddRef();
    return D3D_OK;
}
HRESULT IDirect3DDevice9::SetDepthStencilSurface(IDirect3DSurface9 *ds)
{
    NxVkSurface *s = (NxVkSurface *)ds;
    if (s != s_ds && (s_pass.active || s_pass.clearC || s_pass.clearD || s_pass.clearS))
        nxVkEndPass();
    s_ds = s;
    return D3D_OK;
}
HRESULT IDirect3DDevice9::GetDepthStencilSurface(IDirect3DSurface9 **ds)
{
    if (!ds)
        return D3DERR_INVALIDCALL;
    *ds = (IDirect3DSurface9 *)s_ds;
    if (!s_ds)
        return D3DERR_NOTFOUND;
    ((IUnknown9Like *)s_ds)->AddRef();
    return D3D_OK;
}
HRESULT IDirect3DDevice9::BeginScene() { return D3D_OK; }
HRESULT IDirect3DDevice9::EndScene() { return D3D_OK; }
HRESULT IDirect3DDevice9::SetViewport(const D3DVIEWPORT9 *vp)
{
    if (vp) s_vp = *vp;
    return D3D_OK;
}
HRESULT IDirect3DDevice9::GetViewport(D3DVIEWPORT9 *vp)
{
    if (vp) *vp = s_vp;
    return D3D_OK;
}
// RESZ: the depth surface in use copied into the INTZ texture at stage 0 (R_ResolveIntZ_PC).
// RESZ: copy the depth buffer into the INTZ texture the game samples for soft particles and
// fog. Only the depth aspect is copied (nothing reads the stencil). A straight depth-to-depth
// image copy left the INTZ texture unusable on Adreno (the fog in Der Riese vanished while
// T5_VK_INTZ=0 showed it), so by default the depth goes through a buffer, which drivers do
// as a plain linear copy. T5_VK_RESZ=image keeps the direct copy.
static VkBuffer s_reszBuf;
static VkDeviceMemory s_reszMem;
static VkDeviceSize s_reszSize;

static bool nxVkReszBuffer(VkDeviceSize size)
{
    if (s_reszBuf && s_reszSize >= size)
        return true;
    if (s_reszBuf) {
        vkDeviceWaitIdle(s_dev);
        vkDestroyBuffer(s_dev, s_reszBuf, nullptr);
        vkFreeMemory(s_dev, s_reszMem, nullptr);
        s_reszBuf = VK_NULL_HANDLE;
        s_reszMem = VK_NULL_HANDLE;
    }
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bi.size = size;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(s_dev, &bi, nullptr, &s_reszBuf) != VK_SUCCESS)
        return false;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(s_dev, s_reszBuf, &req);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = nxVkMemType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    if (ai.memoryTypeIndex == ~0u || vkAllocateMemory(s_dev, &ai, nullptr, &s_reszMem) != VK_SUCCESS) {
        vkDestroyBuffer(s_dev, s_reszBuf, nullptr);
        s_reszBuf = VK_NULL_HANDLE;
        return false;
    }
    vkBindBufferMemory(s_dev, s_reszBuf, s_reszMem, 0);
    s_reszSize = size;
    s_bytesBuffers += req.size;
    return true;
}

static void nxVkResolveDepth(void)
{
    NxVkTexture *dst = s_tex[0];
    NxVkSurface *src = s_ds;
    if (!dst || dst->magic != NXVK_TEX_MAGIC || !dst->vf.intz || !dst->image || !src || !src->owner
        || !src->owner->image || src->owner == dst || src->owner->vf.fmt != dst->vf.fmt)
        return;
    nxVkEndPass();
    NxVkTexture *a = src->owner;
    const uint32_t w = std::min(src->width, dst->width), h = std::min(src->height, dst->height);
    static int s_mode = -1;   // 0 image copy, 1 through a buffer
    if (s_mode < 0) {
        const char *e = getenv("T5_VK_RESZ");
        s_mode = e && !strcmp(e, "image") ? 0 : 1;
    }
    bool viaBuffer = s_mode == 1 && nxVkReszBuffer((VkDeviceSize)w * h * 4);
    nxVkTransition(a, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    nxVkTransition(dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkCommandBuffer cb = nxVkCmd();
    if (viaBuffer) {
        VkBufferImageCopy r = {};
        r.imageSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, src->level, src->face, 1 };
        r.imageExtent = { w, h, 1 };
        VkBufferMemoryBarrier war = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER };   // last frame's read
        war.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        war.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        war.srcQueueFamilyIndex = war.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        war.buffer = s_reszBuf;
        war.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                             0, nullptr, 1, &war, 0, nullptr);
        vkCmdCopyImageToBuffer(cb, a->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s_reszBuf, 1, &r);
        VkBufferMemoryBarrier bb = { VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER };
        bb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        bb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        bb.srcQueueFamilyIndex = bb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bb.buffer = s_reszBuf;
        bb.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                             0, nullptr, 1, &bb, 0, nullptr);
        r.imageSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
        vkCmdCopyBufferToImage(cb, s_reszBuf, dst->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
    } else {
        VkImageCopy c = {};
        c.srcSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, src->level, src->face, 1 };
        c.dstSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
        c.extent = { w, h, 1 };
        vkCmdCopyImage(cb, a->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst->image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    }
    a->lastUse = dst->lastUse = s_serial;
    static bool s_said;
    if (!s_said) {
        s_said = true;
        VKLOG("RESZ: the depth buffer copied into the INTZ floatz (%ux%u, %s)\n", w, h,
              viaBuffer ? "through a buffer" : "image copy");
    }
}

HRESULT IDirect3DDevice9::SetRenderState(D3DRENDERSTATETYPE state, DWORD value)
{
    NXVK_PROF(NXVK_P_STATE);
    if (state == D3DRS_POINTSIZE && value == 0x7FA05000u)
        nxVkResolveDepth();
    if ((unsigned)state < NXVK_RS) s_rs[state] = value;
    return D3D_OK;
}
HRESULT IDirect3DDevice9::GetRenderState(D3DRENDERSTATETYPE state, DWORD *value)
{
    if (value) *value = (unsigned)state < NXVK_RS ? s_rs[state] : 0;
    return D3D_OK;
}
HRESULT IDirect3DDevice9::SetTexture(DWORD stage, IDirect3DBaseTexture9 *texture)
{
    NXVK_PROF(NXVK_P_STATE);
    NxVkTexture *t = (NxVkTexture *)texture;
    if (t && t->magic != NXVK_TEX_MAGIC)
        t = nullptr;
    if (stage >= NXVK_VTX_SAMPLER0 && stage < NXVK_VTX_SAMPLER0 + NXVK_VS_SAMPLERS)
        s_tex[NXVK_SAMPLERS + stage - NXVK_VTX_SAMPLER0] = t;
    else if (stage < NXVK_SAMPLERS)
        s_tex[stage] = t;
    return D3D_OK;
}
HRESULT IDirect3DDevice9::SetTextureStageState(DWORD, D3DTEXTURESTAGESTATETYPE, DWORD) { return D3D_OK; }
HRESULT IDirect3DDevice9::SetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value)
{
    NXVK_PROF(NXVK_P_STATE);
    unsigned slot = sampler < NXVK_SAMPLERS ? sampler
                  : sampler >= NXVK_VTX_SAMPLER0 && sampler < NXVK_VTX_SAMPLER0 + NXVK_VS_SAMPLERS
                  ? NXVK_SAMPLERS + sampler - NXVK_VTX_SAMPLER0 : ~0u;
    if (slot != ~0u && (unsigned)type < NXVK_SAMP_STATES)
        s_samp[slot][type] = value;
    return D3D_OK;
}
HRESULT IDirect3DDevice9::SetScissorRect(const RECT *rect)
{
    if (rect) s_scissor = *rect;
    return D3D_OK;
}

HRESULT IDirect3DDevice9::DrawPrimitive(D3DPRIMITIVETYPE type, UINT startVertex, UINT prims)
{
    NXVK_PROF(NXVK_P_DRAW);
    if (!prims || !nxVkDrawSetup(type, nullptr))
        return D3D_OK;
    vkCmdDraw(nxVkCmd(), nxVkIndexCount(type, prims), 1, startVertex, 0);
    return D3D_OK;
}
HRESULT IDirect3DDevice9::DrawIndexedPrimitive(D3DPRIMITIVETYPE type, INT baseVertex, UINT, UINT, UINT startIndex,
                                              UINT prims)
{
    NXVK_PROF(NXVK_P_DRAW);
    if (!prims || !s_ib || !s_ib->mem)
        return D3D_OK;
    if (!nxVkDrawSetup(type, nullptr))
        return D3D_OK;
    const VkIndexType it = s_ib->format == D3DFMT_INDEX32 ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16;
    const VkBuffer b = s_ib->mem.buffer();
    const VkDeviceSize off = s_ib->mem.off;
    if (b != s_boundIb || off != s_boundIbOff || it != s_boundIbType) {
        vkCmdBindIndexBuffer(nxVkCmd(), b, off, it);
        s_boundIb = b;
        s_boundIbOff = off;
        s_boundIbType = it;
    }
    s_ib->lastUse = s_serial;
    vkCmdDrawIndexed(nxVkCmd(), nxVkIndexCount(type, prims), 1, startIndex, baseVertex, 0);
    return D3D_OK;
}
HRESULT IDirect3DDevice9::DrawPrimitiveUP(D3DPRIMITIVETYPE type, UINT prims, const void *data, UINT stride)
{
    NXVK_PROF(NXVK_P_DRAW);
    if (!prims || !data || !stride || s_vkFailed)
        return D3D_OK;
    const UINT n = nxVkIndexCount(type, prims);
    NxVkRingSlice sl;
    if (!nxVkRingAlloc((VkDeviceSize)n * stride, 16, 0, &sl))
        return D3D_OK;
    memcpy(sl.ptr, data, (size_t)n * stride);
    const UINT savedStride = s_streamStride[0];
    s_streamStride[0] = stride;
    if (nxVkDrawSetup(type, &sl))
        vkCmdDraw(nxVkCmd(), n, 1, 0, 0);
    s_streamStride[0] = savedStride;
    s_boundVb[0] = VK_NULL_HANDLE;   // the next draw binds stream 0 again
    return D3D_OK;
}
HRESULT IDirect3DDevice9::SetVertexDeclaration(IDirect3DVertexDeclaration9 *decl)
{
    s_decl = (NxVkDecl *)decl;
    return D3D_OK;
}
HRESULT IDirect3DDevice9::SetFVF(DWORD) { return D3D_OK; }
HRESULT IDirect3DDevice9::SetVertexShader(IDirect3DVertexShader9 *shader)
{
    s_vs = (NxVkShader *)shader;
    return D3D_OK;
}
HRESULT IDirect3DDevice9::SetVertexShaderConstantF(UINT start, const float *data, UINT count)
{
    NXVK_PROF(NXVK_P_STATE);
    if (!data || start >= NXVK_CONST_ROWS)
        return D3D_OK;
    count = std::min(count, NXVK_CONST_ROWS - start);
    if (memcmp(s_vsConst[start], data, count * 16)) {
        memcpy(s_vsConst[start], data, count * 16);
        ++s_vsConstVer;
    }
    return D3D_OK;
}
HRESULT IDirect3DDevice9::SetPixelShader(IDirect3DPixelShader9 *shader)
{
    s_ps = (NxVkShader *)shader;
    return D3D_OK;
}
HRESULT IDirect3DDevice9::SetPixelShaderConstantF(UINT start, const float *data, UINT count)
{
    NXVK_PROF(NXVK_P_STATE);
    if (!data || start >= NXVK_CONST_ROWS)
        return D3D_OK;
    count = std::min(count, NXVK_CONST_ROWS - start);
    if (memcmp(s_psConst[start], data, count * 16)) {
        memcpy(s_psConst[start], data, count * 16);
        ++s_psConstVer;
    }
    return D3D_OK;
}
HRESULT IDirect3DDevice9::SetStreamSource(UINT n, IDirect3DVertexBuffer9 *vb, UINT offset, UINT stride)
{
    if (n < NXVK_STREAMS) {
        s_stream[n] = (NxVkBuffer *)vb;
        s_streamOff[n] = offset;
        s_streamStride[n] = stride;
    }
    return D3D_OK;
}
HRESULT IDirect3DDevice9::SetIndices(IDirect3DIndexBuffer9 *ib)
{
    s_ib = (NxVkBuffer *)ib;
    return D3D_OK;
}
HRESULT IDirect3DDevice9::EvictManagedResources() { return D3D_OK; }

// ---------------------------------------------------------------------------
// Present
// ---------------------------------------------------------------------------
// A frame that took much longer than the ones around it is logged with what the render thread did in it, to
// find the small lags in play (T5_VK_HITCH=0 turns it off).
static void nxVkHitchLog(void)
{
    static const bool s_on = [] { const char *e = getenv("T5_VK_HITCH"); return !e || e[0] != '0'; }();
    static double s_last, s_avg = 16.0;
    static unsigned s_logged;
    const double now = nxVkNowMs(), dt = s_last > 0.0 ? now - s_last : 0.0;
    s_last = now;
    if (s_on && dt > 0.0 && dt > s_avg * 2.5 && dt > 20.0 && dt < 2000.0 && s_logged < 400) {
        ++s_logged;
        VKLOG("hitch: frame %.1f ms (usual %.1f); render thread made %u pipelines in %.1f ms, waited %.1f ms, %u uploads, "
              "%u new pipelines queued\n", dt, s_avg, s_frameSyncPipes, s_frameSyncPipeMs, s_hitchWaitMs, s_hitchUploads,
              s_hitchQueued);
    }
    if (dt > 0.0 && dt < 200.0)
        s_avg += (dt - s_avg) * 0.05;
    s_frameSyncPipeMs = 0.0;
    s_frameSyncPipes = 0;
    s_hitchWaitMs = 0.0;
    s_hitchUploads = 0;
    s_hitchQueued = 0;
}

static void nxVkReport(void)
{
    nxVkHitchLog();
    ++s_stat.frames;
    static const bool s_verbose = [] { const char *e = getenv("T5_VK_STATS"); return e && e[0] == '1'; }();
    const unsigned every = s_verbose ? 60 : 600;
    {
        const double now = nxVkNowMs();
        if (s_profOn) {
            s_profFrameMs += now - s_profLastPresent;
            ++s_profFrames;
        }
        s_profLastPresent = now;
        s_profOn = s_stat.frames + 60 >= every;
        s_profThread = std::this_thread::get_id();
    }
    if (s_stat.frames < every)
        return;
    VKLOG("%u frames: %.1f draws, %.1f passes, %.1f texture sets (%.1f reused), %.1f barriers, %.1f uploads a frame; %u pipelines "
          "new (%u in all); waited %.2f ms a frame; skipped %u draws; memory %llu MB buffers, %llu MB images\n",
          s_stat.frames, (double)s_stat.draws / s_stat.frames, (double)s_stat.passes / s_stat.frames,
          (double)s_stat.setAllocs / s_stat.frames, (double)s_stat.setReuses / s_stat.frames,
          (double)s_stat.barriers / s_stat.frames,
          (double)s_stat.uploads / s_stat.frames, s_stat.pipelines, s_totalPipelines, s_stat.waitMs / s_stat.frames,
          s_stat.skipped, (unsigned long long)(s_bytesBuffers >> 20), (unsigned long long)(s_bytesImages >> 20));
    if (s_profFrames) {
        const double frame = s_profFrameMs / s_profFrames, draws = s_profDrawMs / s_profFrames;
        VKLOG("last %u frames: %.1f ms a frame (%.0f fps), %.1f ms of it preparing draws on the render thread\n",
              s_profFrames, frame, frame > 0.0 ? 1000.0 / frame : 0.0, draws);
        double in = 0.0;
        for (double v : s_profMs)
            in += v;
        const double n = s_profFrames;
        VKLOG("  in the device a frame: draws %.1f, state and constants %.1f, targets and clears %.1f, locks %.1f, "
              "queries %.1f, present %.1f ms; the engine's own %.1f ms\n",
              s_profMs[NXVK_P_DRAW] / n, s_profMs[NXVK_P_STATE] / n, s_profMs[NXVK_P_TARGET] / n,
              s_profMs[NXVK_P_LOCK] / n, s_profMs[NXVK_P_QUERY] / n, s_profMs[NXVK_P_PRESENT] / n, frame - in / n);
    }
    for (double &v : s_profMs)
        v = 0.0;
    s_profFrames = 0;
    s_profFrameMs = s_profDrawMs = 0.0;
    if (s_occFlushWaits) {
        VKLOG("%u waits for the GPU to read an occlusion query\n", s_occFlushWaits);
        s_occFlushWaits = 0;
    }
    if (s_cachedPipes) {
        VKLOG("%u pipelines straight from the cache\n", s_cachedPipes);
        s_cachedPipes = 0;
    }
    if (s_slowPipes) {
        VKLOG("%u pipelines took over 30 ms to make%s\n", s_slowPipes, s_asyncPipes ? " (on the workers)" : "");
        s_slowPipes = 0;
    }
    // Saved while the workers are still busy too: Android often ends the app without running atexit, and a
    // session spent building pipelines then left nothing for the next run (the sky took several restarts).
    // At most once a minute: the cache grows to tens of MB (60 on an Adreno 830), and writing all of it every
    // ten seconds of a new map kept the storage and a core busy (and the driver's cache lock, which the
    // pipeline workers need) for the whole first minutes of play.
    static double s_lastCacheSave = -1e9;
    const double nowSave = nxVkNowMs();
    if (s_pipeCacheDirty && !s_pipeSaving && nowSave - s_lastCacheSave >= 60000.0) {
        s_pipeCacheDirty = false;
        s_lastCacheSave = nowSave;
        nxVkSavePipelineCacheAsync();
    }
    memset(&s_stat, 0, sizeof(s_stat));
}

// ---------------------------------------------------------------------------
// The overlay (T5_GL_HUD, from the launcher's Graphics overlay): one line at the top left of the screen,
//   Render Vulkan | CPU 13% | GPU 11% | RAM 449 MB | FPS 62
// drawn into the swap chain image after the back buffer is copied there, so at the screen's own resolution and
// in a smooth font (DejaVu Sans Mono Bold, nx_vk_hudfont.inc). frametimes (or full) adds a graph of the last
// frames under it, version/devinfo the GPU and driver. T5_GL_HUD_SCALE scales it.
// ---------------------------------------------------------------------------
#include "nx_vk_hudfont.inc"

static struct {
    bool parsed, on, graph, devinfo, failed;
    float scale;
    NxVkTexture *font;
    VkSampler sampler;
    VkDescriptorSetLayout setLayout;
    VkPipelineLayout layout;
    std::map<VkFormat, VkPipeline> pipes;
    std::vector<float> verts;
    float frameMs[160];
    unsigned frameNext;
    double lastMs, windowStart, cpuStart;
    unsigned windowFrames;
    double gpuSum;
    unsigned gpuCount;
    float fps, cpu, gpu, ramMb;
    char device[96];
} s_hud;

static void nxVkHudParse(void)
{
    s_hud.parsed = true;
    const char *items = getenv("T5_GL_HUD");
    if (!items || !items[0] || !strcmp(items, "0"))
        return;
    s_hud.on = true;
    const bool full = strstr(items, "full") != nullptr;
    s_hud.graph = full || strstr(items, "frametimes");
    s_hud.devinfo = full || strstr(items, "version") || strstr(items, "devinfo") || strstr(items, "api");
    s_hud.scale = 1.0f;
    if (const char *sc = getenv("T5_GL_HUD_SCALE"))
        s_hud.scale = (float)atof(sc);
    if (s_hud.scale < 0.25f || s_hud.scale > 4.0f)
        s_hud.scale = 1.0f;
    snprintf(s_hud.device, sizeof(s_hud.device), "%s  Vulkan %u.%u  driver %X", s_props.deviceName,
             VK_VERSION_MAJOR(s_props.apiVersion), VK_VERSION_MINOR(s_props.apiVersion), s_props.driverVersion);
}

static bool nxVkHudSpirv(const char *src, EShLanguage stage, std::vector<uint32_t> &spv)
{
    {
        std::lock_guard<std::mutex> g(s_spvMutex);
        if (!s_glslangReady) {
            glslang::InitializeProcess();
            s_glslangReady = true;
        }
    }
    glslang::TShader sh(stage);
    sh.setStrings(&src, 1);
    sh.setEnvInput(glslang::EShSourceGlsl, stage, glslang::EShClientVulkan, 100);
    sh.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
    sh.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
    const EShMessages msg = (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules);
    if (!sh.parse(GetDefaultResources(), 450, false, msg)) {
        VKLOG("overlay shader: %s\n", sh.getInfoLog());
        return false;
    }
    glslang::TProgram prog;
    prog.addShader(&sh);
    if (!prog.link(msg))
        return false;
    glslang::GlslangToSpv(*prog.getIntermediate(stage), spv);
    return !spv.empty();
}

static VkPipeline nxVkHudPipeline(VkFormat fmt)
{
    if (s_hud.failed)
        return VK_NULL_HANDLE;
    auto it = s_hud.pipes.find(fmt);
    if (it != s_hud.pipes.end())
        return it->second;
    if (!s_hud.font) {
        s_hud.font = nxVkTextureCreate(D3DRTYPE_TEXTURE, D3DFMT_A8, HUDF_W, HUDF_H, 1, 1, 1, 0, true);
        if (!s_hud.font->bits || !s_hud.font->image) {
            s_hud.failed = true;
            return VK_NULL_HANDLE;
        }
        memcpy(s_hud.font->bits[0], s_hudFontPixels, sizeof(s_hudFontPixels));
        VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        vkCreateSampler(s_dev, &si, nullptr, &s_hud.sampler);
        VkDescriptorSetLayoutBinding b = {};
        b.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b.descriptorCount = 1;
        b.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        li.bindingCount = 1;
        li.pBindings = &b;
        vkCreateDescriptorSetLayout(s_dev, &li, nullptr, &s_hud.setLayout);
        VkPushConstantRange pr = { VK_SHADER_STAGE_VERTEX_BIT, 0, 8 };
        VkPipelineLayoutCreateInfo pi = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        pi.setLayoutCount = 1;
        pi.pSetLayouts = &s_hud.setLayout;
        pi.pushConstantRangeCount = 1;
        pi.pPushConstantRanges = &pr;
        vkCreatePipelineLayout(s_dev, &pi, nullptr, &s_hud.layout);
    }
    static const char *vs =
        "#version 450\n"
        "layout(push_constant) uniform P { vec2 screen; } p;\n"
        "layout(location = 0) in vec2 pos;\n"
        "layout(location = 1) in vec2 uv;\n"
        "layout(location = 2) in vec4 col;\n"
        "layout(location = 0) out vec2 vUv;\n"
        "layout(location = 1) out vec4 vCol;\n"
        "void main() { vUv = uv; vCol = col; gl_Position = vec4(pos / p.screen * 2.0 - 1.0, 0.0, 1.0); }\n";
    static const char *fs =
        "#version 450\n"
        "layout(set = 0, binding = 0) uniform sampler2D font;\n"
        "layout(location = 0) in vec2 vUv;\n"
        "layout(location = 1) in vec4 vCol;\n"
        "layout(location = 0) out vec4 o;\n"
        "void main() { o = vec4(vCol.rgb, vCol.a * texture(font, vUv).a); }\n";
    std::vector<uint32_t> vspv, fspv;
    if (!nxVkHudSpirv(vs, EShLangVertex, vspv) || !nxVkHudSpirv(fs, EShLangFragment, fspv)) {
        s_hud.failed = true;
        return VK_NULL_HANDLE;
    }
    VkShaderModule mods[2] = {};
    for (int i = 0; i < 2; ++i) {
        VkShaderModuleCreateInfo ci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
        const std::vector<uint32_t> &code = i ? fspv : vspv;
        ci.codeSize = code.size() * 4;
        ci.pCode = code.data();
        vkCreateShaderModule(s_dev, &ci, nullptr, &mods[i]);
    }
    VkPipelineShaderStageCreateInfo st[2] = {};
    for (int i = 0; i < 2; ++i) {
        st[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        st[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        st[i].module = mods[i];
        st[i].pName = "main";
    }
    VkVertexInputBindingDescription bind = { 0, 32, VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription at[3] = { { 0, 0, VK_FORMAT_R32G32_SFLOAT, 0 },
                                                { 1, 0, VK_FORMAT_R32G32_SFLOAT, 8 },
                                                { 2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, 16 } };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &bind;
    vi.vertexAttributeDescriptionCount = 3;
    vi.pVertexAttributeDescriptions = at;
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    VkPipelineColorBlendAttachmentState cba = {};
    cba.blendEnable = VK_TRUE;
    cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.colorBlendOp = VK_BLEND_OP_ADD;
    cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.alphaBlendOp = VK_BLEND_OP_ADD;
    cba.colorWriteMask = 0xF;
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;
    const VkDynamicState dyn[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dy = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dy.dynamicStateCount = 2;
    dy.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo ci = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    ci.stageCount = 2;
    ci.pStages = st;
    ci.pVertexInputState = &vi;
    ci.pInputAssemblyState = &ia;
    ci.pViewportState = &vp;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    ci.pDepthStencilState = &ds;
    ci.pColorBlendState = &cb;
    ci.pDynamicState = &dy;
    ci.layout = s_hud.layout;
    ci.renderPass = nxVkRenderPass(fmt, VK_FORMAT_UNDEFINED, false, VK_ATTACHMENT_LOAD_OP_LOAD,
                                   VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_LOAD);
    VkPipeline pipe = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(s_dev, s_pipeCache, 1, &ci, nullptr, &pipe) != VK_SUCCESS)
        pipe = VK_NULL_HANDLE;
    vkDestroyShaderModule(s_dev, mods[0], nullptr);
    vkDestroyShaderModule(s_dev, mods[1], nullptr);
    if (!pipe)
        s_hud.failed = true;
    s_hud.pipes[fmt] = pipe;
    return pipe;
}

static void nxVkHudRect(float x0, float y0, float x1, float y1, const float col[4])
{
    // the solid cell, sampled in its middle
    const float u = ((HUDF_COUNT - 1) * HUDF_CELL_W + HUDF_CELL_W * 0.5f) / HUDF_W, v = 0.5f;
    const float q[6][2] = { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y0 }, { x1, y1 }, { x0, y1 } };
    for (auto &p : q)
        s_hud.verts.insert(s_hud.verts.end(), { p[0], p[1], u, v, col[0], col[1], col[2], col[3] });
}

// Text at (x, y) (its top), k = scale of the 28 px font; returns the x after it.
static float nxVkHudText(float x, float y, float k, const char *s, const float col[4])
{
    for (; *s; ++s, x += HUDF_ADVANCE * k) {
        int c = (unsigned char)*s;
        if (c <= 32 || c > 126)
            continue;
        const int cell = c - 32;
        const float x0 = x - HUDF_PAD * k, y0 = y - HUDF_PAD * k;
        const float x1 = x0 + HUDF_CELL_W * k, y1 = y0 + HUDF_CELL_H * k;
        const float u0 = (float)(cell * HUDF_CELL_W) / HUDF_W, u1 = (float)((cell + 1) * HUDF_CELL_W) / HUDF_W;
        const float q[6][4] = { { x0, y0, u0, 0.0f }, { x1, y0, u1, 0.0f }, { x1, y1, u1, 1.0f },
                                { x0, y0, u0, 0.0f }, { x1, y1, u1, 1.0f }, { x0, y1, u0, 1.0f } };
        for (auto &p : q)
            s_hud.verts.insert(s_hud.verts.end(), { p[0], p[1], p[2], p[3], col[0], col[1], col[2], col[3] });
    }
    return x;
}

static double nxVkProcessCpuMs(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static float nxVkRssMb(void)
{
    long pages = 0, rss = 0;
    if (FILE *f = fopen("/proc/self/statm", "r")) {
        if (fscanf(f, "%ld %ld", &pages, &rss) != 2)
            rss = 0;
        fclose(f);
    }
    return (float)((double)rss * (double)sysconf(_SC_PAGESIZE) / (1024.0 * 1024.0));
}

// The numbers, then the quads for a screen of sw x sh.
static bool nxVkHudBuild(float sw, float sh)
{
    const double now = nxVkNowMs();
    if (s_hud.lastMs > 0.0)
        s_hud.frameMs[s_hud.frameNext++ % 160] = (float)(now - s_hud.lastMs);
    s_hud.lastMs = now;
    if (s_gpuLastMs > 0.0) {
        s_hud.gpuSum += s_gpuLastMs;
        ++s_hud.gpuCount;
    }
    if (s_hud.windowStart <= 0.0) {
        s_hud.windowStart = now;
        s_hud.cpuStart = nxVkProcessCpuMs();
        s_hud.ramMb = nxVkRssMb();
    }
    ++s_hud.windowFrames;
    const double win = now - s_hud.windowStart;
    if (win >= 500.0) {
        const double cpuNow = nxVkProcessCpuMs();
        const long cores = std::max(1L, sysconf(_SC_NPROCESSORS_ONLN));
        s_hud.fps = (float)(s_hud.windowFrames * 1000.0 / win);
        s_hud.cpu = (float)std::min(100.0, (cpuNow - s_hud.cpuStart) / win / cores * 100.0);
        const double frameAvg = win / s_hud.windowFrames;
        s_hud.gpu = s_hud.gpuCount ? (float)std::min(100.0, s_hud.gpuSum / s_hud.gpuCount / frameAvg * 100.0) : 0.0f;
        // The kernel driver's busy figure when the device shows it (t5_android.cpp): the same measure under
        // every renderer, where the timestamps above count the frame's span, idle gaps on the GPU included.
        if (T5_GpuBusy && T5_GpuBusy() >= 0.0f)
            s_hud.gpu = T5_GpuBusy();
        s_hud.ramMb = nxVkRssMb();
        s_hud.windowStart = now;
        s_hud.cpuStart = cpuNow;
        s_hud.windowFrames = 0;
        s_hud.gpuSum = 0.0;
        s_hud.gpuCount = 0;
    }

    const float k = std::max(0.5f, sh / 1080.0f * 0.9f * s_hud.scale);
    const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f }, sep[4] = { 0.55f, 0.55f, 0.6f, 1.0f };
    const float cRender[4] = { 0.72f, 0.58f, 1.0f, 1.0f }, cCpu[4] = { 0.45f, 0.72f, 1.0f, 1.0f };
    const float cGpu[4] = { 1.0f, 0.42f, 0.42f, 1.0f }, cRam[4] = { 0.62f, 0.95f, 0.45f, 1.0f };
    const float cFps[4] = { 1.0f, 0.86f, 0.35f, 1.0f }, panel[4] = { 0.0f, 0.0f, 0.0f, 0.5f };
    const float green[4] = { 0.45f, 0.95f, 0.45f, 0.9f }, red[4] = { 1.0f, 0.35f, 0.3f, 0.9f };
    const float lineH = (HUDF_CELL_H - 2 * HUDF_PAD) * k;
    const float padX = 10.0f * k, padY = 4.0f * k;
    const float x0 = 0.04f * sh, y0 = 0.0f;
    std::vector<float> text;
    s_hud.verts.clear();
    float x = x0 + padX, y = y0 + padY;
    char buf[64];
    struct Seg { const char *label; const float *col; };
    auto field = [&](const char *label, const float *lc, const char *value, bool last) {
        x = nxVkHudText(x, y, k, label, lc);
        x = nxVkHudText(x, y, k, " ", white);
        x = nxVkHudText(x, y, k, value, white);
        if (!last)
            x = nxVkHudText(x, y, k, " | ", sep);
    };
    field("Render", cRender, "Vulkan", false);
    snprintf(buf, sizeof(buf), "%.0f%%", s_hud.cpu);
    field("CPU", cCpu, buf, false);
    snprintf(buf, sizeof(buf), "%.0f%%", s_hud.gpu);
    field("GPU", cGpu, buf, false);
    snprintf(buf, sizeof(buf), "%.0f MB", s_hud.ramMb);
    field("RAM", cRam, buf, false);
    snprintf(buf, sizeof(buf), "%.0f", s_hud.fps);
    field("FPS", cFps, buf, true);
    float w = x - x0 + padX;
    y += lineH;
    if (s_hud.devinfo) {
        y += padY;
        const float xe = nxVkHudText(x0 + padX, y, k * 0.75f, s_hud.device, sep);
        w = std::max(w, xe - x0 + padX);
        y += lineH * 0.75f;
    }
    if (s_hud.graph) {
        y += padY;
        const float gh = lineH * 1.6f, bw = std::max(1.0f, 2.0f * k);
        const unsigned count = std::min<unsigned>(s_hud.frameNext, 160);
        float maxMs = 33.4f;
        for (unsigned i = 0; i < count; ++i)
            maxMs = std::max(maxMs, s_hud.frameMs[i]);
        for (unsigned i = 0; i < count; ++i) {
            const float ms = s_hud.frameMs[(s_hud.frameNext - count + i) % 160];
            const float hgt = std::max(1.0f, gh * ms / maxMs);
            nxVkHudRect(x0 + padX + i * bw, y + gh - hgt, x0 + padX + (i + 1) * bw - (bw > 2 ? 1 : 0), y + gh,
                        ms > 34.0f ? red : green);
        }
        w = std::max(w, padX * 2 + 160 * bw);
        y += gh;
    }
    y += padY;
    text.swap(s_hud.verts);
    nxVkHudRect(x0, y0, x0 + w, y, panel);
    s_hud.verts.insert(s_hud.verts.end(), text.begin(), text.end());
    (void)sw;
    return !s_hud.verts.empty();
}

// Into `view` (an image in COLOR_ATTACHMENT_OPTIMAL), in its own pass. The engine's bindings are forgotten after.
static void nxVkHudRecord(VkImageView view, VkFormat fmt, uint32_t w, uint32_t h)
{
    VkPipeline pipe = nxVkHudPipeline(fmt);
    if (!pipe || !nxVkHudBuild((float)w, (float)h))
        return;
    if (s_hud.font->anyDirty)
        nxVkUploadTexture(s_hud.font);
    NxVkRingSlice sl;
    const VkDeviceSize bytes = s_hud.verts.size() * sizeof(float);
    if (!nxVkRingAlloc(bytes, 16, 0, &sl))
        return;
    memcpy(sl.ptr, s_hud.verts.data(), (size_t)bytes);
    NxVkFrame &f = nxVkCur();
    VkDescriptorSet set = VK_NULL_HANDLE;
    for (int tries = 0; tries < 3 && !set; ++tries) {
        if (f.texPoolCur == f.texPools.size()) {
            VkDescriptorPool pool = nxVkNewTexPool();
            if (!pool)
                break;
            f.texPools.push_back(pool);
        }
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        ai.descriptorPool = f.texPools[f.texPoolCur];
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &s_hud.setLayout;
        if (vkAllocateDescriptorSets(s_dev, &ai, &set) != VK_SUCCESS) {
            set = VK_NULL_HANDLE;
            ++f.texPoolCur;
        }
    }
    if (!set)
        return;
    VkDescriptorImageInfo ii = { s_hud.sampler, s_hud.font->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wr = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
    wr.dstSet = set;
    wr.descriptorCount = 1;
    wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wr.pImageInfo = &ii;
    vkUpdateDescriptorSets(s_dev, 1, &wr, 0, nullptr);

    VkCommandBuffer cmd = nxVkCmd();
    VkRenderPass rp = nxVkRenderPass(fmt, VK_FORMAT_UNDEFINED, false, VK_ATTACHMENT_LOAD_OP_LOAD,
                                     VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_LOAD);
    NxVkFbKey fk;
    memset(&fk, 0, sizeof(fk));
    fk.c = view;
    fk.w = w;
    fk.h = h;
    fk.rp = rp;
    VkFramebuffer fb;
    auto it = s_framebuffers.find(fk);
    if (it != s_framebuffers.end()) {
        fb = it->second;
    } else {
        VkFramebufferCreateInfo fi = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        fi.renderPass = rp;
        fi.attachmentCount = 1;
        fi.pAttachments = &view;
        fi.width = w;
        fi.height = h;
        fi.layers = 1;
        if (vkCreateFramebuffer(s_dev, &fi, nullptr, &fb) != VK_SUCCESS)
            return;
        s_framebuffers[fk] = fb;
    }
    VkRenderPassBeginInfo bi = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    bi.renderPass = rp;
    bi.framebuffer = fb;
    bi.renderArea = { { 0, 0 }, { w, h } };
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s_hud.layout, 0, 1, &set, 0, nullptr);
    const float screen[2] = { (float)w, (float)h };
    vkCmdPushConstants(cmd, s_hud.layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 8, screen);
    VkViewport v = { 0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f };
    vkCmdSetViewport(cmd, 0, 1, &v);
    VkRect2D sc = { { 0, 0 }, { w, h } };
    vkCmdSetScissor(cmd, 0, 1, &sc);
    vkCmdBindVertexBuffers(cmd, 0, 1, &sl.buf, &sl.off);
    vkCmdDraw(cmd, (uint32_t)(s_hud.verts.size() / 8), 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    s_hud.font->lastUse = s_serial;
    nxVkForgetBindings();
}

static bool nxVkHudOn(void)
{
    if (!s_hud.parsed)
        nxVkHudParse();
    return s_hud.on && !s_hud.failed;
}

// Headless (the test harness): into the back buffer.
static void nxVkHudDraw(NxVkSurface *bb)
{
    if (s_surface || !nxVkHudOn() || !bb || !bb->owner || !bb->owner->image)
        return;
    NxVkTexture *t = bb->owner;
    nxVkEndPass();
    nxVkTransition(t, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    nxVkHudRecord(nxVkAttachView(t, bb->face, bb->level), t->vf.fmt, bb->width, bb->height);
    t->lastUse = s_serial;
}

static HRESULT nxVkPresent(DWORD flags)
{
    NXVK_PROF(NXVK_P_PRESENT);
    s_bbFresh = true;   // see nxVkBeginPass (set first: Present's own passes don't touch the game's back buffer)
    if (s_vkFailed)
        return D3D_OK;
    ++s_presents;
    const bool immediate = (flags & D3DPRESENT_FORCEIMMEDIATE) != 0 || s_swapImmediate;
    nxVkEndPass();
    NxVkSurface *bb = s_device.backBuffer;
    s_lastDraws = s_frameDraws;
    s_lastPasses = s_framePasses;
    s_frameDraws = s_framePasses = 0;
    if (bb)
        nxVkBbDiagFrame(bb->width, bb->height, s_swapExtent.width, s_swapExtent.height);
    nxVkHudDraw(bb);
    NxVkFrame &f = nxVkCur();
    bool presented = false;
    uint32_t image = 0;
#ifdef __ANDROID__
    const bool windowReady = nxVkWindowReady();
#else
    const bool windowReady = true;
#endif
    if (windowReady && s_surface && s_swapchain && bb && bb->owner && bb->owner->image) {
        VkResult r = vkAcquireNextImageKHR(s_dev, s_swapchain, UINT64_MAX, f.acquired, VK_NULL_HANDLE, &image);
#ifdef __ANDROID__
        if (r == VK_ERROR_SURFACE_LOST_KHR)
            s_surfaceLost = true;   // made again at the next present
#endif
        if (r == VK_ERROR_OUT_OF_DATE_KHR) {
            vkDeviceWaitIdle(s_dev);
            nxVkCreateSwapchain();
        } else if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) {
            NxVkTexture *t = bb->owner;
            VkCommandBuffer cb = nxVkCmd();
            nxVkTransition(t, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            {
                // After the acquire semaphore, which the submit waits for at the transfer stage: the barrier's
                // source stage has to be that one for the layout change to come after it.
                VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
                b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.image = s_swapImages[image];
                b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                                     0, nullptr, 1, &b);
            }
            if (s_swapBlitOk) {
                VkImageBlit bl = {};
                bl.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                bl.srcOffsets[1] = { (int32_t)bb->width, (int32_t)bb->height, 1 };
                bl.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
                bl.dstOffsets[1] = { (int32_t)s_swapExtent.width, (int32_t)s_swapExtent.height, 1 };
                vkCmdBlitImage(cb, t->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s_swapImages[image],
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bl, VK_FILTER_LINEAR);
            }
            VkImageLayout last = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            if (nxVkHudOn() && image < s_swapViews.size() && s_swapViews[image]) {
                nxVkBarrierImage(cb, s_swapImages[image], VK_IMAGE_ASPECT_COLOR_BIT, last,
                                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                nxVkHudRecord(s_swapViews[image], s_swapFormat, s_swapExtent.width, s_swapExtent.height);
                last = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }
            nxVkBarrierImage(cb, s_swapImages[image], VK_IMAGE_ASPECT_COLOR_BIT, last, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
            t->lastUse = s_serial;
            presented = true;
        }
    }
    VkSemaphore rendered = f.rendered;
    nxVkSubmit(presented ? f.acquired : VK_NULL_HANDLE, presented ? rendered : VK_NULL_HANDLE);
    if (s_capState == 1) {
        vkQueueWaitIdle(s_queue);
        nxVkCapWrite();
        s_capState = 2;
    } else if (s_capState == 0 && s_capAtMs > 0.0 && nxVkNowMs() - s_startMs >= s_capAtMs) {
        s_capState = 1;   // the next frame
    }
    if (presented) {
        VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &rendered;
        pi.swapchainCount = 1;
        pi.pSwapchains = &s_swapchain;
        pi.pImageIndices = &image;
        VkResult r = vkQueuePresentKHR(s_queue, &pi);
#ifdef __ANDROID__
        if (r == VK_ERROR_SURFACE_LOST_KHR)
            s_surfaceLost = true;
#endif
        if (r == VK_ERROR_OUT_OF_DATE_KHR) {
            vkDeviceWaitIdle(s_dev);
            nxVkCreateSwapchain();
        }
    }
    if (immediate != s_swapImmediate && s_swapchain) {
        s_swapImmediate = immediate;
        vkDeviceWaitIdle(s_dev);
        nxVkCreateSwapchain();
    }
    nxVkReport();
    return D3D_OK;
}

HRESULT IDirect3DSwapChain9::Present(const RECT *, const RECT *, HWND, const void *, DWORD flags)
{
    return nxVkPresent(flags);
}
HRESULT IDirect3DSwapChain9::GetBackBuffer(UINT, D3DBACKBUFFER_TYPE, IDirect3DSurface9 **surface)
{
    ++s_device.backBuffer->obj.refs;
    *surface = (IDirect3DSurface9 *)s_device.backBuffer;
    return D3D_OK;
}

// ---------------------------------------------------------------------------
// Surfaces, textures, buffers
// ---------------------------------------------------------------------------
static void *nxVkLockPtr(void *base, D3DFORMAT fmt, UINT pitch, const RECT *rect)
{
    if (!rect)
        return base;
    if (nxVkIsDXT(fmt)) {
        const UINT bs = fmt == D3DFMT_DXT1 ? 8 : 16;
        return (BYTE *)base + (rect->top / 4) * pitch + (rect->left / 4) * bs;
    }
    return (BYTE *)base + rect->top * pitch + rect->left * nxVkBytesPerPixel(fmt);
}

// The CPU copy of one level, made on demand for a target (whose pixels live on the GPU).
static void *nxVkLevelBits(NxVkTexture *t, UINT face, UINT level)
{
    const UINT n = t->faces * t->levels, i = face * t->levels + level;
    if (i >= n)
        return nullptr;
    if (!t->bits)
        t->bits = (void **)calloc(n, sizeof(void *));
    if (!t->bits[i]) {
        UINT pitch, size;
        nxVkLevelLayout(t->format, nxVkMip(t->width, level), nxVkMip(t->height, level), &pitch, &size);
        t->bits[i] = calloc(1, (size_t)(size ? size : 16) * nxVkMip(t->depth, level));
    }
    return t->bits[i];
}

static void nxVkMarkDirty(NxVkTexture *t, UINT face, UINT level)
{
    if (t->usage)
        return;   // a target: the GPU's copy is the real one
    UINT i = face * t->levels + level;
    if (i < t->dirty.size())
        t->dirty[i] = 1;
    t->anyDirty = true;
    ++t->gen;
}

HRESULT IDirect3DSurface9::LockRect(D3DLOCKED_RECT *lr, const RECT *rect, DWORD)
{
    NXVK_PROF(NXVK_P_LOCK);
    NxVkSurface *s = (NxVkSurface *)this;
    void *base = s->owner ? nxVkLevelBits(s->owner, s->face, s->level) : s->bits;
    if (!base)
        return D3DERR_INVALIDCALL;
    lr->Pitch = (INT)s->pitch;
    lr->pBits = nxVkLockPtr(base, s->format, s->pitch, rect);
    return D3D_OK;
}
HRESULT IDirect3DSurface9::UnlockRect()
{
    NXVK_PROF(NXVK_P_LOCK);
    NxVkSurface *s = (NxVkSurface *)this;
    if (s->owner)
        nxVkMarkDirty(s->owner, s->face, s->level);
    return D3D_OK;
}
HRESULT IDirect3DSurface9::GetDesc(D3DSURFACE_DESC *d)
{
    NxVkSurface *s = (NxVkSurface *)this;
    memset(d, 0, sizeof(*d));
    d->Format = s->format;
    d->Type = D3DRTYPE_SURFACE;
    d->Usage = s->usage;
    d->Pool = D3DPOOL_DEFAULT;
    d->Width = s->width;
    d->Height = s->height;
    return D3D_OK;
}
DWORD IDirect3DBaseTexture9::GetLevelCount() { return ((NxVkTexture *)this)->levels; }

static HRESULT nxVkLockLevel(NxVkTexture *t, UINT face, UINT level, D3DLOCKED_RECT *lr, const RECT *rect)
{
    if (level >= t->levels)
        return D3DERR_INVALIDCALL;
    void *base = nxVkLevelBits(t, face, level);
    UINT pitch, size;
    nxVkLevelLayout(t->format, nxVkMip(t->width, level), nxVkMip(t->height, level), &pitch, &size);
    lr->Pitch = (INT)pitch;
    lr->pBits = nxVkLockPtr(base, t->format, pitch, rect);
    return D3D_OK;
}
static void nxVkLevelDesc(NxVkTexture *t, UINT level, D3DSURFACE_DESC *d)
{
    memset(d, 0, sizeof(*d));
    d->Format = t->format;
    d->Type = D3DRTYPE_SURFACE;
    d->Usage = t->usage;
    d->Pool = t->usage ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED;
    d->Width = nxVkMip(t->width, level);
    d->Height = nxVkMip(t->height, level);
}

HRESULT IDirect3DTexture9::LockRect(UINT level, D3DLOCKED_RECT *lr, const RECT *rect, DWORD)
{
    NXVK_PROF(NXVK_P_LOCK);
    return nxVkLockLevel((NxVkTexture *)this, 0, level, lr, rect);
}
HRESULT IDirect3DTexture9::UnlockRect(UINT level)
{
    NXVK_PROF(NXVK_P_LOCK);
    nxVkMarkDirty((NxVkTexture *)this, 0, level);
    return D3D_OK;
}
HRESULT IDirect3DTexture9::GetSurfaceLevel(UINT level, IDirect3DSurface9 **surface)
{
    *surface = (IDirect3DSurface9 *)nxVkTextureSurface((NxVkTexture *)this, 0, level);
    return D3D_OK;
}
HRESULT IDirect3DTexture9::GetLevelDesc(UINT level, D3DSURFACE_DESC *d)
{
    nxVkLevelDesc((NxVkTexture *)this, level, d);
    return D3D_OK;
}
HRESULT IDirect3DTexture9::AddDirtyRect(const RECT *)
{
    NxVkTexture *t = (NxVkTexture *)this;
    for (UINT l = 0; l < t->levels; ++l)
        nxVkMarkDirty(t, 0, l);
    return D3D_OK;
}
HRESULT IDirect3DCubeTexture9::LockRect(D3DCUBEMAP_FACES face, UINT level, D3DLOCKED_RECT *lr, const RECT *rect, DWORD)
{
    return nxVkLockLevel((NxVkTexture *)this, (UINT)face, level, lr, rect);
}
HRESULT IDirect3DCubeTexture9::UnlockRect(D3DCUBEMAP_FACES face, UINT level)
{
    nxVkMarkDirty((NxVkTexture *)this, (UINT)face, level);
    return D3D_OK;
}
HRESULT IDirect3DCubeTexture9::GetLevelDesc(UINT level, D3DSURFACE_DESC *d)
{
    nxVkLevelDesc((NxVkTexture *)this, level, d);
    return D3D_OK;
}
HRESULT IDirect3DCubeTexture9::GetCubeMapSurface(D3DCUBEMAP_FACES face, UINT level, IDirect3DSurface9 **surface)
{
    *surface = (IDirect3DSurface9 *)nxVkTextureSurface((NxVkTexture *)this, (UINT)face, level);
    return D3D_OK;
}
HRESULT IDirect3DVolumeTexture9::LockBox(UINT level, D3DLOCKED_BOX *lb, const D3DBOX *, DWORD)
{
    NxVkTexture *t = (NxVkTexture *)this;
    if (level >= t->levels)
        return D3DERR_INVALIDCALL;
    UINT pitch, size;
    nxVkLevelLayout(t->format, nxVkMip(t->width, level), nxVkMip(t->height, level), &pitch, &size);
    lb->RowPitch = (INT)pitch;
    lb->SlicePitch = (INT)size;
    lb->pBits = nxVkLevelBits(t, 0, level);
    return D3D_OK;
}
HRESULT IDirect3DVolumeTexture9::UnlockBox(UINT level)
{
    nxVkMarkDirty((NxVkTexture *)this, 0, level);
    return D3D_OK;
}
HRESULT IDirect3DVolumeTexture9::GetLevelDesc(UINT level, D3DVOLUME_DESC *d)
{
    NxVkTexture *t = (NxVkTexture *)this;
    memset(d, 0, sizeof(*d));
    d->Format = t->format;
    d->Type = D3DRTYPE_VOLUME;
    d->Pool = D3DPOOL_MANAGED;
    d->Width = nxVkMip(t->width, level);
    d->Height = nxVkMip(t->height, level);
    d->Depth = nxVkMip(t->depth, level);
    return D3D_OK;
}

// A lock that could write bytes the GPU has yet to read moves the buffer to fresh memory first: DISCARD gets it
// empty, a plain lock gets a copy of what it held. NOOVERWRITE and READONLY write in place, as D3D9 promises.
static HRESULT nxVkBufferLock(NxVkBuffer *b, UINT offset, UINT size, void **data, DWORD flags)
{
    if (!b->mem) {
        *data = nullptr;
        return D3DERR_INVALIDCALL;
    }
    const bool inUse = b->lastUse > s_completed;
    if (inUse && !(flags & (D3DLOCK_NOOVERWRITE | D3DLOCK_READONLY))) {
        NxVkAlloc fresh;
        if (nxVkArenaAlloc(&s_bufArena, b->length ? b->length : 16, 256, &fresh)) {
            if (!(flags & D3DLOCK_DISCARD))
                memcpy(fresh.ptr(), b->mem.ptr(), b->length);
            NxVkAlloc old = b->mem;
            nxVkDefer(b->lastUse, [old] { nxVkArenaFree(old); });
            b->mem = fresh;
            b->lastUse = 0;
            ++b->moves;
        }
    }
    if (offset > b->length)
        offset = 0;
    (void)size;
    *data = b->mem.ptr() + offset;
    return D3D_OK;
}

HRESULT IDirect3DVertexBuffer9::Lock(UINT offset, UINT size, void **data, DWORD flags)
{
    NXVK_PROF(NXVK_P_LOCK);
    return nxVkBufferLock((NxVkBuffer *)this, offset, size, data, flags);
}
HRESULT IDirect3DVertexBuffer9::Unlock() { return D3D_OK; }
HRESULT IDirect3DVertexBuffer9::GetDesc(D3DVERTEXBUFFER_DESC *d)
{
    NxVkBuffer *b = (NxVkBuffer *)this;
    memset(d, 0, sizeof(*d));
    d->Format = D3DFMT_VERTEXDATA;
    d->Type = D3DRTYPE_VERTEXBUFFER;
    d->Usage = b->usage;
    d->Size = b->length;
    return D3D_OK;
}
HRESULT IDirect3DIndexBuffer9::Lock(UINT offset, UINT size, void **data, DWORD flags)
{
    NXVK_PROF(NXVK_P_LOCK);
    return nxVkBufferLock((NxVkBuffer *)this, offset, size, data, flags);
}
HRESULT IDirect3DIndexBuffer9::Unlock() { return D3D_OK; }
HRESULT IDirect3DIndexBuffer9::GetDesc(D3DINDEXBUFFER_DESC *d)
{
    NxVkBuffer *b = (NxVkBuffer *)this;
    memset(d, 0, sizeof(*d));
    d->Format = b->format;
    d->Type = D3DRTYPE_INDEXBUFFER;
    d->Usage = b->usage;
    d->Size = b->length;
    return D3D_OK;
}
HRESULT IDirect3DVertexDeclaration9::GetDeclaration(D3DVERTEXELEMENT9 *decl, UINT *n)
{
    NxVkDecl *d = (NxVkDecl *)this;
    if (decl) memcpy(decl, d->el, d->count * sizeof(D3DVERTEXELEMENT9));
    if (n) *n = d->count;
    return D3D_OK;
}
HRESULT IDirect3DQuery9::Issue(DWORD flags)
{
    NXVK_PROF(NXVK_P_QUERY);
    NxVkQuery *q = (NxVkQuery *)this;
    if (q->type != D3DQUERYTYPE_OCCLUSION || !s_occPool)
        return D3D_OK;
    if (flags & D3DISSUE_BEGIN) {
        if (s_occActive && s_occActive != q) {   // D3D9 has one occlusion query running at a time
            nxVkOccClose();
            s_occActive->state = 2;
            s_occActive->serial = s_serial;
            s_occActive->frame = s_frameIdx;
            nxVkCur().queries.push_back(s_occActive);
        }
        // issued again before its last count was read (GetData gave the older one): that count still arrives
        if (q->state == 2 && !q->slots.empty()) {
            if (q->serial <= s_completed)
                nxVkOccRead(q);
            else if (q->serial < s_serial)
                s_frames[q->frame].occOld.emplace_back(q, std::move(q->slots));
        }
        nxVkOccForget(q);
        q->slots.clear();
        q->state = 1;
        s_occActive = q;
        if (s_pass.active)
            nxVkOccOpen();
    } else if (flags & D3DISSUE_END) {
        if (s_occActive == q) {
            nxVkOccClose();
            s_occActive = nullptr;
        }
        if (q->state == 1) {
            q->state = 2;
            q->serial = s_serial;
            q->frame = s_frameIdx;
            nxVkCur().queries.push_back(q);
        }
    }
    return D3D_OK;
}
// Events and timestamps complete at once; occlusion queries count the samples drawn between BEGIN and END.
HRESULT IDirect3DQuery9::GetData(void *data, DWORD size, DWORD flags)
{
    NXVK_PROF(NXVK_P_QUERY);
    NxVkQuery *q = (NxVkQuery *)this;
    if (q->type == D3DQUERYTYPE_OCCLUSION && s_occPool) {
        if (q->state == 1)
            return S_FALSE;
        if (q->state == 2) {
            if (q->serial >= s_serial) {   // still being recorded
                if (!(flags & D3DGETDATA_FLUSH))
                    return S_FALSE;
                // Split-screen reads queries in the frame that issued them, with FLUSH: a wait for the GPU each
                // time, 4-5 ms a frame. Give the last count, as for a frame in flight; wait only for a query that
                // never counted (the start-up calibration).
                if (q->counted) {
                    if (data && size >= sizeof(DWORD))
                        *(DWORD *)data = q->result;
                    return S_OK;
                }
                ++s_occFlushWaits;
                nxVkFlushAndWait();
            } else if (q->serial > s_completed) {
                // A frame the GPU has not finished. The game spins on GetData until it has a result (coronas, the
                // sun), so waiting here made the CPU wait for the GPU every frame: 0.22 lost 20-30% on fast GPUs.
                // Give the last count instead, a frame or two old; the glow fades over several frames anyway.
                NxVkFrame &f = s_frames[q->frame];
                if (vkGetFenceStatus(s_dev, f.fence) != VK_SUCCESS) {
                    if (data && size >= sizeof(DWORD))
                        *(DWORD *)data = q->result;
                    return S_OK;
                }
            }
            nxVkOccRead(q);
        }
        if (data && size >= sizeof(DWORD))
            *(DWORD *)data = q->result;
        return S_OK;
    }
    if (data && size) {
        memset(data, 0, size);
        if (q->type == D3DQUERYTYPE_EVENT && size >= sizeof(BOOL))
            *(BOOL *)data = TRUE;
    }
    return S_OK;
}
DWORD IDirect3DQuery9::GetDataSize()
{
    NxVkQuery *q = (NxVkQuery *)this;
    return q->type == D3DQUERYTYPE_TIMESTAMP || q->type == (D3DQUERYTYPE)NXVK_QUERY_TIMESTAMPFREQ ? 8 : 4;
}

// ===========================================================================
// Entry points for the D3D9 bridge (d3d9_bridge.cpp) and the engine
// ===========================================================================
static IDirect3D9 *nxVkDirect3DCreate9(void)
{
    s_d3d.obj.refs = 1;
    s_d3d.obj.kind = K_D3D;
    return (IDirect3D9 *)&s_d3d;
}

extern "C" void *T5VK_Direct3DCreate9(unsigned) { return nxVkDirect3DCreate9(); }
extern "C" unsigned int t5vk_AddRef(void *self)
{
    NxVkLock lock;
    return ((IUnknown9Like *)self)->AddRef();
}
extern "C" unsigned int t5vk_Release(void *self)
{
    NxVkLock lock;
    return ((IUnknown9Like *)self)->Release();
}
extern "C" void t5vk_HoldDeviceLock(bool hold)
{
    if (hold)
        s_vkMutex.lock();
    else
        s_vkMutex.unlock();
}
extern "C" bool t5vk_IsTexture(const void *p)
{
    NxVkLock lock;
    return s_allTextures.count((NxVkTexture *)p) != 0;
}

#include "d3d9_vk_thunks.inc"

} // namespace t5vk
