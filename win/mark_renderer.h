#pragma once
#include <emmintrin.h>

// Included in editor.cpp's namespace after Surface. Label fonts use capture pixels,
// vector strokes use logical points. Use the same bold font and line layout for input and export.
inline HFONT markLabelFont(int fontSize) {
    return ui::createFont(96, fontSize, FW_BOLD, nullptr, false, ANTIALIASED_QUALITY);
}

inline bool layoutMarkLabel(HDC dc, const std::wstring& text, int fontSize, RECT& box,
                            COLORREF color, bool measure) {
    ui::FontGuard font(markLabelFont(fontSize));
    if (!font) return false;
    HGDIOBJ old = SelectObject(dc, font.handle);
    if (!old) return false;
    int oldBk = SetBkMode(dc, TRANSPARENT);
    COLORREF oldColor = SetTextColor(dc, color);
    UINT flags = DT_NOPREFIX | DT_WORDBREAK | DT_EDITCONTROL | DT_EXPANDTABS;
    int height = DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &box,
                           flags | (measure ? DT_CALCRECT : DT_NOCLIP));
    SetTextColor(dc, oldColor);
    SetBkMode(dc, oldBk);
    SelectObject(dc, old);
    return height > 0;
}

inline SIZE measureMarkLabel(HDC dc, const std::wstring& label, int fontSize, int maxWidth) {
    RECT box{0, 0, std::max(1, maxWidth), 0};
    // Include the empty final line so the caret stays visible after Shift+Enter.
    bool emptyLine = label.empty() || label.back() == L'\n';
    if (!layoutMarkLabel(dc, emptyLine ? label + L" " : label, fontSize, box, 0, true)) return {};
    return {box.right, box.bottom};
}

