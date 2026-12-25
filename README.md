# Glimmerdeep Wii

A Nintendo Wii homebrew port of **Glimmerdeep** (16-bit top-down action roguelike), built with devkitPPC + libogc and [Wiistero](https://github.com/faqro/wiistero) for cross-play online co-op with other versions (Phaser/Wii U/3DS/Vita).

Port of [the original game built in Phaser](https://github.com/faqro/glimmerdeep).

## Building
1. Generate assets (if regenerating `assets_gen/`):
   ```sh
   node tools/extract_phaser_assets.mjs
   node tools/extract_custom_skins.mjs   # optional: re-renders the 8 newer skin sheets (no Electron) into the extracted sprites/manifest
   python tools/pack_wii_assets.py
   ```
2. Configure and build with devkitPPC (devkitPro `wii-dev`, `DEVKITPRO` set, CMake 3.21+):
   ```sh
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=cmake/WiiToolchain.cmake
   cmake --build build -j
   ```
   Output: `build/boot.dol`

**TURN relay for co-op.** To let players behind strict NATs connect, set the repository variable `TURN_CREDENTIALS_URL` (Settings > Secrets and variables > Actions > Variables) to the URL of the Phaser version's turn-credentials Worker (the value used for its `VITE_TURN_CREDENTIALS_URL`). The release workflow bakes only that URL into the build; the game fetches short-lived Cloudflare TURN credentials from it over HTTPS when co-op starts (`src/net/turn_credentials.cpp`) and adds them to the default STUN servers. If the variable is not set, or the Worker cannot be reached, co-op uses STUN only. For a local build, put `#define GD_TURN_CREDENTIALS_URL "https://your-worker.example/"` in `src/net/turn_config.hpp` (git-ignored).
