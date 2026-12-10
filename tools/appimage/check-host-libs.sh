#!/usr/bin/env bash
#
# Fails when an AppDir's bundled ELF files need a shared library that the AppDir does not ship and that
# is not on the reviewed host allowlist below.
#
# Every soname left out of the AppDir becomes a hard requirement on the user's machine. libmpv is linked
# BIND_NOW, so one missing library anywhere in its closure fails the whole dlopen and video playback is
# gone, and dlerror names only the first missing library. This happened with libsndio.so.7: Ubuntu's
# libopenal needs it, Fedora does not install sndio by default, and Arch's sndio 1.11 moved to
# libsndio.so.9. libcaca, libsixel and libOpenCL were missing in the same way on stock Arch or Fedora
# with mpv installed. So nothing may become host-provided without someone deciding it on purpose.
#
# Usage:
#   tools/appimage/check-host-libs.sh <AppDir>
#
# The AppDir can be the one make-appimage.sh stages, or a shipped AppImage unpacked with
# `./ofs-ng.AppImage --appimage-extract` (which gives squashfs-root/). The check only reads ELF headers,
# so it runs the same on any Linux host.

set -euo pipefail

die() { printf '\033[1;31merror:\033[0m %s\n' "$*" >&2; exit 1; }

[ $# -eq 1 ] || die "usage: $(basename "$0") <AppDir>"
appdir="$1"
[ -d "${appdir}/usr/lib" ] || die "${appdir}/usr/lib not found; is this an AppDir?"
command -v readelf >/dev/null || die "readelf not found (binutils)"

# A soname belongs here only when the user's machine has to provide it. Two kinds qualify: a library
# every supported desktop already has, or one that is coupled to the host's drivers, display server,
# daemons or desktop and so must not be shadowed by a copy from the build container. "OFS never uses
# this part of mpv" does not qualify by itself. Unused code still has to load, and a library like that
# should be bundled instead. See the exclude list in make-appimage.sh for why each group stays
# host-provided.
host_libs=(
    # glibc and the toolchain runtime. These set the glibc floor and are never bundled.
    ld-linux-x86-64.so.2 libc.so.6 libm.so.6 libresolv.so.2 libgcc_s.so.1 libstdc++.so.6 libz.so.1
    # Graphics and compute dispatch: must match the host's drivers and ICDs.
    libEGL.so.1 libGL.so.1 libgbm.so.1 libdrm.so.2 libvulkan.so.1 libvdpau.so.1
    libva.so.2 libva-drm.so.2 libva-x11.so.2 libva-wayland.so.2
    # Display server clients.
    libX11.so.6 libXext.so.6 libXpresent.so.1 libXrandr.so.2 libXss.so.1 libXv.so.1
    libxcb.so.1 libxcb-shape.so.0 libxcb-shm.so.0 libxcb-xfixes.so.0
    libwayland-client.so.0 libwayland-cursor.so.0 libwayland-egl.so.1 libxkbcommon.so.0
    # Sound server clients. SDL's audio backends dlopen these, so a bundled copy would shadow the host's.
    libasound.so.2 libpulse.so.0 libpipewire-0.3.so.0 libjack.so.0
    # The host's GTK desktop stack, which SDL's native file dialog runs on.
    libglib-2.0.so.0 libgobject-2.0.so.0 libcairo.so.2 librsvg-2.so.2
    libfontconfig.so.1 libfreetype.so.6 libfribidi.so.0 libharfbuzz.so.0
    # System glue that host-provided libraries above also use, so it must match the host. OpenSSL is
    # not here: Fedora 45 ships only libssl.so.4, so make-appimage.sh grafts a private copy instead.
    libcom_err.so.2 libgmp.so.10 libgpg-error.so.0 libusb-1.0.so.0
    # An mpv video output: Ubuntu's SDL2 would bring a second SDL and its backends into the process.
    libSDL2-2.0.so.0
)

declare -A allowed=()
for so in "${host_libs[@]}"; do allowed[$so]=1; done

declare -A shipped=()
for f in "${appdir}"/usr/lib/*; do shipped[$(basename "$f")]=1; done

# The ELF files the loader maps from the AppDir: the bundled closure and the binaries in usr/bin. The
# .NET runtime under usr/share/dotnet is left out. It is Microsoft's portable build, and it loads its
# optional native dependencies (ICU, OpenSSL) with dlopen, which ELF headers do not show.
mapfile -t elves < <(find "${appdir}/usr/lib" "${appdir}/usr/bin" -maxdepth 1 -type f \
    \( -name '*.so*' -o -perm -u+x \) | sort)

declare -A missing=()
for f in "${elves[@]}"; do
    # readelf fails on a non-ELF executable (a script). It has no NEEDED entries to check anyway.
    needed=$(readelf -d "$f" 2>/dev/null | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p') || continue
    for so in $needed; do
        [ -n "${shipped[$so]:-}" ] && continue
        [ -n "${allowed[$so]:-}" ] && continue
        missing[$so]+=" $(basename "$f")"
    done
done

if [ ${#missing[@]} -gt 0 ]; then
    {
        printf '\033[1;31merror:\033[0m bundled libraries need host libraries that are not on the allowlist:\n'
        for so in $(printf '%s\n' "${!missing[@]}" | sort); do
            printf '    %-28s needed by%s\n' "$so" "${missing[$so]}"
        done
        printf '  Bundle each one: remove its pattern from ofs_excludes in make-appimage.sh. If it really must\n'
        printf '  match the host, add it to host_libs in %s with the reason.\n' "$(basename "${BASH_SOURCE[0]}")"
    } >&2
    exit 1
fi

printf 'host libraries OK: %d ELF files checked, every unbundled dependency is on the allowlist\n' \
    "${#elves[@]}" >&2
