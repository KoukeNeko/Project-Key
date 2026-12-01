// The microphone, for dictation (SpeechModel.h): records the default input device while the
// dictation key is held, through miniaudio (vendored by llama.cpp), which opens the system's audio
// at run time (PulseAudio or PipeWire, Core Audio, WASAPI). Only platforms built with llama.cpp
// compile this file.
#pragma once

#include <memory>
#include <vector>

namespace ProjectKey {

class Microphone {
 public:
  Microphone();
  ~Microphone();
  Microphone(const Microphone&) = delete;
  Microphone& operator=(const Microphone&) = delete;

  // Starts recording mono samples at sampleRate, dropping any earlier recording; false when there
  // is no microphone or it cannot be opened (or, on macOS, the user has not allowed it).
  bool start(int sampleRate);
  // Stops and returns what was recorded, at most kDictationLimit (Controller.h) and without the
  // silence at either end (TrimSilence); empty when it was not recording or nothing was said.
  std::vector<float> stop();
  // The RMS level of what it heard last, 0 to 1, for the bars (Controller::dictationTick); 0 when
  // not recording. On the thread that starts and stops it.
  float level() const;

 private:
  struct Device;
  std::unique_ptr<Device> device_;
};

}  // namespace ProjectKey
