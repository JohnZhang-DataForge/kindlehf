#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "$0")" && pwd)"
cd "$ROOT"

TOOLCHAIN_TAG="2026.08"
CROSS="arm-kindlehf-linux-gnueabihf"
TOOLCHAIN_SHA256="8cc7dfbd71abd78f9e947d6b2e20670288a4402edc7b07176bca791f7eaf87d0"
LIBXNES_COMMIT="45cab8022732542d0a8c6eddd4fb26c393744afe"
SNES9X_COMMIT="1bcc369e89f08243e0a462882fb1f3e42e51de3a"
FBINK_COMMIT="bab62e96716ef978dab52048eb4d1c79a8eecfa7"
KINDLE_SDK_COMMIT="b4a6c99d718a7cf74935f36105c62491b4336a61"
PREFIX="$HOME/x-tools/$CROSS"
ARCHIVE="$ROOT/build/kindlehf.tar.zst"

mkdir -p "$ROOT/build" "$ROOT/dist" "$ROOT/vendor" "$HOME/x-tools"
if [[ ! -x "$PREFIX/bin/$CROSS-gcc" ]]; then
    curl --fail --location --retry 3 \
      "https://github.com/koreader/koxtoolchain/releases/download/$TOOLCHAIN_TAG/kindlehf.tar.zst" \
      -o "$ARCHIVE"
    echo "$TOOLCHAIN_SHA256  $ARCHIVE" | sha256sum --check -
    tar --zstd -xf "$ARCHIVE" -C "$HOME"
fi

export PATH="$PREFIX/bin:$PATH"
CC="$PREFIX/bin/$CROSS-gcc"
CXX="$PREFIX/bin/$CROSS-g++"
AR="$PREFIX/bin/$CROSS-ar"
STRIP="$PREFIX/bin/$CROSS-strip"
READELF="$PREFIX/bin/$CROSS-readelf"
test -x "$CC"
"$CC" --version | head -n 1
"$CC" -dumpmachine

# Build against the GTK2/GLib libraries shipped in Kindle firmware. The SDK
# extracts the target libraries and headers into the KOX sysroot; no GTK
# libraries are bundled into the installation package.
SDK_DIR="$ROOT/build/kindle-sdk"
SYSROOT="$PREFIX/$CROSS/sysroot"
if [[ ! -d "$SDK_DIR/.git" ]]; then
    git clone --recurse-submodules https://github.com/KindleModding/kindle-sdk "$SDK_DIR"
fi
git -C "$SDK_DIR" fetch --depth 1 origin "$KINDLE_SDK_COMMIT"
git -C "$SDK_DIR" checkout --detach "$KINDLE_SDK_COMMIT"
git -C "$SDK_DIR" submodule update --init --recursive

if [[ ! -f "$SYSROOT/usr/lib/pkgconfig/gtk+-2.0.pc" ]]; then
    # One KindleHF firmware image is sufficient to populate the GTK2 ABI
    # sysroot; use the Scribe 5.16.3 image (same KindleHF ABI generation).
    sed -i 's@Setup_SDK "arm-kindlehf-linux-gnueabihf" "kindlehf" "https://s3.amazonaws.com/firmwaredownloads/update_kindle_all_new_paperwhite_v2_5.16.3.bin" "https://s3.amazonaws.com/firmwaredownloads/update_kindle_scribe_5.16.3.bin"@Setup_SDK "arm-kindlehf-linux-gnueabihf" "kindlehf" "https://s3.amazonaws.com/firmwaredownloads/update_kindle_scribe_5.16.3.bin"@' "$SDK_DIR/gen-sdk.sh"
    (cd "$SDK_DIR" && ./gen-sdk.sh kindlehf "$PREFIX")
fi

test -f "$SYSROOT/usr/lib/pkgconfig/gtk+-2.0.pc"
export PKG_CONFIG_SYSROOT_DIR="$SYSROOT"
export PKG_CONFIG_LIBDIR="$SYSROOT/usr/lib/pkgconfig:$SYSROOT/usr/share/pkgconfig"
GTK_CFLAGS="$(pkg-config --cflags gtk+-2.0)"
GTK_LIBS="$(pkg-config --libs gtk+-2.0)"
for gtk_lib in libgtk-x11-2.0.so.0 libgdk-x11-2.0.so.0 libglib-2.0.so.0 libgobject-2.0.so.0; do
    if ! find "$SYSROOT/lib" "$SYSROOT/usr/lib" -name "$gtk_lib" -print -quit 2>/dev/null | grep -q .; then
        echo "Missing Kindle firmware library in SDK: $gtk_lib" >&2
        exit 1
    fi
done

if [[ ! -d vendor/libxnes/src ]]; then
    git clone https://github.com/xboot/libxnes vendor/libxnes
fi
if [[ -d vendor/libxnes/.git ]]; then
    git -C vendor/libxnes fetch --depth 1 origin "$LIBXNES_COMMIT"
    git -C vendor/libxnes checkout --detach "$LIBXNES_COMMIT"
