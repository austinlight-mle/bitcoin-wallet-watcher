#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "ui_theme.h"

#include <algorithm>
#include <cmath>

namespace ui {

using namespace Gdiplus;

std::wstring U(const std::string& utf8) {
    if (utf8.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), out.data(), n);
    return out;
}

static std::unique_ptr<Font> MakeFont(const FontFamily* family, float px, int style) {
    return std::make_unique<Font>(family, px, style, UnitPixel);
}

void Fonts::Init(int newDpi) {
    dpi = newDpi;
    scale = dpi / 96.0f;
    sans = std::make_unique<FontFamily>(L"Segoe UI");
    std::unique_ptr<FontFamily> semiTry = std::make_unique<FontFamily>(L"Segoe UI Semibold");
    semiFallbackActive = !semiTry->IsAvailable();
    if (!semiFallbackActive)
        semi = std::move(semiTry);
    else
        semi = std::make_unique<FontFamily>(L"Segoe UI");
    mono = std::make_unique<FontFamily>(L"Consolas");
    auto px = [&](float v) { return v * scale; };
    int semiStyle = semiFallbackActive ? FontStyleBold : FontStyleRegular;
    // Compact sizes for the desktop app; dialogs still read comfortably at these values.
    logo = MakeFont(sans.get(), px(21), FontStyleBold);
    title = MakeFont(semi.get(), px(19), semiStyle);
    dialogTitle = MakeFont(semi.get(), px(21), semiStyle);
    h2 = MakeFont(semi.get(), px(14), semiStyle);
    h3 = MakeFont(semi.get(), px(13), semiStyle);
    big = MakeFont(semi.get(), px(20), semiStyle);
    body = MakeFont(sans.get(), px(12.5f), FontStyleRegular);
    bodyBold = MakeFont(semi.get(), px(12.5f), semiStyle);
    button = MakeFont(semi.get(), px(12), semiStyle);
    smallFont = MakeFont(sans.get(), px(11), FontStyleRegular);
    smallBoldFont = MakeFont(semi.get(), px(11), semiStyle);
    tiny = MakeFont(sans.get(), px(10.5f), FontStyleRegular);
    label = MakeFont(semi.get(), px(9.5f), semiStyle);
    pill = MakeFont(semi.get(), px(10.5f), semiStyle);
    cardValue = MakeFont(semi.get(), px(19), semiStyle);
    cardValueSmall = MakeFont(semi.get(), px(15), semiStyle);
    addr = MakeFont(mono.get(), px(11.5f), FontStyleRegular);
    monoSmall = MakeFont(mono.get(), px(10.5f), FontStyleRegular);
    logText = MakeFont(sans.get(), px(11.5f), FontStyleRegular);
    inputLabel = MakeFont(semi.get(), px(11.5f), semiStyle);
}

void PrepareGraphics(Graphics& g) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
    g.SetCompositingQuality(CompositingQualityHighQuality);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
}

void MakeRoundRect(GraphicsPath& path, const RectF& r, float radius) {
    path.Reset();
    float d = std::min(radius * 2.0f, std::min(r.Width, r.Height));
    if (d <= 0.01f) {
        path.AddRectangle(r);
        return;
    }
    path.AddArc(r.X, r.Y, d, d, 180, 90);
    path.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    path.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    path.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    path.CloseFigure();
}

void FillRoundRect(Graphics& g, const RectF& r, float radius, const Color& c) {
    GraphicsPath p(FillModeWinding);
    MakeRoundRect(p, r, radius);
    SolidBrush b(c);
    g.FillPath(&b, &p);
}

void StrokeRoundRect(Graphics& g, const RectF& r, float radius, const Color& c, float width) {
    GraphicsPath p(FillModeWinding);
    MakeRoundRect(p, r, radius);
    Pen pen(c, width);
    g.DrawPath(&pen, &p);
}

void FillCircle(Graphics& g, float cx, float cy, float radius, const Color& c) {
    SolidBrush b(c);
    g.FillEllipse(&b, cx - radius, cy - radius, radius * 2, radius * 2);
}

