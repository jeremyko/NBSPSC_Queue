// Compares the original queue with the current one, two threads.
//
//   nbspsc_benchmark [messages] [repeats] [producer cpu] [consumer cpu]
//
// The producer generates each payload and the consumer reads all of it, so the
// numbers include real work, not only the queue. The variants are interleaved
// (A B C, A B C...) so that a slow period of the machine affects all of them,
// and the median is reported.

#include "NBSPSC_Queue.hpp"
#include "legacy_queue.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
#include <immintrin.h>
#define CPU_RELAX() _mm_pause()
#else
#define CPU_RELAX() ((void)0)
#endif

namespace {

const int kCapacity = 1024;

int g_producer_cpu = 0;
int g_consumer_cpu = 1;

void PinThisThread(int cpu) {
    if (cpu < 0) { return; }
    bool ok = true;
#if defined(_WIN32)
    ok = cpu < 64 &&
         SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR(1) << cpu) != 0;
#elif defined(__linux__)
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    ok = pthread_setaffinity_np(pthread_self(), sizeof(set), &set) == 0;
#endif
    if (!ok) { std::fprintf(stderr, "warning: cannot pin to cpu %d\n", cpu); }
}

// Spin, but let the other thread run if both share one cpu.
class Backoff {
    int spins_;
public:
    Backoff() : spins_(0) {}
    void Wait() {
        if (++spins_ < 10000) { CPU_RELAX(); }
        else { std::this_thread::yield(); }
    }
};

///////////////////////////////////////////////////////////////////////////////
// Payloads
template <std::size_t BYTES>
struct Blob { std::uint64_t words[BYTES / 8]; };

template <std::size_t BYTES>
void Fill(Blob<BYTES>& blob, std::uint64_t seq) {
    for (std::uint64_t& word : blob.words) { word = seq++; }
}
template <std::size_t BYTES>
std::uint64_t Read(const Blob<BYTES>& blob) {
    std::uint64_t sum = 0;
    for (std::uint64_t word : blob.words) { sum += word; }
    return sum;
}
template <std::size_t BYTES>
std::uint64_t Expected(const Blob<BYTES>*, std::uint64_t seq) {
    const std::uint64_t n = BYTES / 8;
    return n * seq + n * (n - 1) / 2;
}

const std::size_t kStringLength = 256;
void Fill(std::string& text, std::uint64_t seq) {
    text.assign(kStringLength, static_cast<char>('a' + seq % 26));
}
std::uint64_t Read(const std::string& text) {
    // word by word: reading byte by byte would hide the cost of the queue
    std::uint64_t sum = 0;
    for (std::size_t i = 0; i + sizeof(sum) <= text.size(); i += sizeof(sum)) {
        std::uint64_t word;
        std::memcpy(&word, text.data() + i, sizeof(word));
        sum += word;
    }
    return sum;
}
std::uint64_t Expected(const std::string*, std::uint64_t seq) {
    return kStringLength / 8 * (('a' + seq % 26) * 0x0101010101010101ULL);
}

///////////////////////////////////////////////////////////////////////////////
// Ways of sending one message. QUEUE_OK is 0 in both versions.
struct PushCopy {
    template <typename Queue, typename T>
    static void Send(Queue& queue, T& local, std::uint64_t seq) {
        Fill(local, seq);
        Backoff backoff;
        while (queue.Push(local) != 0) { backoff.Wait(); }
    }
};
struct PushMove {
    template <typename Queue, typename T>
    static void Send(Queue& queue, T& local, std::uint64_t seq) {
        Fill(local, seq);
        Backoff backoff;
        while (queue.Push(std::move(local)) != 0) { backoff.Wait(); }
    }
};
struct InPlace {
    template <typename Queue, typename T>
    static void Send(Queue& queue, T&, std::uint64_t seq) {
        T* slot = nullptr;
        Backoff backoff;
        while (queue.PreparePush(&slot) != 0) { backoff.Wait(); }
        Fill(*slot, seq);
        queue.CommitPush();
    }
};

template <typename T, typename Queue>
void Receive(Queue& queue, std::uint64_t seq) {
    T* data = nullptr;
    Backoff backoff;
    while (queue.Pop(&data) != 0) { backoff.Wait(); }
    const std::uint64_t value = Read(*data);
    queue.CommitPop();
    if (value != Expected(static_cast<const T*>(nullptr), seq)) {
        std::fprintf(stderr, "corrupted message %llu\n",
                     static_cast<unsigned long long>(seq));
        std::abort();
    }
}

///////////////////////////////////////////////////////////////////////////////
typedef std::chrono::steady_clock Clock;

double NanosPer(Clock::duration elapsed, std::uint64_t count) {
    return std::chrono::duration<double, std::nano>(elapsed).count() /
           static_cast<double>(count);
}

