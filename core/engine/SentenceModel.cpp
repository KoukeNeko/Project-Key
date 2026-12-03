#include "SentenceModel.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <mutex>
#include <thread>

#include "Utf8.h"

#ifndef _WIN32
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#if defined(__APPLE__) && !defined(PK_NO_ACCELERATE)
#define ACCELERATE_NEW_LAPACK
#include <Accelerate/Accelerate.h>
#include <mach/mach.h>
#include <mach/vm_map.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#define PK_USE_APPLE_ACCELERATE 1
#else
#define PK_USE_APPLE_ACCELERATE 0
#endif

namespace ProjectKey {

namespace {

constexpr char kMagicV1[8] = {'P', 'K', 'S', 'M', '0', '0', '0', '1'};
constexpr char kMagicV2[8] = {'P', 'K', 'S', 'M', '0', '0', '0', '2'};
constexpr uint32_t kStart = 2, kEnd = 3;  // [CLS] and [SEP], as tools/lm-trainer/prepare.py wraps sentences
constexpr int kMaxVocab = 1 << 20;
constexpr int kMaxLayers = 64;
constexpr int kMaxEmbd = 4096;
constexpr int kMaxContext = 4096;
constexpr float kLayerNormEps = 1e-5f;
constexpr float kGeluSqrt2OverPi = 0.7978845608f;
constexpr float kGeluCoeff = 0.044715f;

float HalfToFloat(uint16_t h) {
  uint32_t sign = (h & 0x8000u) << 16, exponent = (h >> 10) & 0x1f, mantissa = h & 0x3ff, bits;
  if (exponent == 0) {
    if (mantissa == 0) {
      bits = sign;
    } else {  // subnormal: normalize it
      exponent = 127 - 15 + 1;
      while (!(mantissa & 0x400)) {
        mantissa <<= 1;
        exponent--;
      }
      bits = sign | exponent << 23 | (mantissa & 0x3ff) << 13;
    }
  } else if (exponent == 31) {
    bits = sign | 0x7f800000u | mantissa << 13;
  } else {
    bits = sign | (exponent + 127 - 15) << 23 | mantissa << 13;
  }
  float f;
  std::memcpy(&f, &bits, sizeof f);
  return f;
}

// HalfToFloat of every half, so the matrix products can widen the weights as they read them.
const float* Halves() {
  static const std::vector<float> table = [] {
    std::vector<float> values(1 << 16);
    for (size_t h = 0; h < values.size(); h++) values[h] = HalfToFloat(static_cast<uint16_t>(h));
    return values;
  }();
  return table.data();
}

// Runs task(0..count-1) on the calling thread and a few that wait for work between calls.
class Pool {
 public:
  static Pool& Shared() {
    static Pool pool(std::clamp(static_cast<int>(std::thread::hardware_concurrency()) - 1, 0, 7));
    return pool;
  }
  void run(int count, const std::function<void(int)>& task) {
    if (workers_.empty() || count <= 1) {
      for (int i = 0; i < count; i++) task(i);
      return;
    }
    std::unique_lock<std::mutex> lock(mutex_);
    task_ = &task;
    count_ = count;
    next_ = 0;
    done_ = 0;
    generation_++;
    wake_.notify_all();
    lock.unlock();
    work();
    lock.lock();
    finished_.wait(lock, [&] { return done_ == count_; });
    task_ = nullptr;
  }
  ~Pool() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
    }
    wake_.notify_all();
    for (std::thread& worker : workers_) worker.join();
  }

 private:
  explicit Pool(int threads) {
    for (int i = 0; i < threads; i++) {
      workers_.emplace_back([this] {
        unsigned seen = 0;
        for (;;) {
          {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [&] { return stopping_ || generation_ != seen; });
            if (stopping_) return;
            seen = generation_;
          }
          work();
        }
      });
    }
  }
  // Takes an index and the task it belongs to under the lock: a worker that is late from the call
  // before may get here while run() sets up the next one, and must see all of it or none of it.
  void work() {
    for (;;) {
      const std::function<void(int)>* task;
      int i;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (next_ >= count_) return;
        i = next_++;
        task = task_;
      }
      (*task)(i);
      std::lock_guard<std::mutex> lock(mutex_);
      if (++done_ == count_) finished_.notify_all();
    }
  }
  std::vector<std::thread> workers_;
  std::mutex mutex_;
  std::condition_variable wake_, finished_;
  const std::function<void(int)>* task_ = nullptr;
  int next_ = 0, count_ = 0, done_ = 0;
  unsigned generation_ = 0;
  bool stopping_ = false;
};

