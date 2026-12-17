#!/bin/bash
# Notarizes a signed installer package with Apple and staples the ticket to it, so it
# opens without a warning, offline too. Notarizing the package also registers the
# signed plugins inside it, so the same bundles from the zip pass Gatekeeper's online
# check.
#
#   packaging/macos/notarize.sh dist/BiltroyScope-<version>-macOS.pkg
#
# Needs NOTARY_KEY (the App Store Connect API key's .p8 path), NOTARY_KEY_ID and
# NOTARY_ISSUER (import_signing.sh sets them). Without NOTARY_KEY it does nothing and
# says so; with REQUIRE_SIGNING=1 that is an error. The package must be signed with a
# Developer ID Installer certificate, and every program in it with a Developer ID
# Application one, the hardened runtime and a timestamp: Apple refuses anything else,
# and the log it returns is printed.

set -euo pipefail
die() { echo "notarize: $*" >&2; exit 1; }

PKG=${1:-}
[ -f "$PKG" ] || die "no package at '$PKG'"
if [ -z "${NOTARY_KEY:-}" ]; then
    [ "${REQUIRE_SIGNING:-}" = "1" ] && die "REQUIRE_SIGNING=1 and no NOTARY_KEY"
    echo "notarize: no NOTARY_KEY, $PKG is not notarized"
    exit 0
fi
[ -f "$NOTARY_KEY" ] && [ -n "${NOTARY_KEY_ID:-}" ] && [ -n "${NOTARY_ISSUER:-}" ] \
    || die "NOTARY_KEY, NOTARY_KEY_ID and NOTARY_ISSUER must all be set"
sig=$(pkgutil --check-signature "$PKG" 2>&1) || die "pkgutil --check-signature failed on $PKG: $sig"
case "$sig" in *"Developer ID Installer"*) ;; *) die "$PKG is not signed with a Developer ID Installer certificate";; esac

auth=(--key "$NOTARY_KEY" --key-id "$NOTARY_KEY_ID" --issuer "$NOTARY_ISSUER")
out=$(mktemp)
trap 'rm -f "$out"' EXIT
echo "notarize: submitting $PKG (usually a few minutes)"
# notarytool exits non-zero on a rejection too: the status decides.
xcrun notarytool submit "$PKG" "${auth[@]}" --wait --timeout 25m --output-format json > "$out" || true
status=$(plutil -extract status raw -o - "$out" 2>/dev/null || echo "")
id=$(plutil -extract id raw -o - "$out" 2>/dev/null || echo "")
if [ "$status" != "Accepted" ]; then
    cat "$out" >&2
    [ -n "$id" ] && xcrun notarytool log "$id" "${auth[@]}" >&2 || true
    die "Apple did not accept $PKG (status '${status:-none}')"
fi
echo "notarize: accepted ($id)"

# The ticket can take a little while to reach Apple's servers after "Accepted".
for try in 1 2 3 4 5; do
    xcrun stapler staple "$PKG" && break
    [ "$try" = 5 ] && die "stapler could not staple $PKG after five tries (it IS notarized: staple it by hand)"
    echo "notarize: staple failed (try $try of 5), again in 15 s"
    sleep 15
done
xcrun stapler validate "$PKG"
# What a user's Mac decides when they open the download.
# Gatekeeper must actually assess it ("security disabled" on a runner proves nothing)
# and see Apple's notarization.
assess=$(spctl --assess --type install -vv "$PKG" 2>&1) || die "Gatekeeper rejects $PKG: $assess"
echo "$assess"
case "$assess" in *"override=security disabled"*) die "Gatekeeper is off on this Mac: $PKG was not assessed";; esac
case "$assess" in *"Notarized Developer ID"*) ;; *) die "Gatekeeper does not see $PKG as notarized: $assess";; esac
echo "notarize: $PKG is notarized and stapled"
