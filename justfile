set shell := ["powershell.exe", "-NoLogo", "-NoProfile", "-Command"]

clang_format := "C:/Program Files/LLVM/bin/clang-format.exe"

# Fetch the xmake-based CommonLibSSE-NG dependency if it is not present.
setup-commonlib:
    if (-not (Test-Path "lib/commonlibsse-ng/xmake.lua")) { git clone --depth 1 https://github.com/CharmedBaryon/CommonLibSSE-NG.git lib/commonlibsse-ng; if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE } }

# Configure the single universal MSVC x64 AE/VR plugin build.
configure *xmake_args: setup-commonlib
    xmake f -m release --plat=windows --toolchain=msvc --skyrim_se=n --skyrim_ae=y --skyrim_vr=y --tests=n --skse_xbyak=n --yes {{xmake_args}}

# Configure and build the plugin.
build: configure
    xmake build Mirrorborn

# Build a clean distribution directory containing the plugin DLL.
dist: configure
    if (Test-Path "dist") { Remove-Item -LiteralPath "dist" -Recurse -Force }
    New-Item -ItemType Directory -Path "dist" | Out-Null
    xmake build Mirrorborn
    Copy-Item -LiteralPath "build/release/bin/Mirrorborn.dll" -Destination "dist/"

# Format the plugin's C++ source files.
format:
    & "{{clang_format}}" -i src/main.cpp src/pch.h include/CCA/SKEEAPI.h

# Check C++ formatting without changing files.
format-check:
    & "{{clang_format}}" --dry-run --Werror src/main.cpp src/pch.h include/CCA/SKEEAPI.h

# Remove generated build outputs.
clean:
    xmake clean