#if defined(_MSC_VER)
#define PK_RESTRICT __restrict
#else
#define PK_RESTRICT __restrict__
#endif

// y[0..n) += a * row[0..n), the loop every portable matrix product spends its time in.
void AddScaled(float* PK_RESTRICT y, const float* PK_RESTRICT row, float a, int n) {
  for (int i = 0; i < n; i++) y[i] += a * row[i];
}

void WidenFp16Row(const uint16_t* src, float* dst, int count) {
#if PK_USE_APPLE_ACCELERATE && defined(__aarch64__)
  int i = 0;
  for (; i + 8 <= count; i += 8) {
    uint16x8_t raw = vld1q_u16(src + i);
    float16x8_t half = vreinterpretq_f16_u16(raw);
    vst1q_f32(dst + i, vcvt_f32_f16(vget_low_f16(half)));
    vst1q_f32(dst + i + 4, vcvt_f32_f16(vget_high_f16(half)));
  }
  const float* halves = Halves();
  for (; i < count; i++) dst[i] = halves[src[i]];
#else
  const float* halves = Halves();
  for (int i = 0; i < count; i++) dst[i] = halves[src[i]];
#endif
}

void DequantizeInt8Row(const int8_t* src, float scale, float* dst, int count) {
#if PK_USE_APPLE_ACCELERATE && defined(__aarch64__)
  int i = 0;
  float32x4_t vscale = vdupq_n_f32(scale);
  for (; i + 8 <= count; i += 8) {
    int8x8_t q8 = vld1_s8(src + i);
    int16x8_t q16 = vmovl_s8(q8);
    float32x4_t f0 = vcvtq_f32_s32(vmovl_s16(vget_low_s16(q16)));
    float32x4_t f1 = vcvtq_f32_s32(vmovl_s16(vget_high_s16(q16)));
    vst1q_f32(dst + i, vmulq_f32(f0, vscale));
    vst1q_f32(dst + i + 4, vmulq_f32(f1, vscale));
  }
  for (; i < count; i++) dst[i] = static_cast<float>(src[i]) * scale;
#else
  for (int i = 0; i < count; i++) dst[i] = static_cast<float>(src[i]) * scale;
#endif
}

void LayerNorm(const float* x, int rows, int n, const std::vector<float>& w, const std::vector<float>& b, float* y) {
  for (int r = 0; r < rows; r++) {
    const float* xr = x + r * n;
    float mean = 0, var = 0;
    for (int i = 0; i < n; i++) mean += xr[i];
    mean /= static_cast<float>(n);
    for (int i = 0; i < n; i++) {
      float diff = xr[i] - mean;
      var += diff * diff;
    }
    float scale = 1.0f / std::sqrt(var / static_cast<float>(n) + kLayerNormEps);
    for (int i = 0; i < n; i++) y[r * n + i] = (xr[i] - mean) * scale * w[i] + b[i];
  }
}

bool ValidateDimensions(int vocab, int layers, int heads, int embd, int context) {
  return vocab > 4 && layers > 0 && heads > 0 && embd > 0 && (embd % heads == 0) && context > 1 &&
         vocab <= kMaxVocab && layers <= kMaxLayers && embd <= kMaxEmbd && context <= kMaxContext;
}

}  // namespace

bool SentenceModel::MappedFile::open(const std::string& path) {
  close();
#ifndef _WIN32
  int fd = ::open(path.c_str(), O_RDONLY);
  if (fd < 0) return false;
  struct stat st{};
  if (::fstat(fd, &st) != 0 || st.st_size <= 0) {
    ::close(fd);
    return false;
  }
  size_t fileSize = static_cast<size_t>(st.st_size);
  void* ptr = ::mmap(nullptr, fileSize, PROT_READ, MAP_PRIVATE, fd, 0);
  ::close(fd);
  if (ptr != MAP_FAILED) {
    data = static_cast<const uint8_t*>(ptr);
    size = fileSize;
    mapped = true;
    return true;
  }
#endif
  std::ifstream in(Path(path), std::ios::binary | std::ios::ate);
  if (!in) return false;
  std::streamoff end = in.tellg();
  if (end <= 0) return false;
  in.seekg(0);
  fallback.resize(static_cast<size_t>(end));
  if (!in.read(reinterpret_cast<char*>(fallback.data()), end)) {
    fallback.clear();
    return false;
  }
  data = fallback.data();
  size = fallback.size();
  mapped = false;
  return true;
}

