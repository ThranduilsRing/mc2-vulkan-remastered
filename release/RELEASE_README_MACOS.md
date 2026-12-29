# MechCommander 2 Remastered: Apple Silicon macOS (arm64)

This archive holds the macOS engine only (`mc2`, `crashpad_handler`, the
baked Vulkan shaders, the shore foam texture, the remaster string catalogue in
`data/defs`, and the licence files). It is an engine overlay and needs
a private stock game install. Intel Macs are not supported.

## Install

Extract `mc2-remastered-engine-macos-arm64.zip` over a private stock game
install with the stock data, archives, and configuration files. Install
`sdl3`, `sdl3_mixer`, `sdl3_ttf`, and `ffmpeg` with Homebrew. Install the
LunarG Vulkan SDK with KosmicKrisp support and set `VULKAN_SDK` to its `macOS`
directory. From the game install directory, run:

```sh
export DYLD_LIBRARY_PATH="$VULKAN_SDK/lib"
export VK_DRIVER_FILES="$VULKAN_SDK/share/vulkan/icd.d/libkosmickrisp_icd.json"
export SDL_VULKAN_LIBRARY="$VULKAN_SDK/lib/libvulkan.1.dylib"
./mc2
```

The binary is not signed or notarized. If Gatekeeper blocks it, clear the
quarantine flag with `xattr -dr com.apple.quarantine <install folder>`.

The game draws the 3D scene at 70% size by default on a Mac. You can change the
scene render scale in the graphics options.

The Windows release, the community campaigns and the full game data are
described in the main release README.
