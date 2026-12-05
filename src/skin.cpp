#include "skin.h"

#include "theme.h"

#include <algorithm>
#include <cmath>

namespace scp::skin
{

namespace
{
constexpr float kPi = 3.14159265f;

/// Deterministic noise in 0..1 for textures (the same every frame).
float Noise(uint32_t i)
{
    i = (i ^ 61u) ^ (i >> 16);
    i *= 9u;
    i ^= i >> 4;
    i *= 0x27D4EB2Du;
    i ^= i >> 15;
    return float(i & 0xFFFFu) / 65535.0f;
}

ImU32 Black(float a) { return IM_COL32(0, 0, 0, int(std::clamp(a, 0.0f, 1.0f) * 255)); }
ImU32 White(float a) { return IM_COL32(255, 255, 255, int(std::clamp(a, 0.0f, 1.0f) * 255)); }

void Gradient(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 top, ImU32 bottom)
{
    if (b.y > a.y && b.x > a.x) dl->AddRectFilledMultiColor(a, b, top, top, bottom, bottom);
}

void Wood(ImDrawList* dl, ImVec2 a, ImVec2 b, uint32_t base, float scale)
{
    dl->AddRectFilled(a, b, U32(base));
    // grain along the strip: wavy darker and lighter lines
    const float w = b.x - a.x;
    const int lines = std::max(3, int(w / (1.2f * scale)));
    for (int i = 0; i < lines; ++i)
    {
        const float x0 = a.x + w * (float(i) + 0.5f) / float(lines);
        const float phase = Noise(uint32_t(i) * 7u + 1u) * 6.28f, freq = 0.004f + 0.01f * Noise(uint32_t(i) * 13u + 5u);
        const float k = (Noise(uint32_t(i) * 31u + 3u) - 0.5f) * 1.1f;
        const ImU32 col = U32(Shade(base, k), 0.75f);
        ImVec2 pts[48];
        for (int j = 0; j < 48; ++j)
        {
            const float y = a.y + (b.y - a.y) * float(j) / 47.0f;
            pts[j] = ImVec2(std::clamp(x0 + std::sin(y * freq / scale + phase) * w * 0.12f, a.x, b.x), y);
        }
        dl->AddPolyline(pts, 48, col, ImDrawFlags_None, std::max(1.0f, 0.9f * scale));
    }
    // a few knots
    for (int i = 0; i < 2; ++i)
    {
        const ImVec2 c(a.x + w * (0.3f + 0.4f * Noise(uint32_t(i) + 90u)), a.y + (b.y - a.y) * (0.25f + 0.5f * Noise(uint32_t(i) + 77u)));
        dl->AddEllipse(c, ImVec2(w * 0.18f, w * 0.5f), U32(Shade(base, -0.35f), 0.5f), 0, 16, 1.0f * scale);
    }
    // rounded edge: light on the left, shadow on the right
    Gradient(dl, a, ImVec2(a.x + w * 0.25f, b.y), White(0.10f), White(0.10f));
    dl->AddRectFilled(ImVec2(b.x - w * 0.2f, a.y), b, Black(0.25f));
}

} // namespace

uint32_t Shade(uint32_t rgb, float k)
{
    auto ch = [&](int shift) {
        const float v = float((rgb >> shift) & 255);
        const float out = k >= 0 ? v + (255.0f - v) * k : v * (1.0f + k);
        return uint32_t(std::clamp(out, 0.0f, 255.0f)) << shift;
    };
    return ch(16) | ch(8) | ch(0);
}

ImU32 U32(uint32_t rgb, float alpha)
{
    return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, int(std::clamp(alpha, 0.0f, 1.0f) * 255));
}

