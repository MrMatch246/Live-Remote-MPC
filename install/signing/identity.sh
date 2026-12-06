#!/bin/sh
# The code signing identity for the Live Remote app (macOS keeps Local Network and Login Items answers per signature:
# an ad-hoc signed program is a new program after every build, a signature from one fixed certificate is the same
# program across builds and updates).
#
#   identity.sh --release [--identity NAME]
#       A release: the project's own identity "TheGreatElemonade" (a self-made code signing certificate that names
#       nothing but the project: no e-mail, no person, no team ID), the same for every release so updates keep their
#       signature. Taken from the login keychain if it is there, else from its own keychain
#       ~/Library/Keychains/live-remote-release.keychain-db, created there once. Never an Apple Development / Apple
#       Distribution identity: only an explicit --identity (e.g. a Developer ID) replaces it.
#   identity.sh [--identity NAME]
#       A development or local build: --identity or LR_SIGN_IDENTITY if given, else an "Apple Development" /
#       "Developer ID Application" identity from the login keychain when there is a valid one, else a self-made
#       certificate "Live Remote Local Signing" in ~/Library/Keychains/live-remote-signing.keychain-db.
#
# The self-made keychains are not in the keychain search list and have an empty password: no prompt, no change to
# the login keychain, and nothing to trust (a signature checks against the certificate's hash, not against a trusted
# root). Keep them: a new certificate makes macOS ask Local Network once more.
#
# Prints: <identity (name or SHA-1)>\t<keychain path or "">
set -e
RELEASE=0; GIVEN=""
while [ $# -gt 0 ]; do case "$1" in
    --release) RELEASE=1;;
    --identity) GIVEN="$2"; shift;;
    *) echo "identity.sh [--release] [--identity NAME]" >&2; exit 2;; esac; shift; done

# a self-made code signing identity: make_identity <common name> <keychain>
make_identity() {
    KC="$2"
    if [ ! -f "$KC" ]; then
        T=$(mktemp -d)
        cat > "$T/cert.cnf" <<EOF
[req]
distinguished_name=dn
x509_extensions=ext
prompt=no
[dn]
CN=$1
O=TheGreatElemonade
[ext]
basicConstraints=critical,CA:false
keyUsage=critical,digitalSignature
extendedKeyUsage=critical,codeSigning
subjectKeyIdentifier=hash
EOF
        /usr/bin/openssl req -x509 -newkey rsa:2048 -nodes -keyout "$T/key.pem" -out "$T/cert.pem" -days 7300 -config "$T/cert.cnf" 2>/dev/null
        /usr/bin/openssl pkcs12 -export -inkey "$T/key.pem" -in "$T/cert.pem" -out "$T/id.p12" -passout pass:lr 2>/dev/null
        security create-keychain -p "" "$KC"
        security set-keychain-settings "$KC"          # no auto-lock
        security unlock-keychain -p "" "$KC"
        security import "$T/id.p12" -k "$KC" -P lr -T /usr/bin/codesign >/dev/null
        security set-key-partition-list -S apple-tool:,apple:,codesign: -s -k "" "$KC" >/dev/null
        rm -rf "$T"
        echo "created the signing identity \"$1\" in $KC" >&2
    fi
    security unlock-keychain -p "" "$KC"
    printf '%s\t%s\n' "$1" "$KC"
}

if [ -n "$GIVEN" ]; then printf '%s\t\n' "$GIVEN"; exit 0; fi
if [ $RELEASE = 1 ]; then
    NAME="TheGreatElemonade"
    if security find-identity -v -p codesigning "$HOME/Library/Keychains/login.keychain-db" 2>/dev/null | grep -q "\"$NAME\""; then
        printf '%s\t\n' "$NAME"; exit 0
    fi
    make_identity "$NAME" "$HOME/Library/Keychains/live-remote-release.keychain-db"
    exit 0
fi
if [ -n "$LR_SIGN_IDENTITY" ]; then printf '%s\t\n' "$LR_SIGN_IDENTITY"; exit 0; fi
# the first valid Apple identity, by its SHA-1 (a name can belong to several certificates after a renewal)
real=$(security find-identity -v -p codesigning 2>/dev/null | grep -E '"(Apple Development|Developer ID Application): ' | awk '{print $2}' | head -n 1)
if [ -n "$real" ]; then printf '%s\t\n' "$real"; exit 0; fi
make_identity "Live Remote Local Signing" "$HOME/Library/Keychains/live-remote-signing.keychain-db"