elif ! grep -qx "libxnes=$LIBXNES_COMMIT" vendor/UPSTREAM_VERSIONS.txt 2>/dev/null; then
    echo "Bundled libxnes source is not pinned to $LIBXNES_COMMIT" >&2
    exit 1
fi

if [[ ! -d vendor/snes9x/libretro ]]; then
    git clone --recurse-submodules https://github.com/snes9xgit/snes9x vendor/snes9x
fi
if [[ -d vendor/snes9x/.git ]]; then
    git -C vendor/snes9x fetch --depth 1 origin "$SNES9X_COMMIT"
    git -C vendor/snes9x checkout --detach "$SNES9X_COMMIT"
    git -C vendor/snes9x submodule update --init --recursive
elif ! grep -qx "Snes9x=$SNES9X_COMMIT" vendor/UPSTREAM_VERSIONS.txt 2>/dev/null; then
    echo "Bundled Snes9x source is not pinned to $SNES9X_COMMIT" >&2
    exit 1
fi

# Build Snes9x as an optional, dynamically loaded libretro module. It is not
# statically linked into the GPL frontend; its upstream non-commercial license
# and notices are shipped separately with the optional core.
make -C vendor/snes9x/libretro clean || true
CFLAGS="-O2 -DNDEBUG -DARM -march=armv7-a -mtune=cortex-a7 -mfpu=neon -mfloat-abi=hard -marm -fPIC" \
CXXFLAGS="-O2 -DNDEBUG -std=gnu++17 -march=armv7-a -mtune=cortex-a7 -mfpu=neon -mfloat-abi=hard -marm -fPIC" \
make -j2 -C vendor/snes9x/libretro \
    platform=unix-armv7-neon-hardfloat HAVE_NEON=1 ARCH=arm \
    CC="$CC" CXX="$CXX" AR="$AR" LTO= \
    LDFLAGS="-static-libgcc -static-libstdc++"
test -s vendor/snes9x/libretro/snes9x_libretro.so
cp vendor/snes9x/libretro/snes9x_libretro.so dist/snes9x_libretro.so
"$STRIP" --strip-unneeded dist/snes9x_libretro.so
file dist/snes9x_libretro.so
"$READELF" -h dist/snes9x_libretro.so | tee dist/snes9x-elf-header.txt
"$READELF" -A dist/snes9x_libretro.so | tee dist/snes9x-elf-attributes.txt
"$READELF" -d dist/snes9x_libretro.so | tee dist/snes9x-elf-dynamic.txt
grep -q 'Machine:.*ARM' dist/snes9x-elf-header.txt
grep -q 'Tag_CPU_arch: v7' dist/snes9x-elf-attributes.txt
grep -q 'Tag_Advanced_SIMD_arch: NEONv1' dist/snes9x-elf-attributes.txt
grep -q 'Tag_ABI_VFP_args: VFP registers' dist/snes9x-elf-attributes.txt

# Apply the small, source-controlled mapper extension after checking out the
# pinned upstream core. This keeps the upstream dependency reproducible.
bash patches/apply-libxnes-mapper227.sh vendor/libxnes

if [[ ! -f vendor/FBInk/fbink.c ]]; then
    git clone --recurse-submodules https://github.com/NiLuJe/FBInk vendor/FBInk
fi
if [[ -d vendor/FBInk/.git ]]; then
    git -C vendor/FBInk fetch --depth 1 origin "$FBINK_COMMIT"
    git -C vendor/FBInk checkout --detach "$FBINK_COMMIT"
    git -C vendor/FBInk submodule update --init --recursive
elif ! grep -qx "FBInk=$FBINK_COMMIT" vendor/UPSTREAM_VERSIONS.txt 2>/dev/null; then
    echo "Bundled FBInk source is not pinned to $FBINK_COMMIT" >&2
    exit 1
fi

make -C vendor/FBInk cleanstaticlib || true
make -C vendor/FBInk staticlib KINDLE=1 MINIMAL=1 CROSS_TC="$CROSS"

mapfile -t XNES_SOURCES < <(find vendor/libxnes/src -type f -name '*.c' -print | sort)
test "${#XNES_SOURCES[@]}" -gt 0

"$CC" -std=gnu11 -O2 -DNDEBUG -DPLATFORM_KINDLE \
    -march=armv7-a -mtune=cortex-a7 -mfpu=neon -mfloat-abi=hard -mthumb \
    -fomit-frame-pointer -fno-strict-aliasing -ffunction-sections -fdata-sections \
    -Wall -Wextra \
    -Ivendor/FBInk -Ivendor/libxnes/src -Ivendor/snes9x/libretro -Isrc $GTK_CFLAGS \
    src/main.c src/file_picker.c src/rom_compat.c src/snes_core.c src/framebuffer_blit.c "${XNES_SOURCES[@]}" vendor/FBInk/Release/libfbink.a \
    -Wl,--gc-sections -Wl,--no-undefined -Wl,-rpath-link,"$SYSROOT/usr/lib" \
    $GTK_LIBS -lm -lrt -lpthread -ldl \
    -o dist/nes