namespace
{
void Brushed(ImDrawList* dl, ImVec2 a, ImVec2 b, uint32_t base, float scale, bool vertical)
{
    dl->AddRectFilled(a, b, U32(base));
    const float step = std::max(1.0f, scale);
    const float len = vertical ? b.y - a.y : b.x - a.x;
    const float span = vertical ? b.x - a.x : b.y - a.y;
    for (float t = 0; t < span; t += step)
    {
        const uint32_t i = uint32_t(t / step);
        const float k = (Noise(i * 2654435761u) - 0.5f) * 0.10f;
        const ImU32 col = U32(Shade(base, k), 0.7f);
        // streaks of different lengths
        const float s0 = Noise(i * 97u + 11u) * len * 0.3f, s1 = len - Noise(i * 53u + 7u) * len * 0.3f;
        if (vertical)
            dl->AddLine(ImVec2(a.x + t, a.y + s0), ImVec2(a.x + t, a.y + s1), col, step);
        else
            dl->AddLine(ImVec2(a.x + s0, a.y + t), ImVec2(a.x + s1, a.y + t), col, step);
    }
}
} // namespace

void PanelBackground(float rounding, float scale)
{
    const Theme& t = Th();
    if (!t.skeuo) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetWindowPos();
    const ImVec2 b(a.x + ImGui::GetWindowWidth(), a.y + ImGui::GetWindowHeight());
    dl->PushClipRect(a, b, false);
    const float r = rounding;
    // gradient body: rounded caps in the end colors, a gradient between them
    dl->AddRectFilled(a, b, U32(t.panelBottom), r);
    dl->AddRectFilled(a, ImVec2(b.x, a.y + r * 2), U32(t.panelTop), r, ImDrawFlags_RoundCornersTop);
    Gradient(dl, ImVec2(a.x, a.y + r), ImVec2(b.x, b.y - r), U32(t.panelTop), U32(t.panelBottom));
    if (t.brushed)
    {
        dl->PushClipRect(ImVec2(a.x + r * 0.5f, a.y + 1), ImVec2(b.x - r * 0.5f, b.y - 1), true);
        const float step = std::max(1.0f, scale) * 2.0f;
        for (float y = a.y; y < b.y; y += step)
            dl->AddLine(ImVec2(a.x, y), ImVec2(b.x, y), White(0.05f + 0.06f * Noise(uint32_t((y - a.y) / step) * 31u)), std::max(1.0f, scale * 0.8f));
        dl->PopClipRect();
    }
    // bevel: a lit top edge, a shadowed bottom, a dark outline
    dl->AddLine(ImVec2(a.x + r, a.y + 1), ImVec2(b.x - r, a.y + 1), White(0.22f), 1.0f);
    dl->AddLine(ImVec2(a.x + 1, a.y + r), ImVec2(a.x + 1, b.y - r), White(0.08f), 1.0f);
    dl->AddLine(ImVec2(a.x + r, b.y - 1.5f), ImVec2(b.x - r, b.y - 1.5f), Black(0.30f), 1.5f);
    dl->AddRect(a, b, Black(0.55f), r, 0, 1.2f);
    dl->PopClipRect();
}

float CheekWidth(float scale)
{
    return Th().skeuo && Th().cheeks ? 16.0f * scale : 0.0f;
}

void WindowBackground(float scale)
{
    const Theme& t = Th();
    const float cheekWidth = CheekWidth(scale);
    if (!t.skeuo) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetWindowPos();
    const ImVec2 b(a.x + ImGui::GetWindowWidth(), a.y + ImGui::GetWindowHeight());
    dl->PushClipRect(a, b, false);
    if (t.brushed) Brushed(dl, a, b, t.bg, scale, false);
    if (t.cheeks)
    {
        const ImVec2 l0 = a, l1(a.x + cheekWidth, b.y), r0(b.x - cheekWidth, a.y), r1 = b;
        if (t.cheeks == 1)
        {
            Wood(dl, l0, l1, t.cheek, scale);
            Wood(dl, r0, r1, Shade(t.cheek, -0.06f), scale);
        }
        else
        {
            Brushed(dl, l0, l1, t.cheek, scale, true);
            Brushed(dl, r0, r1, t.cheek, scale, true);
            dl->AddRectFilled(ImVec2(l1.x - 2 * scale, a.y), l1, Black(0.3f));
            dl->AddRectFilled(r0, ImVec2(r0.x + 2 * scale, b.y), White(0.15f));
        }
        // the cheeks cast a little shadow on the panel
        dl->AddRectFilledMultiColor(ImVec2(l1.x, a.y), ImVec2(l1.x + 5 * scale, b.y), Black(0.35f), Black(0.0f), Black(0.0f), Black(0.35f));
        dl->AddRectFilledMultiColor(ImVec2(r0.x - 5 * scale, a.y), ImVec2(r0.x, b.y), Black(0.0f), Black(0.35f), Black(0.35f), Black(0.0f));
    }
    dl->PopClipRect();
}

