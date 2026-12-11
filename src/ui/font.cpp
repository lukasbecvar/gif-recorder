#include "ui/font.hpp"
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "stb/stb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#include <cmath>

extern "C"
{
    extern const uint8_t gifrec_font_regular[];
    extern const uint8_t gifrec_font_regular_end[];
    extern const uint8_t gifrec_font_bold[];
    extern const uint8_t gifrec_font_bold_end[];
}

UiFont::UiFont(const uint8_t *data, size_t size): info_(std::make_unique<stbtt_fontinfo>())
{
    (void)size;
    int offset = stbtt_GetFontOffsetForIndex(data, 0);
    valid_ = offset >= 0 && stbtt_InitFont(info_.get(), data, offset);
    if (valid_)
    {
        stbtt_GetFontVMetrics(info_.get(), &ascent_, &descent_, &line_gap_);
    }
}

UiFont::~UiFont() = default;

UiFont &UiFont::regular()
{
    static UiFont f(gifrec_font_regular, gifrec_font_regular_end - gifrec_font_regular);
    return f;
}

UiFont &UiFont::bold()
{
    static UiFont f(gifrec_font_bold, gifrec_font_bold_end - gifrec_font_bold);
    return f;
}

float UiFont::ascent(float px) const
{
    return valid_ ? ascent_ * stbtt_ScaleForPixelHeight(info_.get(), px) : px * 0.8f;
}

float UiFont::descent(float px) const
{
    return valid_ ? descent_ * stbtt_ScaleForPixelHeight(info_.get(), px) : -px * 0.2f;
}

const UiFont::Glyph &UiFont::glyph(uint32_t cp, float px, int subpixel)
{
    uint64_t key = (uint64_t(cp) << 32) | (uint64_t(uint32_t(std::lround(px * 16))) << 2) | (subpixel & 3);
    auto it = cache_.find(key);
    if (it != cache_.end())
    {
        return it->second;
    }

    Glyph g;
    if (valid_)
    {
        float scale = stbtt_ScaleForPixelHeight(info_.get(), px);
        float shift = (subpixel & 3) * 0.25f;
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(info_.get(), int(cp), &adv, &lsb);
        g.advance = adv * scale;
        int x0, y0, x1, y1;
        stbtt_GetCodepointBitmapBoxSubpixel(info_.get(), int(cp), scale, scale, shift, 0, &x0, &y0, &x1, &y1);
        g.w = x1 - x0;
        g.h = y1 - y0;
        g.xoff = x0;
        g.yoff = y0;
        if (g.w > 0 && g.h > 0)
        {
            g.bitmap.resize(size_t(g.w) * g.h);
            stbtt_MakeCodepointBitmapSubpixel(info_.get(), g.bitmap.data(), g.w, g.h, g.w, scale, scale, shift, 0, int(cp));
        }
        else
        {
            g.w = g.h = 0;
        }
    }
    return cache_.emplace(key, std::move(g)).first->second;
}

float UiFont::kerning(uint32_t a, uint32_t b, float px) const
{
    if (!valid_)
    {
        return 0;
    }
    return stbtt_GetCodepointKernAdvance(info_.get(), int(a), int(b)) * stbtt_ScaleForPixelHeight(info_.get(), px);
}

float UiFont::measure(std::string_view s, float px)
{
    float w = 0;
    uint32_t prev = 0;
    for (size_t i = 0; i < s.size();)
    {
        uint32_t cp = utf8_next(s, i);
        if (prev)
        {
            w += kerning(prev, cp, px);
        }
        w += glyph(cp, px, 0).advance;
        prev = cp;
    }
    return w;
}

uint32_t utf8_next(std::string_view s, size_t &i)
{
    unsigned char c = static_cast<unsigned char>(s[i++]);
    if (c < 0x80)
    {
        return c;
    }
    int extra = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : (c >= 0xC0) ? 1 : -1;
    if (extra < 0)
    {
        return 0xFFFD;
    }
    uint32_t cp = c & (0x3F >> extra);
    for (int k = 0; k < extra; ++k)
    {
        if (i >= s.size() || (static_cast<unsigned char>(s[i]) & 0xC0) != 0x80)
        {
            return 0xFFFD;
        }
        cp = (cp << 6) | (static_cast<unsigned char>(s[i++]) & 0x3F);
    }
    return cp;
}
