#!/bin/sh
# SPDX-FileCopyrightText: 2026 NERV Systems Lab
# SPDX-License-Identifier: AGPL-3.0-only
# Stage the common desktop UI and the two native Windows engines on a Unix builder.
set -eu
cd "$(dirname "$0")/../../.."
sh axis.sh
version=$(sh packages/version.sh)
out=$PWD/build/windows-app
mkdir -p "$out"
stage=$(mktemp -d "$out/stage.XXXXXXXX")
root=$stage/root
mkdir "$root"
fetch() {
    file="$out/$1"
    if [ ! -f "$file" ]; then
        curl --fail --location --retry 3 --output "$stage/$1" "$2"
        echo "$3  $stage/$1" | shasum -a 256 -c -
        mv "$stage/$1" "$file"
    fi
    echo "$3  $file" | shasum -a 256 -c -
}
fetch view.zip https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.3650.58/microsoft.web.webview2.1.0.3650.58.nupkg 911a472128c82ac8baa0c486c23342cc9dd6e7dc50d754e676726642ca065c60
font=https://raw.githubusercontent.com/google/fonts/main/ofl/notosanssc
fetch NotoSansSC.ttf "$font/NotoSansSC%5Bwght%5D.ttf" a3041811a78c361b1de50f953c805e0244951c21c5bd412f7232ef0d899af0da
fetch OFL.txt "$font/OFL.txt" 1c05c68c34f9708415aada51f17e1b0092d2cea709bf4a94cd38114f9e73d7d9
for arch in amd64 arm64;do
    machine=$arch
    if [ "$arch" = amd64 ];then machine=x64;fi
    mkdir "$root/$arch"
    sh cli/build.sh windows "$arch" "$root/$arch/xtrim.exe" "$version"
    cp "axis/core/build/sdk/wintun/bin/$arch/wintun.dll" "$root/$arch/"
    unzip -p "$out/view.zip" "build/native/$machine/WebView2Loader.dll" >"$root/$arch/WebView2Loader.dll"
done
sh packages/notices.sh "$root"
cp axis/core/build/sdk/wintun/LICENSE.txt "$root/notices/Wintun.txt"
cp "$out/OFL.txt" "$root/notices/NotoSansSC.txt"
unzip -p "$out/view.zip" LICENSE.txt >"$root/notices/WebView2.txt"
for name in Core WinForms;do
    unzip -j "$out/view.zip" "lib/net462/Microsoft.Web.WebView2.$name.dll" -d "$root"
done
cd platforms/macos
flutter pub get --enforce-lockfile
flutter build web --release --no-pub --no-web-resources-cdn -t lib/windows.dart --dart-define=XTRIM_RELEASE="$version"
cp -R build/web "$root/ui"
find "$root/ui/canvaskit" -type f \( -name '*.symbols' -o -name 'skwasm*' -o -name 'wimp*' \) -delete
cp "$out/NotoSansSC.ttf" "$root/ui/assets/fonts/"
python3 - "$root/ui/assets/FontManifest.json" <<'PY'
import json, pathlib, sys
p = pathlib.Path(sys.argv[1])
fonts = json.loads(p.read_text())
fonts.append(dict(family='Roboto', fonts=[dict(asset='fonts/NotoSansSC.ttf')]))
p.write_text(json.dumps(fonts))
PY
convert=magick
command -v magick >/dev/null 2>&1 || convert=convert
"$convert" macos/Runner/Assets.xcassets/AppIcon.appiconset/icon_128x128@2x.png -define icon:auto-resize=256,64,48,32,16 "$stage/Xtrim.ico"
cp windows/InstallFiles.cs windows/Xtrim.cs windows/WindowTest.cs windows/app.manifest windows/compile.cmd windows/setup.nsi windows/package.py "$stage/"
printf 'static class Release { public const string Version="%s"; }\n' "$version" >"$stage/Release.cs"
echo "$stage"
