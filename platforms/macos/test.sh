#!/bin/sh
# Builds with build.sh, then runs the engine, controller and IMK controller tests. Takes
# build.sh's arguments.
set -eu
. "$(dirname "$0")/build.sh"  # cds here and also defines the compiler flags, engine sources and libraries the tests link

# ControllerTest tests 日 only with japanese.txt beside the dictionary it is given, as the app finds them.
if [ -f "$TRAINED/japanese.txt" ]; then
  ln -sf "$PWD/../../core/data/japanese-context.bin" "$MCB/Source/Data/japanese-context.bin"
  ln -sf "$PWD/../../core/data/japanese-sentence.bin" "$MCB/Source/Data/japanese-sentence.bin"
  ln -sf "$PWD/../../core/data/JAPANESE-SENTENCE-NOTICE.txt" "$MCB/Source/Data/JAPANESE-SENTENCE-NOTICE.txt"
  ln -sf "$PWD/../../core/data/jmnedict.tsv" "$MCB/Source/Data/jmnedict.tsv"
  ln -sf "$PWD/../../core/data/JMNEDICT-NOTICE.txt" "$MCB/Source/Data/JMNEDICT-NOTICE.txt"
  ln -sf "$PWD/../../core/data/japanese-postal.txt" "$MCB/Source/Data/japanese-postal.txt"
  for file in japanese.txt japanese-bigram.bin japanese-readings.tsv; do ln -sf "$PWD/$TRAINED/$file" "$MCB/Source/Data/$file"; done
else
  echo "no $TRAINED/japanese.txt: testing without 日"
fi
# shellcheck disable=SC2086
for test in ComposerTest ControllerTest; do
  c++ $CXXFLAGS $ENGINE "$CORE/Tests/$test.cpp" $LIBS -framework Accelerate -o "$BUILD/$test"
  "$BUILD/$test" "$MCB/Source/Data/data.txt"
done
# IMKControllerTest loads the dictionaries beside its executable, as the app does in Resources.
ln -sf "$PWD/$MCB/Source/Data/data.txt" $BUILD/data.txt
ln -sf "$PWD/../../core/data/english-words.txt" "$BUILD/english-words.txt"
ln -sfn "$PWD/../../core/data/mixed-words" "$BUILD/mixed-words"
# shellcheck disable=SC2086
c++ $CXXFLAGS $IME_CXXFLAGS -fobjc-arc $ENGINE $IME_SPEECH Sources/CandidatePanel.mm Sources/OnScreenKeyboardPanel.mm Sources/SettingsWindow.mm Sources/InputController.mm Tests/IMKControllerTest.mm $LIBS \
  $STORAGE_LINK -framework Cocoa -framework QuartzCore -framework InputMethodKit -framework Carbon -framework ApplicationServices -framework Accelerate -framework IOKit -framework UserNotifications -o $BUILD/IMKControllerTest
if ! out=$($BUILD/IMKControllerTest 2>&1); then echo "$out" >&2; exit 1; fi
echo "$out" | grep -v 'Keyboard Layouts\|TISFileInterrogator' || true  # system noise from loading input sources
python3 Tests/RegisterHelperTest.py
