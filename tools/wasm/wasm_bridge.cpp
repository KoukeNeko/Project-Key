// WebAssembly C-ABI bridge for Project Key's core C++ engine (Composer + Lexicon + MixedWords).
// Compiled to WASM via tools/wasm/build.sh (Emscripten), or compiled natively on host with
// -DPK_WASM_HOST_TEST to verify the bridge and JSON output in unit tests.
#include <cstddef>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "Composer.h"
#include "MixedWords.h"
#include "UserChoices.h"

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define PK_EXPORT EMSCRIPTEN_KEEPALIVE
#else
#define PK_EXPORT
#endif

namespace {

struct WasmEngine {
  std::shared_ptr<ProjectKey::Lexicon> lexicon;
  std::shared_ptr<ProjectKey::UserChoices> choices;
  std::shared_ptr<ProjectKey::MixedWords> mixed;
  std::unique_ptr<ProjectKey::Composer> composer;
  std::string lastJson;
};

WasmEngine& Engine() {
  static WasmEngine instance;
  return instance;
}

std::string EscapeJson(const std::string& raw) {
  std::string out;
  out.reserve(raw.size() + 8);
  for (unsigned char c : raw) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out += static_cast<char>(c);
        }
        break;
    }
  }
  return out;
}

void SerializeCandidates(std::ostringstream& out, const ProjectKey::Composer& composer,
                         const ProjectKey::Segment& segment) {
  auto cands = const_cast<ProjectKey::Composer&>(composer).candidates(segment);
  size_t limit = std::min<size_t>(cands.size(), 9);
  out << '[';
  for (size_t i = 0; i < limit; i++) {
    if (i > 0) out << ',';
    out << '"' << EscapeJson(cands[i]) << '"';
  }
  out << ']';
}

std::string SerializeState(const ProjectKey::Composer& composer) {
  std::ostringstream out;
  out << "{\"text\":\"" << EscapeJson(composer.text()) << "\","
      << "\"pending\":\"" << EscapeJson(composer.pendingReading()) << "\","
      << "\"cursor\":" << composer.cursor() << ","
      << "\"segments\":[";
  const auto& segments = composer.segments();
  for (size_t i = 0; i < segments.size(); i++) {
    if (i > 0) out << ',';
    out << "{\"text\":\"" << EscapeJson(segments[i].text) << "\","
        << "\"reading\":\"" << EscapeJson(segments[i].reading) << "\","
        << "\"start\":" << segments[i].start << ","
        << "\"length\":" << segments[i].length << ","
        << "\"doubtful\":" << (segments[i].doubtful ? "true" : "false") << '}';
  }
  out << "],\"candidates\":";
  if (segments.empty()) {
    out << "[]";
  } else {
    // Offer candidates for the first doubtful segment, or the last segment before the cursor.
    size_t targetIdx = segments.size() - 1;
    for (size_t i = 0; i < segments.size(); i++) {
      if (segments[i].doubtful) {
        targetIdx = i;
        break;
      }
    }
    SerializeCandidates(out, composer, segments[targetIdx]);
  }
  out << '}';
  return out.str();
}

}  // namespace

extern "C" {

PK_EXPORT int pk_init(const char* dataPath, const char* mixedWordsPath) {
  WasmEngine& eng = Engine();
  eng.lexicon = std::make_shared<ProjectKey::Lexicon>();
  eng.lexicon->loadLanguageModel(dataPath);
  if (!eng.lexicon->isDataModelLoaded()) return 0;
  eng.choices = std::make_shared<ProjectKey::UserChoices>();
  eng.mixed = std::make_shared<ProjectKey::MixedWords>();
  if (mixedWordsPath && mixedWordsPath[0] != '\0') eng.mixed->load(mixedWordsPath);
  eng.composer = std::make_unique<ProjectKey::Composer>(eng.lexicon);
  eng.composer->setUserChoices(eng.choices);
  return 1;
}

// Rebuilds the composer with the context model and, when sentencePath is non-empty, the sentence
// model, so a page can start on the dictionary and switch once the large files have downloaded.
// The composition is cleared. Returns 0 (keeping the old composer) if a file does not load.
PK_EXPORT int pk_load_models(const char* bigramPath, const char* sentencePath) {
  WasmEngine& eng = Engine();
  if (!eng.lexicon || !bigramPath) return 0;
  auto bigram = std::make_shared<ProjectKey::Bigram>();
  if (!bigram->load(bigramPath)) return 0;
  std::shared_ptr<ProjectKey::SentenceModel> sentences;
  if (sentencePath && sentencePath[0] != '\0') {
    sentences = std::make_shared<ProjectKey::SentenceModel>();
    if (!sentences->load(sentencePath)) return 0;
  }
  eng.composer = std::make_unique<ProjectKey::Composer>(eng.lexicon, bigram);
  eng.composer->setUserChoices(eng.choices);
  if (sentences) {
    eng.composer->setSentenceModel(sentences);
    // The sentence model costs tens of ms per key in WASM; the page reranks with pk_refine when idle.
    eng.composer->setDeferredRerank(true);
  }
  return 1;
}

// Runs a sentence rerank deferred by earlier keys. Returns 1 if the text changed.
PK_EXPORT int pk_refine() {
  WasmEngine& eng = Engine();
  return eng.composer && eng.composer->refinePending() && eng.composer->refine() ? 1 : 0;
}

PK_EXPORT void pk_reset() {
  if (Engine().composer) Engine().composer->clear();
}

PK_EXPORT void pk_set_text_before(const char* text) {
  if (Engine().composer && text) Engine().composer->setTextBefore(text);
}

PK_EXPORT int pk_type_key(int ch) {
  if (!Engine().composer) return 0;
  if (ch == ' ') {
    return Engine().composer->completeWithFirstTone() == ProjectKey::Composer::KeyResult::kHandled ? 1 : 0;
  }
  if (ch == 8 || ch == 127) {
    return Engine().composer->backspace() ? 1 : 0;
  }
  return Engine().composer->typeReadingKey(static_cast<char>(ch)) == ProjectKey::Composer::KeyResult::kHandled ? 1 : 0;
}

PK_EXPORT int pk_choose_segment(int segmentIndex, const char* value) {
  WasmEngine& eng = Engine();
  if (!eng.composer || !value) return 0;
  const auto& segments = eng.composer->segments();
  if (segmentIndex < 0 || static_cast<size_t>(segmentIndex) >= segments.size()) return 0;
  return eng.composer->choose(segments[static_cast<size_t>(segmentIndex)], value) ? 1 : 0;
}

// Up to 9 candidates for segment `segmentIndex` as a JSON array; [] when out of range.
PK_EXPORT const char* pk_candidates_json(int segmentIndex) {
  WasmEngine& eng = Engine();
  std::ostringstream out;
  if (eng.composer && segmentIndex >= 0 &&
      static_cast<size_t>(segmentIndex) < eng.composer->segments().size()) {
    SerializeCandidates(out, *eng.composer, eng.composer->segments()[static_cast<size_t>(segmentIndex)]);
  } else {
    out << "[]";
  }
  eng.lastJson = out.str();
  return eng.lastJson.c_str();
}

PK_EXPORT const char* pk_state_json() {
  WasmEngine& eng = Engine();
  if (!eng.composer) {
    eng.lastJson = "{\"error\":\"not_initialized\"}";
    return eng.lastJson.c_str();
  }
  eng.lastJson = SerializeState(*eng.composer);
  return eng.lastJson.c_str();
}

}  // extern "C"
