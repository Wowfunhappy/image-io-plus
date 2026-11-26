# Sourced: the llvm-project release the vendored clang was built from, for its runtimes' sources.
LLVM_VERSION=22.1.1
LLVM_SHA256=9c6f37f6f5f68d38f435d25f770fc48c62d92b2412205767a16dac2c942f0c95
LLVM_SRC="$TBUILD/work/llvm-project-$LLVM_VERSION.src"
llvm_source_extract() {
    fetch "https://github.com/llvm/llvm-project/releases/download/llvmorg-$LLVM_VERSION/llvm-project-$LLVM_VERSION.src.tar.xz" \
        $LLVM_SHA256 "$TBUILD/src/llvm-project-$LLVM_VERSION.src.tar.xz"
    if [ ! -d "$LLVM_SRC/runtimes" ]; then
        mkdir -p "$TBUILD/work"
        tar xJf "$TBUILD/src/llvm-project-$LLVM_VERSION.src.tar.xz" -C "$TBUILD/work" \
            llvm-project-$LLVM_VERSION.src/{cmake,libc,libcxx,libcxxabi,libunwind,runtimes,llvm/cmake,llvm/utils/llvm-lit,third-party}
        local p
        for p in "$TOOLCHAIN"/patches/libcxx-*.patch; do
            patch -p1 --batch -d "$LLVM_SRC" < "$p"
        done
    fi
}