void KnobDial(ImDrawList* dl, ImVec2 c, float r, float angle, float alpha, bool hot, float scale, const Theme* theme)
{
    const Theme& t = theme ? *theme : Th();
    const ImVec2 dir(std::cos(angle), std::sin(angle));
    if (!t.skeuo || t.knobStyle == 0)
    {
        dl->AddCircleFilled(c, r, U32(hot ? t.knobHover : t.knobFace, alpha), 32);
        dl->AddLine(ImVec2(c.x + dir.x * r * 0.3f, c.y + dir.y * r * 0.3f), ImVec2(c.x + dir.x * (r - 3 * scale), c.y + dir.y * (r - 3 * scale)),
                    U32(t.knobPointer, alpha), 2 * scale);
        return;
    }
    // drop shadow, then the body
    dl->AddCircleFilled(ImVec2(c.x + 0.8f * scale, c.y + 2.2f * scale), r * 1.02f, Black(0.45f * alpha), 32);
    const uint32_t face = hot ? Shade(t.knobFace, 0.06f) : t.knobFace;
    dl->AddCircleFilled(c, r, U32(Shade(face, -0.25f), alpha), 40);
    dl->AddCircleFilled(ImVec2(c.x, c.y - r * 0.04f), r * 0.94f, U32(face, alpha), 40);
    // light from above: a soft highlight on the upper half
    dl->AddCircleFilled(ImVec2(c.x, c.y - r * 0.32f), r * 0.6f, White(0.10f * alpha), 32);
    if (t.knobStyle == 1)
    {
        // knurled metal: grooves round the rim, a concave cap
        for (int i = 0; i < 36; ++i)
        {
            const float a = 2.0f * kPi * float(i) / 36.0f;
            const ImVec2 d(std::cos(a), std::sin(a));
            dl->AddLine(ImVec2(c.x + d.x * r * 0.8f, c.y + d.y * r * 0.8f), ImVec2(c.x + d.x * r * 0.97f, c.y + d.y * r * 0.97f), Black(0.28f * alpha),
                        std::max(1.0f, 0.8f * scale));
        }
        const float cr = r * 0.72f;
        dl->AddCircleFilled(c, cr, U32(Shade(t.knobCap, -0.12f), alpha), 32);
        dl->AddCircleFilled(ImVec2(c.x, c.y + cr * 0.1f), cr * 0.88f, U32(t.knobCap, alpha), 32);
        dl->AddCircleFilled(ImVec2(c.x - cr * 0.15f, c.y - cr * 0.3f), cr * 0.45f, White(0.35f * alpha), 24);
        dl->AddLine(c, ImVec2(c.x + dir.x * cr * 0.92f, c.y + dir.y * cr * 0.92f), U32(t.knobPointer, alpha), 2.2f * scale);
        return;
    }
    // black knob with a skirt line and a cap (metal or colored)
    dl->AddCircle(c, r * 0.8f, U32(Shade(face, 0.18f), alpha), 40, std::max(1.0f, 0.8f * scale));
    const float cr = r * (t.knobStyle == 2 ? 0.58f : 0.5f);
    dl->AddLine(ImVec2(c.x + dir.x * cr, c.y + dir.y * cr), ImVec2(c.x + dir.x * r * 0.92f, c.y + dir.y * r * 0.92f), White(0.9f * alpha), 2.2f * scale);
    dl->AddCircleFilled(ImVec2(c.x, c.y + 0.8f * scale), cr, Black(0.4f * alpha), 32);
    dl->AddCircleFilled(c, cr, U32(Shade(t.knobCap, -0.15f), alpha), 32);
    dl->AddCircleFilled(ImVec2(c.x, c.y - cr * 0.06f), cr * 0.88f, U32(t.knobCap, alpha), 32);
    dl->AddCircleFilled(ImVec2(c.x - cr * 0.18f, c.y - cr * 0.32f), cr * 0.42f, White((t.knobStyle == 2 ? 0.45f : 0.3f) * alpha), 24);
    if (t.knobStyle == 2)
        dl->AddLine(c, ImVec2(c.x + dir.x * cr * 0.9f, c.y + dir.y * cr * 0.9f), U32(t.knobPointer, alpha), 2.0f * scale);
}

