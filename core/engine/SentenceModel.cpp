#include "SentenceModel.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <mutex>
#include <numeric>
#include <thread>


#include <sys/mman.h>
#ifdef __linux__
#include <unistd.h>  // sysconf
#endif

#if defined(__APPLE__) && !defined(PK_NO_ACCELERATE)
#define ACCELERATE_NEW_LAPACK
#include <Accelerate/Accelerate.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#define PK_USE_APPLE_ACCELERATE 1
#else
#define PK_USE_APPLE_ACCELERATE 0
#endif

#if (defined(__x86_64__) || defined(_M_X64)) && !PK_USE_APPLE_ACCELERATE
#define PK_X86_SIMD 1
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#if defined(__GNUC__) || defined(__clang__)
#define PK_TARGET_AVX2_FMA __attribute__((target("avx2,fma")))
#define PK_TARGET_F16C __attribute__((target("avx2,fma,f16c")))
#else
#define PK_TARGET_AVX2_FMA
#define PK_TARGET_F16C
#endif
#else
#define PK_X86_SIMD 0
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
constexpr size_t kRunRows = 32;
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

// The nearest half, ties to even as F16C and NEON round (Fabian Giesen's float_to_half_fast3_rtne).
uint16_t FloatToHalf(float f) {
  uint32_t bits;
  std::memcpy(&bits, &f, sizeof bits);
  const uint32_t sign = bits & 0x80000000u;
  bits ^= sign;
  uint16_t half;
  if (bits >= 0x47800000u) {  // 65536 and up: infinity, or NaN
    half = bits > 0x7f800000u ? 0x7e00 : 0x7c00;
  } else if (bits < 0x38800000u) {  // under 2^-14: adding 0.5 rounds it to a subnormal half
    float sum;
    std::memcpy(&sum, &bits, sizeof sum);
    sum += 0.5f;
    std::memcpy(&bits, &sum, sizeof bits);
    half = static_cast<uint16_t>(bits - 0x3f000000u);
  } else {
    const uint32_t odd = (bits >> 13) & 1;
    bits += 0xc8000fffu + odd;  // rebias the exponent from 127 to 15 and round
    half = static_cast<uint16_t>(bits >> 13);
  }
  return static_cast<uint16_t>(half | sign >> 16);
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
    int firstIdx = 0;
    bool needWake = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      task_ = &task;
      count_ = count;
      next_.store(0, std::memory_order_relaxed);
      done_.store(0, std::memory_order_relaxed);
      generation_++;
      atomicGen_.store(generation_, std::memory_order_release);
      needWake = sleeping_ > 0;
      firstIdx = next_.fetch_add(1, std::memory_order_relaxed);
    }
    if (needWake) wake_.notify_all();
    if (firstIdx < count) work(&task, count, firstIdx);
    for (int spin = 0; spin < 4000; spin++) {
      if (done_.load(std::memory_order_acquire) == count) return;
      pauseCpu();
    }
    if (done_.load(std::memory_order_acquire) != count) {
      std::unique_lock<std::mutex> lock(mutex_);
      waitingDone_.store(1, std::memory_order_seq_cst);
      finished_.wait(lock, [&] { return done_.load(std::memory_order_seq_cst) == count; });
      waitingDone_.store(0, std::memory_order_relaxed);
    }
  }
  ~Pool() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
      stoppingAtomic_.store(true, std::memory_order_release);
    }
    wake_.notify_all();
    for (std::thread& worker : workers_) worker.join();
  }

 private:
  static inline void pauseCpu() {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    _mm_pause();
#elif defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield");
#endif
  }
  void wakeSpin(unsigned seen) const {
    for (int spin = 0; spin < 4000; spin++) {
      if (atomicGen_.load(std::memory_order_acquire) != seen || stoppingAtomic_.load(std::memory_order_relaxed)) return;
      pauseCpu();
    }
  }
  explicit Pool(int threads) {
    for (int i = 0; i < threads; i++) {
      workers_.emplace_back([this] {
        unsigned seen = 0;
        for (;;) {
          wakeSpin(seen);
          const std::function<void(int)>* task = nullptr;
          int count = 0;
          int firstIdx = 0;
          {
            std::unique_lock<std::mutex> lock(mutex_);
            if (!stopping_ && generation_ == seen) {
              sleeping_++;
              wake_.wait(lock, [&] { return stopping_ || generation_ != seen; });
              sleeping_--;
            }
            if (stopping_) return;
            seen = generation_;
            task = task_;
            count = count_;
            firstIdx = next_.fetch_add(1, std::memory_order_relaxed);
          }
          if (firstIdx < count) work(task, count, firstIdx);
        }
      });
    }
  }
  // Claims the next index lock-free BEFORE marking done_, so run() never resets state while active.
  void work(const std::function<void(int)>* task, int count, int i) {
    while (i < count) {
      (*task)(i);
      int nextIdx = next_.fetch_add(1, std::memory_order_relaxed);
      if (done_.fetch_add(1, std::memory_order_seq_cst) + 1 == count) {
        if (waitingDone_.load(std::memory_order_seq_cst) > 0) {
          std::lock_guard<std::mutex> lock(mutex_);
          finished_.notify_all();
        }
      }
      i = nextIdx;
    }
  }
  std::vector<std::thread> workers_;
  std::mutex mutex_;
  std::condition_variable wake_, finished_;
  const std::function<void(int)>* task_ = nullptr;
  int count_ = 0;
  int sleeping_ = 0;
  std::atomic<int> next_{0}, done_{0}, waitingDone_{0};
  unsigned generation_ = 0;
  std::atomic<unsigned> atomicGen_{0};
  bool stopping_ = false;
  std::atomic<bool> stoppingAtomic_{false};
};

#if defined(_MSC_VER)
#define PK_RESTRICT __restrict
#else
#define PK_RESTRICT __restrict__
#endif

#if PK_X86_SIMD
struct CpuFeatures {
  bool avx2Fma = false;
  bool f16c = false;
};

const CpuFeatures& X86Features() {
  static const CpuFeatures features = [] {
    CpuFeatures f;
#if defined(_MSC_VER)
    int info0[4]{};
    __cpuid(info0, 0);
    if (info0[0] >= 7) {
      int info1[4]{}, info7[4]{};
      __cpuid(info1, 1);
      __cpuidex(info7, 7, 0);
      bool osxsave = (info1[2] & (1 << 27)) != 0 && (_xgetbv(0) & 0x6) == 0x6;
      bool fma = (info1[2] & (1 << 12)) != 0;
      bool f16c = (info1[2] & (1 << 29)) != 0;
      bool avx2 = (info7[1] & (1 << 5)) != 0;
      f.avx2Fma = osxsave && avx2 && fma;
      f.f16c = osxsave && f16c;
    }
#elif defined(__GNUC__) || defined(__clang__)
    f.avx2Fma = __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
    f.f16c = __builtin_cpu_supports("avx2") && __builtin_cpu_supports("f16c");
#endif
    return f;
  }();
  return features;
}

PK_TARGET_AVX2_FMA inline float HorizontalSum256(__m256 v) {
  __m128 hi = _mm256_extractf128_ps(v, 1);
  __m128 lo = _mm256_castps256_ps128(v);
  __m128 sum4 = _mm_add_ps(lo, hi);
  __m128 sum2 = _mm_add_ps(sum4, _mm_movehdup_ps(sum4));
  __m128 sum1 = _mm_add_ss(sum2, _mm_movehl_ps(sum2, sum2));
  return _mm_cvtss_f32(sum1);
}

