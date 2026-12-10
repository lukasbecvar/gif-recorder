#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct stbtt_fontinfo;

// a TrueType font with a small glyph cache; all sizes are in physical pixels
class UiFont
{
    public:
        struct Glyph
        {
            int w = 0, h = 0;       // bitmap size
            int xoff = 0, yoff = 0; // offset of the bitmap from the pen position
            float advance = 0;      // horizontal advance
            std::vector<uint8_t> bitmap;
        };

        UiFont(const uint8_t *data, size_t size);
        ~UiFont();
        UiFont(const UiFont &) = delete;
        UiFont &operator=(const UiFont &) = delete;

        bool valid() const { return valid_; }

        // subpixel: 0..3, quarter-pixel horizontal offset
        const Glyph &glyph(uint32_t codepoint, float px, int subpixel);
        float kerning(uint32_t a, uint32_t b, float px) const;
        float ascent(float px) const;
        float descent(float px) const; // negative
        float measure(std::string_view utf8, float px);

        static UiFont &regular();
        static UiFont &bold();

    private:
        std::unique_ptr<stbtt_fontinfo> info_;
        bool valid_ = false;
        int ascent_ = 0, descent_ = 0, line_gap_ = 0;
        std::unordered_map<uint64_t, Glyph> cache_;
};

// decodes one UTF-8 code point and advances i; returns U+FFFD on bad input
uint32_t utf8_next(std::string_view s, size_t &i);