void StrokeLine(Graphics& g, float x1, float y1, float x2, float y2, const Color& c, float width) {
    Pen pen(c, width);
    pen.SetStartCap(LineCapRound);
    pen.SetEndCap(LineCapRound);
    g.DrawLine(&pen, x1, y1, x2, y2);
}

float MeasureText(Graphics& g, const std::wstring& text, const Font& font) {
    if (text.empty()) return 0.0f;
    StringFormat fmt(StringFormat::GenericTypographic());
    fmt.SetFormatFlags(fmt.GetFormatFlags() | StringFormatFlagsMeasureTrailingSpaces | StringFormatFlagsNoWrap);
    RectF layout(0, 0, 100000.0f, 10000.0f);
    RectF bound;
    g.MeasureString(text.c_str(), (INT)text.size(), &font, layout, &fmt, &bound);
    return bound.Width;
}

void DrawTextG(Graphics& g, const std::wstring& text, const Font& font, const RectF& rect, const Color& color,
              StringAlignment hAlign, StringAlignment vAlign, bool ellipsis, bool wrap) {
    if (text.empty()) return;
    StringFormat fmt;
    fmt.SetAlignment(hAlign);
    fmt.SetLineAlignment(vAlign);
    fmt.SetHotkeyPrefix(HotkeyPrefixNone);
    if (wrap) {
        fmt.SetFormatFlags(0);
        fmt.SetTrimming(StringTrimmingNone);
    } else {
        fmt.SetFormatFlags(StringFormatFlagsNoWrap | StringFormatFlagsLineLimit);
        fmt.SetTrimming(ellipsis ? StringTrimmingEllipsisCharacter : StringTrimmingNone);
    }
    SolidBrush brush(color);
    g.DrawString(text.c_str(), (INT)text.size(), &font, rect, &fmt, &brush);
}

float DrawPill(Graphics& g, float x, float centerY, const std::wstring& text, const Font& font, const Color& bg,
               const Color& fg, float height, float padH) {
    float tw = MeasureText(g, text, font);
    float w = tw + padH * 2.0f;
    RectF r(x, centerY - height * 0.5f, w, height);
    FillRoundRect(g, r, height * 0.5f, bg);
    RectF tr(r.X, r.Y - 0.5f, r.Width, r.Height);
    DrawTextG(g, text, font, tr, fg, StringAlignmentCenter, StringAlignmentCenter, false);
    return w;
}

void DrawGlyph(Graphics& g, Glyph glyph, const RectF& box, const Color& color, float stroke) {
    if (glyph == Glyph::None) return;
    float cx = box.X + box.Width * 0.5f;
    float cy = box.Y + box.Height * 0.5f;
    float s = std::min(box.Width, box.Height);
    Pen pen(color, stroke);
    pen.SetStartCap(LineCapRound);
    pen.SetEndCap(LineCapRound);
    pen.SetLineJoin(LineJoinRound);
    SolidBrush brush(color);
    switch (glyph) {
        case Glyph::Play: {
            PointF pts[3] = {{cx - s * 0.24f, cy - s * 0.32f}, {cx + s * 0.34f, cy}, {cx - s * 0.24f, cy + s * 0.32f}};
            g.FillPolygon(&brush, pts, 3);
            break;
        }
        case Glyph::Stop: {
            float h = s * 0.23f;
            g.FillRectangle(&brush, cx - h, cy - h, h * 2, h * 2);
            break;
        }
        case Glyph::Import: {
            g.DrawLine(&pen, cx, cy - s * 0.36f, cx, cy + s * 0.12f);
            g.DrawLine(&pen, cx - s * 0.22f, cy - s * 0.08f, cx, cy + s * 0.14f);
            g.DrawLine(&pen, cx + s * 0.22f, cy - s * 0.08f, cx, cy + s * 0.14f);
            g.DrawLine(&pen, cx - s * 0.34f, cy + s * 0.34f, cx + s * 0.34f, cy + s * 0.34f);
            break;
        }
        case Glyph::Plus: {
            g.DrawLine(&pen, cx - s * 0.3f, cy, cx + s * 0.3f, cy);
            g.DrawLine(&pen, cx, cy - s * 0.3f, cx, cy + s * 0.3f);
            break;
        }
        case Glyph::Check: {
            g.DrawLine(&pen, cx - s * 0.34f, cy + s * 0.02f, cx - s * 0.10f, cy + s * 0.26f);
            g.DrawLine(&pen, cx - s * 0.10f, cy + s * 0.26f, cx + s * 0.36f, cy - s * 0.26f);
            break;
        }
        default:
            break;
    }
}