PK_TARGET_AVX2_FMA void AddScaledAvx2(float* PK_RESTRICT y, const float* PK_RESTRICT row, float a, int n) {
  __m256 va = _mm256_set1_ps(a);
  int i = 0;
  for (; i + 16 <= n; i += 16) {
    __m256 y0 = _mm256_loadu_ps(y + i);
    __m256 y1 = _mm256_loadu_ps(y + i + 8);
    __m256 r0 = _mm256_loadu_ps(row + i);
    __m256 r1 = _mm256_loadu_ps(row + i + 8);
    _mm256_storeu_ps(y + i, _mm256_fmadd_ps(va, r0, y0));
    _mm256_storeu_ps(y + i + 8, _mm256_fmadd_ps(va, r1, y1));
  }
  for (; i + 8 <= n; i += 8) {
    __m256 vy = _mm256_loadu_ps(y + i);
    __m256 vr = _mm256_loadu_ps(row + i);
    _mm256_storeu_ps(y + i, _mm256_fmadd_ps(va, vr, vy));
  }
  for (; i < n; i++) y[i] += a * row[i];
}

PK_TARGET_AVX2_FMA float DotProductAvx2(const float* PK_RESTRICT a, const float* PK_RESTRICT b, int n) {
  __m256 acc0 = _mm256_setzero_ps();
  __m256 acc1 = _mm256_setzero_ps();
  int i = 0;
  for (; i + 16 <= n; i += 16) {
    acc0 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i), acc0);
    acc1 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i + 8), _mm256_loadu_ps(b + i + 8), acc1);
  }
  for (; i + 8 <= n; i += 8) {
    acc0 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i), acc0);
  }
  float dot = HorizontalSum256(_mm256_add_ps(acc0, acc1));
  for (; i < n; i++) dot += a[i] * b[i];
  return dot;
}

PK_TARGET_F16C void WidenFp16RowF16c(const uint16_t* PK_RESTRICT src, float* PK_RESTRICT dst, int count,
                                     const float* PK_RESTRICT halves) {
  int i = 0;
  for (; i + 8 <= count; i += 8) {
    __m128i h = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
    _mm256_storeu_ps(dst + i, _mm256_cvtph_ps(h));
  }
  for (; i < count; i++) dst[i] = halves[src[i]];
}

PK_TARGET_F16C void NarrowFp16RowF16c(const float* PK_RESTRICT src, uint16_t* PK_RESTRICT dst, int count) {
  int i = 0;
  for (; i + 8 <= count; i += 8) {
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), _mm256_cvtps_ph(_mm256_loadu_ps(src + i), _MM_FROUND_TO_NEAREST_INT));
  }
  for (; i < count; i++) dst[i] = FloatToHalf(src[i]);
}

PK_TARGET_AVX2_FMA void DequantizeInt8RowAvx2(const int8_t* PK_RESTRICT src, float scale, float* PK_RESTRICT dst,
                                              int count) {
  __m256 vscale = _mm256_set1_ps(scale);
  int i = 0;
  for (; i + 8 <= count; i += 8) {
    __m128i q8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(src + i));
    __m256i q32 = _mm256_cvtepi8_epi32(q8);
    _mm256_storeu_ps(dst + i, _mm256_mul_ps(_mm256_cvtepi32_ps(q32), vscale));
  }
  for (; i < count; i++) dst[i] = static_cast<float>(src[i]) * scale;
}

PK_TARGET_F16C void MatMulBlockFp16Avx2(const float* PK_RESTRICT x, int rows, int in, int out,
                                        const uint16_t* PK_RESTRICT w, const float* PK_RESTRICT bias,
                                        float* PK_RESTRICT y, int from, int to, const float* PK_RESTRICT halves) {
  int col = from;
  for (; col + 16 <= to; col += 16) {
    __m256 b0 = _mm256_loadu_ps(bias + col);
    __m256 b1 = _mm256_loadu_ps(bias + col + 8);
    int r = 0;
    for (; r + 4 <= rows; r += 4) {
      __m256 c00 = b0, c01 = b1, c10 = b0, c11 = b1, c20 = b0, c21 = b1, c30 = b0, c31 = b1;
      const float* xr0 = x + static_cast<size_t>(r) * in;
      const float* xr1 = xr0 + in;
      const float* xr2 = xr1 + in;
      const float* xr3 = xr2 + in;
      for (int k = 0; k < in; k++) {
        const uint16_t* wk = w + static_cast<size_t>(k) * out + col;
        __m256 w0 = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(wk)));
        __m256 w1 = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(wk + 8)));
        __m256 x0 = _mm256_set1_ps(xr0[k]);
        c00 = _mm256_fmadd_ps(x0, w0, c00);
        c01 = _mm256_fmadd_ps(x0, w1, c01);
        __m256 x1 = _mm256_set1_ps(xr1[k]);
        c10 = _mm256_fmadd_ps(x1, w0, c10);
        c11 = _mm256_fmadd_ps(x1, w1, c11);
        __m256 x2 = _mm256_set1_ps(xr2[k]);
        c20 = _mm256_fmadd_ps(x2, w0, c20);
        c21 = _mm256_fmadd_ps(x2, w1, c21);
        __m256 x3 = _mm256_set1_ps(xr3[k]);
        c30 = _mm256_fmadd_ps(x3, w0, c30);
        c31 = _mm256_fmadd_ps(x3, w1, c31);
      }
      _mm256_storeu_ps(y + static_cast<size_t>(r) * out + col, c00);
      _mm256_storeu_ps(y + static_cast<size_t>(r) * out + col + 8, c01);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 1) * out + col, c10);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 1) * out + col + 8, c11);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 2) * out + col, c20);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 2) * out + col + 8, c21);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 3) * out + col, c30);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 3) * out + col + 8, c31);
    }
    for (; r < rows; r++) {
      __m256 c0 = b0, c1 = b1;
      const float* xr = x + static_cast<size_t>(r) * in;
      for (int k = 0; k < in; k++) {
        const uint16_t* wk = w + static_cast<size_t>(k) * out + col;
        __m256 w0 = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(wk)));
        __m256 w1 = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(wk + 8)));
        __m256 xv = _mm256_set1_ps(xr[k]);
        c0 = _mm256_fmadd_ps(xv, w0, c0);
        c1 = _mm256_fmadd_ps(xv, w1, c1);
      }
      _mm256_storeu_ps(y + static_cast<size_t>(r) * out + col, c0);
      _mm256_storeu_ps(y + static_cast<size_t>(r) * out + col + 8, c1);
    }
  }
  for (; col + 8 <= to; col += 8) {
    __m256 b0 = _mm256_loadu_ps(bias + col);
    int r = 0;
    for (; r + 4 <= rows; r += 4) {
      __m256 c0 = b0, c1 = b0, c2 = b0, c3 = b0;
      const float* xr0 = x + static_cast<size_t>(r) * in;
      const float* xr1 = xr0 + in;
      const float* xr2 = xr1 + in;
      const float* xr3 = xr2 + in;
      for (int k = 0; k < in; k++) {
        __m256 w0 = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(w + static_cast<size_t>(k) * out + col)));
        c0 = _mm256_fmadd_ps(_mm256_set1_ps(xr0[k]), w0, c0);
        c1 = _mm256_fmadd_ps(_mm256_set1_ps(xr1[k]), w0, c1);
        c2 = _mm256_fmadd_ps(_mm256_set1_ps(xr2[k]), w0, c2);
        c3 = _mm256_fmadd_ps(_mm256_set1_ps(xr3[k]), w0, c3);
      }
      _mm256_storeu_ps(y + static_cast<size_t>(r) * out + col, c0);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 1) * out + col, c1);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 2) * out + col, c2);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 3) * out + col, c3);
    }
    for (; r < rows; r++) {
      __m256 c0 = b0;
      const float* xr = x + static_cast<size_t>(r) * in;
      for (int k = 0; k < in; k++) {
        __m256 w0 = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(w + static_cast<size_t>(k) * out + col)));
        c0 = _mm256_fmadd_ps(_mm256_set1_ps(xr[k]), w0, c0);
      }
      _mm256_storeu_ps(y + static_cast<size_t>(r) * out + col, c0);
    }
  }
  for (; col < to; col++) {
    for (int r = 0; r < rows; r++) {
      float acc = bias[col];
      const float* xr = x + static_cast<size_t>(r) * in;
      for (int k = 0; k < in; k++) acc += xr[k] * halves[w[static_cast<size_t>(k) * out + col]];
      y[static_cast<size_t>(r) * out + col] = acc;
    }
  }
}