void ScreenBack(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float scale)
{
    const Theme& t = Th();
    dl->AddRectFilled(a, b, U32(t.screen), rounding);
    if (!t.skeuo || !t.lcdGrid) return;
    // the LCD's pixel matrix
    const float step = 2.0f * std::max(1.0f, scale);
    const ImU32 col = U32(Shade(t.screen, -0.25f), 0.35f);
    dl->PushClipRect(a, b, true);
    for (float x = a.x + step; x < b.x; x += step) dl->AddLine(ImVec2(x, a.y), ImVec2(x, b.y), col, 1.0f);
    for (float y = a.y + step; y < b.y; y += step) dl->AddLine(ImVec2(a.x, y), ImVec2(b.x, y), col, 1.0f);
    dl->PopClipRect();
}

void ScreenGlass(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float scale)
{
    if (!Th().skeuo) return;
    dl->PushClipRect(a, b, true);
    // set into the panel: shadow along the top and left edge
    dl->AddRectFilledMultiColor(a, ImVec2(b.x, a.y + 7 * scale), Black(0.5f), Black(0.5f), Black(0.0f), Black(0.0f));
    dl->AddRectFilledMultiColor(a, ImVec2(a.x + 5 * scale, b.y), Black(0.35f), Black(0.0f), Black(0.0f), Black(0.35f));
    // glass: a faint diagonal reflection
    const float w = b.x - a.x, h = b.y - a.y;
    dl->AddQuadFilled(ImVec2(a.x + w * 0.08f, a.y), ImVec2(a.x + w * 0.45f, a.y), ImVec2(a.x + w * 0.2f, b.y), ImVec2(a.x - w * 0.17f, b.y), White(0.045f));
    (void)h;
    dl->PopClipRect();
    dl->AddRect(a, b, Black(0.6f), rounding, 0, 1.2f);
    dl->AddLine(ImVec2(a.x + rounding, b.y + 0.5f), ImVec2(b.x - rounding, b.y + 0.5f), White(0.16f), 1.0f);
}

void Gloss()
{
    if (!Th().skeuo) return;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    const float r = ImGui::GetStyle().FrameRounding;
    const bool down = ImGui::IsItemActive() && ImGui::IsItemHovered();
    const float mid = (a.y + b.y) * 0.5f;
    if (!down)
    {
        // raised: a shadow under it, light falling from above, lit top bevel, dark bottom edge
        dl->PushClipRect(ImVec2(a.x - 4, b.y - 0.5f), ImVec2(b.x + 4, b.y + 4), true); // only below it: drawn after the button
        dl->AddRectFilled(ImVec2(a.x + 1, a.y + 1.5f), ImVec2(b.x + 0.5f, b.y + 1.5f), Black(0.25f), r);
        dl->AddRectFilled(ImVec2(a.x + 2, a.y + 2.5f), ImVec2(b.x + 1.0f, b.y + 2.5f), Black(0.10f), r);
        dl->PopClipRect();
        dl->AddRectFilled(a, ImVec2(b.x, mid), White(0.10f), r, ImDrawFlags_RoundCornersTop);
        dl->AddRectFilledMultiColor(ImVec2(a.x + 1, mid), ImVec2(b.x - 1, b.y - r * 0.5f), Black(0.0f), Black(0.0f), Black(0.16f), Black(0.16f));
        dl->AddRectFilled(ImVec2(a.x, b.y - r - 1), b, Black(0.16f), r, ImDrawFlags_RoundCornersBottom);
        dl->AddLine(ImVec2(a.x + r, a.y + 1), ImVec2(b.x - r, a.y + 1), White(0.40f), 1.0f);
        dl->AddLine(ImVec2(a.x + 1, a.y + r), ImVec2(a.x + 1, mid), White(0.12f), 1.0f);
    }
    else
    {
        // pressed in: shadow inside along the top, no gloss
        dl->AddRectFilledMultiColor(ImVec2(a.x + 1, a.y + 1), ImVec2(b.x - 1, a.y + (b.y - a.y) * 0.4f), Black(0.30f), Black(0.30f), Black(0.0f),
                                    Black(0.0f));
        dl->AddLine(ImVec2(a.x + r, b.y - 1), ImVec2(b.x - r, b.y - 1), White(0.15f), 1.0f);
    }
    dl->AddRect(a, b, Black(0.50f), r, 0, 1.0f);
}