// ns per message, one direction
template <typename Queue, typename T, typename Sender>
double Throughput(std::uint64_t count) {
    Queue queue;
    std::atomic<bool> ready(false), go(false);
    std::thread producer([&] {
        PinThisThread(g_producer_cpu);
        T local = T();
        ready = true;
        while (!go) { std::this_thread::yield(); }
        for (std::uint64_t i = 0; i < count; ++i) {
            Sender::Send(queue, local, i);
        }
    });
    PinThisThread(g_consumer_cpu);
    while (!ready) { std::this_thread::yield(); }
    const Clock::time_point start = Clock::now();
    go = true;
    for (std::uint64_t i = 0; i < count; ++i) { Receive<T>(queue, i); }
    const Clock::duration elapsed = Clock::now() - start;
    producer.join();
    return NanosPer(elapsed, count);
}

// ns per round trip: one message at a time, there and back
template <typename Queue, typename T, typename Sender>
double RoundTrip(std::uint64_t count) {
    count = std::max<std::uint64_t>(count / 10, 1);
    Queue ping, pong;
    std::atomic<bool> ready(false);
    std::thread echo([&] {
        PinThisThread(g_producer_cpu);
        T local = T();
        ready = true;
        for (std::uint64_t i = 0; i < count; ++i) {
            Receive<T>(ping, i);
            Sender::Send(pong, local, i);
        }
    });
    PinThisThread(g_consumer_cpu);
    while (!ready) { std::this_thread::yield(); }
    T local = T();
    const Clock::time_point start = Clock::now();
    for (std::uint64_t i = 0; i < count; ++i) {
        Sender::Send(ping, local, i);
        Receive<T>(pong, i);
    }
    const Clock::duration elapsed = Clock::now() - start;
    echo.join();
    return NanosPer(elapsed, count);
}

///////////////////////////////////////////////////////////////////////////////
struct Variant {
    const char* name;
    std::function<double(std::uint64_t)> run;
    std::vector<double> samples;
};

void RunGroup(const char* title, std::vector<Variant> variants,
              std::uint64_t count, int repeats) {
    for (int r = 0; r < repeats; ++r) {
        for (Variant& v : variants) { v.samples.push_back(v.run(count)); }
    }
    std::printf("\n%s\n  %-22s %10s %10s %10s %9s\n", title, "variant",
                "median ns", "min ns", "max ns", "speedup");
    double baseline = 0;
    for (Variant& v : variants) {
        std::sort(v.samples.begin(), v.samples.end());
        const double median = v.samples[v.samples.size() / 2];
        if (baseline == 0) { baseline = median; }
        std::printf("  %-22s %10.1f %10.1f %10.1f %8.2fx\n", v.name, median,
                    v.samples.front(), v.samples.back(), baseline / median);
    }
    std::fflush(stdout);
}

template <typename T>
std::vector<Variant> ThroughputVariants() {
    typedef legacy::NBSPSC_Queue<T, kCapacity> Old;
    typedef NBSPSC_Queue<T, kCapacity> New;
    return {{"original Push", Throughput<Old, T, PushCopy>, {}},
            {"new Push(const T&)", Throughput<New, T, PushCopy>, {}},
            {"new PreparePush", Throughput<New, T, InPlace>, {}}};
}

} // namespace

int main(int argc, char** argv) {
    const long long messages = argc > 1 ? std::atoll(argv[1]) : 2000000;
    const int repeats = argc > 2 ? std::atoi(argv[2]) : 7;
    if (messages < 1 || repeats < 1) {
        std::fprintf(stderr, "usage: %s [messages] [repeats] "
                     "[producer cpu] [consumer cpu]  (cpu -1: do not pin)\n",
                     argv[0]);
        return 1;
    }
    if (std::thread::hardware_concurrency() < 2) {
        g_producer_cpu = g_consumer_cpu = -1;
    }
    if (argc > 3) { g_producer_cpu = std::atoi(argv[3]); }
    if (argc > 4) { g_consumer_cpu = std::atoi(argv[4]); }
    const std::uint64_t count = static_cast<std::uint64_t>(messages);

#ifndef NDEBUG
    std::printf("WARNING: assertions are on; build in Release mode\n");
#endif
    std::printf("messages=%lld repeats=%d capacity=%d cpus=%d,%d\n", messages,
                repeats, kCapacity, g_producer_cpu, g_consumer_cpu);

    RunGroup("Throughput, 8 bytes", ThroughputVariants<Blob<8> >(), count, repeats);
    RunGroup("Throughput, 256 bytes", ThroughputVariants<Blob<256> >(), count, repeats);
    RunGroup("Throughput, 2048 bytes", ThroughputVariants<Blob<2048> >(),
             std::max<std::uint64_t>(count / 5, 1), repeats);

    std::vector<Variant> strings = ThroughputVariants<std::string>();
    strings.push_back({"new Push(T&&)",
        Throughput<NBSPSC_Queue<std::string, kCapacity>, std::string, PushMove>, {}});
    RunGroup("Throughput, std::string (256 chars)", strings, count, repeats);

    typedef Blob<8> Small;
    RunGroup("Round trip, 8 bytes", {
        {"original Push", RoundTrip<legacy::NBSPSC_Queue<Small, kCapacity>, Small, PushCopy>, {}},
        {"new Push(const T&)", RoundTrip<NBSPSC_Queue<Small, kCapacity>, Small, PushCopy>, {}},
        {"new PreparePush", RoundTrip<NBSPSC_Queue<Small, kCapacity>, Small, InPlace>, {}}},
        count, repeats);
    return 0;
}
