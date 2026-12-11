// gif encoder round trip: encode synthetic frames, decode them with an independent decoder, compare pixels

#include "encode/encoder.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace
{
    int g_failures = 0;

#define GIFREC_CHECK(cond, ...) \
    do \
    { \
        if (!(cond)) \
        { \
            fprintf(stderr, "  FAIL %s:%d: ", __FILE__, __LINE__); \
            fprintf(stderr, __VA_ARGS__); \
            fprintf(stderr, "\n"); \
            ++g_failures; \
            return; \
        } \
    } while (0)

    struct Decoded
    {
        int width = 0, height = 0, loops = -1;
        std::vector<std::vector<uint32_t>> frames; // composed RGB frames
        std::vector<int> delays; // centiseconds
    };

    // minimal gif decoder
    bool decode_gif(const std::vector<uint8_t> &f, Decoded &out, std::string &err)
    {
        size_t p = 0;
        auto need = [&](size_t n) { return p + n <= f.size(); };
        auto u16 = [&](size_t at) { return f[at] | f[at + 1] << 8; };
        if (!need(13) || memcmp(f.data(), "GIF89a", 6) != 0)
        {
            return err = "bad header", false;
        }
        out.width = u16(6);
        out.height = u16(8);
        uint8_t flags = f[10];
        p = 13;
        if (flags & 0x80)
        {
            p += 3 * (1 << ((flags & 7) + 1));
        }
        std::vector<uint32_t> canvas(size_t(out.width) * out.height, 0);
        int delay = 0, transparent = -1;

        while (need(1))
        {
            uint8_t b = f[p++];
            if (b == 0x3B)
            {
                return true;
            }
            if (b == 0x21)
            {
                uint8_t label = f[p++];
                if (label == 0xF9)
                {
                    uint8_t packed = f[p + 1];
                    delay = u16(p + 2);
                    transparent = (packed & 1) ? f[p + 4] : -1;
                    if (((packed >> 2) & 7) != 1)
                    {
                        return err = "unexpected disposal", false;
                    }
                }
                else if (label == 0xFF && f[p] == 11 && memcmp(&f[p + 1], "NETSCAPE2.0", 11) == 0)
                {
                    out.loops = u16(p + 14);
                }
                while (need(1) && f[p])
                {
                    p += f[p] + 1;
                }
                ++p;
                continue;
            }
            if (b != 0x2C)
            {
                return err = "unknown block", false;
            }
            int x0 = u16(p), y0 = u16(p + 2), w = u16(p + 4), h = u16(p + 6);
            uint8_t iflags = f[p + 8];
            p += 9;
            if (!(iflags & 0x80))
            {
                return err = "missing local palette", false;
            }
            int ncolors = 1 << ((iflags & 7) + 1);
            std::vector<uint32_t> pal(ncolors);
            for (int i = 0; i < ncolors; ++i)
            {
                pal[i] = f[p + i * 3] << 16 | f[p + i * 3 + 1] << 8 | f[p + i * 3 + 2];
            }
            p += 3 * ncolors;
            if (x0 + w > out.width || y0 + h > out.height)
            {
                return err = "frame out of bounds", false;
            }

            // lzw
            int min_code = f[p++];
            std::vector<uint8_t> data;
            while (need(1) && f[p])
            {
                data.insert(data.end(), f.begin() + p + 1, f.begin() + p + 1 + f[p]);
                p += f[p] + 1;
            }
            ++p;
            const int clear = 1 << min_code, eoi = clear + 1;
            std::vector<std::vector<uint8_t>> dict;
            auto reset = [&]
            {
                dict.assign(clear + 2, {});
                for (int i = 0; i < clear; ++i)
                {
                    dict[i] = {uint8_t(i)};
                }
            };
            reset();
            int size = min_code + 1;
            size_t bitpos = 0;
            std::vector<uint8_t> idx;
            int prev = -1;
            for (;;)
            {
                if ((bitpos + size + 7) / 8 > data.size())
                {
                    return err = "LZW data truncated", false;
                }
                int code = 0;
                for (int i = 0; i < size; ++i, ++bitpos)
                {
                    code |= ((data[bitpos / 8] >> (bitpos % 8)) & 1) << i;
                }
                if (code == clear)
                {
                    reset();
                    size = min_code + 1;
                    prev = -1;
                    continue;
                }
                if (code == eoi)
                {
                    break;
                }
                std::vector<uint8_t> entry;
                if (code < int(dict.size()))
                {
                    entry = dict[code];
                }
                else if (code == int(dict.size()) && prev >= 0)
                {
                    entry = dict[prev];
                    entry.push_back(dict[prev][0]);
                }
                else
                {
                    return err = "invalid LZW code " + std::to_string(code), false;
                }
                idx.insert(idx.end(), entry.begin(), entry.end());
                if (prev >= 0 && dict.size() < 4096)
                {
                    auto e = dict[prev];
                    e.push_back(entry[0]);
                    dict.push_back(e);
                }
                if (int(dict.size()) == (1 << size) && size < 12)
                {
                    ++size;
                }
                prev = code;
            }
            if (int(idx.size()) < w * h)
            {
                return err = "not enough pixels", false;
            }
            for (int y = 0; y < h; ++y)
            {
                for (int x = 0; x < w; ++x)
                {
                    int i = idx[size_t(y) * w + x];
                    if (i == transparent)
                    {
                        continue;
                    }
                    canvas[size_t(y0 + y) * out.width + x0 + x] = pal[i];
                }
            }
            out.frames.push_back(canvas);
            out.delays.push_back(delay);
            transparent = -1;
        }
        return err = "missing trailer", false;
    }

    Image make_frame(int w, int h, int64_t ts, uint32_t (*fn)(int x, int y, int frame), int frame)
    {
        Image img;
        img.resize(w, h);
        img.timestamp_ms = ts;
        for (int y = 0; y < h; ++y)
        {
            for (int x = 0; x < w; ++x)
            {
                uint32_t c = fn(x, y, frame);
                uint8_t *px = img.data.data() + (size_t(y) * w + x) * 4;
                px[0] = c & 0xFF;
                px[1] = c >> 8 & 0xFF;
                px[2] = c >> 16 & 0xFF;
                px[3] = 255;
            }
        }
        return img;
    }

    uint32_t rgb_of(const Image &img, int x, int y)
    {
        const uint8_t *px = img.data.data() + (size_t(y) * img.width + x) * 4;
        return px[2] << 16 | px[1] << 8 | px[0];
    }

    std::vector<uint8_t> read_file(const std::string &path)
    {
        std::ifstream in(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }

    bool encode(const std::string &path, const std::vector<Image> &frames, int fps)
    {
        auto enc = make_gif_encoder();
        std::string err;
        if (!enc->open(path, frames[0].width, frames[0].height, fps, err))
        {
            return false;
        }
        for (const auto &f : frames)
        {
            if (!enc->add_frame(f, err))
            {
                return false;
            }
        }
        return enc->finish(err);
    }

    // distinct input frames after merging identical ones
    std::vector<Image> unique_frames(const std::vector<Image> &frames)
    {
        std::vector<Image> out;
        for (const auto &f : frames)
        {
            if (out.empty() || out.back().data != f.data)
            {
                out.push_back(f);
            }
        }
        return out;
    }

    void run(const char *name, std::vector<Image> frames, int max_error, size_t expect_frames)
    {
        printf("• %s\n", name);
        std::string path = std::string("/tmp/gifrec-test-") + name + ".gif";
        if (const char *dir = getenv("TEST_OUT"))
        {
            path = std::string(dir) + "/" + name + ".gif";
        }
        GIFREC_CHECK(encode(path, frames, 10), "encoding failed");
        Decoded d;
        std::string err;
        GIFREC_CHECK(decode_gif(read_file(path), d, err), "decode failed: %s", err.c_str());
        GIFREC_CHECK(d.loops == 0, "expected infinite loop, got %d", d.loops);
        GIFREC_CHECK(d.width == frames[0].width && d.height == frames[0].height, "size mismatch");
        auto uniq = unique_frames(frames);
        GIFREC_CHECK(d.frames.size() == expect_frames, "expected %zu frames, got %zu", expect_frames, d.frames.size());
        int worst = 0;
        for (size_t i = 0; i < d.frames.size(); ++i)
        {
            for (int y = 0; y < d.height; ++y)
            {
                for (int x = 0; x < d.width; ++x)
                {
                    uint32_t a = d.frames[i][size_t(y) * d.width + x], b = rgb_of(uniq[i], x, y);
                    for (int s = 0; s < 24; s += 8)
                    {
                        worst = std::max(worst, std::abs(int(a >> s & 0xFF) - int(b >> s & 0xFF)));
                    }
                }
            }
        }
        GIFREC_CHECK(worst <= max_error, "max channel error %d > %d", worst, max_error);
        int total = 0;
        for (int dl : d.delays)
        {
            total += dl;
        }
        printf("  ok: %zu frames, max error %d, %d cs total, %zu bytes\n", d.frames.size(), worst, total, read_file(path).size());
    }
}

int main()
{
    // few colours -> exact palette, moving box -> delta frames
    {
        std::vector<Image> frames;
        for (int i = 0; i < 6; ++i)
        {
            frames.push_back(make_frame(160, 100, i * 100, [](int x, int y, int frame) -> uint32_t
            {
                if (x >= 10 + frame * 20 && x < 40 + frame * 20 && y >= 30 && y < 60)
                {
                    return 0xE5484D;
                }
                return ((x / 16 + y / 16) % 2) ? 0x2B2B30 : 0xF1F1F4;
            }, i));
        }
        frames.push_back(frames.back()); // duplicate: must be merged
        frames.back().timestamp_ms = 600;
        run("exact", frames, 0, 6);
    }
    // smooth gradient with thousands of colours -> median cut
    {
        std::vector<Image> frames;
        for (int i = 0; i < 3; ++i)
        {
            frames.push_back(make_frame(256, 128, i * 100, [](int x, int y, int frame) -> uint32_t { return uint32_t((x + frame * 7) & 0xFF) << 16 | uint32_t(y * 2 & 0xFF) << 8 | uint32_t((x + y) / 2); }, i));
        }
        run("gradient", frames, 40, 3);
    }
    // noise from 200 colours on a large frame: long lzw streams, dictionary resets
    {
        static std::vector<uint32_t> palette;
        std::mt19937 rng(42);
        for (int i = 0; i < 200; ++i)
        {
            palette.push_back(rng() & 0xFFFFFF);
        }
        static std::vector<int> noise(640 * 480 * 2);
        for (int &n : noise)
        {
            n = int(rng() % 200);
        }
        std::vector<Image> frames;
        for (int i = 0; i < 2; ++i)
        {
            frames.push_back(make_frame(640, 480, i * 100, [](int x, int y, int frame) -> uint32_t { return palette[noise[size_t(frame) * 640 * 480 + y * 640 + x]]; }, i));
        }
        run("noise", frames, 0, 2);
    }
    // single 1x1 frame
    {
        std::vector<Image> frames{make_frame(1, 1, 0, [](int, int, int) -> uint32_t { return 0x123456; }, 0)};
        run("tiny", frames, 0, 1);
    }

    if (g_failures)
    {
        printf("\n%d test(s) FAILED\n", g_failures);
        return 1;
    }
    printf("\nall GIF tests passed\n");
    return 0;
}
