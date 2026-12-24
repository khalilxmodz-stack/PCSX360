# Building PCSX360

## Host development

Host builds exercise the portable memory and EE interpreter code. They do **not** produce a console executable.

```sh
cmake -S . -B build-host -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-host --parallel
ctest --test-dir build-host --output-on-failure
```

## Xbox 360 XEX build

The console target uses [openpak/x360-sdk](https://github.com/openpak/x360-sdk), pinned by the CI workflow to commit `b7a3f352402b76382911729f18c2c4100a34f639`. It is a from-source Xbox 360 SDK, not the original-Xbox nxdk and not the bare-metal libXenon/XeLL ELF path.

Requirements on Ubuntu/WSL Debian: CMake, Ninja, Python 3, GNU make, GCC build prerequisites, and enough disk space for the binutils/GCC/newlib source and build trees.

```sh
git submodule update --init third_party/x360-sdk
export PREFIX="$HOME/xsdk-gcc"
export WORK="$HOME/xsdk-gcc-work"
export JOBS=2
bash third_party/x360-sdk/tools/toolchain/build.sh

make -C third_party/x360-sdk build/libxsdk.a -j2

cmake -S . -B build-xbox360 -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/third_party/x360-sdk/cmake/xsdk.cmake" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-xbox360 --parallel 2
```

The result is `build-xbox360/pcsx360.xex`. The SDK link script and `xsdk_add_xex()` build step link a PowerPC title and package its ELF as XEX2. CI checks the XEX2 magic and uploads the file as the `pcsx360-xex` artifact.

## BIOS image and console testing

The BIOS image is not shipped with PCSX360. Extract the user's own BIOS dump from its ZIP and place the `.bin` file at `Hdd:\\PCSX360\\bios.bin`. A USB fallback is also checked at `Usb0:\\PCSX360\\bios.bin`. The program accepts an explicit BIOS path as its first launch argument when the launcher supports arguments. The loader accepts BIOS images up to the 4 MiB physical ROM window and maps them read-only at physical `0x1FC00000`.

On startup, the EE reset state is initialized and execution begins at virtual `0xBFC00000`; KSEG0/KSEG1 are direct-mapped while TLB translation is enabled. The current Xbox title executes one BIOS instruction as a fetch smoke test. It does not yet complete the BIOS startup sequence or boot games.

## Console testing

This first title is a smoke-test executable. It records its startup and EE test result using the SDK log service. On a compatible Xbox 360 homebrew setup, copy and launch `pcsx360.xex`; inspect `pcsx360.log` in the title's writable game directory. An XEX produced by CI is a packaging/build result, not proof of successful execution on every console revision or dashboard.

## Toolchain notes

The pinned SDK's toolchain script builds binutils, GCC 15.3.0 and newlib 4.6.0 from source. Its documentation specifies the Xbox 360 PowerPC ABI and XEX packer. First CI build can take a long time; later runs reuse the GitHub Actions cache. Do not replace this toolchain with nxdk: nxdk targets the original Xbox.
