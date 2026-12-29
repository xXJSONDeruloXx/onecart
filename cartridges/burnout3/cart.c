/* OneCart native cartridge entry point. PID 1 provides /game and /saves. */
#include <stdlib.h>
#include <unistd.h>

int main(void)
{
    setenv("B3_NO_USER_SETTINGS", "1", 1);
    setenv("B3NATIVE_RUN_LOG", "0", 1);
    setenv("B3NATIVE_PAGE_LOG", "1", 1);
    setenv("B3_GPU_MARKS", "0", 1);
    setenv("B3_PIPELINE_WARM", "0", 1);
    setenv("B3_CAR_REFLECTIONS", "off", 1);
    setenv("B3_LOADCACHE", "0", 1);
    setenv("B3_UPLOAD_BATCH", "0", 1);
    setenv("MALLOC_ARENA_MAX", "2", 1);
    setenv("MALLOC_TRIM_THRESHOLD_", "131072", 1);
    execl("/game/native_play", "native_play", "--game", "/game/game.iso", "--saves", "/saves",
          "--render-lib", "/game/libb3render.so", "--render-args",
          "--size 320x240 --msaa 1 --no-effects --driver vulkan --no-sun --no-bloom --no-blur "
          "--no-specular --no-reflection --no-room-env --car-reflections off --movie-fill black", NULL);
    return 127;
}
