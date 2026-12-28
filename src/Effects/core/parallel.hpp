// Split a loop over the machine's threads. The first exception reaches the caller.
#pragma once
#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>
#ifdef __linux__
#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace canis {
template <class F> void spread(int count, int grain, F &&body) { // body(first, last)
    const int blocks = (count + grain - 1) / std::max(1, grain);
    const int threads = std::min<int>(blocks, std::max(1u, std::thread::hardware_concurrency()));
    if (threads <= 1) {
        if (count > 0) body(0, count);
        return;
    }
    std::atomic<int> next = 0;
    std::exception_ptr error;
    std::mutex lock;
    const auto run = [&] {
        for (int b; (b = next++) < blocks;)
            try {
                body(b * grain, std::min(count, (b + 1) * grain));
            } catch (...) {
                std::lock_guard hold(lock);
                if (!error) error = std::current_exception();
                next = blocks;
            }
    };
    {
        std::vector<std::jthread> pool;
        for (int i = 1; i < threads; ++i) pool.emplace_back(run);
        run();
    }
    if (error) std::rethrow_exception(error);
}
// This thread and those it starts give way to the window, and leave it two processors where there
// are many. For threads that end after their work.
inline void gently() {
#ifdef __linux__
    const int own = int(syscall(SYS_gettid));
    setpriority(PRIO_PROCESS, id_t(own), getpriority(PRIO_PROCESS, id_t(own)) + 5);
    cpu_set_t set;
    if (sched_getaffinity(0, sizeof set, &set) || CPU_COUNT(&set) < 8) return;
    for (int i = 0, left = 2; i < CPU_SETSIZE && left; ++i)
        if (CPU_ISSET(i, &set)) CPU_CLR(i, &set), --left;
    sched_setaffinity(0, sizeof set, &set);
#endif
}
// Free something large on another thread.
template <class... T> void discard(T &&...old) {
    std::thread([... kept = std::remove_cvref_t<T>(std::move(old))] {}).detach();
}
// Sort on several threads. Elements need a strict order, so ties cannot differ between runs.
template <class T> void sorted(std::vector<T> &v) {
    const int n = int(v.size()), block = std::max(1 << 15, n / 16 + 1);
    spread(n, block, [&](int a, int b) { std::sort(v.begin() + a, v.begin() + b); });
    for (int size = block; size < n; size *= 2) {
        const int pairs = (n + size * 2 - 1) / (size * 2);
        spread(pairs, 1, [&](int a, int b) {
            for (int i = a; i < b; ++i) {
                const int first = i * size * 2, middle = std::min(n, first + size), last = std::min(n, first + size * 2);
                std::inplace_merge(v.begin() + first, v.begin() + middle, v.begin() + last);
            }
        });
        if (size > n / 2) break;
    }
}
} // namespace canis
