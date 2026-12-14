#include "ipc.h"

#include <chrono>
#include <cstring>
#include <new>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <avrt.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <os/os_sync_wait_on_address.h>
#include <pthread.h>
#endif

namespace hotload {

namespace {

std::atomic<std::uint32_t> g_counter{0};

std::string fresh_name() {
#ifdef _WIN32
    const unsigned long pid = GetCurrentProcessId();
#else
    const unsigned long pid = static_cast<unsigned long>(getpid());
#endif
    // macOS caps shared-memory names at 31 characters.
    return "/jhl." + std::to_string(pid) + "." + std::to_string(g_counter.fetch_add(1) + 1);
}

#ifdef _WIN32
std::wstring wide(const std::string& s) {
    std::wstring w;
    for (char c : s) w.push_back(c == '/' ? L'_' : static_cast<wchar_t>(c));
    return L"Local\\" + w;
}
#endif

#ifdef __APPLE__
// A spin of a few microseconds catches a helper that answers quickly without a trip through the kernel.
template <class Pred>
bool spin(Pred done, int rounds) {
    for (int i = 0; i < rounds; ++i) {
        if (done()) return true;
#if defined(__arm64__) || defined(__aarch64__)
        __asm__ __volatile__("yield");
#else
        __builtin_ia32_pause();
#endif
    }
    return done();
}

bool wait_on(std::atomic<std::uint32_t>* a, std::uint32_t seen, std::uint64_t timeout_ns) {
    if (spin([&] { return a->load(std::memory_order_acquire) != seen; }, 2000)) return true;
    const auto end = std::chrono::steady_clock::now() + std::chrono::nanoseconds(timeout_ns);
    for (;;) {
        if (a->load(std::memory_order_acquire) != seen) return true;
        const auto now = std::chrono::steady_clock::now();
        if (now >= end) return false;
        const auto left = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(end - now).count());
        os_sync_wait_on_address_with_timeout(a, seen, sizeof(std::uint32_t), OS_SYNC_WAIT_ON_ADDRESS_SHARED,
                                             OS_CLOCK_MACH_ABSOLUTE_TIME, left > 0 ? left : 1);
    }
}

void wake(std::atomic<std::uint32_t>* a) {
    os_sync_wake_by_address_any(a, sizeof(std::uint32_t), OS_SYNC_WAKE_BY_ADDRESS_SHARED);
}
#endif

#ifdef _WIN32
bool wait_event(std::atomic<std::uint32_t>* a, std::uint32_t seen, void* ev, std::uint64_t timeout_ns) {
    for (int i = 0; i < 2000; ++i) {
        if (a->load(std::memory_order_acquire) != seen) return true;
        YieldProcessor();
    }
    const auto end = std::chrono::steady_clock::now() + std::chrono::nanoseconds(timeout_ns);
    for (;;) {
        if (a->load(std::memory_order_acquire) != seen) return true;
        const auto now = std::chrono::steady_clock::now();
        if (now >= end) return false;
        const auto left_ms = std::chrono::duration_cast<std::chrono::milliseconds>(end - now).count();
        WaitForSingleObject(static_cast<HANDLE>(ev), static_cast<DWORD>(left_ms > 0 ? left_ms : 1));
    }
}
#endif

}   // namespace

SharedAudio::~SharedAudio() { close(); }

bool SharedAudio::create(std::string* error) {
    close();
    name_ = fresh_name();
    owner_ = true;
    const size_t size = sizeof(ShmBlock);
#ifdef _WIN32
    const auto n = wide(name_);
    mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, static_cast<DWORD>(size), n.c_str());
    if (!mapping_) { *error = "cannot create shared memory"; return false; }
    block_ = static_cast<ShmBlock*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, size));
    to_helper_ = CreateEventW(nullptr, FALSE, FALSE, (n + L".req").c_str());
    to_app_ = CreateEventW(nullptr, FALSE, FALSE, (n + L".done").c_str());
    if (!block_ || !to_helper_ || !to_app_) { *error = "cannot map shared memory"; close(); return false; }
#else
    const int fd = shm_open(name_.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0) { *error = "cannot create shared memory " + name_; return false; }
    named_ = true;
    if (ftruncate(fd, static_cast<off_t>(size)) != 0) { ::close(fd); *error = "cannot size shared memory"; close(); return false; }
    void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ::close(fd);
    if (p == MAP_FAILED) { *error = "cannot map shared memory"; close(); return false; }
    block_ = static_cast<ShmBlock*>(p);
