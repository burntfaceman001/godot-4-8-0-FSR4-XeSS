#!/usr/bin/env bash
# Builds dlss_bridge.dll on Linux from NVIDIA's DLSS SDK.
# Usage: misc/dlss_bridge/build.sh <work folder outside of this repository>. The DLLs land in <work folder>/out.
# Needs: clang, lld, llvm and mingw-w64 (for the import libraries of Windows).
set -euo pipefail

DLSS_COMMIT="9981c6350dc58c0ce21f024fd65e31e851c31689" # DLSS SDK 310.9.16
work="$(cd "${1:?usage: build.sh <work folder>}" && pwd)"
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
sdk="$work/dlss_sdk"
obj="$work/dlss_bridge"
mingw="/usr/x86_64-w64-mingw32/lib"
mkdir -p "$obj" "$work/out"

if [ ! -d "$sdk/.git" ]; then
	git clone --filter=blob:none --no-checkout https://github.com/NVIDIA/DLSS "$sdk"
fi
git -C "$sdk" checkout -q "$DLSS_COMMIT" -- LICENSE.txt include lib/Windows_x86_64/x64/nvsdk_ngx_d.lib lib/Windows_x86_64/rel/nvngx_dlss.dll

# Import libraries for the runtime DLLs that mingw has none for.
printf 'LIBRARY vcruntime140.dll\nEXPORTS\n_CxxThrowException\n__CxxFrameHandler3\nmemcmp\nmemcpy\nmemmove\nmemset\nwcsrchr\nwcsstr\n' > "$obj/vcruntime140.def"
printf 'LIBRARY msvcp140.dll\nEXPORTS\n"?_Xbad_alloc@std@@YAXXZ"\n"?_Xlength_error@std@@YAXPEBD@Z"\n' > "$obj/msvcp140.def"
for name in vcruntime140 msvcp140; do
	llvm-dlltool -m i386:x86-64 -d "$obj/$name.def" -l "$obj/$name.lib"
done

flags=(--target=x86_64-pc-windows-msvc -std=c++17 -O2 -fno-exceptions -fno-rtti -fms-extensions -Wall -Wno-ignored-attributes)
clang++ "${flags[@]}" -c "$here/msvc_runtime.cpp" -o "$obj/msvc_runtime.obj"
clang++ "${flags[@]}" -I"$here/include" -I"$sdk/include" -I"$root/thirdparty/vulkan/include" \
	-I"$root/thirdparty/dlss_bridge" -c "$here/dlss_bridge.cpp" -o "$obj/dlss_bridge.obj"

lld-link /dll /nologo /nodefaultlib /machine:x64 /entry:_DllMainCRTStartup /include:_tls_used /out:"$work/out/dlss_bridge.dll" \
	/implib:"$obj/dlss_bridge.lib" "$obj/dlss_bridge.obj" "$obj/msvc_runtime.obj" "$sdk/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib" \
	"$obj/vcruntime140.lib" "$obj/msvcp140.lib" "$mingw/libucrt.a" "$mingw/libkernel32.a" "$mingw/libuser32.a" "$mingw/libadvapi32.a"
cp "$sdk/lib/Windows_x86_64/rel/nvngx_dlss.dll" "$work/out/"
cp "$sdk/LICENSE.txt" "$work/out/nvngx_dlss_LICENSE.txt"
(cd "$work/out" && sha256sum dlss_bridge.dll nvngx_dlss.dll)