// Blur part of the untouched source. Samples lie on a grid fixed to the bounds,
// so a partial repaint produces the same pixels as the full export.
inline bool blurPixels(HDC out, HDC source, int ox, int oy, const RECT& area, const RECT& bounds, int radius) {
    // macOS runs a tent filter of this radius twice. Average into cells, then
    // leave out the spread that averaging and interpolation already add.
    const int step = std::max(1, radius / 3);
    const double cell = step * step;
    const double variance = (radius * (radius + 2) / 3.0 - (cell - 1) / 12 - cell / 6) / cell;
    const int reach = int(std::ceil(3 * std::sqrt(variance)));
    std::vector<float> weights;
    float total = 0;
    for (int k = -reach; k <= reach; ++k) {
        weights.push_back(float(std::exp(-k * k / (2 * variance))));
        total += weights.back();
    }
    for (float& w : weights) w /= total;

    const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    // Cells on either side of a pixel's center, and how far it lies towards the second.
    struct Sample { int a, b; float t; };
    auto sample = [step](int p, int size) {
        int at = std::max(0, 2 * p + 1 - step), a = at / (2 * step);
        return Sample{a, std::min(a + 1, (size - 1) / step), float(at % (2 * step)) / (2 * step)};
    };
    struct Range { int first, last; int count() const { return last - first + 1; } };
    auto widen = [&](Range r, int size) {
        return Range{std::max(0, r.first - reach), std::min((size - 1) / step, r.last + reach)};
    };
    const Range cols{sample(area.left - bounds.left, width).a, sample(area.right - 1 - bounds.left, width).b};
    const Range rows{sample(area.top - bounds.top, height).a, sample(area.bottom - 1 - bounds.top, height).b};
    const Range readCols = widen(cols, width), readRows = widen(rows, height);
    const RECT read{bounds.left + readCols.first * step, bounds.top + readRows.first * step,
                    std::min<LONG>(bounds.right, bounds.left + (readCols.last + 1) * step),
                    std::min<LONG>(bounds.bottom, bounds.top + (readRows.last + 1) * step)};
    const int w = read.right - read.left, h = read.bottom - read.top;
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    std::unique_ptr<HBITMAP__, decltype(&DeleteObject)> bitmap(
        CreateDIBSection(source, &info, DIB_RGB_COLORS, &bits, nullptr, 0), DeleteObject);
    if (!bitmap) return false;
    Surface buffer(source, w, h, bitmap.get());
    if (!buffer.previous || !BitBlt(buffer.dc, 0, 0, w, h, source, read.left, read.top, SRCCOPY)) return false;
    GdiFlush();
    auto* pixels = static_cast<DWORD*>(bits);

    struct Cell { __m128 v; }; // Blue, green, red and an opaque alpha.
    std::vector<Cell> cells;
    cells.reserve(size_t(readCols.count()) * readRows.count());
    for (int top = 0; top < h; top += step) for (int left = 0; left < w; left += step) {
        const int right = std::min(left + step, w), bottom = std::min(top + step, h);
        int r = 0, g = 0, b = 0;
        for (int y = top; y < bottom; ++y) for (int x = left; x < right; ++x) {
            DWORD p = pixels[size_t(y) * w + x];
            r += p >> 16 & 255; g += p >> 8 & 255; b += p & 255;
        }
        float n = float((right - left) * (bottom - top));
        cells.push_back({_mm_setr_ps(b / n, g / n, r / n, 255)});
    }
    // Blur along each line and swap the axes. Past the screen edge the last cell repeats.
    auto pass = [&](const std::vector<Cell>& in, Range from, Range to, int lines) {
        std::vector<Cell> result(size_t(lines) * to.count());
        for (int line = 0; line < lines; ++line) for (int i = to.first; i <= to.last; ++i) {
            __m128 sum = _mm_setzero_ps();
            for (int k = -reach; k <= reach; ++k) {
                const Cell& c = in[size_t(line) * from.count() + std::clamp(i + k, from.first, from.last) - from.first];
                sum = _mm_add_ps(sum, _mm_mul_ps(c.v, _mm_set1_ps(weights[k + reach])));
            }
            result[size_t(i - to.first) * lines + line].v = sum;
        }
        return result;
    };
    cells = pass(pass(cells, readCols, cols, readRows.count()), readRows, rows, cols.count());

    auto mix = [](const Cell& a, const Cell& b, float t) {
        return Cell{_mm_add_ps(a.v, _mm_mul_ps(_mm_sub_ps(b.v, a.v), _mm_set1_ps(t)))};
    };
    std::vector<Cell> line(cols.count());
    std::vector<Sample> across;
    for (int x = area.left; x < area.right; ++x) across.push_back(sample(x - bounds.left, width));
    for (int y = area.top; y < area.bottom; ++y) {
        Sample v = sample(y - bounds.top, height);
        for (int i = 0; i < cols.count(); ++i)
            line[i] = mix(cells[size_t(v.a - rows.first) * cols.count() + i],
                          cells[size_t(v.b - rows.first) * cols.count() + i], v.t);
        DWORD* row = pixels + size_t(y - read.top) * w + area.left - read.left;
        for (const Sample& s : across) {
            __m128i c = _mm_cvtps_epi32(mix(line[s.a - cols.first], line[s.b - cols.first], s.t).v);
            c = _mm_packs_epi32(c, c);
            *row++ = DWORD(_mm_cvtsi128_si32(_mm_packus_epi16(c, c)));
        }
    }
    return BitBlt(out, area.left - ox, area.top - oy, area.right - area.left, area.bottom - area.top,
                  buffer.dc, area.left - read.left, area.top - read.top, SRCCOPY) != FALSE;
}

struct Mark {
    Command tool;
    std::vector<POINT> points;
    std::wstring label{};
    int thickness = 3;
    COLORREF color = kPalette[0];
    int fontSize = 19;
    int number = 1;
    float scale = 1.f; // Capture-time pixels per logical point, also used on export.

    bool filled = false;
    mutable SIZE textSize{}; // Hit bounds, invalidated when the text or its font changes.

