# Glimmerdeep Wii

A Nintendo Wii homebrew port of **Glimmerdeep** (16-bit top-down action roguelike), built with devkitPPC + libogc and [Wiistero](https://github.com/faqro/wiistero) for cross-play online co-op with the Phaser/browser version.

Port of [the original game built in Phaser](https://github.com/faqro/glimmerdeep).

## Features
- **TV-faithful UI & Layout** with automatic **4:3 (`360x270`)** and **16:9 (`480x270`)** support and nearest-neighbour (`GX_NEAR`) pixel-art scaling.
- **Wii Pointer Controls** across all menus, overlays, and virtual keyboard.
- **Three In-Game Control Schemes**:
  - **Wiimote + Nunchuk**: D-Pad move, Nunchuk stick aim, Z attack, A interact, C drop, B dodge, +/- scroll inventory, 1 map, 2 pause.
  - **Classic Controller / Classic Controller Pro**: Twin-stick controls matching Phaser (`L-Stick` move, `R-Stick` aim, `ZR`/`Y` attack, `ZL` secondary, `B` interact, `A` dodge, `X` drop, `L`/`R` scroll inventory, `-` map, `+` pause).
  - **GameCube Controller**: Twin-stick (`Control Stick` move, `C-Stick` aim, `A` attack, `B` interact, `Z` dodge, `X` drop, `Y` map, `L`/`R` scroll inventory, `Start` pause).
- **Local Co-op (1-4 players)** with per-player skin & control scheme selection in the party menu.
- **Online Co-op (Wiistero)** supporting Nostr and MQTT relays, cross-play with browser/3DS players.
- **All 42 Skins & 29 Pets** unlocked and free to use.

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

Wiistero is **not built** here: the configure step downloads the pre-built `wii-ppc` pack of release [`v0.27.0a5`](https://github.com/faqro/wiistero-homebrew/releases/tag/v0.27.0a5)
from [faqro/wiistero-homebrew](https://github.com/faqro/wiistero-homebrew), checks it against the SHA-256 pinned in `CMakeLists.txt` and links it (network access needed on the first configure;
the pack is cached in the build directory). To use another release, change `WIISTERO_TAG` and `WIISTERO_SHA256` (the `archive.sha256` field of that release's
`wiistero-<version>-wii-ppc.pack.json`), or pass `-DWIISTERO_PACK_DIR=<an unpacked pack>` to use a pack you already have (for example one built from a local `wiistero-homebrew`).
`cmake/WiiToolchain.cmake` and `cmake/WiisteroFetch.cmake` are copies of the toolchain file and fetch helper from the Wiistero repositories (v0.27.0a5).

## Releases
Publishing a GitHub Release runs [`.github/workflows/release.yml`](.github/workflows/release.yml), which builds `boot.dol` in the pinned `devkitpro/devkitppc` container (Wiistero is the pinned pre-built pack, downloaded during configure) and attaches `glimmerdeep-wii.zip` (Homebrew Channel layout: `apps/glimmerdeep/{boot.dol,meta.xml}` plus `glimmerdeep/cacert.pem`) and `glimmerdeep-wii-boot.dol` to the release. The workflow can also be run manually (`workflow_dispatch`) to get the build as an artifact. Copy the `apps` and `glimmerdeep` folders to the root of your SD card.
