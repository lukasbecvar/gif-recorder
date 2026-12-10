#include "encode/encode_worker.hpp"
#include "util.hpp"

#include <cstdio>
#include <unistd.h>

namespace
{
    constexpr size_t kMaxQueuedBytes = size_t(1536) << 20; // 1.5 GiB of raw frames
}

EncodeWorker::~EncodeWorker()
{
    cancel();
}

bool EncodeWorker::start(std::unique_ptr<Encoder> encoder, const std::string &path, int w, int h, int fps, std::string &error)
{
    encoder_ = std::move(encoder);
    path_ = path;
    width_ = w;
    height_ = h;
    tmp_path_ = parent_dir(path) + "/." + file_name(path) + ".part";
    if (!encoder_->open(tmp_path_, w, h, fps, error))
    {
        unlink(tmp_path_.c_str());
        encoder_.reset();
        return false;
    }
    pushed_ = done_ = dropped_ = 0;
    finishing_ = cancelled_ = false;
    thread_ = std::thread([this] { run(); });
    return true;
}

void EncodeWorker::push(Image frame)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (finishing_ || cancelled_)
        {
            return;
        }
        if (queued_bytes_ + frame.bytes() > kMaxQueuedBytes)
        {
            dropped_++;
            return;
        }
        queued_bytes_ += frame.bytes();
        queue_.push_back(std::move(frame));
        pushed_++;
    }
    cv_.notify_one();
}

void EncodeWorker::finish(DoneFn done)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        done_fn_ = std::move(done);
        finishing_ = true;
    }
    cv_.notify_one();
}

void EncodeWorker::cancel()
{
    if (!thread_.joinable())
    {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cancelled_ = true;
        queue_.clear();
        queued_bytes_ = 0;
    }
    cv_.notify_one();
    thread_.join();
}

void EncodeWorker::join()
{
    if (thread_.joinable())
    {
        thread_.join();
    }
    encoder_.reset();
}

void EncodeWorker::run()
{
    Result result;
    result.path = path_;
    std::string error;
    bool failed = false;

    for (;;)
    {
        Image frame;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return cancelled_ || finishing_ || !queue_.empty(); });
            if (cancelled_)
            {
                break;
            }
            if (queue_.empty())
            {
                break; // finishing and drained
            }
            frame = std::move(queue_.front());
            queue_.pop_front();
            queued_bytes_ -= frame.bytes();
        }
        if (!failed && (frame.width != width_ || frame.height != height_))
        {
            frame = downscale(frame, width_, height_);
        }
        if (!failed && !encoder_->add_frame(frame, error))
        {
            failed = true;
            logx::error("encoder: %s", error.c_str());
        }
        done_++;
    }

    bool cancelled;
    DoneFn done;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cancelled = cancelled_;
        done = done_fn_;
    }

    if (cancelled)
    {
        encoder_->abort();
        unlink(tmp_path_.c_str());
        result.cancelled = true;
    }
    else if (failed)
    {
        encoder_->abort();
        unlink(tmp_path_.c_str());
        result.error = error;
    }
    else if (!encoder_->finish(error))
    {
        unlink(tmp_path_.c_str());
        result.error = error;
    }
    else if (rename(tmp_path_.c_str(), path_.c_str()) != 0)
    {
        result.error = "Could not move the finished file into place";
        unlink(tmp_path_.c_str());
    }
    else
    {
        result.ok = true;
    }
    if (done)
    {
        done(result);
    }
}
