#include <stdio.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#ifdef TEST_SDL
#include <SDL3/SDL.h>
#endif

int main(void)
{
    setbuf(stdout, NULL);
    printf("renderD128=%d fb0=%d\n", !access("/dev/dri/renderD128", F_OK), !access("/dev/fb0", F_OK));
    const char *extensions[] = {"VK_KHR_surface", "VK_KHR_display"};
    VkInstanceCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                               .enabledExtensionCount = 2,
                               .ppEnabledExtensionNames = extensions};
    VkInstance instance;
    VkResult r = vkCreateInstance(&ci, NULL, &instance);
    printf("vkCreateInstance=%d\n", r);
    if (r)
        return 1;
    VkPhysicalDevice gpu;
    uint32_t count = 1;
    r = vkEnumeratePhysicalDevices(instance, &count, &gpu);
    printf("enumerate=%d count=%u\n", r, count);
    if (r < 0 || !count)
        return 2;
    VkPhysicalDeviceProperties p;
    vkGetPhysicalDeviceProperties(gpu, &p);
    printf("%s Vulkan %u.%u\n", p.deviceName, VK_VERSION_MAJOR(p.apiVersion), VK_VERSION_MINOR(p.apiVersion));
    VkPhysicalDeviceFeatures f;
    vkGetPhysicalDeviceFeatures(gpu, &f);
    printf("blend=%u cube=%u sample=%u clip=%u depth=%u indirect=%u aniso=%u\n", f.independentBlend, f.imageCubeArray,
           f.sampleRateShading, f.shaderClipDistance, f.depthClamp, f.drawIndirectFirstInstance, f.samplerAnisotropy);
    uint32_t displays = 0;
    r = vkGetPhysicalDeviceDisplayPropertiesKHR(gpu, &displays, NULL);
    printf("display result=%d count=%u\n", r, displays);
    vkDestroyInstance(instance, NULL);
#ifdef TEST_SDL
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
        goto bad;
    SDL_Window *win = SDL_CreateWindow("OneCart", 640, 480, SDL_WINDOW_VULKAN | SDL_WINDOW_FULLSCREEN);
    if (!win)
        goto bad;
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
    SDL_GPUDevice *dev = SDL_CreateGPUDeviceWithProperties(props);
    if (!dev || !SDL_ClaimWindowForGPUDevice(dev, win))
        goto bad;
    for (int i = 0; i < 120; i++) {
        SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(dev);
        SDL_GPUColorTargetInfo target = {.load_op = SDL_GPU_LOADOP_CLEAR,
                                         .store_op = SDL_GPU_STOREOP_STORE,
                                         .clear_color = {0.02f, 0.45f, 0.55f, 1.f}};
        if (!cmd || !SDL_WaitAndAcquireGPUSwapchainTexture(cmd, win, &target.texture, NULL, NULL) || !target.texture)
            goto bad;
        SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cmd, &target, 1, NULL);
        SDL_EndGPURenderPass(pass);
        if (!SDL_SubmitGPUCommandBuffer(cmd))
            goto bad;
    }
    SDL_WaitForGPUIdle(dev);
    SDL_ReleaseWindowFromGPUDevice(dev, win);
    printf("SDL GPU presented 120 frames\n");
    return 0;
bad:
    fprintf(stderr, "SDL: %s\n", SDL_GetError());
    return 3;
#endif
    return 0;
}
