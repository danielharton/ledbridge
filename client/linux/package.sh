#!/bin/sh
# Packs the built client: package.sh x64|x86|arm64 OUTPUT. Meant for a container of its own, like
# build.sh: its temporary files stay behind.
set -eu
arch=$1
here=$(cd "$(dirname "$0")" && pwd)
client=$(dirname "$here")
mkdir -p "$2"
output=$(cd "$2" && pwd)
id=com.lupbyte.ledbridge
VERSION=$(sed -n 's/^project(.* VERSION \([0-9.]*\).*/\1/p' "$client/CMakeLists.txt")
name="LedBridge-$VERSION-linux-$arch"
work=$(mktemp -d)

RPM_BITS="()(64bit)" RPM_BITS_ONLY="(64bit)"
case $arch in
x64) NFPM_ARCH=amd64 machine=x86_64 ;;
arm64) NFPM_ARCH=arm64 machine=aarch64 ;;
x86) NFPM_ARCH=386 machine=i686 RPM_BITS="" RPM_BITS_ONLY="" ;;
*) echo "Unknown architecture: $arch" && exit 1 ;;
esac

STAGE="$work/stage"
DESTDIR="$STAGE" cmake --install "$client/out/build/linux-$arch" --prefix /usr \
    --component client --strip
desktop-file-validate "$STAGE/usr/share/applications/$id.desktop"

echo "== tar.gz"
mkdir "$work/$name"
cp -R "$STAGE/usr/bin" "$STAGE/usr/share" "$here/README.txt" "$work/$name"
tar -C "$work" --owner=0 --group=0 -czf "$output/$name.tar.gz" "$name"

echo "== Debian, Red Hat and Fedora, Arch"
if ! command -v nfpm >/dev/null; then
    tool=x86_64
    [ "$(uname -m)" = aarch64 ] && tool=arm64
    nfpm=2.49.2
    curl -fsSL "https://github.com/goreleaser/nfpm/releases/download/v$nfpm/nfpm_${nfpm}_Linux_$tool.tar.gz" |
        tar -C "$work" -xzf - nfpm
    PATH="$work:$PATH"
fi
export STAGE VERSION RPM_BITS RPM_BITS_ONLY
pack() { NFPM_ARCH=$3 nfpm package -f "$here/nfpm.yaml" -p "$1" -t "$output/$name$2" >/dev/null; }
pack deb .deb "$NFPM_ARCH"
pack rpm .rpm "$machine"
pack archlinux .pkg.tar.zst "$machine"

echo "== AppImage"
app="$work/app"
mkdir -p "$app/usr/lib"
cp -R "$STAGE/usr" "$app"
cp "$here/AppRun" "$app"
chmod +x "$app/AppRun"
cp "$app/usr/share/applications/$id.desktop" "$app"
cp "$app/usr/share/icons/hicolor/256x256/apps/$id.png" "$app"
ln -s "$id.png" "$app/.DirIcon"
# What every desktop has in a version that fits its own drivers and fonts stays there.
system='^(ld-linux.*|lib(c|m|dl|rt|pthread|resolv|stdc\+\+|gcc_s|X11|X11-xcb|xcb|wayland-client'
system="$system|fontconfig|freetype|harfbuzz|fribidi|gmp|z|expat|uuid|p11-kit|com_err|GL|EGL|gbm"
system="$system|drm))\.so"
# GTK loads its icons with this plugin; without a folder it is found like any other library.
images=$(dirname "$(ldd "$app/usr/bin/ledbridge-client" | awk '/libgdk_pixbuf/ {print $3}')")
images="$images/gdk-pixbuf-2.0/2.10.0"
cp "$images/loaders/libpixbufloader-svg.so" "$app/usr/lib"
# The empty line at the end is part of the entry.
sed -n '/libpixbufloader-svg.so"$/,/^$/p' "$images/loaders.cache" | sed '1s|/.*/||' \
    >"$app/usr/lib/loaders.cache"
ldd "$app/usr/bin/ledbridge-client" "$images/loaders/libpixbufloader-svg.so" |
    awk '$2 == "=>" {print $1, $3}' | sort -u |
    while read -r library path; do
        echo "$library" | grep -qE "$system" && continue
        cp -L "$path" "$app/usr/lib/$library"
        license="/usr/share/licenses/$(rpm -qf --qf '%{name}' "$path")"
        [ ! -d "$license" ] || cp -R "$license" "$app/usr/share/licenses"
    done
curl -fsSL -o "$work/runtime" \
    "https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-$machine"
mksquashfs "$app" "$work/app.squashfs" -root-owned -noappend -quiet -no-progress -comp zstd
cat "$work/runtime" "$work/app.squashfs" >"$output/$name.AppImage"
chmod +x "$output/$name.AppImage"

if [ "$arch" = x86 ]; then
    echo "== No Flatpak: its runtimes no longer exist for x86"
else
    echo "== Flatpak"
    # "flatpak build-init" would need the whole SDK installed, only to write this.
    mkdir -p "$work/flatpak/files" "$work/flatpak/var/tmp"
    printf '[Application]\nname=%s\nruntime=org.gnome.%s\nsdk=org.gnome.%s\n' \
        "$id" "Platform/$machine/51" "Sdk/$machine/51" >"$work/flatpak/metadata"
    cp -R "$STAGE/usr/bin" "$STAGE/usr/share" "$work/flatpak/files"
    flatpak build-finish "$work/flatpak" --command=ledbridge-client --share=network --share=ipc \
        --socket=wayland --socket=fallback-x11 --system-talk-name=org.bluez
    flatpak build-export "--arch=$machine" --disable-sandbox "$work/repository" "$work/flatpak"
    flatpak build-bundle "--arch=$machine" "$work/repository" "$output/$name.flatpak" "$id" \
        --runtime-repo=https://flathub.org/repo/flathub.flatpakrepo
fi
ls -l "$output"
