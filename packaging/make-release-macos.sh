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
#   - needs a newer macOS than the build's deployment target (CMake's
#     CMAKE_OSX_DEPLOYMENT_TARGET, which INSTALL.txt also states),
#   - has a VST3 class ID other than the released one,
#   - has AU codes (type, manufacturer, subtype) other than the pinned ones.
#
# Produces in out-dir (default: the current folder):
#   PlugNspectr-<Version>-macOS.zip  VST3/ and AU/ folders, plus INSTALL.txt
#   PlugNspectr-<Version>-macOS.pkg  installs into /Library/Audio/Plug-Ins/{VST3,Components},
#                                    for all users (system domain only)
#
# Signing: with SIGN_PLUGIN (a "Developer ID Application" identity) and SIGN_PKG
# (a "Developer ID Installer" one), both or neither, each bundle is signed
# (hardened runtime, secure timestamp) before it is zipped or packaged, and the
# .pkg is signed. packaging/macos/import_signing.sh sets both in CI; then
# packaging/macos/notarize.sh notarizes and staples the .pkg. Without them the
# bundles keep the linker's ad-hoc signature, unsigned for distribution.
# REQUIRE_SIGNING=1 makes their absence an error.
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

[ -z "${SIGN_PLUGIN:-}" ] || [ -n "${SIGN_PKG:-}" ] || die "SIGN_PLUGIN without SIGN_PKG: sign both or neither"
[ -z "${SIGN_PKG:-}" ] || [ -n "${SIGN_PLUGIN:-}" ] || die "SIGN_PKG without SIGN_PLUGIN: sign both or neither"
[ -n "${SIGN_PLUGIN:-}" ] || [ "${REQUIRE_SIGNING:-}" != "1" ] || die "REQUIRE_SIGNING=1 and no SIGN_PLUGIN"

# Signs a bundle in place for distribution, then checks it. Retries: the
# timestamp server is remote and now and then slow.
sign_bundle() {
  local b="$1" try shown
  for try in 1 2 3; do
    codesign --force --timestamp --options runtime --sign "$SIGN_PLUGIN" "$b" && break
    [ "$try" = 3 ] && die "codesign failed three times: $b"
    echo "codesign failed (try $try of 3), again in 5 s: $b" >&2
    sleep 5
  done
  codesign --verify --deep --strict "$b" || die "$b does not verify after signing"
  shown=$(codesign --display --verbose=2 "$b" 2>&1)   # whole, then matched (pipefail)
  case "$shown" in *"Authority=Developer ID Application"*) ;; *) die "$b is not Developer ID signed";; esac
  case "$shown" in *"Timestamp="*) ;; *) die "$b has no secure timestamp";; esac
  shown=$(codesign --display --verbose=4 "$b" 2>&1)
  case "$shown" in *"flags="*"runtime"*) ;; *) die "$b lacks the hardened runtime";; esac
}

# One line per plugin: CMake target, product name, VST3 class ID, AU subtype.
# The class IDs are the released ones (the same as make-release.ps1
# checks); a different one makes hosts treat the plugin as new and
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

# The oldest macOS the build supports, from the CMake cache.
MIN_MACOS="$(sed -n 's/^CMAKE_OSX_DEPLOYMENT_TARGET:[A-Z]*=//p' "$BUILD_DIR/CMakeCache.txt" 2>/dev/null || true)"
[ -n "$MIN_MACOS" ] || die "no CMAKE_OSX_DEPLOYMENT_TARGET in $BUILD_DIR/CMakeCache.txt - configure with the top-level CMakeLists.txt"

