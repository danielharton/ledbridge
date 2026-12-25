#!/bin/sh
# Installs what building and packing needs, on AlmaLinux 9: dependencies.sh x64|x86|arm64
set -eu
install="dnf -q -y install --setopt=install_weak_deps=False"
$install dnf-plugins-core
dnf config-manager --set-enabled crb
$install cmake ninja-build gcc-c++ tar gzip binutils \
    dbus-daemon python3-gobject-base desktop-file-utils flatpak squashfs-tools \
    gtk3-devel gnutls-devel librsvg2
if [ "$1" = x86 ]; then
    # dnf would install the 64-bit version of every library these depend on.
    # shellcheck disable=SC2046
    $install --skip-broken libgcc.i686 librsvg2.i686 $(rpm -qa --qf '%{name}.i686\n' '*-devel' | sort -u)
fi
