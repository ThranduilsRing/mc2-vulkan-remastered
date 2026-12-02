# macOS arm64 development build

Use an Apple Silicon Mac with Xcode Command Line Tools and Homebrew. Keep the source at `~/mc2/src` and a private stock data install at `~/mc2/install`. The install needs the stock `data/`, `.fst` and `.cfg` files. The build uses the Vulkan loader and KosmicKrisp from the LunarG SDK. The SDK also supplies glslang, glslc, DXC, Slang, and SPIRV-Cross.

```sh
export PATH=/opt/homebrew/bin:$PATH
brew install cmake ninja pkgconf sdl3 sdl3_mixer sdl3_ttf ffmpeg
mkdir -p ~/mc2
cd ~/mc2
curl -fLO https://sdk.lunarg.com/sdk/download/1.4.363.1/mac/vulkansdk-macos-1.4.363.1.zip
unzip vulkansdk-macos-1.4.363.1.zip
./vulkansdk-macOS-1.4.363.1.app/Contents/MacOS/vulkansdk-macOS-1.4.363.1 \
  --root "$HOME/mc2/sdk" --accept-licenses --default-answer --confirm-command install copy_only=1

export VULKAN_SDK="$HOME/mc2/sdk/macOS"
export PATH="$VULKAN_SDK/bin:$PATH"
export DYLD_LIBRARY_PATH="$VULKAN_SDK/lib"
export VK_DRIVER_FILES="$VULKAN_SDK/share/vulkan/icd.d/libkosmickrisp_icd.json"
vulkaninfo --summary

# Some CLT installations keep libc++ headers only within the SDK sysroot.
export CPLUS_INCLUDE_PATH="$(xcrun --show-sdk-path)/usr/include/c++/v1"
export OBJCPLUS_INCLUDE_PATH="$CPLUS_INCLUDE_PATH"
cd ~/mc2/src
cmake --preset macos-arm64
cmake --build --preset macos-arm64 -j 7
```

Stage the game and the baked Vulkan shaders in the private stock install. Run smoke from the source root in the same shell so the game inherits the SDK environment. The native game binary is `mc2`.

```sh
install_dir="$HOME/mc2/install"
cp ../build-macos-arm64/mc2 ../build-macos-arm64/crashpad_handler "$install_dir/"
mkdir -p "$install_dir/shaders/vulkan"
cp ../build-macos-arm64/shaders/vulkan/*.spv "$install_dir/shaders/vulkan/"
export SDL_MAC_BACKGROUND_APP=1
python3 scripts/run_smoke.py --via-menu --keep-logs --exe "$install_dir/mc2"
```
