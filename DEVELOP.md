# Developer Guide

Help is very much welcome and so are pull requests!

## Building

Dependencies (FFmpeg, libwebp, Boost) come from [vcpkg](https://vcpkg.io), JUCE 9.0.7 is fetched by CMake
(FetchContent) and patched with `cmake/patches/juce-9.0.7-audiogridder.patch` (unix domain sockets, IPv6 listener,
child process timeouts, manual AU channel info) and `cmake/patches/juce-9.0.7-vst3-host.patch` (VST3 hosting fixes for
https://github.com/juce-framework/JUCE/issues/1843, drop it once JUCE has them). The `JUCE` submodule is no longer used. Requires CMake >= 3.22 and
a C++20 compiler.

### macOS plugin (VST3 + AU, arm64, macOS 15+)

Nothing is installed system wide: all tools live in the git-ignored `./tools` folder.

```
git clone https://github.com/apohl79/audiogridder.git && cd audiogridder
mkdir -p tools/bin tools/cmake
# Standalone CMake and Ninja release archives (cmake.org / github.com/ninja-build/ninja)
#   -> unpack CMake to tools/cmake and symlink tools/cmake/CMake.app/Contents/bin/cmake to tools/bin/cmake
#   -> put the ninja binary into tools/bin
git clone https://github.com/microsoft/vcpkg tools/vcpkg && tools/vcpkg/bootstrap-vcpkg.sh -disableMetrics
ln -s ../vcpkg/vcpkg tools/bin/vcpkg
# The libwebp port needs pkg-config on PATH: put any pkgconf/pkg-config binary into tools/bin
# (vcpkg can build one: vcpkg install pkgconf --x-install-root=tools/host, then copy its pkgconf binary)

export PATH=$PWD/tools/bin:$PATH
export VCPKG_DEFAULT_BINARY_CACHE=$PWD/tools/cache VCPKG_DOWNLOADS=$PWD/tools/downloads
mkdir -p $VCPKG_DEFAULT_BINARY_CACHE $VCPKG_DOWNLOADS

cmake -S . -B build-mac -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=tools/vcpkg/scripts/buildsystems/vcpkg.cmake \
  -DAG_WITH_SERVER=OFF -DAG_ENABLE_CODE_SIGNING=OFF -DAG_MACOS_TARGET=15.0
cmake --build build-mac
```

The bundles end up in `build-mac/Plugin/*_artefacts/Release/{VST3,AU}`. Validate an AU with
`auval -v aufx E401 XE47` (Fx), after copying it to `~/Library/Audio/Plug-Ins/Components`.

### Windows 10 server (x64)

Visual Studio 2022 (Desktop development with C++, CMake tools) and vcpkg are required. The build uses the static
runtime (`/MT`), so use the static triplet.

```
git clone https://github.com/microsoft/vcpkg C:\vcpkg && C:\vcpkg\bootstrap-vcpkg.bat
cmake -S . -B build-win -G "Visual Studio 17 2022" -A x64 ^
  -DCMAKE_TOOLCHAIN_FILE=C:\vcpkg\scripts\buildsystems\vcpkg.cmake ^
  -DVCPKG_TARGET_TRIPLET=x64-windows-static -DAG_WITH_PLUGIN=OFF
cmake --build build-win --config Release
```

The macOS server (`Server/Source/Screen.mm`) still uses CGWindowListCreateImage/CGDisplayStream, which are obsolete
in the macOS 15 SDK; it needs a ScreenCaptureKit port before it builds there.

The legacy `AG_DEPS_ROOT` (prebuilt `audiogridder-deps`) mode is still honoured by CMake when the variable is set,
but it is untested with the new JUCE/FFmpeg.

### Building with Visual Studio Code on Linux
- Install juce dependencies, build essentials along with g++
- Download and install VSCode
- Install Microsoft C/C++ extension pack and CMake tools along with ninja build
- Open AudioGridder folder and import. All configuration will be set automatically.
- Select build type, target and build

## Coding conventions

Please follow the existing coding style (*m_* notation for class member
variables, cammel case for class, member and variable names, curly braces for
single statement control blocks, etc). Also before submitting a pull request,
make sure you are running the code formater.

```
python3 build.py format
```

Thanks for your contributions!