PK_TARGET_AVX2_FMA void MatMulBlockInt8Avx2(const float* PK_RESTRICT x, int rows, int in, int out,
                                            const int8_t* PK_RESTRICT w, const float* PK_RESTRICT scales,
                                            const float* PK_RESTRICT bias, float* PK_RESTRICT y, int from, int to) {
  int col = from;
  for (; col + 16 <= to; col += 16) {
    __m256 b0 = _mm256_loadu_ps(bias + col);
    __m256 b1 = _mm256_loadu_ps(bias + col + 8);
    int r = 0;
    for (; r + 4 <= rows; r += 4) {
      __m256 c00 = b0, c01 = b1, c10 = b0, c11 = b1, c20 = b0, c21 = b1, c30 = b0, c31 = b1;
      const float* xr0 = x + static_cast<size_t>(r) * in;
      const float* xr1 = xr0 + in;
      const float* xr2 = xr1 + in;
      const float* xr3 = xr2 + in;
      for (int k = 0; k < in; k++) {
        __m128i q = _mm_loadu_si128(reinterpret_cast<const __m128i*>(w + static_cast<size_t>(k) * out + col));
        __m256 w0 = _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(q));
        __m256 w1 = _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_srli_si128(q, 8)));
        float sc = scales[k];
        __m256 x0 = _mm256_set1_ps(xr0[k] * sc);
        c00 = _mm256_fmadd_ps(x0, w0, c00);
        c01 = _mm256_fmadd_ps(x0, w1, c01);
        __m256 x1 = _mm256_set1_ps(xr1[k] * sc);
        c10 = _mm256_fmadd_ps(x1, w0, c10);
        c11 = _mm256_fmadd_ps(x1, w1, c11);
        __m256 x2 = _mm256_set1_ps(xr2[k] * sc);
        c20 = _mm256_fmadd_ps(x2, w0, c20);
        c21 = _mm256_fmadd_ps(x2, w1, c21);
        __m256 x3 = _mm256_set1_ps(xr3[k] * sc);
        c30 = _mm256_fmadd_ps(x3, w0, c30);
        c31 = _mm256_fmadd_ps(x3, w1, c31);
      }
      _mm256_storeu_ps(y + static_cast<size_t>(r) * out + col, c00);
      _mm256_storeu_ps(y + static_cast<size_t>(r) * out + col + 8, c01);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 1) * out + col, c10);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 1) * out + col + 8, c11);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 2) * out + col, c20);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 2) * out + col + 8, c21);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 3) * out + col, c30);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 3) * out + col + 8, c31);
    }
    for (; r < rows; r++) {
      __m256 c0 = b0, c1 = b1;
      const float* xr = x + static_cast<size_t>(r) * in;
      for (int k = 0; k < in; k++) {
        __m128i q = _mm_loadu_si128(reinterpret_cast<const __m128i*>(w + static_cast<size_t>(k) * out + col));
        __m256 w0 = _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(q));
        __m256 w1 = _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_srli_si128(q, 8)));
        __m256 xv = _mm256_set1_ps(xr[k] * scales[k]);
        c0 = _mm256_fmadd_ps(xv, w0, c0);
        c1 = _mm256_fmadd_ps(xv, w1, c1);
      }
      _mm256_storeu_ps(y + static_cast<size_t>(r) * out + col, c0);
      _mm256_storeu_ps(y + static_cast<size_t>(r) * out + col + 8, c1);
    }
  }
  for (; col + 8 <= to; col += 8) {
    __m256 b0 = _mm256_loadu_ps(bias + col);
    int r = 0;
    for (; r + 4 <= rows; r += 4) {
      __m256 c0 = b0, c1 = b0, c2 = b0, c3 = b0;
      const float* xr0 = x + static_cast<size_t>(r) * in;
      const float* xr1 = xr0 + in;
      const float* xr2 = xr1 + in;
      const float* xr3 = xr2 + in;
      for (int k = 0; k < in; k++) {
        __m128i q8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(w + static_cast<size_t>(k) * out + col));
        __m256 w0 = _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(q8));
        float sc = scales[k];
        c0 = _mm256_fmadd_ps(_mm256_set1_ps(xr0[k] * sc), w0, c0);
        c1 = _mm256_fmadd_ps(_mm256_set1_ps(xr1[k] * sc), w0, c1);
        c2 = _mm256_fmadd_ps(_mm256_set1_ps(xr2[k] * sc), w0, c2);
        c3 = _mm256_fmadd_ps(_mm256_set1_ps(xr3[k] * sc), w0, c3);
      }
      _mm256_storeu_ps(y + static_cast<size_t>(r) * out + col, c0);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 1) * out + col, c1);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 2) * out + col, c2);
      _mm256_storeu_ps(y + static_cast<size_t>(r + 3) * out + col, c3);
    }
    for (; r < rows; r++) {
      __m256 c0 = b0;
      const float* xr = x + static_cast<size_t>(r) * in;
      for (int k = 0; k < in; k++) {
        __m128i q8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(w + static_cast<size_t>(k) * out + col));
        __m256 w0 = _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(q8));
        c0 = _mm256_fmadd_ps(_mm256_set1_ps(xr[k] * scales[k]), w0, c0);
      }
      _mm256_storeu_ps(y + static_cast<size_t>(r) * out + col, c0);
    }
  }
  for (; col < to; col++) {
    for (int r = 0; r < rows; r++) {
      float acc = bias[col];
      const float* xr = x + static_cast<size_t>(r) * in;
      for (int k = 0; k < in; k++) acc += xr[k] * scales[k] * static_cast<float>(w[static_cast<size_t>(k) * out + col]);
      y[static_cast<size_t>(r) * out + col] = acc;
    }
  }
}

