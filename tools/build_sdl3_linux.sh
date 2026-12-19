#!/bin/bash
# Builds SDL3 (3.2.28, zlib licence) for the 32-bit Linux build of Sherman into
# third_party/sdl3/linux-i686 (libSDL3.a and its headers). SDL is static; the system's own
# libraries (X11, Wayland, ALSA, PulseAudio, D-Bus, udev, OpenGL) are opened at run time, so only
# their headers are needed here, and 32-bit copies of them on the player's system.
#   tools/build_sdl3_linux.sh <SDL3-3.2.28 source folder>
# Needs gcc with -m32, cmake, ninja, and the -dev packages of the libraries above (64-bit headers
# serve: the libraries' 32-bit .so files are found through the stand-in folder made below).
set -e
src=$(cd "$1" && pwd); here=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d); dev="$work/i386dev"; mkdir -p "$dev"
# the link checks of SDL's configuration look for lib*.so: point them at the 32-bit libraries
for f in /usr/lib/i386-linux-gnu/lib{X11,Xext,Xcursor,Xi,Xrandr,Xfixes,Xss,asound,pulse,udev,dbus-1,wayland-client,wayland-cursor,wayland-egl,xkbcommon,EGL,GL,X11-xcb,xcb,Xrender}.so.*; do
    [ -e "$f" ] || continue; b=$(basename "$f"); n="${b%%.so*}.so"; [ -e "$dev/$n" ] || ln -s "$f" "$dev/$n"
done
CFLAGS="-m32" CXXFLAGS="-m32" LDFLAGS="-m32 -L$dev" PKG_CONFIG_LIBDIR=/usr/lib/x86_64-linux-gnu/pkgconfig:/usr/share/pkgconfig \
cmake -S "$src" -B "$work/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_LIBRARY_PATH="$dev" \
    -DCMAKE_IGNORE_PATH=/usr/lib/x86_64-linux-gnu -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF \
    -DSDL_EXAMPLES=OFF -DSDL_DEPS_SHARED=ON -DSDL_WAYLAND_LIBDECOR=OFF -DSDL_PIPEWIRE=OFF -DSDL_JACK=OFF -DSDL_SNDIO=OFF \
    -DSDL_IBUS=OFF -DSDL_VULKAN=OFF -DSDL_KMSDRM=OFF -DSDL_HIDAPI_LIBUSB=OFF -DCMAKE_INSTALL_PREFIX="$work/inst"
ninja -C "$work/build" install
mkdir -p "$here/third_party/sdl3/linux-i686/include"
cp "$work/inst/lib/libSDL3.a" "$here/third_party/sdl3/linux-i686/"
cp "$work/inst/share/licenses/SDL3/LICENSE.txt" "$here/third_party/sdl3/linux-i686/"
rm -rf "$here/third_party/sdl3/linux-i686/include/SDL3"; cp -r "$work/inst/include/SDL3" "$here/third_party/sdl3/linux-i686/include/"
rm -rf "$work"
echo "SDL3 for 32-bit Linux: third_party/sdl3/linux-i686"
