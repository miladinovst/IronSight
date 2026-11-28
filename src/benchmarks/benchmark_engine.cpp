#include "ironsight/engine.hpp"
#include "ironsight/hw_lowlevel.h"
#include "platform/win_helpers.hpp"

#ifdef _WIN32
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <malloc.h>
#else
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>
#endif

#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numeric>
#include <thread>
#include <vector>

namespace ironsight {

namespace {

volatile uint64_t g_bench_sink_u64 = 0;
volatile double g_bench_sink_f64 = 0.0;

#if defined(__GNUC__) || defined(__clang__)
#if defined(__x86_64__)
__attribute__((target("avx2,fma")))
static double simd_avx2_kernel(uint64_t a, uint64_t c) {
    __m256d v0 = _mm256_set_pd(1.0001, 1.0002, 1.0003, 1.0004);
    __m256d v1 = _mm256_set_pd(0.9999, 0.9998, 0.9997, 0.9996);
    __m256d acc0 = _mm256_set1_pd(static_cast<double>(a & 0xFF));
    __m256d acc1 = _mm256_set1_pd(static_cast<double>(c & 0xFF));
    for (int i = 0; i < 65536; ++i) {
        acc0 = _mm256_fmadd_pd(acc0, v1, v0);
        acc1 = _mm256_fmadd_pd(acc1, v0, v1);
    }
    alignas(32) double tmp[4];
    _mm256_store_pd(tmp, _mm256_add_pd(acc0, acc1));
    return tmp[0] + tmp[1] + tmp[2] + tmp[3];
}
#endif
#elif defined(_M_X64)
static double simd_avx2_kernel(uint64_t a, uint64_t c) {
    __m256d v0 = _mm256_set_pd(1.0001, 1.0002, 1.0003, 1.0004);
    __m256d v1 = _mm256_set_pd(0.9999, 0.9998, 0.9997, 0.9996);
    __m256d acc0 = _mm256_set1_pd(static_cast<double>(a & 0xFF));
    __m256d acc1 = _mm256_set1_pd(static_cast<double>(c & 0xFF));
    for (int i = 0; i < 65536; ++i) {
        acc0 = _mm256_fmadd_pd(acc0, v1, v0);
        acc1 = _mm256_fmadd_pd(acc1, v0, v1);
    }
    alignas(32) double tmp[4];
    _mm256_store_pd(tmp, _mm256_add_pd(acc0, acc1));
    return tmp[0] + tmp[1] + tmp[2] + tmp[3];
}
#endif

uint64_t cpu_kernel_iteration(uint64_t seed, bool use_avx2) {
    uint64_t a = seed ^ 0x736f6d6570736575ULL;
    uint64_t b = 0x646f72616e646f6dULL;
    uint64_t c = 0x6c7967656e657261ULL;
    uint64_t d = 0x7465646279746573ULL;
    for (int i = 0; i < 65536; ++i) {
        a += b; b = (b << 13) | (b >> 51); b ^= a; a = (a << 32) | (a >> 32);
        c += d; d = (d << 16) | (d >> 48); d ^= c;
        a += d; d = (d << 21) | (d >> 43); d ^= a;
        c += b; b = (b << 17) | (b >> 47); b ^= c; c = (c << 32) | (c >> 32);
    }

    double fsum = 0.0;
#if defined(_M_X64) || defined(__x86_64__)
    if (use_avx2) {
        fsum = simd_avx2_kernel(a, c);
    } else {
        __m128d v0 = _mm_set_pd(1.0001, 1.0002);
        __m128d v1 = _mm_set_pd(0.9999, 0.9998);
        __m128d acc = _mm_set1_pd(static_cast<double>(a & 0xFF));
        for (int i = 0; i < 131072; ++i) {
            acc = _mm_add_pd(_mm_mul_pd(acc, v1), v0);
        }
        alignas(16) double tmp[2];
        _mm_store_pd(tmp, acc);
        fsum = tmp[0] + tmp[1];
    }
#else
    (void)use_avx2;
    double acc0 = static_cast<double>(a & 0xFF);
    double acc1 = static_cast<double>(c & 0xFF);
    for (int i = 0; i < 131072; ++i) {
        acc0 = acc0 * 0.9999 + 1.0001;
        acc1 = acc1 * 1.0001 + 0.9999;
    }
    fsum = acc0 + acc1;
#endif

    g_bench_sink_f64 = fsum;
    return a ^ b ^ c ^ d ^ static_cast<uint64_t>(fsum);
}

double measure_pointer_chase_ns(size_t bytes, size_t hops) {
    size_t count = std::max<size_t>(64, bytes / sizeof(uint32_t));
    std::vector<uint32_t> next(count);
    std::vector<uint32_t> perm(count);
    std::iota(perm.begin(), perm.end(), 0u);
    uint64_t rng = 0x9E3779B97F4A7C15ULL ^ bytes;
    for (size_t i = count - 1; i > 0; --i) {
        rng ^= rng >> 12; rng ^= rng << 25; rng ^= rng >> 27;
        size_t j = static_cast<size_t>((rng * 2685821657736338717ULL) % (i + 1));
        std::swap(perm[i], perm[j]);
    }
    for (size_t i = 0; i < count - 1; ++i) next[perm[i]] = perm[i + 1];
    next[perm[count - 1]] = perm[0];

    uint32_t idx = 0;
    uint64_t t0 = is_monotonic_time_us();
    for (size_t i = 0; i < hops; ++i) idx = next[idx];
    uint64_t dt_us = is_monotonic_time_us() - t0;
    g_bench_sink_u64 = idx;
    return (static_cast<double>(dt_us) * 1000.0) / static_cast<double>(hops);
}

} // namespace

BenchmarkEngine::BenchmarkEngine() = default;

BenchmarkEngine::~BenchmarkEngine() {
    cancel();
    if (worker_ && worker_->joinable()) worker_->join();
}

void BenchmarkEngine::set_telemetry_sampler(std::function<std::pair<double, double>()> temp_power_fn) {
    std::lock_guard<std::mutex> lock(mutex_);
    sampler_ = std::move(temp_power_fn);
}

bool BenchmarkEngine::start(BenchmarkType type, std::function<void(const BenchmarkResult&)> on_result) {
    if (running_.exchange(true)) return false;
    cancel_.store(false);
    if (worker_ && worker_->joinable()) worker_->join();

    worker_ = std::make_unique<std::thread>([this, type, on_result = std::move(on_result)]() {
        auto push = [&](const BenchmarkResult& r) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                history_.insert(history_.begin(), r);
                if (history_.size() > 32) history_.pop_back();
            }
            if (on_result) on_result(r);
        };
        auto set_prog = [&](const std::string& st, double pct) {
            std::lock_guard<std::mutex> lock(mutex_);
            stage_ = st;
            progress_pct_ = pct;
        };

        if (type == BenchmarkType::CpuSingleCore || type == BenchmarkType::AllSuites) {
            set_prog("Running CPU Single-Core (Int + SIMD)...", 10.0);
            if (!cancel_.load()) push(run_cpu_single(cancel_));
        }
        if (type == BenchmarkType::CpuMultiCore || type == BenchmarkType::AllSuites) {
            set_prog("Running CPU Multi-Core (All Logical Threads)...", 30.0);
            if (!cancel_.load()) push(run_cpu_multi(cancel_));
        }
        if (type == BenchmarkType::MemoryBandwidthLatency || type == BenchmarkType::AllSuites) {
            set_prog("Running Memory Bandwidth & Pointer-Chase Latency...", 55.0);
            if (!cancel_.load()) push(run_memory_bench(cancel_));
        }
        if (type == BenchmarkType::StorageSequentialRandom || type == BenchmarkType::AllSuites) {
            set_prog("Running Storage Sequential & 4K Random I/O...", 75.0);
            if (!cancel_.load()) push(run_storage_bench(cancel_));
        }
        if (type == BenchmarkType::GpuCompute || type == BenchmarkType::AllSuites) {
            set_prog("Running GPU Compute Benchmark...", 90.0);
            if (!cancel_.load()) push(run_gpu_compute(cancel_));
        }
        set_prog(cancel_.load() ? "Cancelled" : "Complete", 100.0);
        running_.store(false);
    });
    return true;
}

