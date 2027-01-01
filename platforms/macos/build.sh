#!/bin/sh
# Builds build/ProjectKey.app (test.sh runs the tests). Needs Xcode command
# line tools and CMake. The McBopomofo engine and dictionary (MIT) are fetched
# at a pinned commit into build/. With --require-models it stops unless the trained models
# (tools/bigram-trainer/fetch-models.sh) are there, as releases need them.
set -eu
cd "$(dirname "$0")"
# PROJECTKEY_SIGN_IDENTITY: a Developer ID Application SHA-1 signs for notarization; "-" forces ad-hoc;
# unset auto-detects a local Developer ID / Apple Development identity (preserving TCC grants across rebuilds).
if [ "${PROJECTKEY_SIGN_IDENTITY:-}" = - ]; then
  SIGN="--sign -"
elif [ -n "${PROJECTKEY_SIGN_IDENTITY:-}" ]; then
  SIGN="--sign $PROJECTKEY_SIGN_IDENTITY --options runtime --timestamp"
else
  LOCAL_IDENTITY="$(security find-identity -v -p codesigning 2>/dev/null | awk '/"Developer ID Application:/ { print $2; exit }')"
  if [ -z "$LOCAL_IDENTITY" ]; then
    LOCAL_IDENTITY="$(security find-identity -v -p codesigning 2>/dev/null | awk '/"Apple Development:/ { print $2; exit }')"
  fi
  if [ -n "$LOCAL_IDENTITY" ]; then
    SIGN="--sign $LOCAL_IDENTITY --options runtime --timestamp=none"
  else
    SIGN="--sign -"
  fi
fi
TRAINED=../../tools/bigram-trainer/.cache
if [ "${1:-}" = --require-models ]; then
  for file in data.txt bigram.bin chars.bin models-version.txt; do
    [ -f "$TRAINED/$file" ] || { echo "no $TRAINED/$file: run tools/bigram-trainer/fetch-models.sh" >&2; exit 1; }
  done
fi
BUILD=build
CORE=../../core/engine  # the engine shared with Windows
ENGINE=$(find "$CORE/common" "$CORE/controller" "$CORE/engines" "$CORE/model" "$CORE/ocr" -name '*.cpp' | sort)
QUIRC_C=$(find "$CORE/ocr/third_party/quirc" -name '*.c' | sort)
MCB=$BUILD/mcbopomofo
APP=$BUILD/ProjectKey.app
CXXFLAGS="-std=c++20 -O2 -Wall -mmacosx-version-min=13.0 -I$MCB/Source/Engine -I$CORE -I$BUILD"
mkdir -p "$BUILD/quirc"
QUIRC_OBJS=""
for src in $QUIRC_C; do
  obj="$BUILD/quirc/$(basename "$src" .c).o"
  cc -O2 -mmacosx-version-min=13.0 -c "$src" -o "$obj"
  QUIRC_OBJS="$QUIRC_OBJS $obj"
done
LIBS="$QUIRC_OBJS $MCB/build/libMcBopomofoLMLib.a $MCB/build/Mandarin/libMandarinLib.a $MCB/build/gramambular2/libgramambular2_lib.a"

../../tools/fetch-mcbopomofo.sh "$MCB"
cmake -S "$MCB/Source/Engine" -B "$MCB/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 >/dev/null
cmake --build "$MCB/build" --target McBopomofoLMLib MandarinLib gramambular2_lib >/dev/null

