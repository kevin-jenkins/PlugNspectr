#!/bin/bash
# make-release-macos.sh - package a PlugNspectr macOS release: a zip and a .pkg.
# The macOS twin of make-release.ps1.
#
# Builds are NOT run here. Build Release with the top-level CMake project first:
#
#     cmake -B build -DJUCE_DIR=/path/to/JUCE -DCMAKE_BUILD_TYPE=Release
#     cmake --build build --config Release --parallel
#     packaging/make-release-macos.sh 1.4.0 [out-dir] [build-dir]
#
# Refuses to package if any bundle:
#   - reports a version other than the one being released,
#   - is not universal (arm64 + x86_64),
#   - has a VST3 class ID other than the released one,
#   - has AU codes (type, manufacturer, subtype) other than the pinned ones.
#
# Produces in out-dir (default: the current folder):
#   PlugNspectr-<Version>-macOS.zip  VST3/ and AU/ folders, plus INSTALL.txt
#   PlugNspectr-<Version>-macOS.pkg  installs into /Library/Audio/Plug-Ins/{VST3,Components}
#
# Unsigned for now; signing and notarization come later.
set -euo pipefail

usage() { echo "usage: $0 <version> [out-dir] [build-dir]" >&2; exit 2; }
[ $# -ge 1 ] || usage
VERSION="$1"
OUT_DIR="${2:-$PWD}"
REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${3:-$REPO_ROOT/build}"
NAME="PlugNspectr-$VERSION-macOS"
PKG_ID="com.biltroyaudio.plugnspectr"

die() { echo "error: $*" >&2; exit 1; }

# One line per plugin: CMake target, product name, VST3 class ID, AU subtype.
# The class IDs are the released ones (the same as make-release.ps1 and
# macos.yml check); a different one makes hosts treat the plugin as new and
# saved projects lose their instances. The AU codes are what Logic keys saved
# instances on: type aufx (effect), manufacturer Bilt, subtype the plugin code.
PLUGINS=(
  "PlugNspectrPre|PlugNspectrPre|565354424E5350706C75676E73706563|BNSP"
  "PlugNspectrPost|PlugNspectrPost|565354424E5351706C75676E73706563|BNSQ"
  "BiltroyScope|Biltroy Scope|ABCDEF019182FAEB42696C7442536370|BScp"
)
AU_TYPE="aufx"
AU_MANUFACTURER="Bilt"

plist() { /usr/libexec/PlistBuddy -c "Print :$2" "$1" 2>/dev/null || true; }

check_universal() {
  local bin="$1" archs
  archs="$(lipo -archs "$bin")"
  [[ " $archs " == *" arm64 "* && " $archs " == *" x86_64 "* ]] ||
    die "$bin is not universal (has: $archs)"
}

check_version() {
  local bundle="$1" v
  v="$(plist "$bundle/Contents/Info.plist" CFBundleShortVersionString)"
  [ "$v" = "$VERSION" ] || die "$bundle reports version '$v', not $VERSION - bump the CMake project version and rebuild"
}

check_vst3() {
  local product="$1" cid="$2" bundle="$3" info found
  [ -d "$bundle" ] || die "missing $bundle - build Release first"
  check_version "$bundle"
  check_universal "$bundle/Contents/MacOS/$product"
  info="$bundle/Contents/Resources/moduleinfo.json"
  [ -f "$info" ] || die "$bundle has no moduleinfo.json"
  grep -q "\"Version\": *\"$VERSION\"" "$info" || die "$info does not report Version $VERSION"
  found="$(grep -o '"CID": *"[0-9A-F]*"' "$info" | head -1 | grep -o '[0-9A-F]\{32\}' || true)"
  [ "$found" = "$cid" ] || die "$product VST3 class ID is '$found', not the released $cid"
}

check_au() {
  local product="$1" subtype="$2" bundle="$3" p
  [ -d "$bundle" ] || die "missing $bundle - build Release first"
  check_version "$bundle"
  check_universal "$bundle/Contents/MacOS/$product"
  p="$bundle/Contents/Info.plist"
  [ "$(plist "$p" AudioComponents:0:type)" = "$AU_TYPE" ] || die "$product AU type is not $AU_TYPE"
  [ "$(plist "$p" AudioComponents:0:manufacturer)" = "$AU_MANUFACTURER" ] || die "$product AU manufacturer is not $AU_MANUFACTURER"
  [ "$(plist "$p" AudioComponents:0:subtype)" = "$subtype" ] || die "$product AU subtype is not $subtype"
}

# INSTALL.txt comes from the tracked macOS template. Its licence paragraph
# must match the Windows template's word for word, so the two can't drift.
render_install() {
  local mac="$REPO_ROOT/packaging/INSTALL-macOS.txt" win="$REPO_ROOT/packaging/INSTALL.txt"
  [ -f "$mac" ] || die "missing template $mac"
  if ! diff -q <(sed -n '/^Licensed under/,$p' "$win" | tr -d '\r') \
               <(sed -n '/^Licensed under/,$p' "$mac" | tr -d '\r') >/dev/null; then
    die "the licence text in INSTALL-macOS.txt differs from INSTALL.txt"
  fi
  sed "s/{VERSION}/$VERSION/g" "$mac" > "$1"
}

# ---- Check and stage -------------------------------------------------------
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
ZIP_ROOT="$STAGE/zip/$NAME"
PKG_ROOT="$STAGE/pkg/Library/Audio/Plug-Ins"
mkdir -p "$ZIP_ROOT/VST3" "$ZIP_ROOT/AU" "$PKG_ROOT/VST3" "$PKG_ROOT/Components" "$OUT_DIR"

for entry in "${PLUGINS[@]}"; do
  IFS='|' read -r target product cid subtype <<< "$entry"
  vst3="$BUILD_DIR/${target}_artefacts/Release/VST3/$product.vst3"
  au="$BUILD_DIR/${target}_artefacts/Release/AU/$product.component"
  check_vst3 "$product" "$cid" "$vst3"
  check_au   "$product" "$subtype" "$au"
  echo "$product: version $VERSION, universal, VST3 $cid, AU $AU_TYPE/$subtype/$AU_MANUFACTURER"
  ditto "$vst3" "$ZIP_ROOT/VST3/$product.vst3"
  ditto "$au"   "$ZIP_ROOT/AU/$product.component"
  ditto "$vst3" "$PKG_ROOT/VST3/$product.vst3"
  ditto "$au"   "$PKG_ROOT/Components/$product.component"
done
render_install "$ZIP_ROOT/INSTALL.txt"

# ---- Zip -------------------------------------------------------------------
ZIP="$OUT_DIR/$NAME.zip"
rm -f "$ZIP"
ditto -c -k --keepParent "$ZIP_ROOT" "$ZIP"   # keeps bundle symlinks and metadata

# ---- Installer -------------------------------------------------------------
# pkgbuild marks bundles relocatable by default: the installer would then put
# an update wherever it finds an older copy with the same bundle ID (a user's
# ~/Library copy, say) instead of the system folders. Turn that off.
COMPONENTS="$STAGE/components.plist"
pkgbuild --analyze --root "$STAGE/pkg" "$COMPONENTS" >/dev/null
i=0
while /usr/libexec/PlistBuddy -c "Print :$i" "$COMPONENTS" >/dev/null 2>&1; do
  # Not every entry carries the key, so replace it rather than set it.
  /usr/libexec/PlistBuddy -c "Delete :$i:BundleIsRelocatable" "$COMPONENTS" 2>/dev/null || true
  /usr/libexec/PlistBuddy -c "Add :$i:BundleIsRelocatable bool false" "$COMPONENTS"
  i=$((i + 1))
done
[ "$i" -gt 0 ] || die "pkgbuild found no bundles to install"
PKG="$OUT_DIR/$NAME.pkg"
rm -f "$PKG"
pkgbuild --root "$STAGE/pkg" --component-plist "$COMPONENTS" \
         --identifier "$PKG_ID" --version "$VERSION" \
         --install-location / "$PKG" >/dev/null

echo "Created $ZIP ($(du -h "$ZIP" | cut -f1))"
echo "Created $PKG ($(du -h "$PKG" | cut -f1))"
