#include <App/Loader.h>
#include <CZ/Core/CZEventSource.h>
#include <CZ/Services/SVDAV.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

using namespace CZ;

namespace ML::Loader
{

static constexpr size_t Threads { 4 }, MaxSize { 20 << 20 }, MaxKept { 64 << 20 };

struct State
{
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<std::pair<std::string, std::function<std::string()>>> queue;
    std::vector<std::pair<std::string, std::string>> ready;
    std::atomic<bool> quit { false };
    std::vector<std::thread> threads;
    int fd { -1 };
    std::shared_ptr<CZEventSource> source;

    // Only in the main thread
    std::map<std::string, std::vector<std::function<void(const std::string&)>>> waiting;
    std::map<std::string, std::string> kept;
    size_t keptSize { 0 };
};

static std::unique_ptr<State> s_state;

static void Work(State &s) noexcept
{
    while (true)
    {
        std::pair<std::string, std::function<std::string()>> job;

        {
            std::unique_lock<std::mutex> lock { s.mutex };
            s.wake.wait(lock, [&s]{ return s.quit || !s.queue.empty(); });

            if (s.quit)
                return;

            job = std::move(s.queue.front());
            s.queue.pop_front();
        }

        std::string result { job.second() };

        {
            const std::lock_guard<std::mutex> lock { s.mutex };
            s.ready.emplace_back(std::move(job.first), std::move(result));
        }

        const uint64_t one { 1 };
        [[maybe_unused]] const ssize_t n { write(s.fd, &one, sizeof(one)) };
    }
}

void Run(const std::string &key, std::function<std::string()> work, std::function<void(const std::string&)> done) noexcept
{
    if (!s_state)
    {
        s_state = std::make_unique<State>();
        s_state->fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        s_state->source = CZEventSource::Make(s_state->fd, EPOLLIN, CZOwn::Own, [](int fd, UInt32, CZEventSource*){
            uint64_t n;
            [[maybe_unused]] const ssize_t r { read(fd, &n, sizeof(n)) };
            State &s { *s_state };
            std::vector<std::pair<std::string, std::string>> ready;

            {
                const std::lock_guard<std::mutex> lock { s.mutex };
                ready.swap(s.ready);
            }

            for (auto &[key, data] : ready)
            {
                const auto waiting { std::move(s.waiting[key]) };
                s.waiting.erase(key);

                if (s.keptSize > MaxKept)
                {
                    s.kept.clear();
                    s.keptSize = 0;
                }

                s.keptSize += data.size();
                const std::string &kept { s.kept[key] = std::move(data) };

                for (const auto &fn : waiting)
                    fn(kept);
            }
        });

        for (size_t i = 0; i < Threads; i++)
            s_state->threads.emplace_back([]{ Work(*s_state); });
    }

    State &s { *s_state };

    if (const auto it { s.kept.find(key) }; it != s.kept.end())
        return done(it->second);

    auto &waiting { s.waiting[key] };
    waiting.push_back(std::move(done));

    if (waiting.size() > 1)
        return;

    {
        const std::lock_guard<std::mutex> lock { s.mutex };
        s.queue.emplace_back(key, std::move(work));
    }

    s.wake.notify_one();
}

void Get(const std::string &url, std::function<void(const std::string&)> done) noexcept
{
    Run(url, [url]{
        // Only a request: it isn't WebDAV's
        SVDAV client { "", "" };
        client.setCancelFlag(&s_state->quit);
        auto answer { client.request("GET", url) };

        if (answer.status != 200 || answer.body.size() > MaxSize)
            answer.body.clear();

        return std::move(answer.body);
    }, std::move(done));
}

void Stop() noexcept
{
    if (!s_state)
        return;

    {
        const std::lock_guard<std::mutex> lock { s_state->mutex };
        s_state->quit = true;
    }

    s_state->wake.notify_all();

    for (auto &thread : s_state->threads)
        thread.join();

    s_state.reset();
}

}
