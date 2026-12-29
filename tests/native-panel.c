/* RG28XX: the display controller and Mali are different DRM devices.
 * A single SDL window presents via GPU readback to the 270-degree panel. */
#define _GNU_SOURCE
#include <SDL3/SDL.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

enum { W = 320, H = 240 };
static SDL_GPUDevice *gpu;
static SDL_GPUTexture *target;
static SDL_GPUTransferBuffer *readback;
static SDL_GPUCommandBuffer *present;
static Uint32 *panel;
static size_t stride, length;
static unsigned frames;
static Uint64 start;
void native_pad(void);
void volume_keys(Uint32 *, int, int);

SDL_GPUTextureFormat SDL_GetGPUSwapchainTextureFormat(SDL_GPUDevice *d, SDL_Window *w)
{
    return SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
}
bool SDL_WindowSupportsGPUPresentMode(SDL_GPUDevice *d, SDL_Window *w, SDL_GPUPresentMode p)
{
    return p == SDL_GPU_PRESENTMODE_VSYNC;
}
bool SDL_WindowSupportsGPUSwapchainComposition(SDL_GPUDevice *d, SDL_Window *w, SDL_GPUSwapchainComposition c)
{
    return c == SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
}
bool SDL_SetGPUSwapchainParameters(SDL_GPUDevice *d, SDL_Window *w, SDL_GPUSwapchainComposition c, SDL_GPUPresentMode p)
{
    return c == SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
}
bool SDL_WaitForGPUSwapchain(SDL_GPUDevice *d, SDL_Window *w)
{
    return d == gpu;
}

bool SDL_ClaimWindowForGPUDevice(SDL_GPUDevice *d, SDL_Window *w)
{
    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    int fd = open("/dev/fb0", O_RDWR);
    if (fd < 0 || ioctl(fd, FBIOGET_VSCREENINFO, &var) || ioctl(fd, FBIOGET_FSCREENINFO, &fix) || var.xres != H * 2 ||
        var.yres != W * 2 || var.bits_per_pixel != 32 || var.yoffset || var.xoffset || fix.line_length < var.xres * 4 ||
        fix.smem_len < fix.line_length * var.yres) {
        if (fd >= 0)
            close(fd);
        return SDL_SetError("Unexpected RG28XX framebuffer");
    }
    stride = fix.line_length / 4;
    length = fix.line_length * var.yres;
    panel = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (panel == MAP_FAILED)
        return SDL_SetError("Cannot map panel");
    gpu = d;
    native_pad();
    SDL_GPUTextureCreateInfo tex = {.type = SDL_GPU_TEXTURETYPE_2D,
                                    .format = SDL_GetGPUSwapchainTextureFormat(d, w),
                                    .usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER,
                                    .width = W,
                                    .height = H,
                                    .layer_count_or_depth = 1,
                                    .num_levels = 1,
                                    .sample_count = SDL_GPU_SAMPLECOUNT_1};
    target = SDL_CreateGPUTexture(d, &tex);
    SDL_GPUTransferBufferCreateInfo buf = {.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, .size = W * H * 4};
    readback = SDL_CreateGPUTransferBuffer(d, &buf);
    start = SDL_GetTicks();
    return target && readback;
}

bool SDL_WaitAndAcquireGPUSwapchainTexture(SDL_GPUCommandBuffer *cmd, SDL_Window *win, SDL_GPUTexture **out, Uint32 *w,
                                           Uint32 *h)
{
    present = cmd;
    *out = target;
    if (w)
        *w = W;
    if (h)
        *h = H;
    return target != NULL;
}

static SDL_GPUFence *pending;

