#pragma once

#include <windows.h>
#include <objbase.h>
#include <objidl.h>
#include <propidl.h>
#include <gdiplus.h>

#include <memory>
#include <string>

namespace ui {

inline Gdiplus::Color Rgb(uint32_t hex, BYTE a = 255) {
    return Gdiplus::Color(a, (BYTE)((hex >> 16) & 0xFF), (BYTE)((hex >> 8) & 0xFF), (BYTE)(hex & 0xFF));
}
inline Gdiplus::Color WithAlpha(const Gdiplus::Color& c, BYTE a) {
    return Gdiplus::Color(a, c.GetR(), c.GetG(), c.GetB());
}

namespace col {
inline const Gdiplus::Color Bg = Rgb(0xF3F5F8);
inline const Gdiplus::Color Surface = Rgb(0xFFFFFF);
inline const Gdiplus::Color Border = Rgb(0xE4E8EE);
inline const Gdiplus::Color BorderStrong = Rgb(0xCBD5E1);
inline const Gdiplus::Color Divider = Rgb(0xF1F5F9);
inline const Gdiplus::Color Text = Rgb(0x0F172A);
inline const Gdiplus::Color TextSecondary = Rgb(0x64748B);
inline const Gdiplus::Color TextMuted = Rgb(0x94A3B8);
inline const Gdiplus::Color Accent = Rgb(0xF7931A);
inline const Gdiplus::Color AccentDark = Rgb(0xEA580C);
inline const Gdiplus::Color AccentSoft = Rgb(0xFFF3E0);
inline const Gdiplus::Color Green = Rgb(0x16A34A);
inline const Gdiplus::Color GreenDark = Rgb(0x15803D);
inline const Gdiplus::Color GreenSoft = Rgb(0xDCFCE7);
inline const Gdiplus::Color GreenText = Rgb(0x166534);
inline const Gdiplus::Color Red = Rgb(0xDC2626);
inline const Gdiplus::Color RedDark = Rgb(0xB91C1C);
inline const Gdiplus::Color RedSoft = Rgb(0xFEE2E2);
inline const Gdiplus::Color RedText = Rgb(0xB91C1C);
inline const Gdiplus::Color Amber = Rgb(0xD97706);
inline const Gdiplus::Color AmberText = Rgb(0xB45309);
inline const Gdiplus::Color AmberSoft = Rgb(0xFEF3C7);
inline const Gdiplus::Color Blue = Rgb(0x2563EB);
inline const Gdiplus::Color BlueText = Rgb(0x1D4ED8);
inline const Gdiplus::Color BlueSoft = Rgb(0xDBEAFE);
inline const Gdiplus::Color IndigoText = Rgb(0x4338CA);
inline const Gdiplus::Color IndigoSoft = Rgb(0xE0E7FF);
inline const Gdiplus::Color GraySoft = Rgb(0xF1F5F9);
inline const Gdiplus::Color GrayText = Rgb(0x475569);
inline const Gdiplus::Color HoverRow = Rgb(0xF8FAFC);
inline const Gdiplus::Color SelectedRow = Rgb(0xFFF7ED);
inline const Gdiplus::Color TooltipBg = Rgb(0x0F172A);
inline const Gdiplus::Color White = Rgb(0xFFFFFF);
}  // namespace col

struct Fonts {
    int dpi = 96;
    float scale = 1.0f;
    bool semiFallbackActive = false;
    std::unique_ptr<Gdiplus::FontFamily> sans;
    std::unique_ptr<Gdiplus::FontFamily> semi;
    std::unique_ptr<Gdiplus::FontFamily> mono;
    std::unique_ptr<Gdiplus::Font> logo, title, dialogTitle, h2, h3, big, body, bodyBold, button, smallFont, smallBoldFont, tiny,
        label, pill, cardValue, cardValueSmall, addr, monoSmall, logText, inputLabel;

    void Init(int newDpi);
    float P(float v) const { return v * scale; }
};

std::wstring U(const std::string& utf8);

void MakeRoundRect(Gdiplus::GraphicsPath& path, const Gdiplus::RectF& r, float radius);
void FillRoundRect(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius, const Gdiplus::Color& c);
void StrokeRoundRect(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius, const Gdiplus::Color& c,
                     float width = 1.0f);
void FillCircle(Gdiplus::Graphics& g, float cx, float cy, float radius, const Gdiplus::Color& c);
void StrokeLine(Gdiplus::Graphics& g, float x1, float y1, float x2, float y2, const Gdiplus::Color& c,
                float width = 1.0f);
void PrepareGraphics(Gdiplus::Graphics& g);

float MeasureText(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::Font& font);
void DrawTextG(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::Font& font, const Gdiplus::RectF& rect,
              const Gdiplus::Color& color, Gdiplus::StringAlignment hAlign = Gdiplus::StringAlignmentNear,
              Gdiplus::StringAlignment vAlign = Gdiplus::StringAlignmentCenter, bool ellipsis = true,
              bool wrap = false);

struct PillMetrics {
    float width = 0;
    float fontSize = 0;
};
float DrawPill(Gdiplus::Graphics& g, float x, float centerY, const std::wstring& text, const Gdiplus::Font& font,
               const Gdiplus::Color& bg, const Gdiplus::Color& fg, float height, float padH);

enum class ButtonStyle { Primary, Danger, Secondary, Ghost, Soft, DangerOutline, Disabled };
enum class Glyph { None, Play, Stop, Import, Plus, Check };

void DrawGlyph(Gdiplus::Graphics& g, Glyph glyph, const Gdiplus::RectF& box, const Gdiplus::Color& color,
               float stroke = 1.8f);
void DrawButton(Gdiplus::Graphics& g, const Gdiplus::RectF& rect, const std::wstring& label, ButtonStyle style,
                bool hovered, bool pressed, bool disabled, const Fonts& fonts, Glyph glyph = Glyph::None);

// Lightweight result returned by worker threads to dialogs.
struct AsyncTextResult {
    uint64_t generation = 0;
    bool ok = false;
    std::string text;
};

}  // namespace ui
