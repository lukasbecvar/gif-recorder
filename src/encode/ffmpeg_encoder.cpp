// APNG / WebM / MP4 output by piping raw frames into an ffmpeg process.
// ffmpeg is an optional *runtime* dependency; GIF never needs it

#include "encode/encoder.hpp"
#include "util.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace
{
    class FfmpegEncoder final : public Encoder
    {
        public:
            explicit FfmpegEncoder(OutputFormat f): format_(f) {}

            ~FfmpegEncoder() override { abort(); }

            bool open(const std::string &path, int w, int h, int fps, std::string &error) override
            {
                std::string ffmpeg = find_program("ffmpeg");
                if (ffmpeg.empty())
                {
                    error = strprintf("%s output needs ffmpeg, which was not found in PATH", format_name(format_));
                    return false;
                }
                w_ = w;
                h_ = h;
                fps_ = std::max(1, fps);

                std::vector<std::string> args = {
                    ffmpeg,
                    "-hide_banner",
                    "-nostdin",
                    "-loglevel",
                    "error",
                    "-y",
                    "-f",
                    "rawvideo",
                    "-pix_fmt",
                    "bgra",
                    "-video_size",
                    strprintf("%dx%d", w, h),
                    "-framerate",
                    std::to_string(fps_),
                    "-i",
                    "pipe:0",
                };
                const std::string even = "pad=ceil(iw/2)*2:ceil(ih/2)*2";
                switch (format_)
                {
                case OutputFormat::Apng: args.insert(args.end(), {"-c:v", "apng", "-pred", "mixed", "-plays", "0", "-f", "apng"}); break;
                case OutputFormat::WebM: args.insert(args.end(), {"-vf", even, "-c:v", "libvpx-vp9", "-b:v", "0", "-crf", "32", "-deadline", "realtime", "-cpu-used", "8", "-row-mt", "1", "-pix_fmt", "yuv420p", "-f", "webm"}); break;
                case OutputFormat::Mp4: args.insert(args.end(), {"-vf", even, "-c:v", "libx264", "-preset", "veryfast", "-crf", "23", "-pix_fmt", "yuv420p", "-movflags", "+faststart", "-f", "mp4"}); break;
                case OutputFormat::Gif: break;
                }
                args.push_back(path);

                int fds[2];
                if (pipe2(fds, O_CLOEXEC) != 0)
                {
                    error = strprintf("pipe: %s", strerror(errno));
                    return false;
                }
                pid_ = fork();
                if (pid_ < 0)
                {
                    error = strprintf("fork: %s", strerror(errno));
                    close(fds[0]);
                    close(fds[1]);
                    return false;
                }
                if (pid_ == 0)
                {
                    dup2(fds[0], STDIN_FILENO);
                    if (!logx::verbose())
                    {
                        int devnull = ::open("/dev/null", O_WRONLY);
                        if (devnull >= 0)
                        {
                            dup2(devnull, STDOUT_FILENO);
                        }
                    }
                    std::vector<char *> argv;
                    for (auto &a : args)
                        argv.push_back(const_cast<char *>(a.c_str()));
                    argv.push_back(nullptr);
                    execv(argv[0], argv.data());
                    _exit(127);
                }
                close(fds[0]);
                fd_ = fds[1];
                logx::debug("ffmpeg started (pid %d) for %s", (int)pid_, path.c_str());
                return true;
            }

            bool add_frame(const Image &img, std::string &error) override
            {
                if (img.width != w_ || img.height != h_)
                {
                    error = "Frame size changed during recording";
                    return false;
                }
                // constant frame rate: repeat the frame until its slot is filled
                int64_t target = (img.timestamp_ms * fps_ + 500) / 1000 + 1;
                if (frames_ == 0)
                {
                    target = std::max<int64_t>(target, 1);
                }
                while (frames_ < target)
                {
                    if (!write_all(img.data.data(), img.data.size(), error))
                    {
                        return false;
                    }
                    frames_++;
                }
                return true;
            }

            bool finish(std::string &error) override
            {
                if (fd_ >= 0)
                {
                    close(fd_);
                    fd_ = -1;
                }
                if (pid_ <= 0)
                {
                    return false;
                }
                int status = 0;
                waitpid(pid_, &status, 0);
                pid_ = -1;
                if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
                {
                    error = strprintf("ffmpeg failed (exit code %d). Is the %s encoder available?", WIFEXITED(status) ? WEXITSTATUS(status) : -1, format_ == OutputFormat::WebM ? "libvpx-vp9" : format_ == OutputFormat::Mp4 ? "libx264" : "apng");
                    return false;
                }
                return true;
            }

            void abort() override
            {
                if (fd_ >= 0)
                {
                    close(fd_);
                }
                fd_ = -1;
                if (pid_ > 0)
                {
                    kill(pid_, SIGTERM);
                    waitpid(pid_, nullptr, 0);
                }
                pid_ = -1;
            }

        private:
            bool write_all(const uint8_t *p, size_t n, std::string &error)
            {
                while (n > 0)
                {
                    ssize_t r = write(fd_, p, n);
                    if (r < 0)
                    {
                        if (errno == EINTR)
                        {
                            continue;
                        }
                        error = strprintf("ffmpeg stopped accepting frames: %s", strerror(errno));
                        return false;
                    }
                    p += r;
                    n -= (size_t)r;
                }
                return true;
            }

            OutputFormat format_;
            int w_ = 0, h_ = 0, fps_ = 10;
            int64_t frames_ = 0;
            pid_t pid_ = -1;
            int fd_ = -1;
    };
} // namespace

std::unique_ptr<Encoder> make_ffmpeg_encoder(OutputFormat f)
{
    return std::make_unique<FfmpegEncoder>(f);
}
