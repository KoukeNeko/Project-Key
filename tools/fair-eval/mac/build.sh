#!/bin/bash
# Builds imedrive as two app bundles next to this script, from the same binary:
#   imedrive.app       org.projectkey.fair-eval.imedrive       news rows (run.py --bin)
#   imedrive-chat.app  org.projectkey.fair-eval.imedrive.chat  chat rows (run.py --chat-bin)
# Input methods see the bundle identifier of the app being typed into. A bare `swiftc -o imedrive` executable has none,
# and 善解 (BopoMola), for one, then pauses learning and does not read the text before the caret, so --context has no
# effect on it. Two identifiers let an input method that picks its settings by app (善解: chat or formal) be set up the
# way a user's chat app and writing app would be; see ../README.md, "macOS 安裝版".
set -euo pipefail
cd "$(dirname "$0")"
rm -rf imedrive.app imedrive-chat.app
mkdir -p imedrive.app/Contents/MacOS
swiftc -O -target "$(uname -m)-apple-macos14.0" imedrive.swift -o imedrive.app/Contents/MacOS/imedrive
cp Info.plist imedrive.app/Contents/Info.plist
cp -R imedrive.app imedrive-chat.app
plutil -replace CFBundleIdentifier -string org.projectkey.fair-eval.imedrive.chat imedrive-chat.app/Contents/Info.plist
plutil -replace CFBundleName -string imedrive-chat imedrive-chat.app/Contents/Info.plist
for app in imedrive.app imedrive-chat.app; do
  codesign --force -s - "$app"
  echo "built $(pwd)/$app ($(plutil -extract CFBundleIdentifier raw "$app/Contents/Info.plist"))"
done
