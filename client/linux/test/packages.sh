#!/bin/bash
# Installs the packages in clean distributions and clicks a color in the window, on X11 and on
# Wayland, with a simulated strip. Needs Docker: packages.sh x64|x86|arm64 PACKAGES SCREENSHOTS
set -eu
arch=$1 packages=$2 screenshots=$3
screen=ledbridge-test-$arch-$$

bare=debian:12
case $arch in
x64) images="debian:12 debian:13 ubuntu:24.04 fedora:latest almalinux:9 almalinux:10 archlinux:latest" ;;
arm64) images="debian:12 debian:13 ubuntu:24.04 fedora:latest almalinux:9 almalinux:10" ;;
x86) images="i386/debian:12 ubuntu:24.04 fedora:latest almalinux:9" bare=i386/debian:12 ;;
*) echo "Unknown architecture: $arch" && exit 1 ;;
esac

# Everything runs in containers that end by themselves; this one has the displays and the strip.
docker run -d --rm --name "$screen" --ipc shareable -v /shared -v /tmp/.X11-unix \
    debian:12 sleep 1500 >/dev/null
docker cp "$(dirname "$0")/." "$screen:/shared/test"
docker cp "$packages/." "$screen:/shared/packages"

name() { echo "$screen-$1" | tr ':/' '--'; }
prepare() { # IMAGE PACKAGE
    local rights=
    if [ "$2" = Flatpak ]; then # It makes containers of its own.
        rights="--cap-add SYS_ADMIN --cap-add NET_ADMIN --security-opt seccomp=unconfined
            --security-opt apparmor=unconfined --security-opt systempaths=unconfined"
    fi
    # shellcheck disable=SC2086
    docker run -d --rm --name "$(name "$1-$2")" --network "container:$screen" $rights \
        --ipc "container:$screen" --volumes-from "$screen" "$1" sleep 1500 >/dev/null
    docker exec "$(name "$1-$2")" sh /shared/test/install.sh "$2" "$arch"
}
failed=
use() { # IMAGE PACKAGE x11|wayland LANGUAGE
    local container=$1-$2
    [ "$2" = tar.gz ] && container=$1-package
    docker exec "$screen" touch /shared/using
    docker exec "$(name "$container")" bash /shared/test/start.sh "$2" "$arch" "$3" "$4" &
    docker exec "$screen" python3 /shared/test/window.py "$1 $2" "$3" ||
        failed="$failed, $1 $2 on $3"
    wait $! || true
}

pids=
docker exec "$screen" sh /shared/test/screen.sh &
pids="$pids $!"
for image in $images; do
    prepare "$image" package &
    pids="$pids $!"
done
prepare "$bare" AppImage &
pids="$pids $!"
if [ "$arch" != x86 ]; then
    prepare fedora:latest Flatpak &
    pids="$pids $!"
fi
for pid in $pids; do
    wait "$pid" || failed="$failed, installation"
done

if [ -z "$failed" ]; then
    for image in $images; do
        use "$image" package x11 en_US.UTF-8
        use "$image" package wayland ro_RO.UTF-8
    done
    use "$bare" AppImage x11 ro_RO.UTF-8
    use "$bare" AppImage wayland en_US.UTF-8
    use ubuntu:24.04 tar.gz x11 ro_RO.UTF-8
    use ubuntu:24.04 tar.gz wayland en_US.UTF-8
    if [ "$arch" != x86 ]; then
        use fedora:latest Flatpak x11 en_US.UTF-8
        use fedora:latest Flatpak wayland ro_RO.UTF-8
    fi
fi
mkdir -p "$screenshots"
docker cp "$screen:/shared/screenshots/." "$screenshots" || true
if [ -n "$failed" ]; then
    echo "FAILED: ${failed#, }"
    exit 1
fi
echo "PASS: every package works on X11 and Wayland"