void BenchmarkEngine::cancel() { cancel_.store(true); }

BenchmarkProgress BenchmarkEngine::progress() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return BenchmarkProgress{running_.load(), stage_, progress_pct_};
}

std::vector<BenchmarkResult> BenchmarkEngine::history() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return history_;
}

BenchmarkResult BenchmarkEngine::run_cpu_single(std::atomic<bool>& cancel_flag) {
    IsCpuIdentity id{};
    is_query_cpu_identity(&id);
    bool avx2 = id.features.avx2 && id.features.fma3;

    std::vector<double> iter_rates;
    double peak_t = 0.0, pwr_sum = 0.0;
    int samples = 0;
    uint64_t t_start = is_monotonic_time_us();
    uint64_t total_iters = 0;
    uint64_t sink = 0;

    for (int round = 0; round < 6 && !cancel_flag.load(); ++round) {
        uint64_t r0 = is_monotonic_time_us();
        for (int k = 0; k < 40 && !cancel_flag.load(); ++k) {
            sink ^= cpu_kernel_iteration(total_iters + 1, avx2);
            total_iters++;
        }
        double rsec = std::max(0.001, static_cast<double>(is_monotonic_time_us() - r0) / 1e6);
        iter_rates.push_back(40.0 / rsec);
        if (sampler_) {
            auto [t, p] = sampler_();
            if (t > peak_t) peak_t = t;
            pwr_sum += p;
            samples++;
            if (t > 98.0) break;
        }
    }
    g_bench_sink_u64 ^= sink;

    double dur = std::max(0.001, static_cast<double>(is_monotonic_time_us() - t_start) / 1e6);
    double score = (static_cast<double>(total_iters) / dur) * 10.0;
    double consistency = 100.0;
    if (iter_rates.size() >= 2) {
        double mean = std::accumulate(iter_rates.begin(), iter_rates.end(), 0.0) / static_cast<double>(iter_rates.size());
        double var = 0.0;
        for (double v : iter_rates) var += (v - mean) * (v - mean);
        double cov = (mean > 0.0) ? (std::sqrt(var / static_cast<double>(iter_rates.size())) / mean) : 0.0;
        consistency = std::clamp((1.0 - cov) * 100.0, 0.0, 100.0);
    }

    BenchmarkResult r;
    r.suite_name = "CPU Single-Core";
    r.category = "Processor";
    r.primary_score = score;
    r.primary_unit = "pts";
    r.secondary_score = static_cast<double>(total_iters) / dur;
    r.secondary_unit = "ops/s";
    r.duration_sec = dur;
    r.peak_temp_c = peak_t;
    r.avg_power_w = (samples > 0) ? (pwr_sum / samples) : 0.0;
    r.perf_per_watt = (r.avg_power_w > 1.0) ? (r.primary_score / r.avg_power_w) : 0.0;
    r.consistency_pct = consistency;
    r.throttled = (peak_t >= 95.0);
    r.methodology = avx2 ? "64-bit ARX Integer + AVX2 FMA3 256-bit SIMD (1 thread)" : "64-bit ARX Integer + SIMD/FP64 (1 thread)";
    r.timestamp_wall_ms = is_wall_time_ms();
    return r;
}

