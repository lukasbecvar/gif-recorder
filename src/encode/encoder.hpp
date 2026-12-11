#pragma once

#include "config.hpp"
#include "encode/image.hpp"
#include <memory>
#include <string>

class Encoder
{
    public:
        Encoder() = default;
        virtual ~Encoder() = default;
        Encoder(const Encoder &) = delete;
        Encoder &operator=(const Encoder &) = delete;
        virtual bool open(const std::string &path, int width, int height, int fps, std::string &error) = 0;
        virtual bool add_frame(const Image &frame, std::string &error) = 0;
        virtual bool finish(std::string &error) = 0;
        virtual void abort() = 0;
};

std::unique_ptr<Encoder> make_gif_encoder();
std::unique_ptr<Encoder> make_ffmpeg_encoder(OutputFormat format);

inline std::unique_ptr<Encoder> make_encoder(OutputFormat format)
{
    return format == OutputFormat::Gif ? make_gif_encoder() : make_ffmpeg_encoder(format);
}