    bool paint(HDC out, HDC source, int ox, int oy, const RECT& sourceBounds) const {
        if (points.empty()) return true;
        POINT a = points.front();
        POINT b = points.back();

        // Redactions cover the entire inclusive pixel span. Never antialias an
        // edge or substitute the continuous bounds used by vector annotations.
        if (toolbarTool(tool) == Command::Mosaic) {
            RECT clamped = span(a, b);
            clamped.left = std::clamp(clamped.left, sourceBounds.left, sourceBounds.right);
            clamped.top = std::clamp(clamped.top, sourceBounds.top, sourceBounds.bottom);
            clamped.right = std::clamp(clamped.right, sourceBounds.left, sourceBounds.right);
            clamped.bottom = std::clamp(clamped.bottom, sourceBounds.top, sourceBounds.bottom);
            int w = clamped.right - clamped.left;
            int h = clamped.bottom - clamped.top;
            if (w <= 0 || h <= 0) return true;
            if (tool == Command::Blur) {
                // Same strength as macOS. Blur only the rectangles being repainted.
                int radius = int(std::lround(std::max(6.0, std::round(4 + thickness * 1.8)) * scale));
                HRGN part = CreateRectRgn(clamped.left - ox, clamped.top - oy, clamped.right - ox, clamped.bottom - oy);
                HRGN clip = CreateRectRgn(0, 0, 0, 0);
                if (GetClipRgn(out, clip) == 1) CombineRgn(part, part, clip, RGN_AND);
                std::vector<BYTE> data(GetRegionData(part, 0, nullptr));
                auto* region = reinterpret_cast<RGNDATA*>(data.data());
                bool ok = !data.empty() && GetRegionData(part, DWORD(data.size()), region);
                DeleteObject(clip);
                DeleteObject(part);
                for (DWORD i = 0; ok && i < region->rdh.nCount; ++i) {
                    RECT r = reinterpret_cast<const RECT*>(region->Buffer)[i];
                    OffsetRect(&r, ox, oy);
                    ok = blurPixels(out, source, ox, oy, r, sourceBounds, radius);
                }
                return ok;
            }
            int block = std::max(1, int(std::round(std::max(8, thickness * 3 + 5) * scale)));
            int sw = std::max(1, (w + block - 1) / block);
            int sh = std::max(1, (h + block - 1) / block);
            Surface pixels(source, sw, sh);
            if (!pixels.previous) return false;
            SetStretchBltMode(pixels.dc, HALFTONE);
            SetBrushOrgEx(pixels.dc, 0, 0, nullptr);
            if (!StretchBlt(pixels.dc, 0, 0, sw, sh, source, clamped.left, clamped.top, w, h, SRCCOPY)) return false;
            SetStretchBltMode(out, COLORONCOLOR);
            return StretchBlt(out, clamped.left - ox, clamped.top - oy, w, h, pixels.dc, 0, 0, sw, sh, SRCCOPY) != FALSE;
        }
        if (tool == Command::Box && filled) {
            RECT dst = span(a, b);
            OffsetRect(&dst, -ox, -oy);
            COLORREF previous = SetDCBrushColor(out, color);
            bool ok = FillRect(out, &dst, static_cast<HBRUSH>(GetStockObject(DC_BRUSH))) != 0;
            SetDCBrushColor(out, previous);
            return ok;
        }
        if (tool == Command::Label) {
            // A second point preserves the input's wrap edge across crops.
            LONG right = b.x > a.x ? b.x : sourceBounds.right;
            RECT box{a.x - ox, a.y - oy, right - ox, sourceBounds.bottom - oy};
            return label.empty() || layoutMarkLabel(out, label, fontSize, box, color, false);
        }

        using namespace Gdiplus;
        Graphics g(out);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHighQuality);
        g.TranslateTransform(static_cast<float>(-ox), static_cast<float>(-oy));
        g.ScaleTransform(scale, scale);
        bool highlight = tool == Command::Highlight;
        float width = static_cast<float>(std::max(1, thickness));
        if (highlight) width = static_cast<float>(bs_annotation_highlight_width(width));
        Color ink = ui::gpColor(color, highlight ? 102 : 255);
        SolidBrush fill(ink);
        Pen pen(ink, width);
        pen.SetStartCap(LineCapRound);
        pen.SetEndCap(LineCapRound);
        pen.SetLineJoin(LineJoinRound);
        auto point = [](double x, double y) { return PointF(static_cast<float>(x), static_cast<float>(y)); };
        PointF start = point(a.x / scale, a.y / scale), end = point(b.x / scale, b.y / scale);