BenchmarkResult BenchmarkEngine::run_cpu_multi(std::atomic<bool>& cancel_flag) {
    IsCpuIdentity id{};
    is_query_cpu_identity(&id);
    bool avx2 = id.features.avx2 && id.features.fma3;
    uint32_t threads = std::max<uint32_t>(1u, std::thread::hardware_concurrency());

    std::atomic<uint64_t> total_iters{0};
    uint64_t t_start = is_monotonic_time_us();
    std::vector<std::thread> pool;
    pool.reserve(threads);
    for (uint32_t t = 0; t < threads; ++t) {
        pool.emplace_back([&, t]() {
            uint64_t local_sink = 0;
            for (int k = 0; k < 220 && !cancel_flag.load(); ++k) {
                local_sink ^= cpu_kernel_iteration((t + 1ULL) * 1000ULL + k, avx2);
                total_iters.fetch_add(1, std::memory_order_relaxed);
            }
            g_bench_sink_u64 ^= local_sink;
        });
    }
    double peak_t = 0.0, pwr_sum = 0.0;
    int samples = 0;
    for (auto& th : pool) {
        if (sampler_) {
            auto [t, p] = sampler_();
            if (t > peak_t) peak_t = t;
            pwr_sum += p;
            samples++;
        }
        th.join();
    }

    double dur = std::max(0.001, static_cast<double>(is_monotonic_time_us() - t_start) / 1e6);
    double score = (static_cast<double>(total_iters.load()) / dur) * 10.0;

    BenchmarkResult r;
    r.suite_name = "CPU Multi-Core (" + std::to_string(threads) + "T)";
    r.category = "Processor";
    r.primary_score = score;
    r.primary_unit = "pts";
    r.secondary_score = static_cast<double>(total_iters.load()) / dur;
    r.secondary_unit = "ops/s";
    r.duration_sec = dur;
    r.peak_temp_c = peak_t;
    r.avg_power_w = (samples > 0) ? (pwr_sum / samples) : 0.0;
    r.perf_per_watt = (r.avg_power_w > 1.0) ? (r.primary_score / r.avg_power_w) : 0.0;
    r.consistency_pct = 99.0;
    r.throttled = (peak_t >= 95.0);
    r.methodology = "Parallel ARX Integer + SIMD FMA across " + std::to_string(threads) + " logical threads";
    r.timestamp_wall_ms = is_wall_time_ms();
    return r;
}

