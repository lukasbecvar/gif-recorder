#pragma once

#include "capture/capture.hpp"
#include "config.hpp"
#include "encode/encode_worker.hpp"
#include "util.hpp"
#include <functional>
#include <memory>
#include <string>

// glue between a Capture backend and the EncodeWorker; lives on the UI thread
class Recorder
{
    public:
        using ReadyFn = std::function<void(bool ok, const std::string &error)>;
        using DoneFn = std::function<void(const EncodeWorker::Result &)>;

        explicit Recorder(MainQueue &queue): queue_(queue) {}
        ~Recorder();
        Recorder(const Recorder &) = delete;
        Recorder &operator=(const Recorder &) = delete;

        // starts the capture backend; `ready` runs on the UI thread
        void prepare(std::unique_ptr<Capture> capture, const CaptureTarget &target, ReadyFn ready);
        // starts taking frames at `start_at` (now_ms clock)
        bool begin(const Config &config, int64_t start_at, std::string &error);
        // stops capturing and finalises the file; `done` runs on the UI thread
        void finish(DoneFn done);
        void cancel();

        void tick(); // call regularly; grabs frames when due
        int64_t next_deadline() const;

        bool capturing() const { return capturing_; }
        int64_t elapsed_ms() const;
        int frames() const { return worker_.frames_pushed(); }
        double progress() const; // encoding progress 0..1
        std::string restore_token() const { return capture_ ? capture_->restore_token() : std::string{}; }
        std::string output_path() const { return path_; }

    private:
        MainQueue &queue_;
        std::unique_ptr<Capture> capture_;
        EncodeWorker worker_;
        bool capturing_ = false;
        int64_t start_at_ = 0, next_frame_ = 0, interval_ = 100;
        int64_t last_ts_ = -1;
        std::string path_;
        unsigned generation_ = 0; // invalidates callbacks of cancelled runs
};
