# Source this before building the A40 mainline kernel on macOS
B=/opt/homebrew/opt
export PATH="$B/llvm/bin:$B/lld/bin:$B/make/libexec/gnubin:$B/gnu-sed/libexec/gnubin:$B/coreutils/libexec/gnubin:$B/findutils/libexec/gnubin:$B/gnu-tar/libexec/gnubin:$B/gawk/libexec/gnubin:$PATH"
export ARCH=arm64 LLVM=1