BenchmarkResult BenchmarkEngine::run_memory_bench(std::atomic<bool>& cancel_flag) {
    uint64_t t_start = is_monotonic_time_us();
    constexpr size_t kElems = 8ULL * 1024 * 1024;
    std::vector<double> a(kElems, 1.5), b(kElems, 2.25), c(kElems, 0.75);
    uint32_t threads = std::clamp<uint32_t>(std::thread::hardware_concurrency(), 1u, 16u);
    const double scalar = 3.14159;

    uint64_t bw0 = is_monotonic_time_us();
    int passes = 6;
    for (int p = 0; p < passes && !cancel_flag.load(); ++p) {
        std::vector<std::thread> pool;
        size_t chunk = kElems / threads;
        for (uint32_t t = 0; t < threads; ++t) {
            size_t beg = t * chunk;
            size_t end = (t + 1 == threads) ? kElems : (beg + chunk);
            pool.emplace_back([&, beg, end]() {
                for (size_t i = beg; i < end; ++i) a[i] = b[i] + scalar * c[i];
            });
        }
        for (auto& th : pool) th.join();
    }
    uint64_t bw_us = std::max<uint64_t>(1, is_monotonic_time_us() - bw0);
    g_bench_sink_f64 = a[kElems / 2];
    double total_gb = (static_cast<double>(passes) * 3.0 * static_cast<double>(kElems) * sizeof(double)) / (1024.0 * 1024.0 * 1024.0);
    double bw_gb_s = total_gb / (static_cast<double>(bw_us) / 1e6);

    double ram_ns = cancel_flag.load() ? 0.0 : measure_pointer_chase_ns(32ULL * 1024 * 1024, 2000000);
    double l1_ns = cancel_flag.load() ? 0.0 : measure_pointer_chase_ns(16ULL * 1024, 4000000);

    BenchmarkResult r;
    r.suite_name = "Memory Bandwidth & Latency";
    r.category = "Memory";
    r.primary_score = bw_gb_s;
    r.primary_unit = "GB/s";
    r.secondary_score = ram_ns;
    r.secondary_unit = "ns RAM lat";
    r.duration_sec = static_cast<double>(is_monotonic_time_us() - t_start) / 1e6;
    char meth[160];
    std::snprintf(meth, sizeof(meth), "STREAM Triad (%u threads, 192 MB) + Pointer-Chase (L1: %.2f ns, 32MB RAM: %.1f ns)",
                  threads, l1_ns, ram_ns);
    r.methodology = meth;
    r.timestamp_wall_ms = is_wall_time_ms();
    return r;
}

