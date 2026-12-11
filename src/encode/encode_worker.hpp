#pragma once

#include "encode/encoder.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

// runs an Encoder on a worker thread; frames are queued from the ui thread, `finish` drains and finalises
class EncodeWorker
{
    public:
        struct Result
        {
            bool ok = false;
            bool cancelled = false;
            std::string path;
            std::string error;
        };
        using DoneFn = std::function<void(const Result &)>; // called on the worker thread

        EncodeWorker() = default;
        ~EncodeWorker();
        EncodeWorker(const EncodeWorker &) = delete;
        EncodeWorker &operator=(const EncodeWorker &) = delete;

        bool start(std::unique_ptr<Encoder> encoder, const std::string &path, int w, int h, int fps, std::string &error);
        void push(Image frame);
        void finish(DoneFn done);
        void cancel();
        void join(); // after the done callback fired

        bool running() const { return thread_.joinable(); }
        int frames_pushed() const { return pushed_; }
        int frames_done() const { return done_; }
        int frames_dropped() const { return dropped_; }

    private:
        void run();

        std::unique_ptr<Encoder> encoder_;
        std::string path_, tmp_path_;
        int width_ = 0, height_ = 0;
        std::thread thread_;
        std::mutex mutex_;
        std::condition_variable cv_;
        std::deque<Image> queue_;
        size_t queued_bytes_ = 0;
        bool finishing_ = false;
        bool cancelled_ = false;
        DoneFn done_fn_;
        std::atomic<int> pushed_{0}, done_{0}, dropped_{0};
};
