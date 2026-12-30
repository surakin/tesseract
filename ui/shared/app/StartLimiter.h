#pragma once

#include <cstddef>
#include <deque>
#include <functional>
#include <utility>

namespace tesseract
{

/// Starts jobs so that at most `limit` run at once, the rest waiting their
/// turn. For work whose amount somebody else chooses. UI thread only.
class StartLimiter
{
public:
    explicit StartLimiter(std::size_t limit) : limit_(limit)
    {
    }

    /// `start` must see to it that finished() is called once.
    void add(std::function<void()> start)
    {
        waiting_.push_back(std::move(start));
        fill_();
    }

    void finished()
    {
        if (running_ > 0)
        {
            --running_;
        }
        fill_();
    }

private:
    void fill_()
    {
        while (running_ < limit_ && !waiting_.empty())
        {
            auto start = std::move(waiting_.front());
            waiting_.pop_front();
            ++running_;
            start();
        }
    }

    std::size_t limit_;
    std::size_t running_ = 0;
    std::deque<std::function<void()>> waiting_;
};

} // namespace tesseract