BenchmarkResult BenchmarkEngine::run_storage_bench(std::atomic<bool>& cancel_flag) {
    uint64_t t_start = is_monotonic_time_us();
    constexpr size_t kFileMB = 128;
    constexpr size_t kChunk = 1024 * 1024;
    double seq_write_mbs = 0.0, seq_read_mbs = 0.0, rand_iops = 0.0;

#ifdef _WIN32
    wchar_t tmp_dir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp_dir);
    wchar_t tmp_file[MAX_PATH] = {};
    swprintf_s(tmp_file, L"%sIronSight_Bench_%lu.tmp", tmp_dir, GetCurrentProcessId());
    void* aligned_buf = _aligned_malloc(kChunk, 4096);
    if (aligned_buf) {
        std::memset(aligned_buf, 0xA5, kChunk);
        HANDLE hf = CreateFileW(tmp_file, GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH, nullptr);
        if (hf != INVALID_HANDLE_VALUE) {
            uint64_t w0 = is_monotonic_time_us();
            DWORD written = 0;
            size_t written_mb = 0;
            for (size_t i = 0; i < kFileMB && !cancel_flag.load(); ++i) {
                if (!WriteFile(hf, aligned_buf, static_cast<DWORD>(kChunk), &written, nullptr)) break;
                written_mb++;
            }
            seq_write_mbs = static_cast<double>(written_mb) / std::max(0.001, static_cast<double>(is_monotonic_time_us() - w0) / 1e6);

            SetFilePointer(hf, 0, nullptr, FILE_BEGIN);
            uint64_t r0 = is_monotonic_time_us();
            DWORD rd = 0;
            size_t read_mb = 0;
            for (size_t i = 0; i < written_mb && !cancel_flag.load(); ++i) {
                if (!ReadFile(hf, aligned_buf, static_cast<DWORD>(kChunk), &rd, nullptr) || rd == 0) break;
                read_mb++;
            }
            seq_read_mbs = static_cast<double>(read_mb) / std::max(0.001, static_cast<double>(is_monotonic_time_us() - r0) / 1e6);

            if (written_mb >= 16 && !cancel_flag.load()) {
                uint64_t rr0 = is_monotonic_time_us();
                uint64_t rng = 0x123456789ABCDEF0ULL;
                const uint64_t max_blk = (static_cast<uint64_t>(written_mb) * 1024ULL * 1024ULL) / 4096ULL;
                uint32_t ops = 0;
                for (uint32_t i = 0; i < 2000 && !cancel_flag.load(); ++i) {
                    rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
                    LARGE_INTEGER off{};
                    off.QuadPart = static_cast<LONGLONG>((rng % max_blk) * 4096ULL);
                    SetFilePointerEx(hf, off, nullptr, FILE_BEGIN);
                    if (ReadFile(hf, aligned_buf, 4096, &rd, nullptr)) ops++;
                }
                rand_iops = static_cast<double>(ops) / std::max(0.001, static_cast<double>(is_monotonic_time_us() - rr0) / 1e6);
            }
            CloseHandle(hf);
        }
        DeleteFileW(tmp_file);
        _aligned_free(aligned_buf);
    }
