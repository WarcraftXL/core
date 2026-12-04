<div align="center">

<img src="assets/banner.svg" alt="WarcraftXL" width="100%">

[![License](https://img.shields.io/badge/license-GPLv3-d49a45?style=flat-square&labelColor=0a0a0a)](LICENSE)
[![Client](https://img.shields.io/badge/client-3.3.5a%20·%2012340-c9ccd1?style=flat-square&labelColor=0a0a0a)](#build-and-test)
[![SDK](https://img.shields.io/badge/SDK-1.2-d49a45?style=flat-square&labelColor=0a0a0a)](https://github.com/WarcraftXL/wxl-sdk)
[![Platform](https://img.shields.io/badge/platform-Win32-c9ccd1?style=flat-square&labelColor=0a0a0a)](#build-and-test)

</div>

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

## Support

Sponsoring is optional.

<p align="center">
  <a href="https://github.com/sponsors/iThorgrim"><img src="assets/sponsor.svg" alt="Sponsor iThorgrim on GitHub" height="56"></a>
</p>
