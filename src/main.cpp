#include "core/audio.hpp"
#include "core/input.hpp"
#include "core/save.hpp"
#include "gfx/gx_renderer.hpp"
#include "net/net.hpp"
#include "scenes/scene_manager.hpp"
#include "wiistero/wiistero.hpp"
#include <cstdlib>
#include <gccore.h>
#include <ogc/lwp_watchdog.h>

static volatile bool s_powerOff = false;
static volatile bool s_reset = false;

static void onPowerButton() { s_powerOff = true; }
static void onResetButton(u32, void*) { s_reset = true; }

int main() {
    SYS_SetPowerCallback(onPowerButton);
    SYS_SetResetCallback(onResetButton);

    g_save.init();
    g_gfx.init();
    g_input.init(g_gfx.viewWidth());
    g_audio.init();

    u64 t0 = gettime();
    std::srand(static_cast<unsigned int>(t0 ^ (t0 >> 32)));
    {
        uint32_t seedEnt[2] = { static_cast<uint32_t>(t0), static_cast<uint32_t>(t0 >> 32) };
        wiistero::addEntropy(reinterpret_cast<const uint8_t*>(seedEnt), sizeof(seedEnt));
    }

    g_scenes.goMenu();

    u64 lastTick = gettime();
    while (SYS_MainLoop() && !s_powerOff && !s_reset && !g_scenes.wantsExit()) {
        u64 now = gettime();
        float deltaMs = static_cast<float>(ticks_to_microsecs(now - lastTick)) / 1000.0f;
        lastTick = now;
        if (deltaMs < 1.0f) deltaMs = 16.666f;
        if (deltaMs > 50.0f) deltaMs = 50.0f;

        g_input.poll(deltaMs);

        // Feed controller + timer jitter into Wiistero CSPRNG
        uint32_t jitter[2] = { static_cast<uint32_t>(now), g_input.rawJitter() };
        wiistero::addEntropy(reinterpret_cast<const uint8_t*>(jitter), sizeof(jitter));

        g_scenes.updateAndRender(deltaMs);
    }

    g_net.shutdown();
    g_audio.shutdown();
    g_gfx.shutdown();
    if (s_powerOff) SYS_ResetSystem(SYS_POWEROFF, 0, 0);
    return 0;
}