void SentenceModel::MappedFile::close() {
#ifndef _WIN32
  if (mapped && data) ::munmap(const_cast<uint8_t*>(data), size);
#endif
  data = nullptr;
  size = 0;
  mapped = false;
  fallback.clear();
}

void SentenceModel::MappedFile::releasePages() const {
#ifndef _WIN32
  if (mapped && data && size > 0) ::madvise(const_cast<uint8_t*>(data), size, MADV_DONTNEED);
#endif
}

SentenceModel::~SentenceModel() {
  freeSlab();
}

void SentenceModel::releasePages() const {
  file_.releasePages();
#if PK_USE_APPLE_ACCELERATE
  std::lock_guard<std::mutex> slabLock(slabMutex_);
  if (slab_) {
    int state = VM_PURGABLE_VOLATILE;
    vm_purgable_control(mach_task_self(), reinterpret_cast<vm_address_t>(slab_), VM_PURGABLE_SET_STATE, &state);
  }
#endif
}

void SentenceModel::freeSlab() {
#if PK_USE_APPLE_ACCELERATE
  if (slab_) {
    vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(slab_), slabBytes_);
    slab_ = nullptr;
  }
#endif
  slabFloats_ = 0;
  slabBytes_ = 0;
  slabPopulated_ = false;
}

void SentenceModel::initSlabLayout() {
  freeSlab();
#if PK_USE_APPLE_ACCELERATE
  size_t offset = 0;
  auto assign = [&](WeightMatrix& matrix) {
    matrix.slabOffset = offset;
    offset += static_cast<size_t>(matrix.rows) * static_cast<size_t>(matrix.cols);
  };
  assign(tokenEmbedding_);
  for (Layer& layer : blocks_) {
    assign(layer.attnW);
    assign(layer.projW);
    assign(layer.fcW);
    assign(layer.fcProjW);
  }
  slabFloats_ = offset;
  if (slabFloats_ == 0) return;
  size_t pageSize = static_cast<size_t>(vm_page_size);
  slabBytes_ = ((slabFloats_ * sizeof(float) + pageSize - 1) / pageSize) * pageSize;
  vm_address_t addr = 0;
  if (vm_allocate(mach_task_self(), &addr, slabBytes_, VM_FLAGS_ANYWHERE | VM_FLAGS_PURGABLE) == KERN_SUCCESS) {
    slab_ = reinterpret_cast<float*>(addr);
    materializeSlab();
    int state = VM_PURGABLE_VOLATILE;
    vm_purgable_control(mach_task_self(), addr, VM_PURGABLE_SET_STATE, &state);
  }
#endif
}

void SentenceModel::materializeSlab() const {
#if PK_USE_APPLE_ACCELERATE
  if (!slab_) return;
  auto fillMatrix = [&](const WeightMatrix& matrix) {
    float* dst = slab_ + matrix.slabOffset;
    if (matrix.fp16) {
      WidenFp16Row(matrix.fp16, dst, matrix.rows * matrix.cols);
    } else if (matrix.int8) {
      for (int r = 0; r < matrix.rows; r++) {
        DequantizeInt8Row(matrix.int8 + static_cast<size_t>(r) * matrix.cols, matrix.scales[r],
                          dst + static_cast<size_t>(r) * matrix.cols, matrix.cols);
      }
    }
  };
  fillMatrix(tokenEmbedding_);
  for (const Layer& layer : blocks_) {
    fillMatrix(layer.attnW);
    fillMatrix(layer.projW);
    fillMatrix(layer.fcW);
    fillMatrix(layer.fcProjW);
  }
  slabPopulated_ = true;
#endif
}

