#include "recorder.hpp"
#include <cmath>

Recorder::~Recorder()
{
    cancel();
}

void Recorder::prepare(std::unique_ptr<Capture> capture, const CaptureTarget &target, ReadyFn ready)
{
    cancel();
    capture_ = std::move(capture);
    unsigned gen = ++generation_;
    capture_->start(target, [this, gen, ready](bool ok, const std::string &error)
    {
        queue_.post([this, gen, ready, ok, error]
        {
            if (gen != generation_)
            {
                return; // cancelled meanwhile
            }
            ready(ok, error);
        });
    });
}

bool Recorder::begin(const Config &config, int64_t start_at, std::string &error)
{
    Image probe;
    if (!capture_ || !capture_->grab(probe) || probe.empty())
    {
        error = "No frames received from the screen";
        return false;
    }
    int w = std::max(1, int(std::lround(probe.width * config.scale_percent / 100.0)));
    int h = std::max(1, int(std::lround(probe.height * config.scale_percent / 100.0)));

    std::string dir = config.effective_save_dir();
    if (!make_dirs(dir))
    {
        error = "Cannot create the output folder " + pretty_path(dir);
        return false;
    }
    path_ = dir + "/gif-recorder_" + timestamp_for_filename() + "." + format_extension(config.format);

    int fps = std::clamp(config.framerate, 1, 60);
    if (!worker_.start(make_encoder(config.format), path_, w, h, fps, error))
    {
        return false;
    }

    interval_ = std::max<int64_t>(1, 1000 / fps);
    start_at_ = start_at;
    next_frame_ = start_at;
    last_ts_ = -1;
    capturing_ = true;
    logx::info("Recording %dx%d -> %dx%d @ %d fps to %s", probe.width, probe.height, w, h, fps, pretty_path(path_).c_str());
    return true;
}

void Recorder::tick()
{
    if (!capturing_)
    {
        return;
    }
    int64_t now = now_ms();
    if (now < next_frame_)
    {
        return;
    }
    // skip missed slots instead of bursting
    while (next_frame_ <= now)
    {
        next_frame_ += interval_;
    }
    Image frame;
    if (!capture_->grab(frame))
    {
        return;
    }
    frame.timestamp_ms = now - start_at_;
    if (frame.timestamp_ms <= last_ts_)
    {
        return;
    }
    last_ts_ = frame.timestamp_ms;
    worker_.push(std::move(frame));
}

int64_t Recorder::next_deadline() const
{
    return capturing_ ? next_frame_ : -1;
}

int64_t Recorder::elapsed_ms() const
{
    return capturing_ ? std::max<int64_t>(0, now_ms() - start_at_) : 0;
}

double Recorder::progress() const
{
    int total = worker_.frames_pushed();
    return total > 0 ? std::min(1.0, double(worker_.frames_done()) / total) : 0.0;
}

void Recorder::finish(DoneFn done)
{
    tick();
    capturing_ = false;
    if (capture_)
    {
        capture_->stop();
    }
    unsigned gen = generation_;
    worker_.finish([this, gen, done](const EncodeWorker::Result &r)
    {
        queue_.post([this, gen, done, r]
        {
            worker_.join();
            capture_.reset();
            if (gen != generation_)
            {
                return;
            }
            done(r);
        });
    });
}

void Recorder::cancel()
{
    ++generation_;
    capturing_ = false;
    if (capture_)
    {
        capture_->stop();
    }
    worker_.cancel();
    worker_.join();
    capture_.reset();
}