# Every slice must load on MIN_MACOS: without a deployment target the
# compiler uses the SDK's version, and older Macs refuse the binary.
check_min_os() {
  local bin="$1" minos
  minos="$(vtool -show-build "$bin" | awk '$1 == "minos" { print $2 }' | sort -u)"
  [ "$minos" = "$MIN_MACOS" ] || die "$bin needs macOS '$minos', not $MIN_MACOS"
}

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
  check_min_os "$bundle/Contents/MacOS/$product"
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
  check_min_os "$bundle/Contents/MacOS/$product"
  p="$bundle/Contents/Info.plist"
  [ "$(plist "$p" AudioComponents:0:type)" = "$AU_TYPE" ] || die "$product AU type is not $AU_TYPE"
  [ "$(plist "$p" AudioComponents:0:manufacturer)" = "$AU_MANUFACTURER" ] || die "$product AU manufacturer is not $AU_MANUFACTURER"
  [ "$(plist "$p" AudioComponents:0:subtype)" = "$subtype" ] || die "$product AU subtype is not $subtype"
}

# INSTALL.txt comes from the tracked macOS template. Its licence paragraph
# must match the Windows template's word for word, so the two can't drift.
render_install() {
  local mac="$REPO_ROOT/packaging/INSTALL-macOS.txt" win="$REPO_ROOT/packaging/INSTALL.txt"
  local licence_win licence_mac
  [ -f "$mac" ] || die "missing template $mac"
  [ -f "$win" ] || die "missing template $win"
  licence_win="$(sed -n '/^Licensed under/,$p' "$win" | tr -d '\r')"
  licence_mac="$(sed -n '/^Licensed under/,$p' "$mac" | tr -d '\r')"
  [ -n "$licence_win" ] || die "no licence paragraph in INSTALL.txt"
  [ "$licence_win" = "$licence_mac" ] || die "the licence text in INSTALL-macOS.txt differs from INSTALL.txt"
  sed -e "s/{VERSION}/$VERSION/g" -e "s/{MIN_MACOS}/$MIN_MACOS/g" "$mac" > "$1"
}

# ---- Check and stage -------------------------------------------------------
# Each pkg root holds only the bundles, installed into an existing system
# folder, so the payload never claims or re-permissions /Library itself.
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT
ZIP_ROOT="$STAGE/zip/$NAME"
mkdir -p "$ZIP_ROOT/VST3" "$ZIP_ROOT/AU" "$STAGE/root/vst3" "$STAGE/root/au" "$STAGE/pkgs" "$OUT_DIR"

for entry in "${PLUGINS[@]}"; do
  IFS='|' read -r target product cid subtype <<< "$entry"
  vst3="$BUILD_DIR/${target}_artefacts/Release/VST3/$product.vst3"
  au="$BUILD_DIR/${target}_artefacts/Release/AU/$product.component"
  check_vst3 "$product" "$cid" "$vst3"
  check_au   "$product" "$subtype" "$au"
  echo "$product: version $VERSION, universal, macOS $MIN_MACOS+, VST3 $cid, AU $AU_TYPE/$subtype/$AU_MANUFACTURER"
  # One copy of each bundle, signed once, then copied into the zip and the
  # package; the build's own output is left as it is.
  mkdir -p "$STAGE/signed/vst3" "$STAGE/signed/au"
  ditto "$vst3" "$STAGE/signed/vst3/$product.vst3"
  ditto "$au"   "$STAGE/signed/au/$product.component"
  vst3="$STAGE/signed/vst3/$product.vst3"
  au="$STAGE/signed/au/$product.component"
  if [ -n "${SIGN_PLUGIN:-}" ]; then
    # No extended attributes to land as ._ files inside a sealed bundle. One
    # that won't clear isn't fatal: codesign --verify below still decides.
    xattr -cr "$vst3" "$au" || echo "warning: could not clear every extended attribute on $product" >&2
    sign_bundle "$vst3"
    sign_bundle "$au"
    echo "$product: signed as $SIGN_PLUGIN"
  fi
  ditto "$vst3" "$ZIP_ROOT/VST3/$product.vst3"
  ditto "$au"   "$ZIP_ROOT/AU/$product.component"
  ditto "$vst3" "$STAGE/root/vst3/$product.vst3"
  ditto "$au"   "$STAGE/root/au/$product.component"
done
render_install "$ZIP_ROOT/INSTALL.txt"

