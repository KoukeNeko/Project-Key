#!/bin/sh
# Signs a models release (models-, a speech model's or the advanced model's) for the settings windows,
# which take one only with this signature: GitHub's SHA-256 says what GitHub serves, not who put it there.
# Writes, beside the first file, SHA256SUMS with each file's SHA-256 and SHA256SUMS.sig, the models key's
# signature (ECDSA P-256, SHA-256) over the tag's line and SHA256SUMS. Publish both with the files, and
# name every file the release has: one the list lacks fails the download.
#   tools/sign-models.sh models-YYYY-MM-DD .cache/data.txt .cache/bigram.bin .cache/chars.bin ...
# PROJECTKEY_MODELS_KEY is the private key's file, kept off GitHub; ~/.config/projectkey/models-signing-key.pem
# without it. The settings windows carry its public half (kModelsKey in platforms/linux/Settings/Rows.h,
# modelsKey in platforms/macos/Sources/SettingsForm.swift, ModelsKey in platforms/windows/Settings/MainWindow.xaml.cs).
# A new key, openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out <file>, goes in all three,
# and the programs already installed stop taking the releases it signs.
set -eu
[ $# -ge 2 ] || { echo "usage: $0 <tag> <file>..." >&2; exit 1; }
tag=$1
shift
key=${PROJECTKEY_MODELS_KEY:-$HOME/.config/projectkey/models-signing-key.pem}
root=$(cd "$(dirname "$0")/.." && pwd)
public=$(openssl pkey -in "$key" -pubout -outform DER | openssl base64 -A)
for source in platforms/linux/Settings/Rows.h platforms/macos/Sources/SettingsForm.swift platforms/windows/Settings/MainWindow.xaml.cs; do
  grep -qF "$public" "$root/$source" || { echo "$source does not carry this key's public half" >&2; exit 1; }
done
out=$(dirname "$1")
for file; do
  printf '%s  %s\n' "$(openssl dgst -sha256 -r "$file" | cut -d' ' -f1)" "$(basename "$file")"
done > "$out/SHA256SUMS"
{ printf '%s\n' "$tag"; cat "$out/SHA256SUMS"; } | openssl dgst -sha256 -sign "$key" -out "$out/SHA256SUMS.sig"
echo "wrote $out/SHA256SUMS and $out/SHA256SUMS.sig"
