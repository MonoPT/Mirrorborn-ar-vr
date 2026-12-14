set shell := ["powershell.exe", "-NoLogo", "-NoProfile", "-Command"]
set dotenv-path := "build/dist.env"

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

# Build the installable AE/VR bundle: DLL, MCM plugin, Papyrus scripts, and quest SEQ.
dist caprica=env_var_or_default("MIRRORBORN_CAPRICA", "build/caprica/Caprica.exe") papyrus_imports=env_var_or_default("MIRRORBORN_PAPYRUS_IMPORTS", "build/papyrus-imports"): build
    $ErrorActionPreference = 'Stop'; $compiler = (Resolve-Path -LiteralPath '{{caprica}}').Path; $imports = (('{{papyrus_imports}}' -split ';') | ForEach-Object { (Resolve-Path -LiteralPath $_).Path }) -join ';'; & $compiler --ignorecwd -g skyrim -f scripts/papyrus/skyrim.flg -i $imports -o build scripts/papyrus; if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    if (Test-Path "build/dist-stage") { Remove-Item -LiteralPath "build/dist-stage" -Recurse -Force -ErrorAction Stop }
    node scripts/package-mcm.cjs build/release/bin/Mirrorborn.dll build build/dist-stage
    $ErrorActionPreference = 'Stop'; if (Test-Path "dist") { Remove-Item -LiteralPath "dist" -Recurse -Force }; Move-Item -LiteralPath "build/dist-stage" -Destination "dist"

# Format the plugin's C++ source files.
format:
    & "{{clang_format}}" -i src/main.cpp src/pch.h include/CCA/SKEEAPI.h

# Check C++ formatting without changing files.
format-check:
    & "{{clang_format}}" --dry-run --Werror src/main.cpp src/pch.h include/CCA/SKEEAPI.h

# Remove generated build outputs.
clean:
    xmake clean
