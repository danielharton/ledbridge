#!/bin/sh
# Installs one package and nothing else: install.sh package|AppImage|Flatpak x64|x86|arm64
set -eu
. /etc/os-release
export DEBIAN_FRONTEND=noninteractive
file=$(ls /shared/packages/LedBridge-*-linux-"$2".tar.gz)
file=${file%.tar.gz}
install() {
    if [ "$1" = Flatpak ]; then
        dnf -y install --setopt=install_weak_deps=False flatpak dbus-daemon
        flatpak remote-add --if-not-exists flathub https://flathub.org/repo/flathub.flatpakrepo
        flatpak install -y --noninteractive "$file.flatpak"
        return
    fi
    case "$ID" in
    debian | ubuntu)
        [ "$ID-$2" = ubuntu-x86 ] && dpkg --add-architecture i386
        apt-get -qq update
        if [ "$1" = AppImage ]; then
            # What the AppImage expects from a desktop. GTK is not among them.
            apt-get -qq install -y --no-install-recommends libfontconfig1 libfribidi0 \
                libharfbuzz0b libx11-6 libx11-xcb1 libxcb1 libwayland-client0 libstdc++6 \
                xkb-data shared-mime-info
        else
            apt-get -qq install -y --no-install-recommends "$file.deb"
        fi
        ;;
    arch)
        pacman -Syu --noconfirm
        pacman -U --noconfirm "$file.pkg.tar.zst"
        ;;
    *) dnf -y install --setopt=install_weak_deps=False --nogpgcheck "$file.rpm" ;;
    esac
}
for _ in 1 2 3; do # Mirrors are sometimes out of reach.
    if (install "$1" "$2") >/tmp/install.log 2>&1; then
        echo "$PRETTY_NAME: $1 is ready"
        exit
    fi
    sleep 5
done
echo "== $PRETTY_NAME: $1 does not install"
tail -30 /tmp/install.log
exit 1
