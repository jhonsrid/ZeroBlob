#!/bin/bash
# Build the C compiler for the Pi's GPU (VideoCore IV), vc4-elf-gcc, into toolchain/.
# Julian Brown's port of GCC 6: https://github.com/itszor/vc4-toolchain
#
# Works natively on an Apple silicon Mac; needs `brew install gmp mpfr libmpc`.
# Downloads about 1 GB of source to a temporary folder, removed afterwards.
set -euo pipefail

GCC_COMMIT=02818e1b9d77b8b20ca081f04082524fc16edc5b
BINUTILS_COMMIT=708acc851880dbeda1dd18aca4fd0a95b2573b36

prefix="$(cd "$(dirname "$0")/.." && pwd)/toolchain"
libs="$(brew --prefix)"
jobs=$(( $(sysctl -n hw.ncpu) - 1 ))
work="$(mktemp -d)"
trap 'echo "Failed: see the logs in $work" >&2' ERR
export PATH="$prefix/bin:$PATH"

fetch() {   # repository, commit
    git init -q "$work/$1"
    git -C "$work/$1" fetch -q --depth 1 "https://github.com/itszor/$1.git" "$2"
    git -C "$work/$1" checkout -q FETCH_HEAD
}
echo "Downloading"
fetch binutils-vc4 $BINUTILS_COMMIT
fetch gcc-vc4 $GCC_COMMIT

# The sources are older than today's clang likes.
quiet="-w -Wno-implicit-function-declaration -Wno-int-conversion -Wno-implicit-int"
common=(--target=vc4-elf --prefix="$prefix" --build=aarch64-apple-darwin --disable-nls MAKEINFO=true)

echo "Building the assembler and linker"
mkdir "$work/b-binutils"; cd "$work/b-binutils"
export CFLAGS="-O2 -std=gnu89 $quiet"
../binutils-vc4/configure "${common[@]}" --disable-werror --disable-gdb --disable-sim \
    --disable-readline --disable-libdecnumber > log 2>&1
make -j$jobs MAKEINFO=true >> log 2>&1
make install MAKEINFO=true >> log 2>&1

echo "Building the compiler"
mkdir "$work/b-gcc"; cd "$work/b-gcc"
export CFLAGS="-O1 $quiet" CXXFLAGS="-O1 -w -std=gnu++98"
../gcc-vc4/configure "${common[@]}" --enable-languages=c --without-headers --with-newlib \
    --disable-ssp --disable-decimal-float --disable-threads --disable-libatomic \
    --disable-libitm --disable-libsanitizer --disable-libquadmath --disable-libssp \
    --disable-lto --disable-plugin --enable-sjlj-exceptions \
    --with-gmp="$libs" --with-mpfr="$libs" --with-mpc="$libs" --without-isl > log 2>&1
make -j$jobs MAKEINFO=true all-gcc >> log 2>&1
make -j$jobs MAKEINFO=true all-target-libgcc >> log 2>&1
make MAKEINFO=true install-gcc install-target-libgcc >> log 2>&1

cd /; rm -rf "$work"
"$prefix/bin/vc4-elf-gcc" --version | head -1