PK_TARGET_F16C void MatMulTransposedBlockFp16Avx2(const float* PK_RESTRICT x, int rows, int in, int out,
                                                  const uint16_t* PK_RESTRICT w, float* PK_RESTRICT y, int from, int to,
                                                  const float* PK_RESTRICT halves) {
  int v = from;
  for (; v + 2 <= to; v += 2) {
    const uint16_t* wv0 = w + static_cast<size_t>(v) * in;
    const uint16_t* wv1 = wv0 + in;
    int b = 0;
    for (; b + 4 <= rows; b += 4) {
      const float* x0 = x + static_cast<size_t>(b) * in;
      const float* x1 = x0 + in;
      const float* x2 = x1 + in;
      const float* x3 = x2 + in;
      __m256 a00 = _mm256_setzero_ps(), a01 = _mm256_setzero_ps();
      __m256 a10 = _mm256_setzero_ps(), a11 = _mm256_setzero_ps();
      __m256 a20 = _mm256_setzero_ps(), a21 = _mm256_setzero_ps();
      __m256 a30 = _mm256_setzero_ps(), a31 = _mm256_setzero_ps();
      int k = 0;
      for (; k + 8 <= in; k += 8) {
        __m256 w0 = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(wv0 + k)));
        __m256 w1 = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(wv1 + k)));
        __m256 vx0 = _mm256_loadu_ps(x0 + k);
        a00 = _mm256_fmadd_ps(vx0, w0, a00);
        a01 = _mm256_fmadd_ps(vx0, w1, a01);
        __m256 vx1 = _mm256_loadu_ps(x1 + k);
        a10 = _mm256_fmadd_ps(vx1, w0, a10);
        a11 = _mm256_fmadd_ps(vx1, w1, a11);
        __m256 vx2 = _mm256_loadu_ps(x2 + k);
        a20 = _mm256_fmadd_ps(vx2, w0, a20);
        a21 = _mm256_fmadd_ps(vx2, w1, a21);
        __m256 vx3 = _mm256_loadu_ps(x3 + k);
        a30 = _mm256_fmadd_ps(vx3, w0, a30);
        a31 = _mm256_fmadd_ps(vx3, w1, a31);
      }
      float d00 = HorizontalSum256(a00), d01 = HorizontalSum256(a01);
      float d10 = HorizontalSum256(a10), d11 = HorizontalSum256(a11);
      float d20 = HorizontalSum256(a20), d21 = HorizontalSum256(a21);
      float d30 = HorizontalSum256(a30), d31 = HorizontalSum256(a31);
      for (; k < in; k++) {
        float fw0 = halves[wv0[k]], fw1 = halves[wv1[k]];
        d00 += x0[k] * fw0; d01 += x0[k] * fw1;
        d10 += x1[k] * fw0; d11 += x1[k] * fw1;
        d20 += x2[k] * fw0; d21 += x2[k] * fw1;
        d30 += x3[k] * fw0; d31 += x3[k] * fw1;
      }
      y[static_cast<size_t>(b) * out + v] = d00;     y[static_cast<size_t>(b) * out + v + 1] = d01;
      y[static_cast<size_t>(b + 1) * out + v] = d10; y[static_cast<size_t>(b + 1) * out + v + 1] = d11;
      y[static_cast<size_t>(b + 2) * out + v] = d20; y[static_cast<size_t>(b + 2) * out + v + 1] = d21;
      y[static_cast<size_t>(b + 3) * out + v] = d30; y[static_cast<size_t>(b + 3) * out + v + 1] = d31;
    }
    for (; b < rows; b++) {
      const float* xb = x + static_cast<size_t>(b) * in;
      __m256 a0 = _mm256_setzero_ps(), a1 = _mm256_setzero_ps();
      int k = 0;
      for (; k + 8 <= in; k += 8) {
        __m256 vx = _mm256_loadu_ps(xb + k);
        a0 = _mm256_fmadd_ps(vx, _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(wv0 + k))), a0);
        a1 = _mm256_fmadd_ps(vx, _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(wv1 + k))), a1);
      }
      float d0 = HorizontalSum256(a0), d1 = HorizontalSum256(a1);
      for (; k < in; k++) {
        d0 += xb[k] * halves[wv0[k]];
        d1 += xb[k] * halves[wv1[k]];
      }
      y[static_cast<size_t>(b) * out + v] = d0;
      y[static_cast<size_t>(b) * out + v + 1] = d1;
    }
  }
  for (; v < to; v++) {
    const uint16_t* wv = w + static_cast<size_t>(v) * in;
    int b = 0;
    for (; b + 4 <= rows; b += 4) {
      const float* x0 = x + static_cast<size_t>(b) * in;
      const float* x1 = x0 + in;
      const float* x2 = x1 + in;
      const float* x3 = x2 + in;
      __m256 a0 = _mm256_setzero_ps(), a1 = _mm256_setzero_ps(), a2 = _mm256_setzero_ps(), a3 = _mm256_setzero_ps();
      int k = 0;
      for (; k + 8 <= in; k += 8) {
        __m256 w0 = _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(wv + k)));
        a0 = _mm256_fmadd_ps(_mm256_loadu_ps(x0 + k), w0, a0);
        a1 = _mm256_fmadd_ps(_mm256_loadu_ps(x1 + k), w0, a1);
        a2 = _mm256_fmadd_ps(_mm256_loadu_ps(x2 + k), w0, a2);
        a3 = _mm256_fmadd_ps(_mm256_loadu_ps(x3 + k), w0, a3);
      }
      float d0 = HorizontalSum256(a0), d1 = HorizontalSum256(a1), d2 = HorizontalSum256(a2), d3 = HorizontalSum256(a3);
      for (; k < in; k++) {
        float fw = halves[wv[k]];
        d0 += x0[k] * fw; d1 += x1[k] * fw; d2 += x2[k] * fw; d3 += x3[k] * fw;
      }
      y[static_cast<size_t>(b) * out + v] = d0;
      y[static_cast<size_t>(b + 1) * out + v] = d1;
      y[static_cast<size_t>(b + 2) * out + v] = d2;
      y[static_cast<size_t>(b + 3) * out + v] = d3;
    }
    for (; b < rows; b++) {
      const float* xb = x + static_cast<size_t>(b) * in;
      __m256 a0 = _mm256_setzero_ps();
      int k = 0;
      for (; k + 8 <= in; k += 8) {
        a0 = _mm256_fmadd_ps(_mm256_loadu_ps(xb + k), _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(wv + k))), a0);
      }
      float d = HorizontalSum256(a0);
      for (; k < in; k++) d += xb[k] * halves[wv[k]];
      y[static_cast<size_t>(b) * out + v] = d;
    }
  }
}

