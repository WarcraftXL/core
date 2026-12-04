# WarcraftXL core

WarcraftXL core is the runtime (`WarcraftXL.dll`) that the 3.3.5a client loads to run extensions, and the patcher (`wxl-patcher.exe`) that makes it load it.

## Build and test

Windows (Visual Studio 2022):

```sh
cmake -S . -B build -A Win32 -DWXL_SDK_DIR=../wxl-sdk
cmake --build build --config Release
ctest --test-dir build -C Release
```

```sh
build.ps1 [-ClientPath <client>] [-Test] [-AutoPatch]
```

Linux (llvm-mingw, tests under wine):

```sh
./build.sh [--sdk ../wxl-sdk] [--client <client>] [--test] [--autopatch]
```

Documentation: wxl_docs/core
