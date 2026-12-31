#!/bin/sh
# Downloads the published dictionary and context models (MODELS-NOTICE.txt) into .cache/,
# where the platform builds pick them up, checks them against models.sha256, and records
# the tag's date in .cache/models-version.txt.
# They are published once per training run as the GitHub release $TAG. To ship newly trained ones:
# 1. Run train.sh. Or, to carry only McBopomofo's newer dictionary into the published one, without
#    retraining: supplement.py rebase <McBopomofo's new data.txt> <its old one> .cache/data.txt
#    (the old one: the data.txt fetch-mcbopomofo.sh builds at the MCBOPOMOFO_COMMIT the release was trained on),
#    then supplement.py readings <the result> <McBopomofo's new data.txt> reading-shares.tsv, as rebase
#    brings back McBopomofo's scores for single characters.
#    After a rebase, or to carry only newer standard-punctuation.txt, reported-terms.tsv and rejected-terms.tsv
#    into the published dictionary:
#    python3 supplement.py merge standard-punctuation.txt .cache/data.txt > .cache/merged.txt &&
#      python3 supplement.py curated .cache/merged.txt reported-terms.tsv rejected-terms.tsv > .cache/curated.txt &&
#      python3 ../check-dictionary.py --reported reported-terms.tsv --rejected rejected-terms.tsv \
#        --punctuation standard-punctuation.txt .cache/curated.txt &&
#      mv .cache/curated.txt .cache/data.txt
# 2. Publish them as a pre-release under a new date tag, so the settings window's update check
#    (GitHub's latest release) never finds it:
#    gh release create modelsv3-YYYY-MM-DD --prerelease --latest=false --title "Models v3 YYYY-MM-DD" \
#      .cache/data.txt .cache/bigram.bin .cache/chars.bin .cache/sentence.bin .cache/bidir.bin \
#      .cache/reward.bin .cache/pkbpe.bin MODELS-NOTICE.txt LICENSE-LGPL-2.1.txt ../../LICENSES/Apache-2.0.txt
#    From then on the settings windows offer it to anyone with older models: they take the newest
#    modelsv3-* release with the complete v3 pack, check each file against the SHA-256
#    GitHub lists, and the engine switches to it (core/engine/model/Models.h). The models' file formats
#    must stay readable by the releases already installed; a format change needs a new tag prefix.
# 3. Set TAG below to the new tag, so new installs bundle it, update the checksums with
#    (cd .cache && shasum -a 256 data.txt bigram.bin chars.bin sentence.bin bidir.bin reward.bin pkbpe.bin) > models.sha256
#    and commit both.
# 日's files (japanese.py, JAPANESE-NOTICE.txt) are a release of their own, $JAPANESE_TAG with
# japanese.sha256, which the update check does not look at: they change only with a new program.
set -eu
cd "$(dirname "$0")"
TAG=modelsv3-2027-01-01
URL=https://github.com/KoukeNeko/Project-Key/releases/download/$TAG
tmp=.cache.tmp.$$
trap 'rm -rf "$tmp"' EXIT
rm -rf "$tmp"
mkdir -p "$tmp"
for file in data.txt bigram.bin chars.bin sentence.bin bidir.bin reward.bin pkbpe.bin; do
  curl -fsSL --retry 3 -o "$tmp/$file" "$URL/$file"
done
JAPANESE_TAG=japanese-2026-12-07
for file in japanese.txt japanese-bigram.bin japanese-readings.tsv JAPANESE-NOTICE.txt; do
  curl -fsSL --retry 3 -o "$tmp/$file" "${URL%/*}/$JAPANESE_TAG/$file"
done
# Verify every downloaded file inside the staging directory before moving verified files into .cache/.
(
  cd "$tmp"
  # Git Bash on Windows has sha256sum but no shasum; macOS has shasum.
  cat ../models.sha256 ../japanese.sha256 | if command -v sha256sum >/dev/null; then sha256sum -c -; else shasum -a 256 -c -; fi
)
mkdir -p .cache
mv "$tmp"/* .cache/
# Written last so .cache/models-version.txt only advances once every verified file is in place.
echo "${TAG#modelsv3-}" > .cache/models-version.txt
rm -rf "$tmp"
trap - EXIT