# PROJECTKEY_LLAMA, a llama.cpp checkout (MIT), builds the on-demand speech helper
# (Contents/Helpers/ProjectKeySpeech): one static CPU backend, as on Linux and Windows, kept out of
# the input method binary so ProjectKey pays zero llama.cpp/mtmd/ggml overhead when dictation is off.
IME_CXXFLAGS=""
IME_SPEECH=""
SPEECH_CXXFLAGS=""
LLAMA_LIBS=""
if [ -n "${PROJECTKEY_LLAMA:-}" ]; then
  X86=""
  [ "$(uname -m)" = x86_64 ] && X86="-DGGML_AVX=ON -DGGML_AVX2=ON -DGGML_FMA=ON -DGGML_F16C=ON"
  # shellcheck disable=SC2086
  cmake -S "$PROJECTKEY_LLAMA" -B "$BUILD/llama" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 -DBUILD_SHARED_LIBS=OFF \
    -DGGML_NATIVE=OFF -DGGML_METAL=OFF -DGGML_BLAS=OFF -DGGML_ACCELERATE=OFF -DGGML_OPENMP=OFF $X86 \
    -DLLAMA_BUILD_TESTS=OFF -DLLAMA_BUILD_EXAMPLES=OFF -DLLAMA_BUILD_TOOLS=OFF -DLLAMA_BUILD_SERVER=OFF -DLLAMA_CURL=OFF \
    -DLLAMA_BUILD_MTMD=ON -DMTMD_VIDEO=OFF >/dev/null
  # mtmd, llama.cpp's audio input, for the speech helper (core/engine/speech/SpeechModel.h); the microphone
  # (core/engine/speech/Microphone.h) stays in the input method through the miniaudio header llama.cpp vendors.
  cmake --build "$BUILD/llama" --target llama mtmd >/dev/null
  CXXFLAGS="$CXXFLAGS -DPROJECTKEY_ADVANCED_MODEL"
  IME_CXXFLAGS="-I$PROJECTKEY_LLAMA/vendor"
  IME_SPEECH="$CORE/speech/Microphone.cpp"
  SPEECH_CXXFLAGS="-I$PROJECTKEY_LLAMA/include -I$PROJECTKEY_LLAMA/ggml/include -I$PROJECTKEY_LLAMA/tools/mtmd -I$PROJECTKEY_LLAMA/vendor"
  LLAMA_LIBS="$BUILD/llama/tools/mtmd/libmtmd.a $BUILD/llama/vendor/hash/libvendor-hash.a $BUILD/llama/src/libllama.a $BUILD/llama/ggml/src/libggml.a $BUILD/llama/ggml/src/libggml-cpu.a $BUILD/llama/ggml/src/libggml-base.a"
fi

# Both processes use CryptoKit. Only the settings app links SwiftUI.
xcrun swiftc -c -O -parse-as-library -module-name ProjectKeyStorage -target "$(uname -m)-apple-macos13.0" Sources/Storage.swift -o "$BUILD/Storage.o"
xcrun swiftc -c -O -wmo -parse-as-library -module-name ProjectKey -target "$(uname -m)-apple-macos13.0" \
  -import-objc-header Sources/SettingsWindow.h -emit-objc-header-path $BUILD/ProjectKey-Swift.h \
  Sources/SettingsForm.swift Sources/SnippetsForm.swift Sources/LicensesForm.swift Sources/WelcomeForm.swift -o $BUILD/SettingsForm.o
STORAGE_LINK="$BUILD/Storage.o -framework Security -framework CryptoKit -L$(xcrun --show-sdk-path)/usr/lib/swift -L$(dirname "$(xcrun -f swiftc)")/../lib/swift/macosx -Wl,-rpath,/usr/lib/swift"

rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
# shellcheck disable=SC2086
c++ $CXXFLAGS $IME_CXXFLAGS -fobjc-arc $ENGINE $IME_SPEECH Sources/*.mm $LIBS \
  $STORAGE_LINK -framework Cocoa -framework QuartzCore -framework InputMethodKit -framework Carbon -framework ApplicationServices -framework Accelerate -framework IOKit -framework UserNotifications -framework UniformTypeIdentifiers \
  -o "$APP/Contents/MacOS/ProjectKey"
cp Resources/Info.plist "$APP/Contents/"
cp Resources/icon.tiff Resources/AppIcon.icns "$MCB/Source/Data/data.txt" "$APP/Contents/Resources/"
cp ../linux/fcitx-projectkey.svg "$APP/Contents/Resources/"  # the icon, drawn by the welcome window
cp -R Resources/*.lproj "$APP/Contents/Resources/"
cp "$MCB/LICENSE.txt" "$APP/Contents/Resources/McBopomofo-LICENSE.txt"
cp ../../THIRD_PARTY_NOTICES.md "$APP/Contents/Resources/"  # the notices of what is linked in, as their licenses ask
cp ../../core/data/emoji.txt ../../core/data/EMOJI-NOTICE.txt "$APP/Contents/Resources/"  # the emoji, and the license of their annotations
cp ../../core/data/english-words.txt ../../core/data/SCOWL-LICENSE.txt "$APP/Contents/Resources/"  # the English words typed among Zhuyin, and their license
cp ../../core/data/TSCharacters.txt ../../core/data/OPENCC-LICENSE.txt "$APP/Contents/Resources/"  # OpenCC's table for 簡體中文, and its license
if [ -d ../../core/data/contributors ]; then
  cp -R ../../core/data/contributors "$APP/Contents/Resources/"
else
  echo "no core/data/contributors: building without the contributor list (run tools/fetch-contributors.py)"
fi
cp -R ../../core/data/mixed-words "$APP/Contents/Resources/"  # Taiwan mixed words & official casing
cp ../../core/data/changelog.json ../../core/data/licenses.json "$APP/Contents/Resources/"  # the settings window's 更新摘要 and 授權
# From tools/bigram-trainer: the dictionary with the words McBopomofo lacks, replacing
# McBopomofo's, and the context ranking model; the app falls back to unigrams without it.
if [ -f "$TRAINED/data.txt" ]; then cp "$TRAINED/data.txt" "$APP/Contents/Resources/"; fi
python3 ../../tools/compile-lexicon.py "$APP/Contents/Resources/data.txt" "$APP/Contents/Resources/data.txt.pklx"
if [ -f "$TRAINED/bigram.bin" ]; then cp "$TRAINED/bigram.bin" "$APP/Contents/Resources/"; else echo "no $TRAINED/bigram.bin: building without context ranking"; fi
if [ -f "$TRAINED/chars.bin" ]; then cp "$TRAINED/chars.bin" "$APP/Contents/Resources/"; fi
if [ -f "$TRAINED/sentence.bin" ]; then cp "$TRAINED/sentence.bin" "$APP/Contents/Resources/"; fi  # optional: tools/lm-trainer
if [ -f "$TRAINED/bidir.bin" ]; then cp "$TRAINED/bidir.bin" "$APP/Contents/Resources/"; fi  # optional: PKBM0001 bidirectional MLM
if [ -f "$TRAINED/reward.bin" ]; then cp "$TRAINED/reward.bin" "$APP/Contents/Resources/"; fi  # optional: PKRR0001 reward reranker
if [ -f "$TRAINED/pkbpe.bin" ]; then cp "$TRAINED/pkbpe.bin" "$APP/Contents/Resources/"; fi  # optional: PKBP0001/0002 subword reranker
# optional: 日's lexicon and its notices (tools/bigram-trainer/japanese.py)
if [ -f "$TRAINED/japanese.txt" ]; then cp ../../core/data/japanese-context.bin ../../core/data/japanese-sentence.bin ../../core/data/JAPANESE-SENTENCE-NOTICE.txt ../../core/data/japanese-postal.txt ../../core/data/jmnedict.tsv ../../core/data/JMNEDICT-NOTICE.txt "$TRAINED"/japanese.txt "$TRAINED"/japanese-bigram.bin "$TRAINED"/japanese-readings.tsv "$TRAINED"/JAPANESE-NOTICE.txt "$APP/Contents/Resources/"; fi
if [ -f "$TRAINED/models-version.txt" ]; then cp "$TRAINED/models-version.txt" "$APP/Contents/Resources/"; fi
# Their licenses and sources go with them.
if [ -f "$TRAINED/data.txt" ] || [ -f "$TRAINED/bigram.bin" ]; then
  cp ../../tools/bigram-trainer/MODELS-NOTICE.txt ../../tools/bigram-trainer/LICENSE-LGPL-2.1.txt ../../LICENSES/Apache-2.0.txt "$APP/Contents/Resources/"
fi

# The settings app (Sources/SettingsApp): the same settings window, opened without the input menu.
SETTINGS="$BUILD/Project Key 設定.app"
rm -rf "$SETTINGS"
mkdir -p "$SETTINGS/Contents/MacOS" "$SETTINGS/Contents/Resources"
# shellcheck disable=SC2086
c++ $CXXFLAGS -fobjc-arc -ISources Sources/SettingsApp/main.mm Sources/SettingsWindow.mm Sources/CandidatePanel.mm $CORE/common/Settings.cpp \
  $CORE/common/SymbolKeyboard.cpp $CORE/common/TextSnippets.cpp $CORE/model/LearningRecords.cpp $CORE/model/UserChoices.cpp $CORE/model/PersonalModel.cpp $BUILD/SettingsForm.o $STORAGE_LINK \
  -framework Cocoa -framework QuartzCore -framework Carbon -framework ApplicationServices -framework UserNotifications -framework UniformTypeIdentifiers -o "$SETTINGS/Contents/MacOS/ProjectKeySettings"
cp Resources/SettingsApp/Info.plist "$SETTINGS/Contents/"
. ./build-updater.sh
for key in CFBundleShortVersionString CFBundleVersion; do  # the input method's, which it updates with
  plutil -replace $key -string "$(plutil -extract $key raw Resources/Info.plist)" "$SETTINGS/Contents/Info.plist"
done
if [ -d ../../core/data/contributors ]; then
  cp -R ../../core/data/contributors "$SETTINGS/Contents/Resources/"
fi
cp ../../core/data/changelog.json ../../core/data/licenses.json "$SETTINGS/Contents/Resources/"
cp Resources/AppIcon.icns ../linux/fcitx-projectkey.svg "$SETTINGS/Contents/Resources/"
# shellcheck disable=SC2086
codesign --force $SIGN --entitlements Resources/SettingsApp/ProjectKeySettings.entitlements "$SETTINGS"
echo "built $SETTINGS"

# A copy inside the input method, available even if the standalone copy is missing.
# Nested code is signed before the bundle that holds it.
mkdir -p "$APP/Contents/Helpers"
cp -R "$SETTINGS" "$APP/Contents/Helpers/"

# Unsandboxed registration helper invoked by pkg/postinstall, Homebrew postflight, and install.sh
# so TISRegisterInputSource updates the top-level TIS cache and clears stale sandboxed app caches.
# Signed with Hardened Runtime (when $SIGN carries it) and without App Sandbox entitlements.
# shellcheck disable=SC2086
c++ $CXXFLAGS -fobjc-arc -ISources Sources/RegisterHelper/main.mm \
  -framework AppKit -framework ApplicationServices -framework Carbon -framework Foundation -o "$APP/Contents/Helpers/ProjectKeyRegister"
# shellcheck disable=SC2086
codesign --force $SIGN "$APP/Contents/Helpers/ProjectKeyRegister"
echo "built $APP/Contents/Helpers/ProjectKeyRegister"

# On-demand Shottr-style screen OCR helper (Vision + ScreenCaptureKit + optional local model).
# Kept out of ProjectKey so Vision memory returns to the OS after each capture.
# shellcheck disable=SC2086
c++ $CXXFLAGS -fobjc-arc -ISources Sources/OcrHelper/main.mm "$CORE/common/Settings.cpp" "$CORE/ocr/OcrPostProcess.cpp" \
  -framework Cocoa -framework Carbon -framework CoreGraphics -framework QuartzCore -framework ScreenCaptureKit -framework Vision \
  -o "$APP/Contents/Helpers/ProjectKeyOCR"
# shellcheck disable=SC2086
codesign --force $SIGN "$APP/Contents/Helpers/ProjectKeyOCR"
echo "built $APP/Contents/Helpers/ProjectKeyOCR"

if [ -n "${PROJECTKEY_LLAMA:-}" ]; then
  # shellcheck disable=SC2086
  c++ $CXXFLAGS $SPEECH_CXXFLAGS $CORE/speech/SpeechModel.cpp $CORE/speech/BlackBear.cpp $CORE/speech/SpeechHelper.cpp $LLAMA_LIBS \
    -framework Accelerate -o "$APP/Contents/Helpers/ProjectKeySpeech"
  # shellcheck disable=SC2086
  codesign --force $SIGN --entitlements Resources/ProjectKeySpeech.entitlements "$APP/Contents/Helpers/ProjectKeySpeech"
  echo "built $APP/Contents/Helpers/ProjectKeySpeech"
fi
# shellcheck disable=SC2086
codesign --force $SIGN --entitlements Resources/ProjectKey.entitlements "$APP"
echo "built $APP"
