#!/bin/sh
# Fetch every source the build needs, pinned to known-good revisions.
# Everything comes from GitHub (TomTom's own GPL servers are gone).
set -e
SRC=${1:-src}
mkdir -p "$SRC"
cd "$SRC"

clone() {   # clone <dir> <url> <rev>
    dir=$1 url=$2 rev=$3
    if [ -d "$dir/.git" ] && [ "`git -C $dir rev-parse HEAD`" = "$rev" ]; then
        echo "* $dir: ok ($rev)"; return
    fi
    rm -rf "$dir"
    echo "* $dir: $url @ $rev"
    git init -q "$dir"
    git -C "$dir" remote add origin "$url"
    git -C "$dir" fetch -q --depth 1 origin "$rev"
    git -C "$dir" checkout -q FETCH_HEAD
}

# TomTom GPL kernel golinux-tt1114405 + OpenTom patch (S3C24xx DVS cpufreq, USB gadget)
clone kernel   https://github.com/LeddaZ/opentom-kernel.git  cc70c3ea60f9bdf7a4625cab48a9d4c0789677a2
clone busybox  https://github.com/mirror/busybox.git         d9e0c438e10e2155513e5d26498af472c5137d65   # 1_22_1
clone lvgl     https://github.com/lvgl/lvgl.git              933b2352bfec08b231e289546286aa0ef63d5ef8   # release/v9.2
clone libxmp   https://github.com/libxmp/libxmp.git          5c63c2f7809dc6f17342df738a3dde5ca65221c9
clone xz-embedded https://github.com/tukaani-project/xz-embedded.git 52f2742ffcc8e19ad8fed94c03b8b16337b28bd0

# TomTom toolchain gcc 3.3.4 / glibc 2.3.2 (OABI, i386 host binaries), mirrored by navit
TC=toolchain_redhat_gcc-3.3.4_glibc-2.3.2-20060131a.tar.gz
TC_SHA=87bde84ae58e2df8ae6a1ddeb14e9f64da14164dfe709e7f7694bd36f89c37ff
if [ ! -x gcc-3.3.4_glibc-2.3.2/bin/arm-linux-gcc ]; then
    if [ ! -f "$TC" ]; then
        echo "* toolchain: navit-gps/dependencies"
        rm -rf navit-deps
        git clone -q --depth 1 --filter=blob:none --sparse https://github.com/navit-gps/dependencies.git navit-deps
        git -C navit-deps sparse-checkout set tomtom
        mv "navit-deps/tomtom/$TC" .
        rm -rf navit-deps
    fi
    echo "$TC_SHA  $TC" | sha256sum -c -
    tar xzf "$TC"
fi
if ! ./gcc-3.3.4_glibc-2.3.2/bin/arm-linux-gcc --version >/dev/null 2>&1; then
    echo "!! arm-linux-gcc does not run: it is a 32-bit x86 binary."
    echo "!! Debian/Ubuntu/Mint: sudo apt install libc6-i386"
    exit 1
fi
echo "* all sources ready in $SRC"
