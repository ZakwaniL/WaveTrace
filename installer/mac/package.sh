#!/bin/bash
# Run from the source tree after a Release build with the matching Qt SDK.
set -euo pipefail
cd "$(dirname "$0")/../.."
[[ $(uname -s) == Darwin ]] || { echo "macOS is required" >&2; exit 1; }
build=$(cd "${1:-build/mac}" && pwd -P)
arch=$(uname -m)
case "$arch" in arm64|x86_64) ;; *) exit 1 ;; esac
src="$build/WaveTrace.app/Contents"
version=$(plutil -extract CFBundleShortVersionString raw "$src/Info.plist")
minimum=$(plutil -extract LSMinimumSystemVersion raw "$src/Info.plist")
[[ "${minimum%%.*}" -ge 15 ]] || { echo "Set CMAKE_OSX_DEPLOYMENT_TARGET to 15.0 or newer" >&2; exit 1; }
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Invalid version" >&2; exit 1; }
qt="${QT_ROOT_DIR:-$(qmake -query QT_INSTALL_PREFIX)}"
stage=$(mktemp -d "$build/wt-package.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT

app="$stage/image/WaveTrace.app"
bin="$app/Contents/MacOS"
resources="$app/Contents/Resources"
mkdir -p "$bin" "$resources/integrations" dist
step="$build/_deps/step/package/dist"
mkdir -p "$resources/licenses/step"
cp installer/licenses/step/NOTICE.txt "$step/license.occt-import-js.txt" "$step/license.occt.txt" "$resources/licenses/step/"
cp -R integrations/freertos "$resources/integrations/"
cp "$src/Info.plist" "$app/Contents/"
install -m 755 "$src/MacOS/WaveTrace" "$bin/WaveTrace"
install -m 755 "$build/WaveTrace-cli" "$bin/WaveTrace-cli"
ln -s /Applications "$stage/image/Applications"

icons="$stage/WaveTrace.iconset"
mkdir "$icons"
for n in 16 32 128 256 512; do
    sips -z "$n" "$n" assets/wavetrace.png --out "$icons/icon_${n}x${n}.png" >/dev/null
    sips -z "$((n*2))" "$((n*2))" assets/wavetrace.png --out "$icons/icon_${n}x${n}@2x.png" >/dev/null
done
iconutil -c icns "$icons" -o "$resources/WaveTrace.icns"

# Re-sign the entire bundle after fixing the install names, including the CLI.
"$qt/bin/macdeployqt" "$app" "-executable=$bin/WaveTrace-cli" -no-strip
broker="${WT_DEPS:-$(brew --prefix mosquitto)}"
if [[ -x "$broker/sbin/mosquitto" ]]; then
    broker="$broker/sbin/mosquitto"
else
    broker="$broker/bin/mosquitto"
fi
[[ -f "$broker" && -x "$broker" && ! -L "$broker" ]] || { echo "Invalid Mosquitto executable: $broker" >&2; exit 1; }
install -m 755 "$broker" "$bin/mosquitto"
python3 installer/mac/bundle.py "$app" "$qt" "$broker" "$arch" "$version"

name="WaveTrace-v$version-macos-$arch.dmg"
# DiskImages can briefly keep the staging volume busy on hosted runners.
for attempt in 1 2 3 4; do
    if output=$(LC_ALL=C hdiutil create -ov -volname "WaveTrace $version" -srcfolder "$stage/image" -fs HFS+ -format UDZO "$stage/$name" 2>&1); then
        printf '%s\n' "$output"
        break
    fi
    printf '%s\n' "$output" >&2
    if [[ "$output" != *"Resource busy"* || "$attempt" == 4 ]]; then
        exit 1
    fi
    sleep "$((attempt * 5))"
done
hdiutil verify "$stage/$name"
mv -f "$stage/$name" "dist/$name"
(
    cd dist
    shasum -a 256 "$name" > "$name.sha256"
    shasum -a 256 -c "$name.sha256"
    cat "$name.sha256"
)
