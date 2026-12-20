#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Signs a built package again with another developer key, without the SDK:
#   sh tools/resign.sh lyrics-0.1.0.nbt keys/compass-signing-key.pem [out.nbt]
# An NBT Manager package is a header (magic, manifest length, signature
# length 384, stored size: 24 bytes), the manifest, the RSA-3072 signature of
# the header and the manifest, then the stored payload. Only the signature
# changes; it needs openssl, od, head and tail (macOS and Linux have them).
set -eu

in=${1:?usage: resign.sh PACKAGE PRIVATE_KEY [OUTPUT]}
key=${2:?usage: resign.sh PACKAGE PRIVATE_KEY [OUTPUT]}
out=${3:-$(dirname "$in")/$(basename "$in" .nbt)-resigned.nbt}

magic=$(head -c 7 "$in")
[ "$magic" = NBTMGR2 ] || [ "$magic" = NBTMGR1 ] || { echo "resign: $in is not an NBT Manager package" >&2; exit 1; }
set -- $(od -An -tu1 -j8 -N8 "$in")
mlen=$(( ($1 << 24) | ($2 << 16) | ($3 << 8) | $4 ))
slen=$(( ($5 << 24) | ($6 << 16) | ($7 << 8) | $8 ))
[ "$slen" -eq 384 ] || { echo "resign: unexpected signature length $slen" >&2; exit 1; }

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
head -c $((24 + mlen)) "$in" >"$tmp/signed"
openssl dgst -sha256 -sign "$key" -out "$tmp/sig" "$tmp/signed"
[ "$(wc -c <"$tmp/sig" | tr -d ' ')" -eq 384 ] || { echo "resign: $key is not an RSA-3072 private key" >&2; exit 1; }
openssl pkey -in "$key" -pubout -out "$tmp/pub.pem" 2>/dev/null
openssl dgst -sha256 -verify "$tmp/pub.pem" -signature "$tmp/sig" "$tmp/signed" >/dev/null
tail -c +$((24 + mlen + 384 + 1)) "$in" >"$tmp/stored"
cat "$tmp/signed" "$tmp/sig" "$tmp/stored" >"$out"

fp=$(openssl pkey -pubin -in "$tmp/pub.pem" -outform DER | openssl dgst -sha256 | sed 's/.*= *//' | cut -c1-16)
echo "$out: signed with the key $(echo "$fp" | sed 's/\(....\)/\1 /g; s/ $//')"