"$STRIP" --strip-unneeded dist/nes
file dist/nes
"$READELF" -h dist/nes | tee dist/elf-header.txt
"$READELF" -A dist/nes | tee dist/elf-attributes.txt
"$READELF" -l dist/nes | tee dist/elf-program-headers.txt
"$READELF" -d dist/nes | tee dist/elf-dynamic.txt || true

grep -q 'Machine:.*ARM' dist/elf-header.txt
grep -Eq 'Version5 EABI|EABI5' dist/elf-header.txt
grep -q 'Tag_CPU_arch: v7' dist/elf-attributes.txt
grep -q 'Tag_Advanced_SIMD_arch: NEONv1' dist/elf-attributes.txt
grep -q 'Tag_ABI_VFP_args: VFP registers' dist/elf-attributes.txt
grep -q 'INTERP' dist/elf-program-headers.txt
grep -q 'Requesting program interpreter: /lib/ld-linux-armhf.so.3' dist/elf-program-headers.txt
grep -Fq 'Shared library: [libgtk-x11-2.0.so.0]' dist/elf-dynamic.txt
grep -Fq 'Shared library: [libgdk-x11-2.0.so.0]' dist/elf-dynamic.txt

# Every direct ELF dependency must exist in the firmware-derived Kindle sysroot.
while read -r needed; do
    [[ -z "$needed" ]] && continue
    if ! find "$SYSROOT/lib" "$SYSROOT/usr/lib" -name "$needed" -print -quit 2>/dev/null | grep -q .; then
        echo "Unresolved Kindle runtime dependency: $needed" >&2
        exit 1
    fi
done < <(awk -F'[][]' '/Shared library:/ {print $2}' dist/elf-dynamic.txt)

# Verify direct dependencies of the separately loaded SNES core against the
# Kindle firmware sysroot as well.
while read -r needed; do
    [[ -z "$needed" ]] && continue
    if ! find "$SYSROOT/lib" "$SYSROOT/usr/lib" -name "$needed" -print -quit 2>/dev/null | grep -q .; then
        echo "Unresolved SNES core runtime dependency: $needed" >&2
        exit 1
    fi
done < <(awk -F'[][]' '/Shared library:/ {print $2}' dist/snes9x-elf-dynamic.txt)

sha256sum dist/nes | tee dist/nes.sha256
sha256sum dist/snes9x_libretro.so | tee dist/snes9x_libretro.so.sha256

# Build an ARMv7 virtual-device binary. It uses the exact Kindle-targeted
# frontend and GTK2 ABI, but substitutes a deterministic 600x800 e-ink
# framebuffer and synthetic evdev touchscreen so CI can exercise UI flows
# under qemu-arm without pretending to emulate proprietary Kindle firmware.
"$CC" -std=gnu11 -O2 -DNDEBUG -DPLATFORM_KINDLE -DKINDLEHF_VIRTUAL_DEVICE \
    -march=armv7-a -mtune=cortex-a7 -mfpu=neon -mfloat-abi=hard -mthumb \
    -fomit-frame-pointer -fno-strict-aliasing -ffunction-sections -fdata-sections \
    -Wall -Wextra \
    -Itests/virtual-device/include -Ivendor/FBInk -Ivendor/libxnes/src \
    -Ivendor/snes9x/libretro -Isrc $GTK_CFLAGS \
    src/main.c src/file_picker.c src/rom_compat.c src/snes_core.c \
    src/framebuffer_blit.c tests/virtual-device/fbink_stub.c "\${XNES_SOURCES[@]}" \
    -Wl,--gc-sections -Wl,--no-undefined -Wl,-rpath-link,"$SYSROOT/usr/lib" \
    $GTK_LIBS -lm -lrt -lpthread -ldl -o dist/nes-virtual
"$STRIP" --strip-unneeded dist/nes-virtual
file dist/nes-virtual
"$READELF" -h dist/nes-virtual | tee dist/virtual-elf-header.txt
"$READELF" -A dist/nes-virtual | tee dist/virtual-elf-attributes.txt
grep -q 'Machine:.*ARM' dist/virtual-elf-header.txt
grep -q 'Tag_CPU_arch: v7' dist/virtual-elf-attributes.txt

# The mock libretro core makes the virtual Kindle game loop deterministic;
# it emits a synthetic SNES frame and accepts a small dummy ROM.
"$CC" -std=gnu11 -O2 -fPIC -shared -Ivendor/snes9x/libretro \
    tests/mock_snes_core.c -o dist/mock_snes_core.so
"$STRIP" --strip-unneeded dist/mock_snes_core.so
sha256sum dist/nes-virtual dist/mock_snes_core.so > dist/virtual-device-SHA256SUMS
echo "KindleHF NES/SNES build, ELF ABI checks, and virtual-device binaries built."
