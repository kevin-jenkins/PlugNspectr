#!/bin/bash
# Builds Biltroy Scope's macOS AAX (Pro Tools, universal arm64 + x86_64) from this checkout
# and signs it: PACE's signature (iLok) and the Developer ID signature in one wraptool run,
# then Apple's notarization, stapled. The bundle is never codesigned after wraptool: that
# would replace the signature wraptool wrapped.
#
#   packaging/aax/sign_aax.sh --p12 <devid-application.p12> --notary-key <AuthKey_XXXXXXXXXX.p8> \
#                             --key-id <XXXXXXXXXX> --issuer <uuid>
#
# Result: dist/aax/Biltroy Scope.aaxplugin, replaced only after every check passes (a
# failed run leaves the previous one). docs/aax-signing.md has the one-time setup.
# packaging/make-release-macos.sh then puts it in the .pkg with AAX_BUNDLE=<that path>.
#
# NON-INTERACTIVE (nobody at the Mac): with
# P12_PASSWORD_FILE=<path>, the .p12's password is read from that file instead of macOS's
# dialog, so nobody has to be at the Mac. The file must be this user's, readable by nobody
# else (mode 600 or 400) and not empty; it is read once and left in place: the caller
# writes it and deletes it. The password is then passed to `security import -P` for that
# one command, so it IS on that command line while it runs, visible to other processes on
# this Mac (ps, and any process monitoring that logs command lines); the hosted macOS job
# does the same. It is in no environment variable and no other command. Unset: the dialog,
# as below.
#
# MEANT FOR A SHARED MAC (other users, or software that logs command lines):
# - The .p12's password is never an argument: macOS asks for it in its own dialog
#   (security import without -P), so no command line carries it. The exception is
#   P12_PASSWORD_FILE above: there it is on one `security import -P`
#   command line.
# - The Developer ID key lives in a temporary keychain only from the import to the end of
#   `wraptool sign`, then is deleted, before the long notarization wait. The trap deletes
#   it on any other exit; a kill -9 leaves it, and the next run deletes such leftovers as its
#   first step, before the build. Until then the keychain locks itself after 5 minutes idle
#   (and on sleep).
#   Its own password is random and does appear on `security` command lines: it guards a file
#   that lives for a minute, not a secret worth anything once the file is gone.
# - The login keychain is never touched; the keychain search list is put back exactly
#   (paths with spaces kept whole).
# - The .p12 and .p8 are read where they are (a USB stick, say) and never copied.
# - wraptool's own password is the one thing kept on the Mac (its keychain item, from the
#   one-time `wraptool sync`; `wraptool remove-pswd` removes it).
#
# Needs: Xcode's command line tools, cmake and ninja (brew), JUCE 8.0.12 at JUCE_DIR (default
# JUCE/ in this checkout, where the macOS workflow puts it), PACE's AAX Code Signing Tools 6
# (wraptool) with Scope's wrap configuration synced (`wraptool sync`), the iLok
# plugged in with the PACE licenses and signing certificate (iLok License Manager >
# Synchronize).
#
# It builds what is checked out, and refuses uncommitted changes in the plugin's sources
# (BiltroyScope/, PlugNspectrPre/, PlugNspectrPost/, theme/, CMakeLists.txt). ALLOW_DIRTY=1
# makes a trial anyway, into dist/aax-trial/, never dist/aax/.

set -euo pipefail
cd "$(dirname "$0")/../.."
die() { echo "sign_aax: $*" >&2; exit 1; }

