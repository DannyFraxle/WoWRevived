// A few threads kept waiting for the picture filters' rows (core/ScaleFx.h, core/Dedither.h).
#pragma once
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace wow
{
    // a few threads kept waiting, each taking the next run of rows
    struct RowPool
    {
        static constexpr int Run = 8;

        std::vector<std::thread> workers;
        std::mutex m;
        std::condition_variable go, done;
        const std::function<void(int)>* job = nullptr;
        std::atomic<int> next{ 0 };
        int count = 0, running = 0;
        uint64_t turn = 0;
        bool quit = false;

        explicit RowPool(int threads)
        {
            for (int i = 1; i < threads; i++) workers.emplace_back([this] { Work(); });
        }
        ~RowPool()
        {
            { std::lock_guard lock(m); quit = true; }
            go.notify_all();
            for (std::thread& t : workers) t.join();
        }
        void Take()
        {
            for (int from = next.fetch_add(Run); from < count; from = next.fetch_add(Run))
                for (int i = from; i < std::min(count, from + Run); i++) (*job)(i);
        }
        void Work()
        {
            uint64_t seen = 0;
            for (;;)
            {
                {
                    std::unique_lock lock(m);
                    go.wait(lock, [&] { return quit || turn != seen; });
                    if (quit) return;
                    seen = turn;
                }
                Take();
                std::lock_guard lock(m);
                if (--running == 0) done.notify_one();
            }
        }
        // one set for the filters made with 0 threads, which run one at a time (the main thread's)
        static std::shared_ptr<RowPool> Shared()
        {
            static const auto shared = std::make_shared<RowPool>(std::clamp(int(std::thread::hardware_concurrency()), 1, 12));
            return shared;
        }

        // f(0) .. f(n - 1), all done on return
        void For(int n, const std::function<void(int)>& f)
        {
            if (workers.empty() || n <= Run) { for (int i = 0; i < n; i++) f(i); return; }
            {
                std::lock_guard lock(m);
                job = &f;
                count = n;
                next = 0;
                running = int(workers.size());
                turn++;
            }
            go.notify_all();
            Take();
            std::unique_lock lock(m);
            done.wait(lock, [&] { return running == 0; });
        }
    };
}