bool SentenceModel::loadFp16(const uint8_t* base, size_t size) {
  size_t offset = sizeof(kMagicV1);
  auto readBytes = [&](void* dst, size_t bytes) -> bool {
    if (bytes > size - offset) return false;
    std::memcpy(dst, base + offset, bytes);
    offset += bytes;
    return true;
  };
  uint32_t header[5]{};
  if (!readBytes(header, sizeof(header))) return false;
  int vocab = static_cast<int>(header[0]), layers = static_cast<int>(header[1]),
      heads = static_cast<int>(header[2]), embd = static_cast<int>(header[3]),
      context = static_cast<int>(header[4]);
  if (!ValidateDimensions(vocab, layers, heads, embd, context)) return false;

  std::vector<uint32_t> codePoints(vocab);
  if (!readBytes(codePoints.data(), static_cast<size_t>(vocab) * sizeof(uint32_t))) return false;

  bool ok = true;
  auto takeHalfMatrix = [&](int rows, int cols) -> WeightMatrix {
    size_t count = static_cast<size_t>(rows) * static_cast<size_t>(cols);
    size_t bytes = count * sizeof(uint16_t);
    if (!ok || bytes > size - offset) {
      ok = false;
      return {};
    }
    WeightMatrix matrix;
    matrix.rows = rows;
    matrix.cols = cols;
    matrix.fp16 = reinterpret_cast<const uint16_t*>(base + offset);
    offset += bytes;
    return matrix;
  };
  auto takeFloatFromHalf = [&](size_t count) -> std::vector<float> {
    size_t bytes = count * sizeof(uint16_t);
    if (!ok || bytes > size - offset) {
      ok = false;
      return {};
    }
    const uint16_t* src = reinterpret_cast<const uint16_t*>(base + offset);
    offset += bytes;
    std::vector<float> values(count);
    for (size_t i = 0; i < count; i++) values[i] = HalfToFloat(src[i]);
    return values;
  };

  size_t e = static_cast<size_t>(embd);
  tokenEmbedding_ = takeHalfMatrix(vocab, embd);
  positionEmbedding_ = takeFloatFromHalf(static_cast<size_t>(context) * e);
  blocks_.clear();
  blocks_.reserve(static_cast<size_t>(layers));
  for (int l = 0; l < layers && ok; l++) {
    Layer layer;
    layer.ln1w = takeFloatFromHalf(e);
    layer.ln1b = takeFloatFromHalf(e);
    layer.attnW = takeHalfMatrix(embd, 3 * embd);
    layer.attnB = takeFloatFromHalf(3 * e);
    layer.projW = takeHalfMatrix(embd, embd);
    layer.projB = takeFloatFromHalf(e);
    layer.ln2w = takeFloatFromHalf(e);
    layer.ln2b = takeFloatFromHalf(e);
    layer.fcW = takeHalfMatrix(embd, 4 * embd);
    layer.fcB = takeFloatFromHalf(4 * e);
    layer.fcProjW = takeHalfMatrix(4 * embd, embd);
    layer.fcProjB = takeFloatFromHalf(e);
    blocks_.push_back(std::move(layer));
  }
  lnfW_ = takeFloatFromHalf(e);
  lnfB_ = takeFloatFromHalf(e);
  if (!ok) return false;

  ids_.clear();
  for (int i = 0; i < vocab; i++) {
    if (codePoints[i]) ids_.emplace(codePoints[i], static_cast<uint32_t>(i));
  }
  vocab_ = vocab;
  heads_ = heads;
  embd_ = embd;
  context_ = context;
  layers_ = layers;
  formatVersion_ = 1;
  flags_ = 0;
  initSlabLayout();
  return true;
}

bool SentenceModel::loadInt8(const uint8_t* base, size_t size) {
  size_t offset = sizeof(kMagicV2);
  auto readBytes = [&](void* dst, size_t bytes) -> bool {
    if (bytes > size - offset) return false;
    std::memcpy(dst, base + offset, bytes);
    offset += bytes;
    return true;
  };
  uint32_t header[6]{};
  if (!readBytes(header, sizeof(header))) return false;
  int vocab = static_cast<int>(header[0]), layers = static_cast<int>(header[1]),
      heads = static_cast<int>(header[2]), embd = static_cast<int>(header[3]),
      context = static_cast<int>(header[4]);
  uint32_t flags = header[5];
  if (!ValidateDimensions(vocab, layers, heads, embd, context)) return false;

  std::vector<uint32_t> codePoints(vocab);
  if (!readBytes(codePoints.data(), static_cast<size_t>(vocab) * sizeof(uint32_t))) return false;

  bool ok = true;
  auto takeFloatVec = [&](size_t count) -> std::vector<float> {
    size_t bytes = count * sizeof(float);
    if (!ok || bytes > size - offset) {
      ok = false;
      return {};
    }
    std::vector<float> values(count);
    std::memcpy(values.data(), base + offset, bytes);
    offset += bytes;
    return values;
  };
  auto takeInt8Matrix = [&](int rows, int cols) -> WeightMatrix {
    WeightMatrix matrix;
    matrix.rows = rows;
    matrix.cols = cols;
    matrix.scales = takeFloatVec(static_cast<size_t>(rows));
    size_t bytes = static_cast<size_t>(rows) * static_cast<size_t>(cols);
    if (!ok || bytes > size - offset) {
      ok = false;
      return {};
    }
    matrix.int8 = reinterpret_cast<const int8_t*>(base + offset);
    offset += bytes;
    return matrix;
  };

  size_t e = static_cast<size_t>(embd);
  tokenEmbedding_ = takeInt8Matrix(vocab, embd);
  positionEmbedding_ = takeFloatVec(static_cast<size_t>(context) * e);
  blocks_.clear();
  blocks_.reserve(static_cast<size_t>(layers));
  for (int l = 0; l < layers && ok; l++) {
    Layer layer;
    layer.ln1w = takeFloatVec(e);
    layer.ln1b = takeFloatVec(e);
    layer.attnW = takeInt8Matrix(embd, 3 * embd);
    layer.attnB = takeFloatVec(3 * e);
    layer.projW = takeInt8Matrix(embd, embd);
    layer.projB = takeFloatVec(e);
    layer.ln2w = takeFloatVec(e);
    layer.ln2b = takeFloatVec(e);
    layer.fcW = takeInt8Matrix(embd, 4 * embd);
    layer.fcB = takeFloatVec(4 * e);
    layer.fcProjW = takeInt8Matrix(4 * embd, embd);
    layer.fcProjB = takeFloatVec(e);
    blocks_.push_back(std::move(layer));
  }
  lnfW_ = takeFloatVec(e);
  lnfB_ = takeFloatVec(e);
  if (!ok) return false;

  ids_.clear();
  for (int i = 0; i < vocab; i++) {
    if (codePoints[i]) ids_.emplace(codePoints[i], static_cast<uint32_t>(i));
  }
  vocab_ = vocab;
  heads_ = heads;
  embd_ = embd;
  context_ = context;
  layers_ = layers;
  formatVersion_ = 2;
  flags_ = flags;
  initSlabLayout();
  return true;
}