void FaderCap(ImDrawList* dl, ImVec2 a, ImVec2 b, bool hot, bool active, float scale)
{
    // the cap of a fader that moves sideways: a grip line across it, along the travel's normal
    const Theme& t = Th();
    const float cx = (a.x + b.x) * 0.5f;
    if (!t.skeuo)
    {
        dl->AddRectFilled(a, b, U32(hot || active ? t.capHover : t.capFace), 2 * scale);
        dl->AddRect(a, b, U32(t.border), 2 * scale);
        dl->AddLine(ImVec2(cx, a.y + 3 * scale), ImVec2(cx, b.y - 3 * scale), U32(active ? t.accent : t.knobPointer), 2 * scale);
        return;
    }
    // a molded cap: shadow, light-to-dark body, ridges, a lit center line
    dl->AddRectFilled(ImVec2(a.x + 1 * scale, a.y + 2 * scale), ImVec2(b.x + 1 * scale, b.y + 2 * scale), Black(0.45f), 2 * scale);
    const uint32_t face = hot || active ? t.capHover : t.capFace;
    const float cy = (a.y + b.y) * 0.5f;
    dl->AddRectFilled(a, b, U32(Shade(face, -0.2f)), 2 * scale);
    Gradient(dl, ImVec2(a.x + 1, a.y + 1), ImVec2(b.x - 1, cy), U32(Shade(face, 0.25f)), U32(face));
    Gradient(dl, ImVec2(a.x + 1, cy), ImVec2(b.x - 1, b.y - 1), U32(Shade(face, -0.1f)), U32(Shade(face, -0.3f)));
    for (float dx : {-2.5f, 2.5f})
        dl->AddLine(ImVec2(cx + dx * scale, a.y + 3 * scale), ImVec2(cx + dx * scale, b.y - 3 * scale), Black(0.35f), 1.0f);
    dl->AddLine(ImVec2(cx, a.y + 2 * scale), ImVec2(cx, b.y - 2 * scale), active ? U32(t.accent) : White(0.85f), 1.5f * scale);
    dl->AddRect(a, b, Black(0.6f), 2 * scale, 0, 1.0f);
}

void KeyDepth(ImDrawList* dl, ImVec2 a, ImVec2 b, uint32_t fill, bool black, float rounding, float scale)
{
    if (!Th().skeuo) return;
    const float h = b.y - a.y;
    if (!black)
    {
        // darker under the fallboard, a lip at the front
        Gradient(dl, a, ImVec2(b.x, a.y + h * 0.3f), U32(Shade(fill, -0.22f)), U32(fill, 0.0f));
        dl->AddRectFilled(ImVec2(a.x, b.y - 5 * scale), b, U32(Shade(fill, -0.14f)), rounding, ImDrawFlags_RoundCornersBottom);
        dl->AddLine(ImVec2(a.x, a.y), ImVec2(a.x, b.y - rounding), Black(0.18f), 1.0f);
        return;
    }
    // black key: a lit top, a sloped front, a shine along the left side
    Gradient(dl, a, ImVec2(b.x, b.y - h * 0.14f), U32(Shade(fill, 0.08f)), U32(fill));
    dl->AddRectFilled(ImVec2(a.x + 1.2f * scale, b.y - h * 0.14f), ImVec2(b.x - 1.2f * scale, b.y - 1.5f * scale), U32(Shade(fill, 0.22f)), rounding);
    dl->AddLine(ImVec2(a.x + 1.5f * scale, a.y), ImVec2(a.x + 1.5f * scale, b.y - h * 0.16f), White(0.12f), 1.0f);
}