PK_TARGET_AVX2_FMA void MatMulTransposedBlockInt8Avx2(const float* PK_RESTRICT x, int rows, int in, int out,
                                                      const int8_t* PK_RESTRICT w, const float* PK_RESTRICT scales,
                                                      float* PK_RESTRICT y, int from, int to) {
  int v = from;
  for (; v + 2 <= to; v += 2) {
    const int8_t* wv0 = w + static_cast<size_t>(v) * in;
    const int8_t* wv1 = wv0 + in;
    float s0 = scales[v], s1 = scales[v + 1];
    int b = 0;
    for (; b + 4 <= rows; b += 4) {
      const float* x0 = x + static_cast<size_t>(b) * in;
      const float* x1 = x0 + in;
      const float* x2 = x1 + in;
      const float* x3 = x2 + in;
      __m256 a00 = _mm256_setzero_ps(), a01 = _mm256_setzero_ps();
      __m256 a10 = _mm256_setzero_ps(), a11 = _mm256_setzero_ps();
      __m256 a20 = _mm256_setzero_ps(), a21 = _mm256_setzero_ps();
      __m256 a30 = _mm256_setzero_ps(), a31 = _mm256_setzero_ps();
      int k = 0;
      for (; k + 8 <= in; k += 8) {
        __m256 w0 = _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(wv0 + k))));
        __m256 w1 = _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(wv1 + k))));
        __m256 vx0 = _mm256_loadu_ps(x0 + k);
        a00 = _mm256_fmadd_ps(vx0, w0, a00);
        a01 = _mm256_fmadd_ps(vx0, w1, a01);
        __m256 vx1 = _mm256_loadu_ps(x1 + k);
        a10 = _mm256_fmadd_ps(vx1, w0, a10);
        a11 = _mm256_fmadd_ps(vx1, w1, a11);
        __m256 vx2 = _mm256_loadu_ps(x2 + k);
        a20 = _mm256_fmadd_ps(vx2, w0, a20);
        a21 = _mm256_fmadd_ps(vx2, w1, a21);
        __m256 vx3 = _mm256_loadu_ps(x3 + k);
        a30 = _mm256_fmadd_ps(vx3, w0, a30);
        a31 = _mm256_fmadd_ps(vx3, w1, a31);
      }
      float d00 = HorizontalSum256(a00), d01 = HorizontalSum256(a01);
      float d10 = HorizontalSum256(a10), d11 = HorizontalSum256(a11);
      float d20 = HorizontalSum256(a20), d21 = HorizontalSum256(a21);
      float d30 = HorizontalSum256(a30), d31 = HorizontalSum256(a31);
      for (; k < in; k++) {
        float fw0 = static_cast<float>(wv0[k]), fw1 = static_cast<float>(wv1[k]);
        d00 += x0[k] * fw0; d01 += x0[k] * fw1;
        d10 += x1[k] * fw0; d11 += x1[k] * fw1;
        d20 += x2[k] * fw0; d21 += x2[k] * fw1;
        d30 += x3[k] * fw0; d31 += x3[k] * fw1;
      }
      y[static_cast<size_t>(b) * out + v] = d00 * s0;     y[static_cast<size_t>(b) * out + v + 1] = d01 * s1;
      y[static_cast<size_t>(b + 1) * out + v] = d10 * s0; y[static_cast<size_t>(b + 1) * out + v + 1] = d11 * s1;
      y[static_cast<size_t>(b + 2) * out + v] = d20 * s0; y[static_cast<size_t>(b + 2) * out + v + 1] = d21 * s1;
      y[static_cast<size_t>(b + 3) * out + v] = d30 * s0; y[static_cast<size_t>(b + 3) * out + v + 1] = d31 * s1;
    }
    for (; b < rows; b++) {
      const float* xb = x + static_cast<size_t>(b) * in;
      __m256 a0 = _mm256_setzero_ps(), a1 = _mm256_setzero_ps();
      int k = 0;
      for (; k + 8 <= in; k += 8) {
        __m256 vx = _mm256_loadu_ps(xb + k);
        a0 = _mm256_fmadd_ps(vx, _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(wv0 + k)))), a0);
        a1 = _mm256_fmadd_ps(vx, _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(wv1 + k)))), a1);
      }
      float d0 = HorizontalSum256(a0), d1 = HorizontalSum256(a1);
      for (; k < in; k++) {
        d0 += xb[k] * static_cast<float>(wv0[k]);
        d1 += xb[k] * static_cast<float>(wv1[k]);
      }
      y[static_cast<size_t>(b) * out + v] = d0 * s0;
      y[static_cast<size_t>(b) * out + v + 1] = d1 * s1;
    }
  }
  for (; v < to; v++) {
    const int8_t* wv = w + static_cast<size_t>(v) * in;
    float sv = scales[v];
    int b = 0;
    for (; b + 4 <= rows; b += 4) {
      const float* x0 = x + static_cast<size_t>(b) * in;
      const float* x1 = x0 + in;
      const float* x2 = x1 + in;
      const float* x3 = x2 + in;
      __m256 a0 = _mm256_setzero_ps(), a1 = _mm256_setzero_ps(), a2 = _mm256_setzero_ps(), a3 = _mm256_setzero_ps();
      int k = 0;
      for (; k + 8 <= in; k += 8) {
        __m256 w0 = _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(wv + k))));
        a0 = _mm256_fmadd_ps(_mm256_loadu_ps(x0 + k), w0, a0);
        a1 = _mm256_fmadd_ps(_mm256_loadu_ps(x1 + k), w0, a1);
        a2 = _mm256_fmadd_ps(_mm256_loadu_ps(x2 + k), w0, a2);
        a3 = _mm256_fmadd_ps(_mm256_loadu_ps(x3 + k), w0, a3);
      }
      float d0 = HorizontalSum256(a0), d1 = HorizontalSum256(a1), d2 = HorizontalSum256(a2), d3 = HorizontalSum256(a3);
      for (; k < in; k++) {
        float fw = static_cast<float>(wv[k]);
        d0 += x0[k] * fw; d1 += x1[k] * fw; d2 += x2[k] * fw; d3 += x3[k] * fw;
      }
      y[static_cast<size_t>(b) * out + v] = d0 * sv;
      y[static_cast<size_t>(b + 1) * out + v] = d1 * sv;
      y[static_cast<size_t>(b + 2) * out + v] = d2 * sv;
      y[static_cast<size_t>(b + 3) * out + v] = d3 * sv;
    }
    for (; b < rows; b++) {
      const float* xb = x + static_cast<size_t>(b) * in;
      __m256 a0 = _mm256_setzero_ps();
      int k = 0;
      for (; k + 8 <= in; k += 8) {
        a0 = _mm256_fmadd_ps(_mm256_loadu_ps(xb + k), _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(wv + k)))), a0);
      }
      float d = HorizontalSum256(a0);
      for (; k < in; k++) d += xb[k] * static_cast<float>(wv[k]);
      y[static_cast<size_t>(b) * out + v] = d * sv;
    }
  }
}

PK_TARGET_AVX2_FMA void GeluAvx2(float* PK_RESTRICT data, int n) {
  const __m256 vhalf = _mm256_set1_ps(0.5f);
  const __m256 vone = _mm256_set1_ps(1.0f);
  const __m256 vnegone = _mm256_set1_ps(-1.0f);
  const __m256 vsqrt2pi = _mm256_set1_ps(kGeluSqrt2OverPi);
  const __m256 vcoeff = _mm256_set1_ps(kGeluCoeff);
  const __m256 vboundHi = _mm256_set1_ps(4.85f);
  const __m256 vboundLo = _mm256_set1_ps(-4.85f);
  const __m256 c0 = _mm256_set1_ps(135135.0f);
  const __m256 c1 = _mm256_set1_ps(17325.0f);
  const __m256 c2 = _mm256_set1_ps(378.0f);
  const __m256 d1 = _mm256_set1_ps(62370.0f);
  const __m256 d2 = _mm256_set1_ps(3150.0f);
  const __m256 d3 = _mm256_set1_ps(28.0f);
  int i = 0;
  for (; i + 8 <= n; i += 8) {
    __m256 v = _mm256_loadu_ps(data + i);
    __m256 v2 = _mm256_mul_ps(v, v);
    __m256 inner = _mm256_mul_ps(vsqrt2pi, _mm256_fmadd_ps(_mm256_mul_ps(vcoeff, v2), v, v));
    __m256 z = _mm256_max_ps(vboundLo, _mm256_min_ps(vboundHi, inner));
    __m256 u = _mm256_mul_ps(z, z);
    __m256 polyN = _mm256_fmadd_ps(_mm256_fmadd_ps(_mm256_add_ps(c2, u), u, c1), u, c0);
    __m256 polyD = _mm256_fmadd_ps(_mm256_fmadd_ps(_mm256_fmadd_ps(d3, u, d2), u, d1), u, c0);
    __m256 t = _mm256_div_ps(_mm256_mul_ps(z, polyN), polyD);
    t = _mm256_max_ps(vnegone, _mm256_min_ps(vone, t));
    __m256 res = _mm256_mul_ps(_mm256_mul_ps(vhalf, v), _mm256_add_ps(vone, t));
    _mm256_storeu_ps(data + i, res);
  }
  for (; i < n; i++) {
    float v = data[i];
    data[i] = 0.5f * v * (1.0f + std::tanh(kGeluSqrt2OverPi * (v + kGeluCoeff * v * v * v)));
  }
}
#endif