bool SentenceModel::load(const std::string& path) {
  layers_ = 0;
  formatVersion_ = 0;
  flags_ = 0;
  freeSlab();
  if (!file_.open(path) || file_.size < sizeof(kMagicV1)) {
    file_.close();
    return false;
  }
  bool loaded = false;
  if (std::memcmp(file_.data, kMagicV1, sizeof(kMagicV1)) == 0) {
    loaded = loadFp16(file_.data, file_.size);
  } else if (std::memcmp(file_.data, kMagicV2, sizeof(kMagicV2)) == 0) {
    loaded = loadInt8(file_.data, file_.size);
  }
  if (!loaded) {
    layers_ = 0;
    blocks_.clear();
    ids_.clear();
    file_.close();
    return false;
  }
  return true;
}

std::optional<std::vector<uint32_t>> SentenceModel::encode(const std::vector<uint32_t>& codePoints) const {
  std::vector<uint32_t> tokens;
  tokens.reserve(codePoints.size());
  for (uint32_t c : codePoints) {
    auto it = ids_.find(c);
    if (it == ids_.end()) return std::nullopt;
    tokens.push_back(it->second);
  }
  return tokens;
}

void SentenceModel::matMul(const float* x, int rows, const WeightMatrix& weight, const std::vector<float>& bias,
                           float* y, const float* slab) const {
  const int in = weight.rows;
  const int out = weight.cols;
#if PK_USE_APPLE_ACCELERATE
  if (slab) {
    if (__builtin_available(macOS 13.3, iOS 16.4, *)) {
      const float* w = slab + weight.slabOffset;
      cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, rows, out, in, 1.0f, x, in, w, out, 0.0f, y, out);
      for (int b = 0; b < rows; b++) {
        vDSP_vadd(y + static_cast<size_t>(b) * out, 1, bias.data(), 1, y + static_cast<size_t>(b) * out, 1,
                  static_cast<vDSP_Length>(out));
      }
      return;
    }
  }
#endif
  constexpr int kBlock = 256;
  int blocks = (out + kBlock - 1) / kBlock;
  Pool::Shared().run(blocks, [&](int block) {
    int from = block * kBlock, to = std::min(out, from + kBlock);
    int width = to - from;
    float row[kBlock];
    for (int b = 0; b < rows; b++) {
      std::memcpy(y + static_cast<size_t>(b) * out + from, bias.data() + from, static_cast<size_t>(width) * sizeof(float));
    }
    for (int k = 0; k < in; k++) {
      if (weight.fp16) {
        WidenFp16Row(weight.fp16 + static_cast<size_t>(k) * out + from, row, width);
      } else {
        DequantizeInt8Row(weight.int8 + static_cast<size_t>(k) * out + from, weight.scales[k], row, width);
      }
      for (int b = 0; b < rows; b++) {
        AddScaled(y + static_cast<size_t>(b) * out + from, row, x[static_cast<size_t>(b) * in + k], width);
      }
    }
  });
}

