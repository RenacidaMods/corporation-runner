#!/usr/bin/env bash
# Configure (first time) and build with Visual Studio 2022's own CMake. 32-bit, so the SDL3 copy that the
# Zone Raiders port already built on this PC can be reused for the window.
#   tools/build.sh [Release|Debug]
set -e
root="$(cd "$(dirname "$0")/.." && pwd -W)"
vs='C:/Program Files/Microsoft Visual Studio/2022/Community'
cmake="$vs/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"
config="${1:-Release}"
mkdir -p "$root/build"
if [ ! -f "$root/build/CMakeCache.txt" ]; then
  "$cmake" -S "$root" -B "$root/build" -G 'Visual Studio 17 2022' -A Win32 > "$root/build/configure-log.txt" 2>&1 || { tail -20 "$root/build/configure-log.txt"; exit 1; }
fi
if ! "$cmake" --build "$root/build" --config "$config" -- -m -v:minimal -nologo > "$root/build/build-log.txt" 2>&1; then
  grep -E ' error |fatal' "$root/build/build-log.txt" | sed 's/.*\\src\\/src\\/' | head -30
  echo BUILD FAILED
  exit 1
fi
grep -E 'warning' "$root/build/build-log.txt" | sed 's/.*\\src\\/src\\/' | sort -u | head -20
echo "build ok: $root/build/$config"
