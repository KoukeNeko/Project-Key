#!/bin/sh
# Builds with build.sh, then runs the engine, controller and IMK controller tests. Takes
# build.sh's arguments.
set -eu
. "$(dirname "$0")/build.sh"  # cds here and also defines the compiler flags, engine sources and libraries the tests link

xcrun swiftc Sources/Storage.swift Tests/StorageTest.swift -o "$BUILD/StorageTest"
"$BUILD/StorageTest"

# ControllerTest tests 日 only with japanese.txt beside the dictionary it is given, as the app finds them.
../../tools/link-test-data.sh "$MCB/Source/Data"
# shellcheck disable=SC2086
for test in ComposerTest ControllerTest GermanKeyboardTest ShanjieModelsTest; do
  c++ $CXXFLAGS $ENGINE "$CORE/Tests/$test.cpp" $LIBS -framework Accelerate -o "$BUILD/$test"
  "$BUILD/$test" "$MCB/Source/Data/data.txt"
done
# shellcheck disable=SC2086
c++ $CXXFLAGS "$CORE/common/TextSnippets.cpp" "$CORE/Tests/TextSnippetsTest.cpp" -o "$BUILD/TextSnippetsTest"
"$BUILD/TextSnippetsTest"
# shellcheck disable=SC2086
c++ $CXXFLAGS -I../../platforms/ios/Keyboard $ENGINE ../../tools/wasm/wasm_bridge.cpp -x c++ ../../platforms/ios/Keyboard/KeyOdds.mm -x none "$CORE/Tests/UpgradesTest.cpp" $LIBS -framework Accelerate -o "$BUILD/UpgradesTest"
"$BUILD/UpgradesTest" "$MCB/Source/Data/data.txt" "../../core/data/mixed-words"
# shellcheck disable=SC2086
c++ $CXXFLAGS "$CORE/ocr/OcrPostProcess.cpp" "$CORE/ocr/QrDecoder.cpp" "$CORE/Tests/OcrTest.cpp" $QUIRC_OBJS -o "$BUILD/OcrTest"
"$BUILD/OcrTest"
# IMKControllerTest loads the dictionaries beside its executable, as the app does in Resources.
ln -sf "$PWD/$MCB/Source/Data/data.txt" $BUILD/data.txt
ln -sf "$PWD/../../core/data/english-words.txt" "$BUILD/english-words.txt"
ln -sfn "$PWD/../../core/data/mixed-words" "$BUILD/mixed-words"
# shellcheck disable=SC2086
c++ $CXXFLAGS $IME_CXXFLAGS -DPROJECTKEY_TEST -fobjc-arc $ENGINE $IME_SPEECH Sources/CandidatePanel.mm Sources/OnScreenKeyboardPanel.mm Sources/SettingsWindow.mm Sources/InputController.mm Tests/IMKControllerTest.mm $LIBS \
  $STORAGE_LINK -framework Cocoa -framework QuartzCore -framework InputMethodKit -framework Carbon -framework ApplicationServices -framework Accelerate -framework IOKit -framework UserNotifications -framework UniformTypeIdentifiers -o $BUILD/IMKControllerTest
if ! out=$($BUILD/IMKControllerTest 2>&1); then echo "$out" >&2; exit 1; fi
echo "$out" | grep -v 'Keyboard Layouts\|TISFileInterrogator' || true  # system noise from loading input sources
python3 Tests/RegisterHelperTest.py