// y[rows][weight.rows] = x[rows][weight.cols] * weight^T (used for tied output logits without duplicating embeddings).
void SentenceModel::matMulTransposed(const float* x, int rows, const WeightMatrix& weight, float* y,
                                     const float* slab) const {
  const int out = weight.rows;
  const int in = weight.cols;
#if PK_USE_APPLE_ACCELERATE
  if (slab) {
    if (__builtin_available(macOS 13.3, iOS 16.4, *)) {
      const float* w = slab + weight.slabOffset;
      cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasTrans, rows, out, in, 1.0f, x, in, w, in, 0.0f, y, out);
      return;
    }
  }
#endif
  constexpr int kVocabBlock = 256;
  int blocks = (out + kVocabBlock - 1) / kVocabBlock;
  Pool::Shared().run(blocks, [&](int block) {
    int from = block * kVocabBlock, to = std::min(out, from + kVocabBlock);
    std::vector<float> row(static_cast<size_t>(in));
    for (int v = from; v < to; v++) {
      if (weight.fp16) {
        WidenFp16Row(weight.fp16 + static_cast<size_t>(v) * in, row.data(), in);
      } else {
        DequantizeInt8Row(weight.int8 + static_cast<size_t>(v) * in, weight.scales[v], row.data(), in);
      }
      for (int b = 0; b < rows; b++) {
        const float* xb = x + static_cast<size_t>(b) * in;
        float dot = 0.0f;
        for (int k = 0; k < in; k++) dot += xb[k] * row[k];
        y[static_cast<size_t>(b) * out + v] = dot;
      }
    }
  });
}