        if (tool == Command::Box || tool == Command::Oval) {
            auto box = bs_annotation_rect(start.X, start.Y, end.X, end.Y);
            RectF rect(static_cast<float>(box.x), static_cast<float>(box.y),
                       static_cast<float>(box.w), static_cast<float>(box.h));
            if (rect.Width == 0 || rect.Height == 0) return true;
            return (tool == Command::Box ? g.DrawRectangle(&pen, rect) : g.DrawEllipse(&pen, rect)) == Ok;
        }
        if (tool == Command::Brush || highlight) {
            std::vector<PointF> path;
            path.reserve(points.size());
            path.push_back(start);
            for (size_t j = 1; j < points.size(); ++j) {
                POINT p = points[j - 1], q = points[j];
                if (p.x == q.x && p.y == q.y) continue;
                int n = bs_annotation_steps((q.x - p.x) / scale, (q.y - p.y) / scale);
                for (int i = 1; i <= n; ++i) {
                    path.push_back(point(bs_annotation_sample(p.x, q.x, i, n) / scale,
                                         bs_annotation_sample(p.y, q.y, i, n) / scale));
                }
            }
            if (path.size() == 1) {
                return g.FillEllipse(&fill, start.X - width / 2, start.Y - width / 2, width, width) == Ok;
            }
            // Stroke once so translucent highlighter segments don't darken at their joins.
            return g.DrawLines(&pen, path.data(), static_cast<INT>(path.size())) == Ok;
        }
        if (tool == Command::Line) return g.DrawLine(&pen, start, end) == Ok;
        if (tool != Command::Arrow && tool != Command::Step) return false;

        float radius = static_cast<float>(bs_annotation_badge_radius(width));
        if (std::hypot(end.X - start.X, end.Y - start.Y) > (tool == Command::Step ? radius : 0)) {
            if (g.DrawLine(&pen, start, end) != Ok) return false;
            auto head = bs_annotation_arrow(bs_annotation_midpoint(start.X, end.X),
                                            bs_annotation_midpoint(start.Y, end.Y), end.X, end.Y, width);
            PointF triangle[] = {point(head.ax, head.ay), end, point(head.bx, head.by)};
            if (g.FillPolygon(&fill, triangle, 3) != Ok) return false;
        }
        if (tool != Command::Step) return true;

        RectF badge(start.X - radius, start.Y - radius, 2 * radius, 2 * radius);
        Pen rim(Color::White, 1.5f);
        if (g.FillEllipse(&fill, badge) != Ok || g.DrawEllipse(&rim, badge) != Ok) return false;
        std::wstring digits = std::to_wstring(number);
        auto font = ui::gdipFont(radius, true);
        SolidBrush digitsInk(bs_annotation_dark_text(GetRValue(color)/255., GetGValue(color)/255.,
                                                     GetBValue(color)/255.) ? Color::Black : Color::White);
        StringFormat center;
        center.SetAlignment(StringAlignmentCenter);
        center.SetLineAlignment(StringAlignmentCenter);
        g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
        return g.DrawString(digits.c_str(), -1, &font, start, &center, &digitsInk) == Ok;
    }
};