// y[0..n) += a * row[0..n), the loop every portable matrix product spends its time in.
void AddScaled(float* PK_RESTRICT y, const float* PK_RESTRICT row, float a, int n) {
#if PK_X86_SIMD
  if (X86Features().avx2Fma) {
    AddScaledAvx2(y, row, a, n);
    return;
  }
#endif
  for (int i = 0; i < n; i++) y[i] += a * row[i];
}

float DotProduct(const float* PK_RESTRICT a, const float* PK_RESTRICT b, int n) {
#if PK_X86_SIMD
  if (X86Features().avx2Fma) return DotProductAvx2(a, b, n);
#endif
  float dot = 0.0f;
  for (int i = 0; i < n; i++) dot += a[i] * b[i];
  return dot;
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
#elif PK_X86_SIMD
  const float* halves = Halves();
  if (X86Features().f16c) {
    WidenFp16RowF16c(src, dst, count, halves);
    return;
  }
  for (int i = 0; i < count; i++) dst[i] = halves[src[i]];
#else
  const float* halves = Halves();
  for (int i = 0; i < count; i++) dst[i] = halves[src[i]];
#endif
}

void NarrowFp16Row(const float* src, uint16_t* dst, int count) {
#if PK_USE_APPLE_ACCELERATE && defined(__aarch64__)
  int i = 0;
  for (; i + 8 <= count; i += 8) {
    float16x8_t half = vcombine_f16(vcvt_f16_f32(vld1q_f32(src + i)), vcvt_f16_f32(vld1q_f32(src + i + 4)));
    vst1q_u16(dst + i, vreinterpretq_u16_f16(half));
  }
  for (; i < count; i++) dst[i] = FloatToHalf(src[i]);
#elif PK_X86_SIMD
  if (X86Features().f16c) {
    NarrowFp16RowF16c(src, dst, count);
    return;
  }
  for (int i = 0; i < count; i++) dst[i] = FloatToHalf(src[i]);
#else
  for (int i = 0; i < count; i++) dst[i] = FloatToHalf(src[i]);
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
#elif PK_X86_SIMD
  if (X86Features().avx2Fma) {
    DequantizeInt8RowAvx2(src, scale, dst, count);
    return;
  }
  for (int i = 0; i < count; i++) dst[i] = static_cast<float>(src[i]) * scale;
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

void SentenceModel::releasePages() const {
  // The pages stay in the system's file cache, so the next composition maps them back cheaply.
  pages_.release(0, file_.length());
}

#if PK_USE_APPLE_ACCELERATE
namespace {
// The rows of weight from `from` on, count of them, as floats: what cblas_sgemm reads.
void Widen(const uint16_t* fp16, const int8_t* int8, const std::vector<float>& scales, int cols, int from, int count, float* dst) {
  if (fp16) {
    WidenFp16Row(fp16 + static_cast<size_t>(from) * cols, dst, count * cols);
    return;
  }
  for (int r = 0; r < count; r++) {
    DequantizeInt8Row(int8 + static_cast<size_t>(from + r) * cols, scales[from + r], dst + static_cast<size_t>(r) * cols, cols);
  }
}
}  // namespace
#endif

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
  selfNormLogZ_ = 0.0f;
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
  float selfNormLogZ = 0.0f;
  if ((flags & kFlagSelfNormalized) != 0) {
    if (!ok || sizeof(float) > size - offset) return false;
    std::memcpy(&selfNormLogZ, base + offset, sizeof(float));
    offset += sizeof(float);
  }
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
  selfNormLogZ_ = selfNormLogZ;
  return true;
}

bool SentenceModel::load(const std::string& path) {
  layers_ = 0;
  formatVersion_ = 0;
  flags_ = 0;
  selfNormLogZ_ = 0.0f;
  // The weights stay in the mapped file, as Bigram's tables do.
  file_.close();
  pages_.close();
  if (!file_.open(path.c_str()) || file_.length() < sizeof(kMagicV1)) {
    file_.close();
    return false;
  }
  pages_.open(path.c_str(), file_.data());
  const uint8_t* base = reinterpret_cast<const uint8_t*>(file_.data());
  bool loaded = false;
  if (std::memcmp(base, kMagicV1, sizeof(kMagicV1)) == 0) {
    loaded = loadFp16(base, file_.length());
  } else if (std::memcmp(base, kMagicV2, sizeof(kMagicV2)) == 0) {
    loaded = loadInt8(base, file_.length());
  }
  if (!loaded) {
    layers_ = 0;
    blocks_.clear();
    ids_.clear();
    file_.close();
    pages_.close();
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
                           float* y, std::vector<float>* scratch) const {
  const int in = weight.rows;
  const int out = weight.cols;
#if PK_USE_APPLE_ACCELERATE
  if (scratch) {
    if (__builtin_available(macOS 13.3, iOS 16.4, *)) {
      float* w = scratch->data();
      Widen(weight.fp16, weight.int8, weight.scales, out, 0, in, w);
      cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasNoTrans, rows, out, in, 1.0f, x, in, w, out, 0.0f, y, out);
      for (int b = 0; b < rows; b++) {
        vDSP_vadd(y + static_cast<size_t>(b) * out, 1, bias.data(), 1, y + static_cast<size_t>(b) * out, 1,
                  static_cast<vDSP_Length>(out));
      }
      return;
    }
  }
#endif
  constexpr int kBlock = 64;
  int blocks = (out + kBlock - 1) / kBlock;
#if PK_X86_SIMD
  const CpuFeatures& cpu = X86Features();
  const float* halves = weight.fp16 ? Halves() : nullptr;
  if (weight.fp16 && cpu.avx2Fma && cpu.f16c) {
    Pool::Shared().run(blocks, [&](int block) {
      int from = block * kBlock, to = std::min(out, from + kBlock);
      MatMulBlockFp16Avx2(x, rows, in, out, weight.fp16, bias.data(), y, from, to, halves);
    });
    return;
  }
  if (!weight.fp16 && cpu.avx2Fma) {
    Pool::Shared().run(blocks, [&](int block) {
      int from = block * kBlock, to = std::min(out, from + kBlock);
      MatMulBlockInt8Avx2(x, rows, in, out, weight.int8, weight.scales.data(), bias.data(), y, from, to);
    });
    return;
  }
#endif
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
                                     std::vector<float>* scratch) const {
  const int out = weight.rows;
  const int in = weight.cols;
#if PK_USE_APPLE_ACCELERATE
  if (scratch) {
    if (__builtin_available(macOS 13.3, iOS 16.4, *)) {
      float* w = scratch->data();
      const int chunk = static_cast<int>(scratch->size()) / in;  // as many rows of the vocabulary as fit
      for (int from = 0; from < out; from += chunk) {
        int count = std::min(chunk, out - from);
        Widen(weight.fp16, weight.int8, weight.scales, in, from, count, w);
        cblas_sgemm(CblasRowMajor, CblasNoTrans, CblasTrans, rows, count, in, 1.0f, x, in, w, in, 0.0f, y + from, out);
      }
      return;
    }
  }
#endif
  constexpr int kVocabBlock = 256;
  int blocks = (out + kVocabBlock - 1) / kVocabBlock;
#if PK_X86_SIMD
  const CpuFeatures& cpu = X86Features();
  const float* halves = weight.fp16 ? Halves() : nullptr;
  if (weight.fp16 && cpu.avx2Fma && cpu.f16c) {
    Pool::Shared().run(blocks, [&](int block) {
      int from = block * kVocabBlock, to = std::min(out, from + kVocabBlock);
      MatMulTransposedBlockFp16Avx2(x, rows, in, out, weight.fp16, y, from, to, halves);
    });
    return;
  }
  if (!weight.fp16 && cpu.avx2Fma) {
    Pool::Shared().run(blocks, [&](int block) {
      int from = block * kVocabBlock, to = std::min(out, from + kVocabBlock);
      MatMulTransposedBlockInt8Avx2(x, rows, in, out, weight.int8, weight.scales.data(), y, from, to);
    });
    return;
  }
#endif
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
        y[static_cast<size_t>(b) * out + v] = DotProduct(xb, row.data(), in);
      }
    }
  });
}

