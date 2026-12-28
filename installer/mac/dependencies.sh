#!/bin/bash
# Build the three small native dependencies where Homebrew has no Intel bottles.
set -euo pipefail
: "${WT_DEPS:?Set WT_DEPS to an empty build prefix}"
mkdir -p "$WT_DEPS/src" "$WT_DEPS/sbin"
prefix=$(cd "$WT_DEPS" && pwd -P)
fetch_source() {
    local project="$1" tag="$2" ref="$3" name="$4"
    git clone --depth 1 -b "$tag" "https://github.com/$project.git" "$prefix/src/$name"
    test "$(git -C "$prefix/src/$name" rev-parse "refs/tags/$tag")" = "$ref"
}
fetch_source libusb/hidapi hidapi-0.15.0 dbff4ea89f55a572aeb0c53a7b32ea70853ec260 hidapi
fetch_source DaveGamble/cJSON v1.7.19 c859b25da02955fef659d658b8f324b5cde87be3 cjson
fetch_source eclipse-mosquitto/mosquitto v2.1.4 3717f2a9ba40e06ebe598663c7f80c167d37ace3 mosquitto

configure() {
    local name="$1"
    shift
    cmake -S "$prefix/src/$name" -B "$prefix/build/$name" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
        -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_PREFIX_PATH="$prefix" "$@"
}
configure hidapi -DBUILD_SHARED_LIBS=OFF -DHIDAPI_BUILD_HIDTEST=OFF -DHIDAPI_WITH_TESTS=OFF
configure cjson -DBUILD_SHARED_LIBS=OFF -DENABLE_CJSON_TEST=OFF -DENABLE_CJSON_UNINSTALL=OFF
for name in hidapi cjson; do
    cmake --build "$prefix/build/$name" --parallel 3
    cmake --install "$prefix/build/$name"
done
configure mosquitto -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)" \
    -DWITH_TESTS=OFF -DWITH_APPS=OFF -DWITH_CLIENTS=OFF -DWITH_PLUGINS=OFF \
    -DWITH_DOCS=OFF -DWITH_CTRL_SHELL=OFF -DWITH_LIB_CPP=OFF -DWITH_LTO=OFF \
    -DWITH_TLS=ON -DWITH_SHARED_LIBCOMMON=OFF -DCMAKE_DISABLE_FIND_PACKAGE_argon2=TRUE
cmake --build "$prefix/build/mosquitto" --parallel 3 --target mosquitto
install -m 755 "$prefix/build/mosquitto/src/mosquitto" "$prefix/sbin/mosquitto"
test -f "$prefix/lib/libhidapi.a"
"$prefix/sbin/mosquitto" -h