// Runs each node's position; a parent is in the cache already or earlier in the batch, whose keys
// and values for a layer are all in place before any node attends in that layer.
void SentenceModel::run(std::vector<Node*>& nodes, const std::vector<uint32_t>& tokens, const float* slab) const {
  const int rows = static_cast<int>(nodes.size()), e = embd_, headSize = e / heads_;
  const float invSqrtHead = 1.0f / std::sqrt(static_cast<float>(headSize));
  std::vector<float> x(static_cast<size_t>(rows) * e), a(static_cast<size_t>(rows) * e),
      qkv(static_cast<size_t>(rows) * 3 * e), attended(static_cast<size_t>(rows) * e),
      out(static_cast<size_t>(rows) * e), hidden(static_cast<size_t>(rows) * 4 * e);
  std::vector<float> tokRow(static_cast<size_t>(e));
  for (int r = 0; r < rows; r++) {
    Node& node = *nodes[r];
    node.keys.assign(static_cast<size_t>(layers_) * e, 0.0f);
    node.values.assign(static_cast<size_t>(layers_) * e, 0.0f);
    const float* tokPtr = nullptr;
    if (slab) {
      tokPtr = slab + tokenEmbedding_.slabOffset + static_cast<size_t>(tokens[r]) * e;
    } else if (tokenEmbedding_.fp16) {
      WidenFp16Row(tokenEmbedding_.fp16 + static_cast<size_t>(tokens[r]) * e, tokRow.data(), e);
      tokPtr = tokRow.data();
    } else {
      DequantizeInt8Row(tokenEmbedding_.int8 + static_cast<size_t>(tokens[r]) * e, tokenEmbedding_.scales[tokens[r]],
                        tokRow.data(), e);
      tokPtr = tokRow.data();
    }
    const float* posPtr = positionEmbedding_.data() + static_cast<size_t>(node.position) * e;
    float* dst = x.data() + static_cast<size_t>(r) * e;
    for (int i = 0; i < e; i++) dst[i] = tokPtr[i] + posPtr[i];
  }
  std::vector<float> weights(static_cast<size_t>(context_));
  for (int l = 0; l < layers_; l++) {
    const Layer& layer = blocks_[l];
    LayerNorm(x.data(), rows, e, layer.ln1w, layer.ln1b, a.data());
    matMul(a.data(), rows, layer.attnW, layer.attnB, qkv.data(), slab);
    for (int r = 0; r < rows; r++) {
      std::memcpy(&nodes[r]->keys[static_cast<size_t>(l) * e], &qkv[static_cast<size_t>(r) * 3 * e + e],
                  static_cast<size_t>(e) * sizeof(float));
      std::memcpy(&nodes[r]->values[static_cast<size_t>(l) * e], &qkv[static_cast<size_t>(r) * 3 * e + 2 * e],
                  static_cast<size_t>(e) * sizeof(float));
    }
    for (int r = 0; r < rows; r++) {
      const float* q = &qkv[static_cast<size_t>(r) * 3 * e];
      for (int h = 0; h < heads_; h++) {
        float most = -std::numeric_limits<float>::infinity();
        int count = 0;
        for (const Node* at = nodes[r]; at; at = at->parent, count++) {
          float dot = 0.0f;
          const float* kh = &at->keys[static_cast<size_t>(l) * e + static_cast<size_t>(h) * headSize];
          const float* qh = &q[static_cast<size_t>(h) * headSize];
          for (int i = 0; i < headSize; i++) dot += qh[i] * kh[i];
          weights[count] = dot * invSqrtHead;
          most = std::max(most, weights[count]);
        }
        float sum = 0.0f;
        for (int k = 0; k < count; k++) sum += weights[k] = std::exp(weights[k] - most);
        float invSum = 1.0f / sum;
        float* o = &attended[static_cast<size_t>(r) * e + static_cast<size_t>(h) * headSize];
        std::fill(o, o + headSize, 0.0f);
        int k = 0;
        for (const Node* at = nodes[r]; at; at = at->parent, k++) {
          float weight = weights[k] * invSum;
          const float* vh = &at->values[static_cast<size_t>(l) * e + static_cast<size_t>(h) * headSize];
          for (int i = 0; i < headSize; i++) o[i] += weight * vh[i];
        }
      }
    }
    matMul(attended.data(), rows, layer.projW, layer.projB, out.data(), slab);
    for (size_t i = 0; i < x.size(); i++) x[i] += out[i];
    LayerNorm(x.data(), rows, e, layer.ln2w, layer.ln2b, a.data());
    matMul(a.data(), rows, layer.fcW, layer.fcB, hidden.data(), slab);
#if PK_USE_APPLE_ACCELERATE
    {
      int hCount = static_cast<int>(hidden.size());
      std::vector<float> inner(hidden.size());
      for (int i = 0; i < hCount; i++) {
        float v = hidden[i];
        inner[i] = kGeluSqrt2OverPi * (v + kGeluCoeff * v * v * v);
      }
      vvtanhf(inner.data(), inner.data(), &hCount);
      for (int i = 0; i < hCount; i++) hidden[i] = 0.5f * hidden[i] * (1.0f + inner[i]);
    }
#else
    for (float& v : hidden) {  // GPT-2's tanh approximation of GELU ("gelu_new")
      v = 0.5f * v * (1.0f + std::tanh(kGeluSqrt2OverPi * (v + kGeluCoeff * v * v * v)));
    }
#endif
    matMul(hidden.data(), rows, layer.fcProjW, layer.fcProjB, out.data(), slab);
    for (size_t i = 0; i < x.size(); i++) x[i] += out[i];
  }
  LayerNorm(x.data(), rows, e, lnfW_, lnfB_, a.data());
  std::vector<float> all(static_cast<size_t>(rows) * vocab_);
  matMulTransposed(a.data(), rows, tokenEmbedding_, all.data(), slab);
#if PK_USE_APPLE_ACCELERATE
  std::vector<float> shifted(static_cast<size_t>(vocab_));
  std::vector<float> exps(static_cast<size_t>(vocab_));
  const int vCount = vocab_;
  for (int r = 0; r < rows; r++) {
    const float* logits = &all[static_cast<size_t>(r) * vocab_];
    float most = 0.0f;
    vDSP_maxv(logits, 1, &most, static_cast<vDSP_Length>(vocab_));
    float negMost = -most;
    vDSP_vsadd(logits, 1, &negMost, shifted.data(), 1, static_cast<vDSP_Length>(vocab_));
    vvexpf(exps.data(), shifted.data(), &vCount);
    float sum = 0.0f;
    vDSP_sve(exps.data(), 1, &sum, static_cast<vDSP_Length>(vocab_));
    nodes[r]->logSum = static_cast<float>(most + std::log(static_cast<double>(sum)));
    nodes[r]->output.assign(a.begin() + static_cast<ptrdiff_t>(r) * e,
                            a.begin() + static_cast<ptrdiff_t>(r + 1) * e);
  }
#else
  for (int r = 0; r < rows; r++) {
    const float* logits = &all[static_cast<size_t>(r) * vocab_];
    float most = *std::max_element(logits, logits + vocab_);
    double sum = 0.0;
    for (int v = 0; v < vocab_; v++) sum += std::exp(logits[v] - most);
    nodes[r]->logSum = static_cast<float>(most + std::log(sum));
    nodes[r]->output.assign(a.begin() + static_cast<ptrdiff_t>(r) * e,
                            a.begin() + static_cast<ptrdiff_t>(r + 1) * e);
  }
#endif
}