// Runs each node's position; a parent is in the cache already or earlier in the batch, whose keys
// and values for a layer are all in place before any node attends in that layer.
void SentenceModel::run(Node* const* nodes, const uint32_t* tokens, int rows, Cache::Scratch& buf) const {
  const int e = embd_, headSize = e / heads_;
  const float invSqrtHead = 1.0f / std::sqrt(static_cast<float>(headSize));
  const size_t xSize = static_cast<size_t>(rows) * e;
  buf.x.resize(xSize);
  buf.a.resize(xSize);
  buf.qkv.resize(static_cast<size_t>(rows) * 3 * e);
  buf.attended.resize(xSize);
  buf.out.resize(xSize);
  buf.hidden.resize(static_cast<size_t>(rows) * 4 * e);
  buf.tokRow.resize(static_cast<size_t>(e));
  buf.weights.resize(static_cast<size_t>(context_));
  std::vector<float>& x = buf.x;
  std::vector<float>& a = buf.a;
  std::vector<float>& qkv = buf.qkv;
  std::vector<float>& attended = buf.attended;
  std::vector<float>& out = buf.out;
  std::vector<float>& hidden = buf.hidden;
  std::vector<float>& tokRow = buf.tokRow;
  std::vector<float>& weights = buf.weights;
  std::vector<float> head(static_cast<size_t>(headSize));  // one cached value, widened
  for (int r = 0; r < rows; r++) {
    Node& node = *nodes[r];
    node.keys.assign(static_cast<size_t>(layers_) * e, 0.0f);
    node.values.assign(static_cast<size_t>(layers_) * e, 0);
    const float* tokPtr = nullptr;
    if (tokenEmbedding_.fp16) {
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
  std::vector<float>* scratch = nullptr;
#if PK_USE_APPLE_ACCELERATE
  // cblas_sgemm reads floats, so each matrix is widened here as it is used: the largest, fcW, is 4e by e.
  // Keeping every matrix widened took 54 MB for as long as a composition was open.
  buf.widened.resize(static_cast<size_t>(4) * e * e);
  scratch = &buf.widened;
#endif
  for (int l = 0; l < layers_; l++) {
    const Layer& layer = blocks_[l];
    LayerNorm(x.data(), rows, e, layer.ln1w, layer.ln1b, a.data());
    matMul(a.data(), rows, layer.attnW, layer.attnB, qkv.data(), scratch);
    for (int r = 0; r < rows; r++) {
      std::memcpy(&nodes[r]->keys[static_cast<size_t>(l) * e], &qkv[static_cast<size_t>(r) * 3 * e + e],
                  static_cast<size_t>(e) * sizeof(float));
      NarrowFp16Row(&qkv[static_cast<size_t>(r) * 3 * e + 2 * e], &nodes[r]->values[static_cast<size_t>(l) * e], e);
    }
    for (int r = 0; r < rows; r++) {
      const float* q = &qkv[static_cast<size_t>(r) * 3 * e];
      for (int h = 0; h < heads_; h++) {
        float most = -std::numeric_limits<float>::infinity();
        int count = 0;
        for (const Node* at = nodes[r]; at; at = at->parent, count++) {
          const float* kh = &at->keys[static_cast<size_t>(l) * e + static_cast<size_t>(h) * headSize];
          const float* qh = &q[static_cast<size_t>(h) * headSize];
          float dot = DotProduct(qh, kh, headSize);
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
          WidenFp16Row(&at->values[static_cast<size_t>(l) * e + static_cast<size_t>(h) * headSize], head.data(), headSize);
          AddScaled(o, head.data(), weight, headSize);
        }
      }
    }
    matMul(attended.data(), rows, layer.projW, layer.projB, out.data(), scratch);
    for (size_t i = 0; i < xSize; i++) x[i] += out[i];
    LayerNorm(x.data(), rows, e, layer.ln2w, layer.ln2b, a.data());
    matMul(a.data(), rows, layer.fcW, layer.fcB, hidden.data(), scratch);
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
#if PK_X86_SIMD
    const bool useAvx2Gelu = X86Features().avx2Fma;
#endif
    auto geluRow = [&](int r) {
      float* row = hidden.data() + static_cast<size_t>(r) * 4 * e;
#if PK_X86_SIMD
      if (useAvx2Gelu) {
        GeluAvx2(row, 4 * e);
        return;
      }
#endif
      for (int i = 0; i < 4 * e; i++) {  // GPT-2's tanh approximation of GELU ("gelu_new")
        float v = row[i];
        row[i] = 0.5f * v * (1.0f + std::tanh(kGeluSqrt2OverPi * (v + kGeluCoeff * v * v * v)));
      }
    };
    if (rows >= 2) {
      Pool::Shared().run(rows, geluRow);
    } else if (rows == 1) {
      geluRow(0);
    }
#endif
    matMul(hidden.data(), rows, layer.fcProjW, layer.fcProjB, out.data(), scratch);
    for (size_t i = 0; i < xSize; i++) x[i] += out[i];
#ifdef __linux__
    // A run reads every layer's weights once, 21 MB of the file: given back layer by layer, it holds one
    // layer's 3.5 MB at a time instead of the model.
    for (const WeightMatrix* weight : {&layer.attnW, &layer.projW, &layer.fcW, &layer.fcProjW}) {
      static const size_t page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
      const char* data = weight->fp16 ? reinterpret_cast<const char*>(weight->fp16) : reinterpret_cast<const char*>(weight->int8);
      size_t from = static_cast<size_t>(data - file_.data());
      size_t to = from + static_cast<size_t>(weight->rows) * weight->cols * (weight->fp16 ? sizeof(uint16_t) : sizeof(int8_t));
      from &= ~(page - 1);  // madvise takes whole pages
      // Only inside the mapped file: the same call on any other memory would empty it.
      if (to <= file_.length()) madvise(const_cast<char*>(file_.data()) + from, to - from, MADV_DONTNEED);
    }
#endif
  }
  LayerNorm(x.data(), rows, e, lnfW_, lnfB_, a.data());
  static const bool forceExactSoftmax = std::getenv("PK_EXACT_SOFTMAX") != nullptr;
  const bool skipSoftmax = (flags_ & kFlagSelfNormalized) != 0 && !forceExactSoftmax;
  if (skipSoftmax) {
    for (int r = 0; r < rows; r++) {
      nodes[r]->logSum = selfNormLogZ_;
      nodes[r]->output.assign(a.begin() + static_cast<ptrdiff_t>(r) * e,
                              a.begin() + static_cast<ptrdiff_t>(r + 1) * e);
    }
    return;
  }
  buf.all.resize(static_cast<size_t>(rows) * vocab_);
  std::vector<float>& all = buf.all;
  matMulTransposed(a.data(), rows, tokenEmbedding_, all.data(), scratch);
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
  auto finalizeRow = [&](int r) {
    const float* logits = &all[static_cast<size_t>(r) * vocab_];
    float most = *std::max_element(logits, logits + vocab_);
    double sum = 0.0;
    for (int v = 0; v < vocab_; v++) sum += std::exp(logits[v] - most);
    nodes[r]->logSum = static_cast<float>(most + std::log(sum));
    nodes[r]->output.assign(a.begin() + static_cast<ptrdiff_t>(r) * e,
                            a.begin() + static_cast<ptrdiff_t>(r + 1) * e);
  };
  if (rows >= 2) {
    Pool::Shared().run(rows, finalizeRow);
  } else if (rows == 1) {
    finalizeRow(0);
  }
#endif
}

std::vector<double> SentenceModel::log10Probabilities(const std::vector<std::vector<uint32_t>>& sentences,
                                                      Cache& cache) const {
  std::vector<double> result(sentences.size(), 0.0);
  if (!isLoaded() || sentences.empty()) return result;

  cache.call++;
  // In token order each sentence's new prefixes follow the last one's, so a parent is cached or earlier in the
  // batch, and the sentences that read a node come one after another: once they are read, it can go.
  std::vector<size_t> order(sentences.size());
  std::iota(order.begin(), order.end(), size_t{0});
  std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return sentences[a] < sentences[b]; });
  std::vector<Node*> batch;
  std::vector<uint32_t> tokens;
  size_t scored = 0;
  // Runs the batch, scores the sentences before order[until] and, past kCacheSize, drops what no sentence from
  // order[until] on reads (the last one's stay when the call ends): first what this call did not read, as after
  // any call, then what it did. A call so holds at most kCacheSize + context + kRunRows nodes, not all it reads.
  auto flush = [&](size_t until) {
    // On Linux a run gives each layer's pages back as it goes, 2 ms more CPU a key for 24 MB less held
    // while a sentence is composed. Elsewhere they stay until the composition ends (Composer::clear):
    // given back only after each run, they cost the CPU and leave the peak where it was.
    if (!batch.empty()) run(batch.data(), tokens.data(), static_cast<int>(batch.size()), cache.scratch);
    cache.computed += batch.size();
    batch.clear();
    tokens.clear();
    cache.scratch.tokRow.resize(static_cast<size_t>(embd_));
    std::vector<float>& tokRow = cache.scratch.tokRow;
    for (; scored < until; scored++) {
      const size_t s = order[scored];
      std::u32string prefix(1, kStart);
      double total = 0.0;
      size_t usable = std::min(sentences[s].size(), static_cast<size_t>(context_) - 1);
      for (size_t i = 0; i <= usable; i++) {
        Node& node = cache.nodes.at(prefix);
        uint32_t next = i < usable ? sentences[s][i] : kEnd;
        float dot = 0.0f;
        if (tokenEmbedding_.fp16) {
          WidenFp16Row(tokenEmbedding_.fp16 + static_cast<size_t>(next) * embd_, tokRow.data(), embd_);
          dot = DotProduct(node.output.data(), tokRow.data(), embd_);
        } else {
          DequantizeInt8Row(tokenEmbedding_.int8 + static_cast<size_t>(next) * embd_, tokenEmbedding_.scales[next],
                            tokRow.data(), embd_);
          dot = DotProduct(node.output.data(), tokRow.data(), embd_);
        }
        total += dot - node.logSum;
        if (i < usable) prefix += static_cast<char32_t>(next);
      }
      result[s] = total / std::log(10.0);
    }
    const auto first = order.begin() + static_cast<ptrdiff_t>(std::min(until, order.size() - 1));
    auto ahead = [&](const std::u32string& prefix) {  // if any sentence from first on starts with it, the first not before it does
      auto at = std::lower_bound(first, order.end(), prefix, [&](size_t s, const std::u32string& p) {
        return std::lexicographical_compare(sentences[s].begin(), sentences[s].end(), p.begin() + 1, p.end());
      });
      return at != order.end() && sentences[*at].size() + 1 >= prefix.size() &&
             std::equal(prefix.begin() + 1, prefix.end(), sentences[*at].begin());
    };
    if (cache.nodes.size() > kCacheSize) {
      std::erase_if(cache.nodes, [&](const auto& entry) { return entry.second.used != cache.call && !ahead(entry.first); });
    }
    if (cache.nodes.size() > kCacheSize) std::erase_if(cache.nodes, [&](const auto& entry) { return !ahead(entry.first); });
  };
  for (size_t k = 0; k < order.size(); k++) {
    const std::vector<uint32_t>& sentence = sentences[order[k]];
    std::u32string prefix(1, kStart);
    const Node* parent = nullptr;
    for (size_t depth = 0, usable = std::min(sentence.size(), static_cast<size_t>(context_) - 1); depth <= usable; depth++) {
      if (depth > 0) prefix += static_cast<char32_t>(sentence[depth - 1]);
      auto [at, added] = cache.nodes.try_emplace(prefix);
      Node& node = at->second;
      node.used = cache.call;
      if (added) {
        node.position = static_cast<int>(depth);
        node.parent = parent;
        batch.push_back(&node);
        tokens.push_back(prefix.back());
        if (batch.size() == kRunRows) flush(k);
      }
      parent = &node;
    }
  }
  flush(order.size());
#ifdef __linux__
  releasePages();  // the token rows, which the layers' pages have gone before (run)
#endif
  return result;
}