static bool flush_panel(void)
{
    if (!pending)
        return true;
    static Uint64 wait_ns, copy_ns;
    Uint64 before = SDL_GetTicksNS();
    if (!SDL_WaitForGPUFences(gpu, true, &pending, 1))
        return false;
    SDL_ReleaseGPUFence(gpu, pending);
    pending = NULL;
    Uint64 ready = SDL_GetTicksNS();
    wait_ns += ready - before;
    const Uint32 *mapped = SDL_MapGPUTransferBuffer(gpu, readback, false);
    if (!mapped)
        return false;
    /* Both mappings can be uncached. Read the download once in bus order,
     * transpose in cached RAM, and never read back from the display. */
    static Uint32 pixels[H * W];
    SDL_memcpy(pixels, mapped, sizeof pixels);
    SDL_UnmapGPUTransferBuffer(gpu, readback);
    volume_keys(pixels, W, H);
    Uint32 line[2 * H];
    for (unsigned x = 0; x < W; x++) {
        Uint32 *row = panel + (W - 1 - x) * 2 * stride;
        for (unsigned y = 0; y < H; y++)
            line[2 * y] = line[2 * y + 1] = pixels[y * W + x];
        SDL_memcpy(row, line, sizeof line);
        SDL_memcpy(row + stride, line, sizeof line);
    }
    copy_ns += SDL_GetTicksNS() - ready;
    if (++frames <= 3 || frames % 30 == 0) {
        Uint32 hash = 2166136261u, lit = 0;
        for (unsigned i = 0; i < W * H; i += 17) {
            hash = (hash ^ pixels[i]) * 16777619u;
            lit += !!(pixels[i] & 0xffffff);
        }
        fprintf(stderr, "panel %u after %llu ms, hash=%08x lit=%u\n", frames,
                (unsigned long long)(SDL_GetTicks() - start), hash, lit);
        if (lit > 100 && hash != 0xa5c16efbU) {
            Uint64 elapsed = SDL_GetTicks() - start;
            const char *path = "/tmp/frame.bgra";
            static int sample;
            if (getenv("ONECART_RACE") && elapsed >= 125000 && !sample) {
                path = "/tmp/early.bgra";
                ++sample;
            } else if (elapsed >= 155000 && sample == 1) {
                path = "/tmp/middle.bgra";
                ++sample;
            }
            int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0600);
            if (fd >= 0) {
                if (write(fd, pixels, W * H * 4) != W * H * 4)
                    unlink(path);
                close(fd);
            }
        }
    }
    if (frames % 60 == 0) {
        fprintf(stderr, "panel timing: fence wait %.2f ms copy %.2f ms\n", wait_ns / 6e7, copy_ns / 6e7);
        wait_ns = copy_ns = 0;
    }
    return true;
}

SDL_GPUFence *SDL_SubmitGPUCommandBufferAndAcquireFence(SDL_GPUCommandBuffer *cmd)
{
    SDL_GPUFence *(*submit)(SDL_GPUCommandBuffer *) = dlsym(RTLD_NEXT, "SDL_SubmitGPUCommandBufferAndAcquireFence");
    if (cmd != present)
        return submit(cmd);
    present = NULL;
    /* The GPU works on this frame while the CPU displays the last one.
     * A separate copy fence belongs to us; the renderer owns the draw fence. */
    SDL_GPUFence *draw = submit(cmd);
    if (!draw)
        return NULL;
    if (!flush_panel()) {
        SDL_ReleaseGPUFence(gpu, draw);
        return NULL;
    }
    SDL_GPUCommandBuffer *download = SDL_AcquireGPUCommandBuffer(gpu);
    if (!download) {
        SDL_ReleaseGPUFence(gpu, draw);
        return NULL;
    }
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(download);
    SDL_GPUTextureRegion src = {.texture = target, .w = W, .h = H, .d = 1};
    SDL_GPUTextureTransferInfo dst = {.transfer_buffer = readback, .pixels_per_row = W, .rows_per_layer = H};
    SDL_DownloadFromGPUTexture(copy, &src, &dst);
    SDL_EndGPUCopyPass(copy);
    pending = submit(download);
    if (!pending) {
        SDL_ReleaseGPUFence(gpu, draw);
        return NULL;
    }
    return draw;
}

bool SDL_SubmitGPUCommandBuffer(SDL_GPUCommandBuffer *cmd)
{
    if (cmd != present) {
        bool (*submit)(SDL_GPUCommandBuffer *) = dlsym(RTLD_NEXT, "SDL_SubmitGPUCommandBuffer");
        return submit(cmd);
    }
    SDL_GPUFence *f = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    if (!f)
        return false;
    SDL_ReleaseGPUFence(gpu, f);
    return true;
}

void SDL_ReleaseWindowFromGPUDevice(SDL_GPUDevice *d, SDL_Window *w)
{
    flush_panel();
    SDL_ReleaseGPUTransferBuffer(d, readback);
    SDL_ReleaseGPUTexture(d, target);
    munmap(panel, length);
    gpu = NULL;
}