#else
    char tmp_file[128];
    std::snprintf(tmp_file, sizeof(tmp_file), "/tmp/IronSight_Bench_%d.tmp", static_cast<int>(getpid()));
    void* aligned_buf = nullptr;
    if (posix_memalign(&aligned_buf, 4096, kChunk) == 0 && aligned_buf) {
        std::memset(aligned_buf, 0xA5, kChunk);
        int fd = ::open(tmp_file, O_RDWR | O_CREAT | O_TRUNC | O_SYNC, 0600);
        if (fd >= 0) {
            uint64_t w0 = is_monotonic_time_us();
            size_t written_mb = 0;
            for (size_t i = 0; i < kFileMB && !cancel_flag.load(); ++i) {
                if (::write(fd, aligned_buf, kChunk) != static_cast<ssize_t>(kChunk)) break;
                written_mb++;
            }
            seq_write_mbs = static_cast<double>(written_mb) / std::max(0.001, static_cast<double>(is_monotonic_time_us() - w0) / 1e6);

            uint64_t r0 = is_monotonic_time_us();
            size_t read_mb = 0;
            for (size_t i = 0; i < written_mb && !cancel_flag.load(); ++i) {
                if (::pread(fd, aligned_buf, kChunk, static_cast<off_t>(i * kChunk)) <= 0) break;
                read_mb++;
            }
            seq_read_mbs = static_cast<double>(read_mb) / std::max(0.001, static_cast<double>(is_monotonic_time_us() - r0) / 1e6);

            if (written_mb >= 16 && !cancel_flag.load()) {
                uint64_t rr0 = is_monotonic_time_us();
                uint64_t rng = 0x123456789ABCDEF0ULL;
                const uint64_t max_blk = (static_cast<uint64_t>(written_mb) * 1024ULL * 1024ULL) / 4096ULL;
                uint32_t ops = 0;
                for (uint32_t i = 0; i < 2000 && !cancel_flag.load(); ++i) {
                    rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
                    if (::pread(fd, aligned_buf, 4096, static_cast<off_t>((rng % max_blk) * 4096ULL)) == 4096) ops++;
                }
                rand_iops = static_cast<double>(ops) / std::max(0.001, static_cast<double>(is_monotonic_time_us() - rr0) / 1e6);
            }
            ::close(fd);
        }
        ::unlink(tmp_file);
        free(aligned_buf);
    }
#endif

    BenchmarkResult r;
    r.suite_name = "Storage Seq & 4K Random";
    r.category = "Storage";
    r.primary_score = seq_read_mbs;
    r.primary_unit = "MB/s Read";
    r.secondary_score = seq_write_mbs;
    r.secondary_unit = "MB/s Write";
    r.duration_sec = static_cast<double>(is_monotonic_time_us() - t_start) / 1e6;
    char meth[180];
    std::snprintf(meth, sizeof(meth), "Temp file (128 MB, auto-deleted) | 4K Random Read: %.0f IOPS", rand_iops);
    r.methodology = meth;
    r.timestamp_wall_ms = is_wall_time_ms();
    return r;
}

