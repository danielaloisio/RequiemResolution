#!/usr/bin/env bash
# Builds on MSYS2. Extra arguments are passed to CMake.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"

missing=()
[ -x /mingw32/bin/g++.exe ]   || missing+=(mingw-w64-i686-gcc)
[ -x /ucrt64/bin/cmake.exe ]  || missing+=(mingw-w64-ucrt-x86_64-cmake)
[ -x /ucrt64/bin/ninja.exe ]  || missing+=(mingw-w64-ucrt-x86_64-ninja)
if [ ${#missing[@]} -gt 0 ]; then
    echo "Missing packages. Run:"
    echo "  pacman -S --needed ${missing[*]}"
    exit 1
fi

# The 32-bit GCC must find its own DLLs first.
export PATH="/mingw32/bin:$PATH"
gcc32="$(cygpath -m /mingw32)/bin"
tools="$(cygpath -m /ucrt64)"

/ucrt64/bin/cmake.exe -S . -B build-msys2 -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_MAKE_PROGRAM="$tools/bin/ninja.exe" \
    -DCMAKE_CXX_COMPILER="$gcc32/g++.exe" \
    -DCMAKE_IGNORE_PREFIX_PATH="$tools" \
    "$@"
/ucrt64/bin/cmake.exe --build build-msys2

mkdir -p dist
cp build-msys2/d3d9.dll RequiemResolution.ini LICENSE dist/
# The MinGW-w64 runtime is linked statically, so its notices ship with the binary.
cat /mingw32/share/licenses/winpthreads/COPYING \
    /mingw32/share/licenses/crt/COPYING.MinGW-w64-runtime.txt > dist/MinGW-w64-LICENSE.txt
echo
echo "Done: $(cygpath -w "$PWD/dist")"
