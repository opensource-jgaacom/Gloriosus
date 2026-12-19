# Build Gloriosus

Run the build commands from the repository root.

## Native build

Use CMake 3.24+, C and C++20 compilers, Ninja, SQLite 3.37+ development files, and Qt 6.8+ with Qt Network, Qt Concurrent, Qt Multimedia, Qt Quick, Quick Controls (Fusion), Quick Layouts, the QtCore QML module, and the SVG image format plugin.

For a native Linux build, install the [Vulkan build dependencies](#vulkan-on-linux) before running CMake. The Vulkan backend is enabled by default with Embedded llama. Linux builds with Embedded llama also use Qt DBus. The Models page uses the desktop’s XDG File Chooser portal for local file and directory selection.

```sh
git submodule update --init externals/logfault externals/qcoro externals/luau externals/whisper.cpp externals/ggml externals/stable-diffusion.cpp
cmake -S . -B build -G Ninja
cmake --build build
./build/bin/gloriosus
```

Use `cmake --build build --target gloriosus_qmllint` to lint the QML module.
Run `bash tests/run-all-tests.sh` to build and run the complete CTest catalog.
The context tests use deterministic providers to exercise all five policies,
including Smart's scoped event tools and batched JSON path.

For Native Light and Dark on KDE, install the KF6 ColorScheme development package and the Breeze color schemes. CMake enables the KDE integration when KF6 ColorScheme is available. The Flatpak enables it through the KDE SDK.

### Vulkan on Linux

In addition to the general build dependencies above, install the Vulkan development files, the `glslc` shader compiler, and the SPIR-V headers. On Debian or Ubuntu, run:

```sh
sudo apt install libvulkan-dev glslc spirv-headers
```

From the repository root, initialize the submodules and configure with Vulkan enabled. The explicit CMake options also work with an existing build directory that cached older defaults.

```sh
git submodule update --init externals/logfault externals/qcoro externals/luau externals/whisper.cpp externals/ggml externals/stable-diffusion.cpp
cmake -S . -B build -G Ninja -DGLORIOSUS_LOCAL_LLAMA=ON -DGGML_VULKAN=ON
cmake --build build
./build/bin/gloriosus
```

If CMake reports `missing: glslc`, install `glslc`. If it cannot find `SPIRV-HeadersConfig.cmake`, install `spirv-headers`. Rerun CMake after installing the missing package.

Running with GPU acceleration also requires a working Vulkan driver for your GPU. For a CPU-only build, configure with `-DGGML_VULKAN=OFF`.

### Embedded llama

CMake downloads the pinned llama.cpp source on the first configure. The Flatpak manifest supplies the pinned llama.cpp and Vulkan build dependencies before the sandboxed build. For GGML revisions that build Shaderc internally, the manifest provides Shaderc and its pinned glslang, SPIRV-Tools and SPIRV-Headers sources through `GGML_VULKAN_SHADERC_SOURCE_DIR`.

Set `-DGLORIOSUS_LOCAL_LLAMA=OFF` to omit the provider. See the [usage guide](Usage.md#local-models) to add a GGUF model.

### Local image generation

The Image pane uses the stable-diffusion.cpp submodule. Set
`-DGLORIOSUS_LOCAL_IMAGE=OFF` to omit the provider. The image engine uses the
same GGML backend configuration as Embedded llama and Whisper. The pane lists
the local devices registered by the build and defaults to the first available
GPU, then integrated GPU, then CPU. Select CPU explicitly to use it in a build
with GPU acceleration.

In Models Hub, choose **Image generation**. Install an SD 1.x, SD 2.x or SDXL
checkpoint package, or a FLUX.1 dev or schnell package with its denoiser,
CLIP-L, T5-XXL and VAE in the same repository revision. Open **Image**, select
the model, and run a prompt. **Unload model** releases image model residency and
keeps the completed image available for export. The export dialog starts at the
source dimensions and offers the image writers installed with Qt.

The image integration pins stable-diffusion.cpp
`7138cbe990a5066eadf9fdfe76865cd031a4cb87` and uses the app's GGML 1.2.0 pin
`4b326040f9303c302abf1ab9703261be2286b167`. The upstream-GGML configuration
reuses the existing CMake target and its matching private graph headers. Image-enabled
builds set `GGML_MAX_NAME=160` for the shared GGML tensor layout across all
engines and backends. The upstream-GGML configuration
disables stable-diffusion.cpp-specific GGML tensor and backend extensions.
CMake removes two stable-diffusion.cpp writes to the shared GGML log callback
in build-tree source copies. The app already applies the equivalent isolation
to Whisper when Embedded llama is built. The image adapter uses the static
registry and keeps stable-diffusion.cpp's own prompt-bearing diagnostics off.
Because the image engine loads components lazily, a running image job holds
model-load admission until it stops. Chat inference on a resident model can
continue during this interval.

Source inspection covered the C API and options, GGML graph-layout fields,
backend registration and logging ownership. Link symbols, runtime coexistence
and peak memory with a resident chat model remain unverified. No CPU or GPU
platform has been exercised for this change. A runtime acceptance session
should run chat and transcription, generate and cancel an image, generate
again after unloading the image model, then run chat and transcription again.
Repeat on CPU and an available GPU with chat weights resident, record peak
host and device memory, and reopen original-size and resized exports to
check their dimensions and format.

## Flatpak

Install Flatpak, Flatpak Builder, jq and OSTree, plus the KDE 6.10 SDK and Platform. Initialize the same submodules before building.

```sh
bash scripts/flatpak-build.sh
```

The script writes `build/flatpak/eu.lastviking.Gloriosus.flatpak`. GitHub Actions
runs the same script and publishes `gloriosus-<version>.flatpak`. On x86_64,
both bundles contain `app/eu.lastviking.Gloriosus/x86_64/main`. The script
validates that ref before publishing the bundle. Existing `master` refs in the
local build repository can stay there.

For a new per-user installation, run either command:

```sh
flatpak install --user --bundle ./build/flatpak/eu.lastviking.Gloriosus.flatpak
flatpak install --user --bundle "./gloriosus-<version>.flatpak"
```

For an existing `main` installation, close Gloriosus and use the incoming bundle
with `--or-update`. Use the same Flatpak installation scope as before.

```sh
flatpak install --user --or-update --bundle ./build/flatpak/eu.lastviking.Gloriosus.flatpak
flatpak install --user --or-update --bundle "./gloriosus-<version>.flatpak"
flatpak info --user --show-ref eu.lastviking.Gloriosus//main
flatpak run eu.lastviking.Gloriosus//main
```

Replace `<version>` with the downloaded bundle's version before running the
command. Updates keep the existing app data under
`~/.var/app/eu.lastviking.Gloriosus/`. If you installed an older local bundle
on `master`, install `main` alongside it and use the explicit `//main` launch
command. Both branches use the same app data directory.

To publish a release, select **Actions → Release GA → Run workflow** on `main`. The workflow reads the current version from `CMakeLists.txt`, attaches the latest successful matching build from `main`, and tags the commit that produced the bundle.