# PACE Central > CONFIGURE > Wrap Configuration "Biltroy Scope AAX" (Signing Only). Not a
# secret: it names the configuration; the iLok and its account sign. Set but empty, or malformed, stops the run: never a default that signs as
# another product.
WRAP_CONFIG=${WRAP_CONFIG-7F4DDF80-F9DB-11F1-B210-00505692C25A}
ACCOUNT=${PACE_ACCOUNT:-}   # the PACE account name: no default, required
PUBLISHER=${PUBLISHER:-Biltroy Audio LLC}
BUILD=${BUILD_DIR:-build-aax}
JUCE_VERSION=8.0.12   # as the macOS workflow and the test suites
JUCE_DIR=${JUCE_DIR:-$PWD/JUCE}
SOURCES=(BiltroyScope PlugNspectrPre PlugNspectrPost theme CMakeLists.txt)
NAME="Biltroy Scope.aaxplugin"

printf '%s' "$WRAP_CONFIG" | grep -Eqx '[0-9A-F]{8}-[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{12}' \
    || die "WRAP_CONFIG '$WRAP_CONFIG' is not a wrap configuration GUID (Biltroy Scope AAX's: 7F4DDF80-F9DB-11F1-B210-00505692C25A)"
# Another Biltroy product's wrap configuration, by its SHA-256 (its identifier is not published here).
[ "$(printf '%s' "$WRAP_CONFIG" | shasum -a 256 | cut -d' ' -f1)" != "7fa2217bc4bb1d0969a55945a407000918ee5bc97b0c85c6966c482b51a7347d" ] \
    || die "WRAP_CONFIG is another product's, not Biltroy Scope's"
[ -n "$ACCOUNT" ] || die "PACE_ACCOUNT is not set: the PACE account wraptool signs with (docs/aax-signing.md)"

p12="" notary_key="" key_id="" issuer=""
p12_pass="" p12_from_file=0
while [ $# -gt 0 ]; do
    case "$1" in
        --p12|--notary-key|--key-id|--issuer)
            [ $# -ge 2 ] || die "$1 needs a value"
            case "$1" in
                --p12) p12=$2 ;; --notary-key) notary_key=$2 ;;
                --key-id) key_id=$2 ;; --issuer) issuer=$2 ;;
            esac
            shift 2 ;;
        *) die "unknown argument '$1' (see the top of this file)" ;;
    esac
done

# --- everything that can refuse, before anything is built or imported -----------------------
[ "$(uname -s)" = "Darwin" ] || die "run this on a Mac"
[ "$(uname -m)" = "arm64" ] || die "an Apple Silicon Mac builds the arm64 plugin; this is $(uname -m)"

# --- a killed run's leftovers, first of all ---------------------------------------------------------
# A kill -9 skips the trap and leaves its temporary keychain (with the Developer ID key) in
# the temp folder and the search list: gone before anything else, not after a long build.
# The user's search list, one path per line (kept whole when a path has a space).
read_list() { security list-keychains -d user | sed -e 's/^ *"//' -e 's/"$//'; }
set_list() {   # the paths, one per line, on stdin
    local paths=() line
    while IFS= read -r line; do [ -n "$line" ] && paths+=("$line"); done
    security list-keychains -d user -s ${paths[@]+"${paths[@]}"}
}
tmp_root=${TMPDIR:-/tmp}
tmp_root=${tmp_root%/}
for d in "$tmp_root"/sign_aax.*; do
    [ -d "$d" ] || continue
    security delete-keychain "$d/signing.keychain-db" >/dev/null 2>&1 || true
    rm -rf "$d"
    echo "Removed a killed run's leftovers: $d" >&2
done
{ read_list | grep -v '/sign_aax\.[^/]*/signing\.keychain-db$' || true; } | set_list