void CheekShadows(ImDrawList* dl, ImVec2 a, ImVec2 b, float scale)
{
    if (!Th().skeuo || !Th().cheeks) return;
    const float w = 5 * scale;
    dl->AddRectFilledMultiColor(a, ImVec2(a.x + w, b.y), Black(0.35f), Black(0.0f), Black(0.0f), Black(0.35f));
    dl->AddRectFilledMultiColor(ImVec2(b.x - w, a.y), b, Black(0.0f), Black(0.35f), Black(0.35f), Black(0.0f));
}

void Felt(ImDrawList* dl, ImVec2 a, float width, float scale)
{
    const Theme& t = Th();
    if (!t.skeuo || !t.felt) return;
    const float x0 = a.x, x1 = a.x + width;
    // the fallboard over the back of the keys: a rail in the panel's color with a lit top bevel and a
    // darker front face
    const float railH = 7 * scale, faceH = 2.5f * scale, feltH = 3 * scale;
    const float yTop = a.y, yFace = a.y + railH - faceH, yFelt = a.y + railH, yEnd = yFelt + feltH;
    const uint32_t rail = t.cheeks == 1 ? t.cheek : t.panelTop;
    // shadow of the fallboard and the felt on the keys
    dl->AddRectFilledMultiColor(ImVec2(x0, yEnd), ImVec2(x1, yEnd + 9 * scale), Black(0.42f), Black(0.42f), Black(0.0f), Black(0.0f));
    Gradient(dl, ImVec2(x0, yTop), ImVec2(x1, yFace), U32(Shade(rail, 0.18f)), U32(Shade(rail, -0.08f)));
    if (t.cheeks == 1)
    {
        // wood grain along the rail
        for (int i = 0; i < 3; ++i)
        {
            const float y = yTop + (yFace - yTop) * (0.25f + 0.25f * float(i));
            dl->AddLine(ImVec2(x0, y), ImVec2(x1, y), U32(Shade(rail, -0.25f), 0.35f), 1.0f);
        }
    }
    else if (t.brushed)
    {
        for (float y = yTop + 1; y < yFace; y += std::max(1.0f, scale))
            dl->AddLine(ImVec2(x0, y), ImVec2(x1, y), White(0.04f + 0.08f * Noise(uint32_t(y * 13))), 1.0f);
    }
    dl->AddLine(ImVec2(x0, yTop + 0.5f), ImVec2(x1, yTop + 0.5f), White(0.45f), 1.0f);              // lit top edge
    dl->AddLine(ImVec2(x0, yTop + 1.5f), ImVec2(x1, yTop + 1.5f), White(0.15f), 1.0f);
    Gradient(dl, ImVec2(x0, yFace), ImVec2(x1, yFelt), U32(Shade(rail, -0.30f)), U32(Shade(rail, -0.45f))); // front face
    dl->AddLine(ImVec2(x0, yFace), ImVec2(x1, yFace), White(0.25f), 1.0f);                       // edge between top and face
    // rounded ends
    dl->AddRectFilledMultiColor(ImVec2(x0, yTop), ImVec2(x0 + 3 * scale, yFelt), White(0.18f), White(0.0f), White(0.0f), White(0.18f));
    dl->AddRectFilledMultiColor(ImVec2(x1 - 3 * scale, yTop), ImVec2(x1, yFelt), Black(0.0f), Black(0.3f), Black(0.3f), Black(0.0f));
    // the felt peeking out under it
    Gradient(dl, ImVec2(x0, yFelt), ImVec2(x1, yEnd), U32(Shade(t.felt, -0.35f)), U32(t.felt));
    dl->AddLine(ImVec2(x0, yEnd - 0.5f), ImVec2(x1, yEnd - 0.5f), U32(Shade(t.felt, 0.15f), 0.8f), 1.0f);
}

} // namespace scp::skin
