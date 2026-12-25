#!/bin/sh
# Builds, tests and packs the client. Run it in the root of the project like this, with Docker:
#   docker run --rm -v "$PWD:/src" -w /src almalinux:9 sh client/linux/build.sh x64 client/out/packages
set -eu
here=$(cd "$(dirname "$0")" && pwd)
sh "$here/dependencies.sh" "$1"
(
    cd "$here/.."
    cmake --preset "linux-$1"
    cmake --build --preset "linux-$1"
    ctest --preset "linux-$1"
)
sh "$here/package.sh" "$1" "$2"