#endif
    std::memset(static_cast<void*>(block_), 0, size);
    new (&block_->request) std::atomic<std::uint32_t>(0);
    new (&block_->done) std::atomic<std::uint32_t>(0);
    new (&block_->quit) std::atomic<std::uint32_t>(0);
    block_->magic = kShmMagic;
    block_->version = kShmVersion;
    block_->max_frames = kMaxFrames;
    return true;
}

bool SharedAudio::open(const std::string& name, std::string* error) {
    close();
    name_ = name;
    const size_t size = sizeof(ShmBlock);
#ifdef _WIN32
    const auto n = wide(name_);
    mapping_ = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, n.c_str());
    if (!mapping_) { *error = "cannot open shared memory " + name; return false; }
    block_ = static_cast<ShmBlock*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, size));
    to_helper_ = OpenEventW(EVENT_ALL_ACCESS, FALSE, (n + L".req").c_str());
    to_app_ = OpenEventW(EVENT_ALL_ACCESS, FALSE, (n + L".done").c_str());
    if (!block_ || !to_helper_ || !to_app_) { *error = "cannot map shared memory"; close(); return false; }
#else
    const int fd = shm_open(name_.c_str(), O_RDWR, 0600);
    if (fd < 0) { *error = "cannot open shared memory " + name; return false; }
    void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ::close(fd);
    if (p == MAP_FAILED) { *error = "cannot map shared memory"; return false; }
    block_ = static_cast<ShmBlock*>(p);
#endif
    if (block_->magic != kShmMagic || block_->version != kShmVersion) {
        *error = "the shared memory is from another version";
        close();
        return false;
    }
    return true;
}

void SharedAudio::forget_name() {
#ifndef _WIN32
    if (owner_ && named_) shm_unlink(name_.c_str());
#endif
    named_ = false;
}

void SharedAudio::close() {
#ifdef _WIN32
    if (block_) UnmapViewOfFile(block_);
    if (mapping_) CloseHandle(mapping_);
    if (to_helper_) CloseHandle(to_helper_);
    if (to_app_) CloseHandle(to_app_);
    mapping_ = to_helper_ = to_app_ = nullptr;
#else
    if (block_) munmap(block_, sizeof(ShmBlock));
#endif
    forget_name();
    block_ = nullptr;
    owner_ = false;
}

void SharedAudio::ring_helper() {
#ifdef _WIN32
    SetEvent(static_cast<HANDLE>(to_helper_));
#elif defined(__APPLE__)
    wake(&block_->request);
#endif
}

void SharedAudio::ring_app() {
#ifdef _WIN32
    SetEvent(static_cast<HANDLE>(to_app_));
#elif defined(__APPLE__)
    wake(&block_->done);
#endif
}

bool SharedAudio::wait_helper_side(std::uint32_t seen, std::uint64_t timeout_ns) {
#ifdef _WIN32
    return wait_event(&block_->request, seen, to_helper_, timeout_ns);
#elif defined(__APPLE__)
    return wait_on(&block_->request, seen, timeout_ns);
#else
    const auto end = std::chrono::steady_clock::now() + std::chrono::nanoseconds(timeout_ns);
    while (block_->request.load(std::memory_order_acquire) == seen)
        if (std::chrono::steady_clock::now() >= end) return false;
        else std::this_thread::yield();
    return true;
#endif
}

bool SharedAudio::wait_app_side(std::uint32_t seen, std::uint64_t timeout_ns) {
#ifdef _WIN32
    return wait_event(&block_->done, seen, to_app_, timeout_ns);
#elif defined(__APPLE__)
    return wait_on(&block_->done, seen, timeout_ns);
#else
    const auto end = std::chrono::steady_clock::now() + std::chrono::nanoseconds(timeout_ns);
    while (block_->done.load(std::memory_order_acquire) == seen)
        if (std::chrono::steady_clock::now() >= end) return false;
        else std::this_thread::yield();
    return true;
#endif
}

void make_audio_thread(double period_seconds) {
#ifdef __APPLE__
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    const double ticks_per_ns = double(tb.denom) / double(tb.numer);
    const double period_ns = period_seconds * 1e9;
    thread_time_constraint_policy_data_t p;
    p.period = static_cast<std::uint32_t>(period_ns * ticks_per_ns);
    p.computation = static_cast<std::uint32_t>(period_ns * 0.5 * ticks_per_ns);
    p.constraint = static_cast<std::uint32_t>(period_ns * 0.9 * ticks_per_ns);
    p.preemptible = 1;
    thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                      reinterpret_cast<thread_policy_t>(&p), THREAD_TIME_CONSTRAINT_POLICY_COUNT);
#elif defined(_WIN32)
    (void)period_seconds;
    DWORD index = 0;
    AvSetMmThreadCharacteristicsW(L"Pro Audio", &index);
#else
    (void)period_seconds;
#endif
}

}   // namespace hotload