double SentenceModel::log10Next(const std::vector<uint32_t>& sentence, size_t length, uint32_t token, Cache& cache) const {
  std::u32string prefix(1, kStart);
  for (size_t i = 0; i < length && i < sentence.size(); i++) prefix += static_cast<char32_t>(sentence[i]);
  auto found = cache.nodes.find(prefix);
  // A later read past kCacheSize may have dropped this sentence's nodes: read it again.
  if (found == cache.nodes.end() && length < static_cast<size_t>(context_)) {
    log10Probabilities({sentence}, cache);
    found = cache.nodes.find(prefix);
  }
  if (found == cache.nodes.end() || token >= static_cast<uint32_t>(vocab_)) return std::nan("");
  cache.scratch.tokRow.resize(static_cast<size_t>(embd_));
  float* row = cache.scratch.tokRow.data();
  if (tokenEmbedding_.fp16) {
    WidenFp16Row(tokenEmbedding_.fp16 + static_cast<size_t>(token) * embd_, row, embd_);
  } else {
    DequantizeInt8Row(tokenEmbedding_.int8 + static_cast<size_t>(token) * embd_, tokenEmbedding_.scales[token], row, embd_);
  }
  return (DotProduct(found->second.output.data(), row, embd_) - found->second.logSum) / std::log(10.0);
}

}  // namespace ProjectKey
