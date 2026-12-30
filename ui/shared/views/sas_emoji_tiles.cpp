#include "views/sas_emoji_tiles.h"

#include "tk/i18n.h"
#include "tk/theme.h"

#include <algorithm>
#include <string>

namespace tesseract::views
{

namespace
{

// The 64 names of the specification's SAS emoji, as the SDK reports them.
[[maybe_unused]] constexpr const char* kSasEmojiNames[] = {
    tk::N_("Dog"),       tk::N_("Cat"),        tk::N_("Lion"),      tk::N_("Horse"),
    tk::N_("Unicorn"),   tk::N_("Pig"),        tk::N_("Elephant"),  tk::N_("Rabbit"),
    tk::N_("Panda"),     tk::N_("Rooster"),    tk::N_("Penguin"),   tk::N_("Turtle"),
    tk::N_("Fish"),      tk::N_("Octopus"),    tk::N_("Butterfly"), tk::N_("Flower"),
    tk::N_("Tree"),      tk::N_("Cactus"),     tk::N_("Mushroom"),  tk::N_("Globe"),
    tk::N_("Moon"),      tk::N_("Cloud"),      tk::N_("Fire"),      tk::N_("Banana"),
    tk::N_("Apple"),     tk::N_("Strawberry"), tk::N_("Corn"),      tk::N_("Pizza"),
    tk::N_("Cake"),      tk::N_("Heart"),      tk::N_("Smiley"),    tk::N_("Robot"),
    tk::N_("Hat"),       tk::N_("Glasses"),    tk::N_("Spanner"),   tk::N_("Santa"),
    tk::N_("Thumbs Up"), tk::N_("Umbrella"),   tk::N_("Hourglass"), tk::N_("Clock"),
    tk::N_("Gift"),      tk::N_("Light Bulb"), tk::N_("Book"),      tk::N_("Pencil"),
    tk::N_("Paperclip"), tk::N_("Scissors"),   tk::N_("Lock"),      tk::N_("Key"),
    tk::N_("Hammer"),    tk::N_("Telephone"),  tk::N_("Flag"),      tk::N_("Train"),
    tk::N_("Bicycle"),   tk::N_("Aeroplane"),  tk::N_("Rocket"),    tk::N_("Trophy"),
    tk::N_("Ball"),      tk::N_("Guitar"),     tk::N_("Trumpet"),   tk::N_("Bell"),
    tk::N_("Anchor"),    tk::N_("Headphones"), tk::N_("Folder"),    tk::N_("Pin"),
};

constexpr int kColumns = 4;
constexpr float kTileH = 72.0f;
constexpr float kTileGap = 8.0f;
constexpr float kGlyphH = 46.0f;
constexpr float kTileRadius = 6.0f;
constexpr float kDecimalH = 56.0f;
} // namespace

float sas_decimal_row_height()
{
    return kDecimalH;
}

void paint_sas_decimal_row(tk::PaintCtx& ctx, tk::Rect area,
                           const std::array<uint16_t, 3>& decimals)
{
    const auto& pal = ctx.theme.palette;
    const int n = static_cast<int>(decimals.size());
    const float tile_w = (area.w - kTileGap * (n - 1)) / n;

    tk::TextStyle st;
    st.role = tk::FontRole::Title;
    st.monospace = true; // equal-width digits, easier to compare

    for (int i = 0; i < n; ++i)
    {
        tk::Rect r{area.x + i * (tile_w + kTileGap), area.y, tile_w, kDecimalH};
        ctx.canvas.fill_rounded_rect(r, kTileRadius, pal.bg);
        ctx.canvas.stroke_rounded_rect(r, kTileRadius, pal.border, 1.0f);
        if (auto lo = ctx.factory.build_text(std::to_string(decimals[i]), st))
        {
            const tk::Size sz = lo->measure();
            ctx.canvas.draw_text(*lo, {r.x + (r.w - sz.w) * 0.5f, r.y + (r.h - sz.h) * 0.5f},
                                 pal.text_primary);
        }
    }
}

float sas_emoji_grid_height()
{
    return 2.0f * kTileH + kTileGap;
}

void paint_sas_emoji_grid(tk::PaintCtx& ctx, tk::Rect area,
                          const std::vector<VerificationEmoji>& emojis)
{
    const auto& pal = ctx.theme.palette;
    const float tile_w = (area.w - kTileGap * (kColumns - 1)) / kColumns;

    tk::TextStyle glyph_style;
    glyph_style.role = tk::FontRole::BigEmoji;

    tk::TextStyle caption_style;
    caption_style.role = tk::FontRole::Small;
    caption_style.trim = tk::TextTrim::Ellipsis;
    caption_style.max_width = tile_w - 8.0f;

    const int count = static_cast<int>(emojis.size());
    for (int i = 0; i < count; ++i)
    {
        const int row = i / kColumns;
        const int col = i % kColumns;
        // Centre a short last row under the full one.
        const int in_row = std::min(kColumns, count - row * kColumns);
        const float row_w = in_row * tile_w + (in_row - 1) * kTileGap;
        const float x0 = area.x + (area.w - row_w) * 0.5f;
        tk::Rect r{x0 + col * (tile_w + kTileGap), area.y + row * (kTileH + kTileGap), tile_w,
                   kTileH};

        ctx.canvas.fill_rounded_rect(r, kTileRadius, pal.bg);
        ctx.canvas.stroke_rounded_rect(r, kTileRadius, pal.border, 1.0f);

        if (auto lo = ctx.factory.build_text(emojis[i].symbol, glyph_style))
        {
            const tk::Size sz = lo->measure();
            ctx.canvas.draw_text(*lo,
                                 {r.x + (r.w - sz.w) * 0.5f, r.y + (kGlyphH - sz.h) * 0.5f + 2.0f},
                                 pal.text_primary);
        }
        if (auto lo = ctx.factory.build_text(tk::tr(emojis[i].description.c_str()), caption_style))
        {
            const tk::Size sz = lo->measure();
            ctx.canvas.draw_text(
                *lo, {r.x + (r.w - sz.w) * 0.5f, r.y + kGlyphH + (r.h - kGlyphH - sz.h) * 0.5f},
                pal.text_secondary);
        }
    }
}

} // namespace tesseract::views
