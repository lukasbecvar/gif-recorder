// native animated GIF encoder.
//
//  * every frame gets its own 256 colour palette (median cut, or the exact
//    colours when there are few enough of them - typical for UI recordings)
//  * only the bounding box of pixels that changed since the previous frame is
//    stored; unchanged pixels inside the box become transparent, which keeps
//    files small and avoids palette flicker on static content
//  * identical consecutive frames are merged by extending the frame delay

#include "encode/encoder.hpp"
#include "util.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace
{
    constexpr int kTransparent = 255; // palette index reserved for "unchanged"

    struct Rgb
    {
        uint8_t r, g, b;
    };

    inline uint32_t pack(uint8_t r, uint8_t g, uint8_t b)
    {
        return (uint32_t)r << 16 | (uint32_t)g << 8 | b;
    }

    // ---------------------------------------------------------------------------
    // Median cut quantiser on a 6-6-6 bit histogram
    // ---------------------------------------------------------------------------
    class Quantizer
    {
        public:
            // colors: packed 0xRRGGBB values to build a palette for
            std::vector<Rgb> build(const std::vector<uint32_t> &colors, int max_colors)
            {
                // 1. exact palette if the colours fit
                exact_.clear();
                for (uint32_t c : colors)
                {
                    if (exact_.size() > (size_t)max_colors)
                    {
                        break;
                    }
                    exact_.emplace(c, 0);
                }
                if (exact_.size() <= (size_t)max_colors)
                {
                    std::vector<Rgb> pal;
                    pal.reserve(exact_.size());
                    for (auto &[c, _] : exact_)
                        pal.push_back({(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c});
                    return pal;
                }

                // 2. histogram
                hist_.assign(1 << 18, Bin{});
                for (uint32_t c : colors)
                {
                    uint32_t r = c >> 16 & 0xFF, g = c >> 8 & 0xFF, b = c & 0xFF;
                    Bin &bin = hist_[(r >> 2) << 12 | (g >> 2) << 6 | (b >> 2)];
                    bin.count++;
                    bin.r += r;
                    bin.g += g;
                    bin.b += b;
                }
                entries_.clear();
                for (uint32_t i = 0; i < hist_.size(); i++)
                    if (hist_[i].count)
                    {
                        entries_.push_back(i);
                    }

                // 3. split boxes
                struct Box
                {
                    size_t begin, end;
                    uint64_t weight;
                    int axis, range;
                };

                auto describe = [&](size_t begin, size_t end)
                {
                    int lo[3] = {63, 63, 63}, hi[3] = {0, 0, 0};
                    uint64_t w = 0;
                    for (size_t i = begin; i < end; i++)
                    {
                        uint32_t e = entries_[i];
                        int v[3] = {(int)(e >> 12 & 63), (int)(e >> 6 & 63), (int)(e & 63)};
                        for (int k = 0; k < 3; k++)
                        {
                            lo[k] = std::min(lo[k], v[k]);
                            hi[k] = std::max(hi[k], v[k]);
                        }
                        w += hist_[e].count;
                    }
                    // perceptual-ish weighting: green matters most, blue least
                    int rr = (hi[0] - lo[0]) * 3, rg = (hi[1] - lo[1]) * 4, rb = (hi[2] - lo[2]) * 2;
                    int axis = rg >= rr && rg >= rb ? 1 : (rr >= rb ? 0 : 2);
                    return Box{begin, end, w, axis, std::max({rr, rg, rb})};
                };

                std::vector<Box> boxes{describe(0, entries_.size())};
                while ((int)boxes.size() < max_colors)
                {
                    // pick the box with the largest (range * sqrt-ish weight)
                    int best = -1;
                    double best_score = 0;
                    for (size_t i = 0; i < boxes.size(); i++)
                    {
                        if (boxes[i].end - boxes[i].begin < 2)
                        {
                            continue;
                        }
                        double score = boxes[i].range * std::sqrt((double)boxes[i].weight);
                        if (score > best_score)
                        {
                            best_score = score;
                            best = (int)i;
                        }
                    }
                    if (best < 0)
                    {
                        break;
                    }
                    Box box = boxes[best];
                    int shift = box.axis == 0 ? 12 : box.axis == 1 ? 6 : 0;
                    std::sort(entries_.begin() + box.begin, entries_.begin() + box.end, [shift](uint32_t a, uint32_t b) { return (a >> shift & 63) < (b >> shift & 63); });
                    uint64_t half = box.weight / 2, acc = 0;
                    size_t mid = box.begin;
                    for (; mid < box.end - 1; mid++)
                    {
                        acc += hist_[entries_[mid]].count;
                        if (acc >= half)
                        {
                            mid++;
                            break;
                        }
                    }
                    mid = std::clamp(mid, box.begin + 1, box.end - 1);
                    boxes[best] = describe(box.begin, mid);
                    boxes.push_back(describe(mid, box.end));
                }

                std::vector<Rgb> pal;
                pal.reserve(boxes.size());
                for (auto &box : boxes)
                {
                    uint64_t n = 0, r = 0, g = 0, b = 0;
                    for (size_t i = box.begin; i < box.end; i++)
                    {
                        const Bin &bin = hist_[entries_[i]];
                        n += bin.count;
                        r += bin.r;
                        g += bin.g;
                        b += bin.b;
                    }
                    if (!n)
                    {
                        continue;
                    }
                    pal.push_back({(uint8_t)((r + n / 2) / n), (uint8_t)((g + n / 2) / n), (uint8_t)((b + n / 2) / n)});
                }
                return pal;
            }

        private:
            struct Bin
            {
                uint32_t count = 0;
                uint64_t r = 0, g = 0, b = 0;
            };

            std::vector<Bin> hist_;
            std::vector<uint32_t> entries_;
            std::unordered_map<uint32_t, int> exact_;
    };

    // maps colours to the nearest palette entry, with a per-palette cache
    class Mapper
    {
        public:
            void reset(const std::vector<Rgb> &pal)
            {
                pal_ = &pal;
                exact_.clear();
                if (pal.size() <= 255)
                {
                    for (size_t i = 0; i < pal.size(); i++)
                        exact_.emplace(pack(pal[i].r, pal[i].g, pal[i].b), (uint8_t)i);
                }
                cache_.assign(1 << 18, -1);
            }

            uint8_t map(uint32_t c)
            {
                auto it = exact_.find(c);
                if (it != exact_.end())
                {
                    return it->second;
                }
                uint32_t r = c >> 16 & 0xFF, g = c >> 8 & 0xFF, b = c & 0xFF;
                uint32_t key = (r >> 2) << 12 | (g >> 2) << 6 | (b >> 2);
                int16_t &slot = cache_[key];
                if (slot >= 0)
                {
                    return (uint8_t)slot;
                }
                int best = 0, best_d = INT32_MAX;
                const auto &pal = *pal_;
                for (size_t i = 0; i < pal.size(); i++)
                {
                    int dr = (int)pal[i].r - (int)r, dg = (int)pal[i].g - (int)g, db = (int)pal[i].b - (int)b;
                    int d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
                    if (d < best_d)
                    {
                        best_d = d;
                        best = (int)i;
                    }
                }
                slot = (int16_t)best;
                return (uint8_t)best;
            }

        private:
            const std::vector<Rgb> *pal_ = nullptr;
            std::unordered_map<uint32_t, uint8_t> exact_;
            std::vector<int16_t> cache_;
    };

    // ---------------------------------------------------------------------------
    // LZW (GIF flavour)
    // ---------------------------------------------------------------------------
    class LzwWriter
    {
        public:
            void encode(const uint8_t *idx, size_t n, int min_code_size, std::vector<uint8_t> &out)
            {
                out_ = &out;
                block_.clear();
                bits_ = 0;
                nbits_ = 0;
                const int clear = 1 << min_code_size;
                const int eoi = clear + 1;
                int code_size = min_code_size + 1;
                int max_code = eoi;
                dict_.assign(4096 * 256, 0);

                out.push_back((uint8_t)min_code_size);
                write_code(clear, code_size);

                int cur = -1;
                for (size_t i = 0; i < n; i++)
                {
                    uint8_t k = idx[i];
                    if (cur < 0)
                    {
                        cur = k;
                        continue;
                    }
                    uint16_t &next = dict_[(size_t)cur * 256 + k];
                    if (next)
                    {
                        cur = next;
                        continue;
                    }
                    write_code(cur, code_size);
                    next = (uint16_t)++max_code;
                    if (max_code >= (1 << code_size))
                    {
                        code_size++;
                    }
                    if (max_code == 4095)
                    {
                        write_code(clear, code_size);
                        std::fill(dict_.begin(), dict_.end(), 0);
                        code_size = min_code_size + 1;
                        max_code = eoi;
                    }
                    cur = k;
                }
                if (cur >= 0)
                {
                    write_code(cur, code_size);
                }
                write_code(eoi, code_size);
                if (nbits_ > 0)
                {
                    push_byte((uint8_t)(bits_ & 0xFF));
                }
                flush_block();
                out.push_back(0); // block terminator
            }

        private:
            void write_code(int code, int size)
            {
                bits_ |= (uint32_t)code << nbits_;
                nbits_ += size;
                while (nbits_ >= 8)
                {
                    push_byte((uint8_t)(bits_ & 0xFF));
                    bits_ >>= 8;
                    nbits_ -= 8;
                }
            }

            void push_byte(uint8_t b)
            {
                block_.push_back(b);
                if (block_.size() == 255)
                {
                    flush_block();
                }
            }

            void flush_block()
            {
                if (block_.empty())
                {
                    return;
                }
                out_->push_back((uint8_t)block_.size());
                out_->insert(out_->end(), block_.begin(), block_.end());
                block_.clear();
            }

            std::vector<uint8_t> *out_ = nullptr;
            std::vector<uint8_t> block_;
            std::vector<uint16_t> dict_;
            uint32_t bits_ = 0;
            int nbits_ = 0;
    };

    // ---------------------------------------------------------------------------
    // Encoder
    // ---------------------------------------------------------------------------
    class GifEncoder final : public Encoder
    {
        public:
            ~GifEncoder() override { abort(); }

            bool open(const std::string &path, int w, int h, int fps, std::string &error) override
            {
                file_ = fopen(path.c_str(), "wb");
                if (!file_)
                {
                    error = strprintf("Cannot create %s: %s", path.c_str(), strerror(errno));
                    return false;
                }
                w_ = std::min(w, 65535);
                h_ = std::min(h, 65535);
                default_delay_ms_ = 1000 / std::max(1, fps);
                prev_.assign((size_t)w_ * h_, 0);

                std::vector<uint8_t> hdr = {'G', 'I', 'F', '8', '9', 'a'};
                put16(hdr, w_);
                put16(hdr, h_);
                hdr.insert(hdr.end(), {0x00, 0x00, 0x00}); // no global colour table
                // NETSCAPE2.0 application extension: loop forever
                const char *app = "NETSCAPE2.0";
                hdr.insert(hdr.end(), {0x21, 0xFF, 0x0B});
                hdr.insert(hdr.end(), app, app + 11);
                hdr.insert(hdr.end(), {0x03, 0x01, 0x00, 0x00, 0x00});
                return write(hdr, error);
            }

            bool add_frame(const Image &img, std::string &error) override
            {
                if (img.width != w_ || img.height != h_)
                {
                    error = "Frame size changed during recording";
                    return false;
                }
                std::vector<uint32_t> cur((size_t)w_ * h_);
                const uint8_t *p = img.data.data();
                for (size_t i = 0; i < cur.size(); i++, p += 4)
                    cur[i] = pack(p[2], p[1], p[0]);

                last_seen_ts_ = img.timestamp_ms;
                if (has_pending_)
                {
                    if (cur == pending_)
                    {
                        return true; // identical: just extends the delay
                    }
                    if (img.timestamp_ms - pending_ts_ < 20)
                    {
                        // GIF can't show frames shorter than 20 ms reliably: replace
                        pending_.swap(cur);
                        return true;
                    }
                    if (!write_frame(pending_, img.timestamp_ms, error))
                    {
                        return false;
                    }
                }
                pending_.swap(cur);
                pending_ts_ = img.timestamp_ms;
                has_pending_ = true;
                return true;
            }

            bool finish(std::string &error) override
            {
                if (!file_)
                {
                    return false;
                }
                bool ok = true;
                if (has_pending_)
                {
                    ok = write_frame(pending_, std::max(pending_ts_, last_seen_ts_) + default_delay_ms_, error);
                }
                if (ok)
                {
                    std::vector<uint8_t> trailer = {0x3B};
                    ok = write(trailer, error);
                }
                if (fclose(file_) != 0 && ok)
                {
                    error = strprintf("Write error: %s", strerror(errno));
                    ok = false;
                }
                file_ = nullptr;
                return ok;
            }

            void abort() override
            {
                if (file_)
                {
                    fclose(file_);
                }
                file_ = nullptr;
            }

        private:
            static void put16(std::vector<uint8_t> &v, int x)
            {
                v.push_back((uint8_t)(x & 0xFF));
                v.push_back((uint8_t)(x >> 8 & 0xFF));
            }

            bool write(const std::vector<uint8_t> &v, std::string &error)
            {
                if (fwrite(v.data(), 1, v.size(), file_) != v.size())
                {
                    error = strprintf("Write error: %s", strerror(errno));
                    return false;
                }
                return true;
            }

            // writes `frame`, displayed until `end_ts` (ms since start)
            bool write_frame(const std::vector<uint32_t> &frame, int64_t end_ts, std::string &error)
            {
                // delay in centiseconds, accumulated so rounding errors don't drift
                int64_t end_cs = (end_ts + 5) / 10;
                int delay = (int)std::clamp<int64_t>(end_cs - written_cs_, 2, 65535);
                written_cs_ += delay;

                // bounding box of the changes
                int x0 = 0, y0 = 0, x1 = w_, y1 = h_;
                if (!first_)
                {
                    x0 = w_;
                    y0 = h_;
                    x1 = -1;
                    y1 = -1;
                    for (int y = 0; y < h_; y++)
                    {
                        const uint32_t *a = frame.data() + (size_t)y * w_;
                        const uint32_t *b = prev_.data() + (size_t)y * w_;
                        if (memcmp(a, b, (size_t)w_ * 4) == 0)
                        {
                            continue;
                        }
                        int l = 0, r = w_ - 1;
                        while (a[l] == b[l])
                            l++;
                        while (a[r] == b[r])
                            r--;
                        x0 = std::min(x0, l);
                        x1 = std::max(x1, r + 1);
                        y0 = std::min(y0, y);
                        y1 = y + 1;
                    }
                    if (x1 < 0)
                    { // nothing changed: 1x1 transparent frame
                        x0 = y0 = 0;
                        x1 = y1 = 1;
                    }
                }
                const int bw = x1 - x0, bh = y1 - y0;

                // palette from the changed pixels
                colors_.clear();
                for (int y = y0; y < y1; y++)
                    for (int x = x0; x < x1; x++)
                    {
                        size_t i = (size_t)y * w_ + x;
                        if (first_ || frame[i] != prev_[i])
                        {
                            colors_.push_back(frame[i]);
                        }
                    }
                const bool transparency = !first_;
                std::vector<Rgb> pal = colors_.empty() ? std::vector<Rgb>{{0, 0, 0}} : quant_.build(colors_, transparency ? 255 : 256);
                mapper_.reset(pal);

                indices_.resize((size_t)bw * bh);
                uint8_t *out = indices_.data();
                for (int y = y0; y < y1; y++)
                    for (int x = x0; x < x1; x++)
                    {
                        size_t i = (size_t)y * w_ + x;
                        if (!first_ && frame[i] == prev_[i])
                        {
                            *out++ = kTransparent;
                        }
                        else
                        {
                            *out++ = mapper_.map(frame[i]);
                            prev_[i] = frame[i];
                        }
                    }

                buf_.clear();
                // graphic control extension
                buf_.insert(buf_.end(), {0x21, 0xF9, 0x04});
                buf_.push_back((uint8_t)((1 << 2) | (transparency ? 1 : 0))); // disposal: keep
                put16(buf_, delay);
                buf_.push_back(transparency ? (uint8_t)kTransparent : 0);
                buf_.push_back(0);
                // image descriptor with a 256 entry local colour table
                buf_.push_back(0x2C);
                put16(buf_, x0);
                put16(buf_, y0);
                put16(buf_, bw);
                put16(buf_, bh);
                buf_.push_back(0x80 | 7);
                for (int i = 0; i < 256; i++)
                {
                    Rgb c = i < (int)pal.size() ? pal[i] : Rgb{0, 0, 0};
                    buf_.insert(buf_.end(), {c.r, c.g, c.b});
                }
                lzw_.encode(indices_.data(), indices_.size(), 8, buf_);
                first_ = false;
                return write(buf_, error);
            }

            FILE *file_ = nullptr;
            int w_ = 0, h_ = 0;
            int default_delay_ms_ = 100;
            bool first_ = true;
            bool has_pending_ = false;
            int64_t pending_ts_ = 0;
            int64_t last_seen_ts_ = 0;
            int64_t written_cs_ = 0;
            std::vector<uint32_t> prev_, pending_, colors_;
            std::vector<uint8_t> indices_, buf_;
            Quantizer quant_;
            Mapper mapper_;
            LzwWriter lzw_;
    };
} // namespace

std::unique_ptr<Encoder> make_gif_encoder()
{
    return std::make_unique<GifEncoder>();
}
