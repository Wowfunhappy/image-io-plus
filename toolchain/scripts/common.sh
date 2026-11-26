# Sourced by every toolchain and deps script: host paths and the 10.9 target flags.
TOOLCHAIN="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
REPO="$(cd "$TOOLCHAIN/.." && pwd)"
case "$REPO" in *" "*)
    echo "ERROR: the checkout path contains a space ($REPO); autotools and CMake projects cannot build there." >&2
    echo "Build through a symlink without spaces, e.g. ln -s \"$REPO\" ~/src/iiop && cd ~/src/iiop" >&2
    exit 1 ;;
esac
TBUILD="$TOOLCHAIN/build"
SDK="${IIOP_SDK:-/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX10.9.sdk}"
NCPU="$(sysctl -n hw.ncpu)"
export MACOSX_DEPLOYMENT_TARGET=10.9
export SDKROOT="$SDK"
export PATH="$TBUILD/meson/bin:$TBUILD/python3/bin:$TBUILD/cmake/bin:$TBUILD/ninja/bin:$TBUILD/nasm/bin:$TBUILD/clang/bin:/usr/bin:/bin:/usr/sbin:/sbin"
LOG="${IIOP_LOG:-/tmp/iiop_build.log}"

# fetch URL SHA256 DEST: download once into toolchain/build/src (or deps/work/src) and verify.
fetch() {
    local url="$1" sum="$2" dest="$3"
    if [ ! -f "$dest" ] || [ "$(shasum -a 256 "$dest" | awk '{print $1}')" != "$sum" ]; then
        mkdir -p "$(dirname "$dest")"
        curl -fsSL --retry 3 -o "$dest.part" "$url"
        local got; got="$(shasum -a 256 "$dest.part" | awk '{print $1}')"
        if [ "$got" != "$sum" ]; then
            echo "ERROR: $url sha256 $got != pinned $sum" >&2; rm -f "$dest.part"; return 1
        fi
        mv "$dest.part" "$dest"
    fi
}

# Host tools (cmake, ninja, nasm): clang-22 + libc++ 22 headers, loading the vendored libc++ dylibs.
HOST_CC="$TBUILD/clang/bin/clang"
HOST_CXX="$TBUILD/clang/bin/clang++"
HOST_CFLAGS="-O2 -isysroot $SDK -mmacosx-version-min=10.9"
HOST_CXXFLAGS="$HOST_CFLAGS -nostdinc++ -isystem $TBUILD/clang/include/c++/v1"
HOST_LDFLAGS="-isysroot $SDK -mlinker-version=241.8 -Wl,-U,__availability_version_check -L$TBUILD/clang/lib -Wl,-rpath,$TBUILD/clang/lib -lc++abi"
