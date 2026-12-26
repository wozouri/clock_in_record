#!/bin/bash
# Usage: package-macos.sh build/mac output-directory [--release]
set -euo pipefail
build="$(cd "${1:?build directory}" && pwd)"
output="${2:?new output directory}"
mode="${3:---local}"
[[ "$mode" == --local || "$mode" == --release ]] || exit 2
[[ ! -e "$output" ]] || { echo "Use a new output directory" >&2; exit 1; }
mkdir -p "$output"/{installers,packages}
output="$(cd "$output" && pwd)"
stage="$(mktemp -d "$build/package.XXXXXX")"
app="$stage/AttendanceApp.app"
ditto "$build/AttendanceApp.app" "$app"
contents="$app/Contents"
plist="$contents/Info.plist"
version="v$(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$plist")"
[[ "$version" =~ ^v[0-9]{4}\.[0-9]{2}\.[0-9]{2}$ ]]
[[ "$(/usr/libexec/PlistBuddy -c 'Print CFBundleIdentifier' "$plist")" == com.wozouri.attendance ]]
[[ -x "$contents/Helpers/AttendanceUpdater" ]]
base="AttendanceApp-$version-macos-arm64"
identity=-
sign=(--force --sign - --timestamp=none)
if [[ "$mode" == --release ]]; then
    [[ -z "$(git status --porcelain --untracked-files=no)" ]]
    [[ "$(git rev-parse HEAD)" == "$(git rev-parse origin/main)" ]]
    tag="${RELEASE_TAG:-$version}"
    [[ "$tag" == "$version" || "$tag" == "$version"-r* ]]
    [[ "$(git cat-file -t "$tag")" == tag && "$(git rev-parse "$tag^{}")" == "$(git rev-parse HEAD)" ]]
    identity="${MAC_SIGN_IDENTITY:?Developer ID Application identity required}"
    profile="${MAC_NOTARY_PROFILE:?Keychain profile required}"
    sign=(--force --options runtime --timestamp --sign "$identity")
fi
qt="${QT_MAC_ROOT:-$(qmake -query QT_INSTALL_PREFIX)}"
sqlite="$contents/PlugIns/sqldrivers/libqsqlite.dylib"
mkdir -p "$(dirname "$sqlite")"
cp "$qt/plugins/sqldrivers/libqsqlite.dylib" "$sqlite"
"$qt/bin/macdeployqt" "$app" -no-strip -always-overwrite -executable="$sqlite"
[[ -f "$contents/PlugIns/platforms/libqcocoa.dylib" && -f "$sqlite" ]]
while IFS= read -r -d '' binary; do
    if ! file -b "$binary" | grep -q Mach-O; then continue; fi
    lipo "$binary" -verify_arch arm64
    if [[ "$binary" == *.dylib ]]; then
        install_name_tool -id "@rpath/$(basename "$binary")" "$binary"
    fi
    if otool -L "$binary" | tail -n +2 | grep -Ev '^[[:space:]]+(@|/usr/lib/|/System/)' ; then
        echo "External dependency: $binary" >&2; exit 1
    fi
    codesign "${sign[@]}" "$binary"
done < <(find "$contents/Frameworks" "$contents/PlugIns" "$contents/Helpers" "$contents/MacOS" -type f -print0)
for fw in "$contents"/Frameworks/*.framework; do codesign "${sign[@]}" "$fw"; done
codesign "${sign[@]}" "$app"
codesign --verify --deep --strict "$app"
echo "Staged application: $app"
env -u QT_PLUGIN_PATH -u DYLD_FRAMEWORK_PATH -u DYLD_LIBRARY_PATH "$contents/MacOS/AttendanceApp" --check-bundle
if [[ "$mode" == --release ]]; then
    codesign --verify -R='anchor apple generic and certificate leaf[subject.OU] = "DPG2R9596A" and identifier "com.wozouri.attendance"' "$app"
    ditto -c -k --keepParent "$app" "$stage/notary.zip"
    xcrun notarytool submit "$stage/notary.zip" --keychain-profile "$profile" --wait
    xcrun stapler staple "$app"
    xcrun stapler validate "$app"
    spctl --assess --type execute --verbose "$app"
fi
zip="$output/packages/$base.zip"
dmg="$output/installers/$base.dmg"
ditto -c -k --keepParent --norsrc "$app" "$zip"
mkdir "$stage/image"
ditto "$app" "$stage/image/工时簿.app"
ln -s /Applications "$stage/image/Applications"
hdiutil create -format UDZO -volname "工时簿 $version" -srcfolder "$stage/image" "$dmg"
if [[ "$mode" == --release ]]; then
    codesign --timestamp --sign "$identity" "$dmg"
    xcrun notarytool submit "$dmg" --keychain-profile "$profile" --wait
    xcrun stapler staple "$dmg"
    xcrun stapler validate "$dmg"
    mkdir "$stage/verify"
    tar -xf "$zip" -C "$stage/verify" --no-same-owner
    codesign --verify --deep --strict "$stage/verify/AttendanceApp.app"
    xcrun stapler validate "$stage/verify/AttendanceApp.app"
    spctl --assess --type execute "$stage/verify/AttendanceApp.app"
    python3 - "$output" "$version" "$base" <<'PY'
from pathlib import Path
import hashlib, json, sys, datetime
out, version, base = sys.argv[1:]
root = Path(out)
package, installer = f"packages/{base}.zip", f"installers/{base}.dmg"
notes = Path(f"docs/release-{version[1:]}.md").read_text().split("## 更新说明\n",1)[1].split("\n## ",1)[0].strip()
manifest = dict(available=True, target="macos-arm64", version=version, notes=notes,
    publishedAt=datetime.datetime.now().isoformat(timespec="minutes"),
    downloadUrl="/"+package, installerUrl="/"+installer,
    sha256=hashlib.sha256((root/package).read_bytes()).hexdigest(),
    installerSha256=hashlib.sha256((root/installer).read_bytes()).hexdigest())
(root/"manifest-macos.json").write_text(json.dumps(manifest,ensure_ascii=False,indent=2)+"\n")
PY
fi
(cd "$output" && shasum -a 256 installers/*.dmg packages/*.zip > SHA256SUMS)
echo "Packages: $output"