# ---- Zip -------------------------------------------------------------------
ZIP="$OUT_DIR/$NAME.zip"
rm -f "$ZIP"
# Keeps bundle symlinks; --sequesterRsrc puts any extended attributes in
# __MACOSX/ instead of ._ files beside the bundle's own, which other unzip
# tools would leave inside Contents/ and break the signature's seal.
ditto -c -k --sequesterRsrc --keepParent "$ZIP_ROOT" "$ZIP"

# ---- Installer -------------------------------------------------------------
# One component package per folder. pkgbuild marks bundles relocatable by
# default: the installer would then put an update wherever it finds an older
# copy with the same bundle ID (a user's ~/Library copy, say) instead of the
# system folder. Turn that off.
component_pkg() {
  local root="$1" id="$2" location="$3" plist="$STAGE/$2.plist" i=0
  chmod 755 "$root"
  pkgbuild --analyze --root "$root" "$plist" >/dev/null
  while /usr/libexec/PlistBuddy -c "Print :$i" "$plist" >/dev/null 2>&1; do
    # Not every entry carries the key, so replace it rather than set it.
    /usr/libexec/PlistBuddy -c "Delete :$i:BundleIsRelocatable" "$plist" 2>/dev/null || true
    /usr/libexec/PlistBuddy -c "Add :$i:BundleIsRelocatable bool false" "$plist"
    i=$((i + 1))
  done
  [ "$i" -eq "${#PLUGINS[@]}" ] || die "pkgbuild found $i bundles in $root, expected ${#PLUGINS[@]}"
  pkgbuild --root "$root" --component-plist "$plist" --identifier "$id" --version "$VERSION" \
           --ownership recommended --install-location "$location" "$STAGE/pkgs/$id.pkg" >/dev/null
}
component_pkg "$STAGE/root/vst3" "$PKG_ID.vst3" /Library/Audio/Plug-Ins/VST3
component_pkg "$STAGE/root/au"   "$PKG_ID.au"   /Library/Audio/Plug-Ins/Components

# The product: both components, for the whole Mac only. Plug-in folders in a
# user's home would leave the system ones stale (and hosts scan both).
DIST="$STAGE/distribution.xml"
productbuild --synthesize --package "$STAGE/pkgs/$PKG_ID.vst3.pkg" --package "$STAGE/pkgs/$PKG_ID.au.pkg" "$DIST"
sed -i '' 's|<installer-gui-script minSpecVersion="[0-9]*">|&\
    <title>PlugNspectr '"$VERSION"'</title>\
    <domains enable_localSystem="true" enable_currentUserHome="false" enable_anywhere="false"/>|' "$DIST"
grep -q 'enable_currentUserHome="false"' "$DIST" || die "could not restrict the installer to the system domain"
# Native on both: without this, Installer on Apple Silicon can ask for Rosetta.
if ! grep -q 'hostArchitectures' "$DIST"; then
  sed -i '' 's|<installer-gui-script minSpecVersion="[0-9]*">|&\
    <options hostArchitectures="arm64,x86_64"/>|' "$DIST"
fi
grep -q 'hostArchitectures="[^"]*arm64' "$DIST" || die "the installer does not declare arm64"
PKG="$OUT_DIR/$NAME.pkg"
rm -f "$PKG"
sign_args=()
[ -n "${SIGN_PKG:-}" ] && sign_args=(--sign "$SIGN_PKG" --timestamp)
productbuild --distribution "$DIST" --package-path "$STAGE/pkgs" --identifier "$PKG_ID" --version "$VERSION" \
             ${sign_args[@]+"${sign_args[@]}"} "$PKG" >/dev/null
if [ -n "${SIGN_PKG:-}" ]; then
  sig=$(pkgutil --check-signature "$PKG" 2>&1) || die "$PKG: pkgutil --check-signature failed: $sig"
  case "$sig" in *"Developer ID Installer"*) ;; *) die "$PKG is not signed with a Developer ID Installer certificate";; esac
  echo "$PKG: signed as $SIGN_PKG"
fi

echo "Created $ZIP ($(du -h "$ZIP" | cut -f1))"
echo "Created $PKG ($(du -h "$PKG" | cut -f1))"
