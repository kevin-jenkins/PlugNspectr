#!/bin/bash
# Puts the Apple Developer certificates and the notary key on a CI Mac (the macOS
# release workflow's runner) and tells the packaging steps which to use.
#
# Reads six values, which the workflow maps from the repository's secrets:
#   MACOS_CERT_APP_P12        "Developer ID Application" certificate + key, .p12, base64
#   MACOS_CERT_INSTALLER_P12  "Developer ID Installer" certificate + key, .p12, base64
#   MACOS_CERT_PASSWORD       the password both .p12 files were exported with
#   MACOS_NOTARY_KEY          the App Store Connect API key, the .p8 file's text
#   MACOS_NOTARY_KEY_ID       that key's Key ID
#   MACOS_NOTARY_ISSUER       the Issuer ID shown above the keys
# All six or none: none builds unsigned, as before the account; some is an error, so a
# half-configured repository never ships a half-signed build. REQUIRE_SIGNING=1 makes none
# an error too (the workflow sets it from the repository variable MACOS_REQUIRE_SIGNING).
#
# Writes to $GITHUB_ENV: SIGN_PLUGIN (the Application identity), SIGN_PKG (the
# Installer identity), NOTARY_KEY (a path), NOTARY_KEY_ID, NOTARY_ISSUER, and
# SIGNING_KEYCHAIN (for the clean-up step). Never prints a secret.

set -euo pipefail
die() { echo "::error::import_signing: $*" >&2; exit 1; }

names=(MACOS_CERT_APP_P12 MACOS_CERT_INSTALLER_P12 MACOS_CERT_PASSWORD
       MACOS_NOTARY_KEY MACOS_NOTARY_KEY_ID MACOS_NOTARY_ISSUER)
set_count=0 missing=()
for n in "${names[@]}"; do
    if [ -n "${!n:-}" ]; then set_count=$((set_count + 1)); else missing+=("$n"); fi
done
if [ "$set_count" -eq 0 ]; then
    [ "${REQUIRE_SIGNING:-}" = "1" ] && die "MACOS_REQUIRE_SIGNING is on: set the six MACOS_* secrets (docs/releasing.md, macOS)"
    echo "::warning::No Apple signing secrets: this build is unsigned and not notarized."
    exit 0
fi
[ "$set_count" -eq "${#names[@]}" ] || die "signing is half-configured; missing secrets: ${missing[*]}"
[ -n "${RUNNER_TEMP:-}" ] && [ -n "${GITHUB_ENV:-}" ] || die "run this in a GitHub Actions job"
# A pasted ID often carries a space or a line break; one inside GITHUB_ENV would break it.
key_id=$(printf '%s' "$MACOS_NOTARY_KEY_ID" | tr -d '[:space:]')
issuer=$(printf '%s' "$MACOS_NOTARY_ISSUER" | tr -d '[:space:]')
printf '%s' "$key_id" | grep -Eqx '[A-Z0-9]{10}' \
    || die "MACOS_NOTARY_KEY_ID is not a Key ID (ten capital letters and digits, from App Store Connect > Integrations)"
printf '%s' "$issuer" | grep -Eqx '[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}' \
    || die "MACOS_NOTARY_ISSUER is not an Issuer ID (a UUID, shown above the keys in App Store Connect)"

work="$RUNNER_TEMP/apple-signing"
rm -rf "$work"
mkdir -m 700 "$work"
keychain="$work/signing.keychain-db"
kc_pass=$(openssl rand -hex 24)

security create-keychain -p "$kc_pass" "$keychain"
security set-keychain-settings -lut 21600 "$keychain"   # stays unlocked for the job
security unlock-keychain -p "$kc_pass" "$keychain"
for v in MACOS_CERT_APP_P12 MACOS_CERT_INSTALLER_P12; do
    f="$work/$v.p12"
    printf '%s' "${!v}" | base64 --decode > "$f" || die "$v is not base64 (base64 -i cert.p12 | pbcopy)"
    security import "$f" -k "$keychain" -P "$MACOS_CERT_PASSWORD" -f pkcs12 \
        -T /usr/bin/codesign -T /usr/bin/productbuild -T /usr/bin/pkgbuild -T /usr/bin/productsign \
        >/dev/null || die "$v would not import: a wrong MACOS_CERT_PASSWORD, or not a .p12"
    rm -f "$f"
done
# Apple's Developer ID G2 intermediate, so the chain validates even when a .p12 was
# exported without it and the runner lacks it. Best effort: the runner usually has it.
if curl -fsSL --max-time 30 https://www.apple.com/certificateauthority/DeveloperIDG2CA.cer -o "$work/DeveloperIDG2CA.cer"; then
    security import "$work/DeveloperIDG2CA.cer" -k "$keychain" >/dev/null 2>&1 \
        || echo "::notice::Apple's Developer ID G2 intermediate was not imported (already present?)"
else
    echo "::warning::could not download Apple's Developer ID G2 intermediate; relying on the runner's"
fi
# Lets codesign and the package tools use the keys without a prompt.
security set-key-partition-list -S apple-tool:,apple:,codesign: -s -k "$kc_pass" "$keychain" >/dev/null
# Searched first, the user's own keychains after it.
existing=$(security list-keychains -d user | sed -e 's/^ *"//' -e 's/"$//')
# shellcheck disable=SC2086
security list-keychains -d user -s "$keychain" $existing

# The identities by name, exactly one of each kind.
identity() {   # $1: the certificate kind, e.g. "Developer ID Application"
    local found
    found=$(security find-identity -v "$keychain" | sed -nE "s/^ *[0-9]+\) [0-9A-F]{40} \"($1: .*)\"$/\1/p" | sort -u)
    [ -n "$found" ] || die "no valid \"$1\" identity in the imported certificates (a .p12 without that certificate, or Apple's Developer ID G2 intermediate missing: see any warning above)"
    [ "$(printf '%s\n' "$found" | wc -l | tr -d ' ')" = "1" ] || die "more than one \"$1\" identity: $found"
    printf '%s' "$found"
}
app_id=$(identity "Developer ID Application")
pkg_id=$(identity "Developer ID Installer")
team_app=$(printf '%s' "$app_id" | sed -nE 's/.*\(([A-Z0-9]{10})\)$/\1/p')
team_pkg=$(printf '%s' "$pkg_id" | sed -nE 's/.*\(([A-Z0-9]{10})\)$/\1/p')
[ -n "$team_app" ] && [ "$team_app" = "$team_pkg" ] || die "the two certificates are from different teams ($team_app, $team_pkg)"

key="$work/AuthKey_$key_id.p8"
printf '%s\n' "$MACOS_NOTARY_KEY" > "$key"
chmod 600 "$key"
grep -q "BEGIN PRIVATE KEY" "$key" || die "MACOS_NOTARY_KEY is not the .p8 file's text"

{
    echo "SIGN_PLUGIN=$app_id"
    echo "SIGN_PKG=$pkg_id"
    echo "NOTARY_KEY=$key"
    echo "NOTARY_KEY_ID=$key_id"
    echo "NOTARY_ISSUER=$issuer"
    echo "SIGNING_KEYCHAIN=$keychain"
} >> "$GITHUB_ENV"
echo "Signing as \"$app_id\" and \"$pkg_id\" (team $team_app); notarizing with key $key_id."