# Non-interactive: the .p12's password from P12_PASSWORD_FILE, read once (the caller deletes it).
[ -z "${P12_PASSWORD+set}" ] || die "P12_PASSWORD is not read: put the password in a mode-600 file and pass P12_PASSWORD_FILE=<path>"
if [ -n "${P12_PASSWORD_FILE+set}" ]; then
    pf=$P12_PASSWORD_FILE
    [ -n "$pf" ] || die "P12_PASSWORD_FILE is set but empty"
    [ -f "$pf" ] && [ -r "$pf" ] || die "P12_PASSWORD_FILE: no readable file at '$pf'"
    [ -O "$pf" ] || die "P12_PASSWORD_FILE: '$pf' is not this user's"
    perm=$(stat -f %Lp "$pf")
    (( (8#$perm & 8#077) == 0 )) || die "P12_PASSWORD_FILE: '$pf' is mode $perm; others can read it (chmod 600)"
    p12_pass=$(cat "$pf") || die "P12_PASSWORD_FILE: could not read '$pf'"
    [ -n "$p12_pass" ] || die "P12_PASSWORD_FILE: '$pf' is empty"
    p12_from_file=1
fi
[ -f "$p12" ] || die "no Developer ID Application .p12 at '$p12' (--p12)"
[ -f "$notary_key" ] || die "no App Store Connect API key .p8 at '$notary_key' (--notary-key)"
grep -q "BEGIN PRIVATE KEY" "$notary_key" || die "$notary_key is not a .p8 key file"
printf '%s' "$key_id" | grep -Eqx '[A-Z0-9]{10}' || die "--key-id is not a Key ID (ten capital letters and digits)"
printf '%s' "$issuer" | grep -Eqx '[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}' \
    || die "--issuer is not an Issuer ID (a UUID)"
[ -f "$JUCE_DIR/CMakeLists.txt" ] || die "no JUCE at $JUCE_DIR (JUCE_DIR=<a JUCE $JUCE_VERSION checkout>)"
grep -Eq "^project\(JUCE VERSION $JUCE_VERSION[ )]" "$JUCE_DIR/CMakeLists.txt" \
    || die "$JUCE_DIR is not JUCE $JUCE_VERSION"
[ -z "$(git -C "$JUCE_DIR" status --porcelain 2>/dev/null)" ] || die "$JUCE_DIR has local changes"
for t in cmake ninja xcrun codesign security ditto git lipo; do
    command -v "$t" >/dev/null || die "$t not found"
done

WRAPTOOL=${WRAPTOOL:-}
if [ -z "$WRAPTOOL" ]; then
    for w in "$(command -v wraptool 2>/dev/null || true)" \
             /Applications/PACEAntiPiracy/Eden/Fusion/Versions/6/bin/wraptool \
             /Library/Application\ Support/PACEAntiPiracy/Eden/Fusion/Versions/6/bin/wraptool; do
        [ -n "$w" ] && [ -x "$w" ] && { WRAPTOOL=$w; break; }
    done
fi
[ -n "$WRAPTOOL" ] && [ -x "$WRAPTOOL" ] \
    || die "wraptool not found: install PACE's AAX Code Signing Tools, or set WRAPTOOL=<path>"

sha=$(git rev-parse HEAD) || die "not a git checkout"
dirty=$(git status --porcelain -- "${SOURCES[@]}")
OUT=dist/aax
if [ -n "$dirty" ]; then
    [ "${ALLOW_DIRTY:-}" = "1" ] \
        || die "uncommitted changes in ${SOURCES[*]}: commit or discard them (ALLOW_DIRTY=1 for a trial)"
    OUT=dist/aax-trial   # a trial never takes the place of a real signed build
fi
# The plugin's version is CMakeLists.txt's project version, as the VST3's and AU's.
# PLUGIN_VERSION (the release's) must agree with it, so a release never signs another.
VERSION=$(sed -nE 's/^project\(PlugNspectr VERSION ([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' CMakeLists.txt | head -1)
[ -n "$VERSION" ] || die "cannot read the project version from CMakeLists.txt"
[ -z "${PLUGIN_VERSION:-}" ] || [ "$PLUGIN_VERSION" = "$VERSION" ] \
    || die "PLUGIN_VERSION is $PLUGIN_VERSION, but CMakeLists.txt says $VERSION: bump it first"

# --- build -----------------------------------------------------------------------------------
# The top-level CMakeLists.txt: universal (arm64 + x86_64) and its deployment target, as the
# VST3 and AU in the same release.
cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DJUCE_DIR="$JUCE_DIR"
cmake --build "$BUILD" --parallel 4 --target BiltroyScope_AAX
# Still the commit read above, as clean as it was: nothing changed under the build.
[ "$(git rev-parse HEAD)" = "$sha" ] || die "the checkout moved during the build ($sha before): run again"
[ "$(git status --porcelain -- "${SOURCES[@]}")" = "$dirty" ] || die "${SOURCES[*]} changed during the build: run again"
built="$BUILD/BiltroyScope_artefacts/Release/AAX/$NAME"
[ -d "$built" ] || die "no AAX bundle at $built"
bin="$built/Contents/MacOS/Biltroy Scope"
archs=$(lipo -archs "$bin") || die "no binary at $bin"
[[ " $archs " == *" arm64 "* && " $archs " == *" x86_64 "* ]] || die "$bin is not universal (has: $archs)"
v=$(/usr/libexec/PlistBuddy -c "Print :CFBundleShortVersionString" "$built/Contents/Info.plist" 2>/dev/null || true)
[ "$v" = "$VERSION" ] || die "the AAX reports version '$v', not $VERSION"

# --- the temporary keychain ----------------------------------------------------------------------
# (A killed run's leftovers were removed at the start.)
saved_list=$(read_list)

work=$(mktemp -d "$tmp_root/sign_aax.XXXXXX")
chmod 700 "$work"
keychain="$work/signing.keychain-db"
drop_keychain() {
    printf '%s\n' "$saved_list" | set_list >/dev/null 2>&1 || true
    security delete-keychain "$keychain" >/dev/null 2>&1 || true
    rm -f "$keychain"
}
cleanup() { drop_keychain; rm -rf "$work"; }
trap cleanup EXIT
trap 'exit 130' INT TERM HUP   # exit runs the EXIT trap

kc_pass=$(openssl rand -hex 24)
security create-keychain -p "$kc_pass" "$keychain"
# Locks after 5 minutes idle, and on sleep. Its whole life is the import, the partition list,
# the chain check (with Apple's G2 download, 30 s at most, when it is missing) and one `wraptool sign` (PACE's wrap plus codesign with a
# timestamp: well under a minute when it works). 300 s covers that with room for a slow
# timestamp server; a lock mid-sign fails the run, never signs with something else.
security set-keychain-settings -lut 300 "$keychain"
security unlock-keychain -p "$kc_pass" "$keychain"
if [ "$p12_from_file" = 1 ]; then
    # The one command line that carries the password (see the top of this file).
    security import "$p12" -k "$keychain" -f pkcs12 -P "$p12_pass" -T /usr/bin/codesign >/dev/null \
        || die "the .p12 would not import: a wrong password in P12_PASSWORD_FILE, or not a .p12"
    p12_pass=""
else
    echo "macOS will ask for the password of $(basename "$p12") in a dialog." >&2
    security import "$p12" -k "$keychain" -f pkcs12 -T /usr/bin/codesign >/dev/null \
        || die "the .p12 would not import: a wrong password, a cancelled dialog, or not a .p12"
fi
security set-key-partition-list -S apple-tool:,apple:,codesign: -s -k "$kc_pass" "$keychain" >/dev/null
{ printf '%s\n' "$keychain"; printf '%s\n' "$saved_list"; } | set_list

found=$(security find-identity -v -p codesigning "$keychain" \
        | sed -nE 's/^ *[0-9]+\) [0-9A-F]{40} "(Developer ID Application: .*)"$/\1/p' | sort -u)
[ -n "$found" ] || die "no valid Developer ID Application identity in $(basename "$p12") (an expired or revoked certificate, or not a Developer ID Application one)"
[ "$(printf '%s\n' "$found" | wc -l | tr -d ' ')" = "1" ] || die "more than one Developer ID Application identity: $found"
identity=$found
team=$(printf '%s' "$identity" | sed -nE 's/.*\(([A-Z0-9]{10})\)$/\1/p')

# --- the certificate chain, before signing ---------------------------------------------------------
# codesign needs the CA that issued the Developer ID certificate (Apple's "Developer ID
# Certification Authority", G2 for every certificate issued since 2019) in a keychain it
# searches; the root is in macOS. Without it codesign fails with errSecInternalComponent /
# "unable to build chain to self-signed root", which does not say what is missing. So: the issuer is looked for in the keychains codesign searches
# (this run's, the user's search list, the System keychain); when it is in none, Apple's G2
# is downloaded into this run's keychain (as packaging/macos/import_signing.sh); and when it is still
# missing the run stops here, saying what is missing and how to install it.
INSTALL_G2='curl -fsSL -o /tmp/g2.cer https://www.apple.com/certificateauthority/DeveloperIDG2CA.cer && security add-certificates -k ~/Library/Keychains/login.keychain-db /tmp/g2.cer'
security find-certificate -c "$identity" -p "$keychain" > "$work/leaf.pem" 2>/dev/null \
    || die "could not read the certificate of \"$identity\" from the imported .p12"
dn() { sed -E 's/^(subject|issuer)= *//'; }   # openssl's "subject=..." / "issuer=...", same format
need=$(openssl x509 -in "$work/leaf.pem" -noout -issuer | dn)
[ -n "$need" ] || die "could not read the issuer of \"$identity\"'s certificate"
issuer_present() {   # true when a "Developer ID Certification Authority" in reach has subject $need
    local kcs=("$keychain") line f
    while IFS= read -r line; do [ -n "$line" ] && kcs+=("$line"); done <<< "$saved_list"
    [ -f /Library/Keychains/System.keychain ] && kcs+=(/Library/Keychains/System.keychain)
    rm -rf "$work/ca" && mkdir "$work/ca"
    security find-certificate -a -c "Developer ID Certification Authority" -p "${kcs[@]}" 2>/dev/null \
        | awk -v d="$work/ca" '/-----BEGIN CERTIFICATE-----/ { n++ } n { print > (d "/" n ".pem") }'
    for f in "$work/ca"/*.pem; do
        [ -f "$f" ] || continue
        if [ "$(openssl x509 -in "$f" -noout -subject 2>/dev/null | dn)" = "$need" ]; then return 0; fi
    done
    return 1
}
if ! issuer_present; then
    echo "The Developer ID intermediate ($need) is in no keychain; downloading Apple's G2." >&2
    fetched="downloading it failed"
    if curl -fsSL --max-time 30 https://www.apple.com/certificateauthority/DeveloperIDG2CA.cer -o "$work/g2.cer"; then
        security import "$work/g2.cer" -k "$keychain" >/dev/null 2>&1 || true
        fetched="Apple's G2 download did not supply it"
    fi
    issuer_present || die "missing Apple's Developer ID intermediate certificate ($need), so codesign cannot build the chain (errSecInternalComponent), and $fetched. Install it, then run this again: $INSTALL_G2"
fi

# --- sign (a staging copy) ---------------------------------------------------------------------
stage="$work/stage"
mkdir "$stage"
mkdir "$stage/in"
unsigned="$stage/in/$NAME"
bundle="$stage/$NAME"
ditto "$built" "$unsigned"
echo "Signing $built ($VERSION, $sha) as \"$identity\" and PACE account $ACCOUNT"
# Notarization needs the hardened runtime and a secure timestamp on the Developer ID
# signature; wraptool passes --extrasigningoptions through to codesign. The checks below
# refuse a result without them, whatever wraptool did.
"$WRAPTOOL" sign --verbose --account "$ACCOUNT" --wcguid "$WRAP_CONFIG" \
    --signid "$identity" --keychain "$keychain" --extrasigningoptions="--options runtime --timestamp" \
    --in "$unsigned" --out "$bundle" \
    || die "wraptool sign failed. Is the iLok plugged in and synchronized? Is wraptool's password stored (docs/aax-signing.md)?"
# Nothing needs the key after this: gone before the notarization wait.
drop_keychain

check_signatures() {   # $1: the moment, for the message
    local shown
    "$WRAPTOOL" verify --in "$bundle" > "$work/verify.txt" 2>&1 \
        || { cat "$work/verify.txt" >&2; die "PACE signature did not verify $1"; }
    sed -nE 's/^[[:space:]]*Signer name:[[:space:]]+(.*[^[:space:]])[[:space:]]*$/\1/p' "$work/verify.txt" \
        | grep -Fxq -- "$PUBLISHER" \
        || { cat "$work/verify.txt" >&2; die "the PACE signer is not $PUBLISHER $1"; }
    codesign --verify --deep --strict "$bundle" || die "codesign does not verify the bundle $1"
    shown=$(codesign --display --verbose=4 "$bundle" 2>&1)
    case "$shown" in *"Authority=$identity"*) ;; *) die "not signed by $identity $1";; esac
    case "$shown" in *"(runtime)"*) ;; *) die "no hardened runtime $1 (notarization would refuse it)";; esac
    case "$shown" in *"Timestamp="*) ;; *) die "no secure timestamp $1 (notarization would refuse it)";; esac
}
check_signatures "after signing"

# --- notarize and staple ------------------------------------------------------------------------
zip="$work/notarize.zip"
ditto -c -k --keepParent "$bundle" "$zip"
echo "Notarizing (this waits for Apple, usually a few minutes)"
result=$(xcrun notarytool submit "$zip" --key "$notary_key" --key-id "$key_id" --issuer "$issuer" \
         --wait --output-format json | tr -d '\n') || true
status=$(printf '%s' "$result" | sed -nE 's/.*"status" *: *"([^"]+)".*/\1/p')
id=$(printf '%s' "$result" | sed -nE 's/.*"id" *: *"([^"]+)".*/\1/p')
if [ "$status" != "Accepted" ]; then
    [ -n "$id" ] && xcrun notarytool log "$id" --key "$notary_key" --key-id "$key_id" --issuer "$issuer" >&2 || true
    die "notarization: ${status:-no answer} ($result)"
fi
for try in 1 2 3; do
    xcrun stapler staple "$bundle" && break
    [ "$try" = 3 ] && die "stapling failed three times"
    sleep 10
done
xcrun stapler validate "$bundle" >/dev/null || die "the stapled ticket does not validate"
check_signatures "after stapling"

# --- put it in place (renames only; a failure leaves the previous one) ---------------------------
mkdir -p "$OUT"
dest="$OUT/$NAME"
# A run killed mid-swap left the previous one as .old-<pid>: put it back, then clear leftovers.
if [ ! -e "$dest" ]; then
    orphan=$(ls -dt "$OUT"/.old-* 2>/dev/null | head -1 || true)
    [ -n "$orphan" ] && mv "$orphan" "$dest"
fi
rm -rf "$OUT"/.new-* "$OUT"/.old-*
new="$OUT/.new-$$"
old="$OUT/.old-$$"
rm -rf "$new" "$old"
ditto "$bundle" "$new"
if [ -e "$dest" ]; then mv "$dest" "$old"; fi
if ! mv "$new" "$dest"; then
    [ -e "$old" ] && mv "$old" "$dest"
    rm -rf "$new"
    die "could not put the signed bundle in place; nothing was replaced"
fi
rm -rf "$old"
# What it was built from, beside it (make-release-macos.sh checks it): "<sha> clean|dirty".
printf '%s %s\n' "$sha" "$( [ -n "$dirty" ] && echo dirty || echo clean )" > "$dest.built-from"

echo
echo "Signed: $dest"
echo "  version $VERSION, commit $sha$( [ -n "$dirty" ] && echo ' (WITH UNCOMMITTED CHANGES: trial only)')"
echo "  PACE:  $PUBLISHER (verified by wraptool)"
echo "  Apple: $identity, team $team, notarized and stapled"