void DrawButton(Graphics& g, const RectF& rect, const std::wstring& label, ButtonStyle style, bool hovered,
                bool pressed, bool disabled, const Fonts& fonts, Glyph glyph) {
    Color bg, border, fg;
    bool hasBorder = false;
    switch (style) {
        case ButtonStyle::Primary:
            bg = disabled ? Rgb(0xA7D9BC) : pressed ? Rgb(0x116B3C) : hovered ? Rgb(0x128A48) : col::Green;
            fg = col::White;
            break;
        case ButtonStyle::Danger:
            bg = disabled ? Rgb(0xF0B4B4) : pressed ? Rgb(0x991B1B) : hovered ? Rgb(0xC52222) : col::Red;
            fg = col::White;
            break;
        case ButtonStyle::Secondary:
            bg = disabled ? Rgb(0xF8FAFC) : pressed ? Rgb(0xE2E8F0) : hovered ? Rgb(0xF8FAFC) : col::Surface;
            border = hasBorder = true;
            border = col::BorderStrong;
            fg = disabled ? col::TextMuted : col::Text;
            break;
        case ButtonStyle::Soft:
            bg = disabled ? Rgb(0xF8FAFC) : pressed ? Rgb(0xE0F2E8) : hovered ? Rgb(0xD5F5E1) : col::GreenSoft;
            fg = disabled ? col::TextMuted : col::GreenText;
            break;
        case ButtonStyle::DangerOutline:
            bg = disabled ? Rgb(0xF8FAFC) : pressed ? Rgb(0xFEE2E2) : hovered ? Rgb(0xFEF2F2) : col::Surface;
            border = hasBorder = true;
            border = disabled ? col::Border : Rgb(0xFCA5A5);
            fg = disabled ? col::TextMuted : col::RedDark;
            break;
        case ButtonStyle::Ghost:
        default:
            bg = disabled ? Color(0, 255, 255, 255) : pressed ? Rgb(0xE2E8F0) : hovered ? Rgb(0xF1F5F9) : Color(0, 255, 255, 255);
            fg = disabled ? col::TextMuted : col::TextSecondary;
            break;
    }
    if (disabled && style != ButtonStyle::Ghost) {
        // keep disabled background already chosen
    }
    float radius = std::min(9.0f * fonts.scale, rect.Height * 0.5f);
    if (!(disabled && style == ButtonStyle::Ghost)) FillRoundRect(g, rect, radius, bg);
    if (hasBorder) StrokeRoundRect(g, rect, radius, border, 1.0f);
    if (pressed && !disabled) {
        // subtle pressed shade overlay
        FillRoundRect(g, rect, radius, Color(18, 0, 0, 0));
    }
    float tw = MeasureText(g, label, *fonts.button);
    float glyphSize = glyph == Glyph::None ? 0.0f : fonts.P(13.0f);
    float gap = glyph == Glyph::None ? 0.0f : fonts.P(7.0f);
    float contentW = tw + (glyph == Glyph::None ? 0.0f : glyphSize + gap);
    float startX = rect.X + (rect.Width - contentW) * 0.5f;
    float cy = rect.Y + rect.Height * 0.5f;
    if (glyph != Glyph::None) {
        RectF gb(startX, cy - glyphSize * 0.5f, glyphSize, glyphSize);
        DrawGlyph(g, glyph, gb, fg, std::max(1.6f, fonts.P(1.7f)));
        startX += glyphSize + gap;
    }
    RectF tr(startX, rect.Y - fonts.P(0.5f), tw + fonts.P(6.0f), rect.Height);
    DrawTextG(g, label, *fonts.button, tr, fg, StringAlignmentNear, StringAlignmentCenter, false);
}

}  // namespace ui
