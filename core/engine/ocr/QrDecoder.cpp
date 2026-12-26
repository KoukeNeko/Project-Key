#include "ocr/QrDecoder.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

extern "C" {
#include "ocr/third_party/quirc/quirc.h"
}

namespace ProjectKey::Ocr {

namespace {

constexpr uint32_t kMaxQrDim = 4096u;

struct QuircDeleter {
  void operator()(quirc* q) const {
    if (q) quirc_destroy(q);
  }
};

std::vector<OcrBarcode> DecodeGrayscale(quirc* q, uint32_t width, uint32_t height, const std::vector<uint8_t>& gray,
                                        bool invert) {
  int rw = 0, rh = 0;
  uint8_t* buf = quirc_begin(q, &rw, &rh);
  if (!buf || rw != static_cast<int>(width) || rh != static_cast<int>(height)) return {};

  const size_t total = static_cast<size_t>(width) * static_cast<size_t>(height);
  if (invert) {
    for (size_t i = 0; i < total; i++) buf[i] = static_cast<uint8_t>(255u - gray[i]);
  } else {
    std::memcpy(buf, gray.data(), total);
  }
  quirc_end(q);

  std::vector<OcrBarcode> out;
  int count = quirc_count(q);
  for (int i = 0; i < count; i++) {
    quirc_code code{};
    quirc_data data{};
    quirc_extract(q, i, &code);
    quirc_decode_error_t err = quirc_decode(&code, &data);
    if (err == QUIRC_ERROR_DATA_ECC) {
      quirc_flip(&code);
      err = quirc_decode(&code, &data);
    }
    if (err != QUIRC_SUCCESS || data.payload_len <= 0) continue;
    std::string payload(reinterpret_cast<const char*>(data.payload), static_cast<size_t>(data.payload_len));
    bool dup = std::any_of(out.begin(), out.end(), [&](const OcrBarcode& b) { return b.payload == payload; });
    if (!dup) out.push_back({"QR", std::move(payload)});
  }
  return out;
}

std::vector<OcrBarcode> DecodePixels(const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t stride, bool bgra) {
  if (!pixels || width < 16 || height < 16 || stride < width * 4u) return {};

  // Downsample huge captures so quirc stays fast and within bounded memory.
  uint32_t scale = 1;
  while ((width / scale) > kMaxQrDim || (height / scale) > kMaxQrDim) scale *= 2;
  uint32_t outW = std::max(1u, width / scale);
  uint32_t outH = std::max(1u, height / scale);

  std::vector<uint8_t> gray(static_cast<size_t>(outW) * static_cast<size_t>(outH));
  const int rOff = bgra ? 2 : 0;
  const int gOff = 1;
  const int bOff = bgra ? 0 : 2;
  for (uint32_t y = 0; y < outH; y++) {
    const uint8_t* row = pixels + static_cast<size_t>(y * scale) * stride;
    uint8_t* dst = gray.data() + static_cast<size_t>(y) * outW;
    for (uint32_t x = 0; x < outW; x++) {
      const uint8_t* px = row + static_cast<size_t>(x * scale) * 4u;
      // BT.601 integer luminance: (77*R + 150*G + 29*B) >> 8
      dst[x] = static_cast<uint8_t>((77u * px[rOff] + 150u * px[gOff] + 29u * px[bOff]) >> 8);
    }
  }

  std::unique_ptr<quirc, QuircDeleter> q(quirc_new());
  if (!q || quirc_resize(q.get(), static_cast<int>(outW), static_cast<int>(outH)) < 0) return {};

  auto found = DecodeGrayscale(q.get(), outW, outH, gray, /*invert=*/false);
  if (found.empty()) {
    found = DecodeGrayscale(q.get(), outW, outH, gray, /*invert=*/true);
  }
  return found;
}

}  // namespace

std::vector<OcrBarcode> DecodeQrBgra(const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t stride) {
  return DecodePixels(pixels, width, height, stride, /*bgra=*/true);
}

std::vector<OcrBarcode> DecodeQrRgba(const uint8_t* pixels, uint32_t width, uint32_t height, uint32_t stride) {
  return DecodePixels(pixels, width, height, stride, /*bgra=*/false);
}

}  // namespace ProjectKey::Ocr