std::vector<double> SentenceModel::log10Probabilities(const std::vector<std::vector<uint32_t>>& sentences,
                                                      Cache& cache) const {
  std::vector<double> result(sentences.size(), 0.0);
  if (!isLoaded() || sentences.empty()) return result;

  // Pin Mach purgeable FP32 slab non-volatile while composing; releasePages() marks it volatile when idle.
  std::lock_guard<std::mutex> slabLock(slabMutex_);
  const float* activeSlab = nullptr;
#if PK_USE_APPLE_ACCELERATE
  if (slab_) {
    int state = VM_PURGABLE_NONVOLATILE;
    if (vm_purgable_control(mach_task_self(), reinterpret_cast<vm_address_t>(slab_), VM_PURGABLE_SET_STATE, &state) ==
        KERN_SUCCESS) {
      if (!slabPopulated_ || (state & VM_PURGABLE_STATE_MASK) == VM_PURGABLE_EMPTY) materializeSlab();
      activeSlab = slab_;
    }
  }
#endif

  cache.call++;
  size_t longest = 0;
  for (const auto& s : sentences) longest = std::max(longest, s.size());
  longest = std::min(longest + 1, static_cast<size_t>(context_));
  std::vector<std::u32string> prefixes(sentences.size(), std::u32string(1, kStart));
  std::vector<Node*> batch;
  std::vector<uint32_t> tokens;
  for (size_t depth = 0; depth < longest; depth++) {
    std::vector<std::u32string> added;
    for (size_t s = 0; s < sentences.size(); s++) {
      if (depth > sentences[s].size()) continue;
      if (depth > 0) prefixes[s] += static_cast<char32_t>(sentences[s][depth - 1]);
      if (cache.nodes.count(prefixes[s]) || std::find(added.begin(), added.end(), prefixes[s]) != added.end()) continue;
      added.push_back(prefixes[s]);
    }
    for (const std::u32string& prefix : added) {
      Node& node = cache.nodes[prefix];
      node.position = static_cast<int>(depth);
      node.parent = depth > 0 ? &cache.nodes.at(prefix.substr(0, prefix.size() - 1)) : nullptr;
      batch.push_back(&node);
      tokens.push_back(prefix.back());
    }
  }
  if (!batch.empty()) run(batch, tokens, activeSlab);
  cache.computed += batch.size();

  std::vector<float> tokRow(static_cast<size_t>(embd_));
  for (size_t s = 0; s < sentences.size(); s++) {
    std::u32string prefix(1, kStart);
    double total = 0.0;
    size_t usable = std::min(sentences[s].size(), static_cast<size_t>(context_) - 1);
    for (size_t i = 0; i <= usable; i++) {
      Node& node = cache.nodes.at(prefix);
      node.used = cache.call;
      uint32_t next = i < usable ? sentences[s][i] : kEnd;
      float dot = 0.0f;
      if (activeSlab) {
        const float* row = activeSlab + tokenEmbedding_.slabOffset + static_cast<size_t>(next) * embd_;
#if PK_USE_APPLE_ACCELERATE
        vDSP_dotpr(node.output.data(), 1, row, 1, &dot, static_cast<vDSP_Length>(embd_));
#else
        for (int k = 0; k < embd_; k++) dot += node.output[k] * row[k];
#endif
      } else if (tokenEmbedding_.fp16) {
        WidenFp16Row(tokenEmbedding_.fp16 + static_cast<size_t>(next) * embd_, tokRow.data(), embd_);
        for (int k = 0; k < embd_; k++) dot += node.output[k] * tokRow[k];
      } else {
        DequantizeInt8Row(tokenEmbedding_.int8 + static_cast<size_t>(next) * embd_, tokenEmbedding_.scales[next],
                          tokRow.data(), embd_);
        for (int k = 0; k < embd_; k++) dot += node.output[k] * tokRow[k];
      }
      total += dot - node.logSum;
      if (i < usable) prefix += static_cast<char32_t>(next);
    }
    result[s] = total / std::log(10.0);
  }
  if (cache.nodes.size() > kCacheSize) {
    std::erase_if(cache.nodes, [&](const auto& entry) { return entry.second.used != cache.call; });
  }
  return result;
}

}  // namespace ProjectKey