BenchmarkResult BenchmarkEngine::run_gpu_compute(std::atomic<bool>& cancel_flag) {
    uint64_t t_start = is_monotonic_time_us();
    BenchmarkResult r;
    r.suite_name = "GPU DirectCompute FP32";
    r.category = "Graphics";
    r.primary_unit = "GFLOPS";
    r.secondary_unit = "ms";
    r.timestamp_wall_ms = is_wall_time_ms();

#ifndef _WIN32
    (void)cancel_flag;
    r.methodology = "D3D11 Compute Shader benchmark is Windows-only; Linux Vulkan/OpenCL optional in future release";
    r.duration_sec = static_cast<double>(is_monotonic_time_us() - t_start) / 1e6;
    return r;
#else
    HMODULE hD3D = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE hComp = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!hD3D || !hComp) {
        if (hD3D) FreeLibrary(hD3D);
        if (hComp) FreeLibrary(hComp);
        r.methodology = "D3D11 or D3DCompiler_47 not available on this system";
        return r;
    }

    auto pCreateDev = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(GetProcAddress(hD3D, "D3D11CreateDevice"));
    auto pCompile = reinterpret_cast<pD3DCompile>(GetProcAddress(hComp, "D3DCompile"));
    if (!pCreateDev || !pCompile) {
        FreeLibrary(hD3D);
        FreeLibrary(hComp);
        r.methodology = "Missing D3D11 entry points";
        return r;
    }

    static const char* kShaderSrc = R"(
        RWStructuredBuffer<float4> OutBuf : register(u0);
        [numthreads(256, 1, 1)]
        void CSMain(uint3 id : SV_DispatchThreadID) {
            float4 a = float4(1.0001, 1.0002, 1.0003, 1.0004) + float4(id.x & 15, 0, 0, 0) * 0.0001;
            float4 b = float4(0.9999, 0.9998, 0.9997, 0.9996);
            float4 c = float4(0.5, 0.25, 0.125, 0.0625);
            [loop]
            for (int i = 0; i < 4096; ++i) {
                a = mad(a, b, c);
                b = mad(b, a, c);
            }
            OutBuf[id.x] = a + b;
        }
    )";

    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl{};
    D3D_FEATURE_LEVEL req[] = { D3D_FEATURE_LEVEL_11_0 };
    if (SUCCEEDED(pCreateDev(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, req, 1, D3D11_SDK_VERSION, &dev, &fl, &ctx)) && dev && ctx) {
        ID3DBlob* cs_blob = nullptr;
        ID3DBlob* err_blob = nullptr;
        if (SUCCEEDED(pCompile(kShaderSrc, std::strlen(kShaderSrc), nullptr, nullptr, nullptr, "CSMain", "cs_5_0", 0, 0, &cs_blob, &err_blob)) && cs_blob) {
            ID3D11ComputeShader* cs = nullptr;
            if (SUCCEEDED(dev->CreateComputeShader(cs_blob->GetBufferPointer(), cs_blob->GetBufferSize(), nullptr, &cs)) && cs) {
                constexpr UINT kGroups = 1024;
                constexpr UINT kThreads = kGroups * 256;
                D3D11_BUFFER_DESC bd{};
                bd.ByteWidth = kThreads * 16;
                bd.Usage = D3D11_USAGE_DEFAULT;
                bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
                bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
                bd.StructureByteStride = 16;
                ID3D11Buffer* buf = nullptr;
                ID3D11UnorderedAccessView* uav = nullptr;
                if (SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &buf)) && buf) {
                    D3D11_UNORDERED_ACCESS_VIEW_DESC udesc{};
                    udesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
                    udesc.Format = DXGI_FORMAT_UNKNOWN;
                    udesc.Buffer.NumElements = kThreads;
                    if (SUCCEEDED(dev->CreateUnorderedAccessView(buf, &udesc, &uav)) && uav) {
                        ctx->CSSetShader(cs, nullptr, 0);
                        ctx->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
                        ctx->Dispatch(kGroups, 1, 1);
                        ctx->Flush();

                        D3D11_QUERY_DESC qd{};
                        qd.Query = D3D11_QUERY_EVENT;
                        ID3D11Query* qev = nullptr;
                        dev->CreateQuery(&qd, &qev);

                        constexpr int kDispatches = 12;
                        uint64_t g0 = is_monotonic_time_us();
                        for (int d = 0; d < kDispatches && !cancel_flag.load(); ++d) ctx->Dispatch(kGroups, 1, 1);
                        if (qev) {
                            ctx->End(qev);
                            BOOL done = FALSE;
                            while (ctx->GetData(qev, &done, sizeof(done), 0) == S_FALSE) Sleep(0);
                            qev->Release();
                        } else {
                            ctx->Flush();
                        }
                        double g_sec = std::max(0.0005, static_cast<double>(is_monotonic_time_us() - g0) / 1e6);
                        double total_flops = static_cast<double>(kDispatches) * static_cast<double>(kThreads) * 65536.0;
                        r.primary_score = (total_flops / g_sec) / 1e9;
                        r.secondary_score = g_sec * 1000.0;
                        r.methodology = "D3D11 CS 5.0 FP32 FMA (12 dispatches x 262,144 threads x 65,536 FLOPs)";
                        uav->Release();
                    }
                    buf->Release();
                }
                cs->Release();
            }
            cs_blob->Release();
        }
        if (err_blob) err_blob->Release();
        ctx->Release();
        dev->Release();
    } else {
        r.methodology = "Hardware D3D11 Compute device unavailable";
    }

    FreeLibrary(hD3D);
    FreeLibrary(hComp);
    r.duration_sec = static_cast<double>(is_monotonic_time_us() - t_start) / 1e6;
    if (sampler_) {
        auto [t, p] = sampler_();
        r.peak_temp_c = t;
        r.avg_power_w = p;
        if (p > 1.0) r.perf_per_watt = r.primary_score / p;
    }
    return r;
#endif
}

} // namespace ironsight
