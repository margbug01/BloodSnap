#pragma once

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
        if (tool == Command::Mosaic) {
            RECT clamped = span(a, b);
            clamped.left = std::clamp(clamped.left, sourceBounds.left, sourceBounds.right);
            clamped.top = std::clamp(clamped.top, sourceBounds.top, sourceBounds.bottom);
            clamped.right = std::clamp(clamped.right, sourceBounds.left, sourceBounds.right);
            clamped.bottom = std::clamp(clamped.bottom, sourceBounds.top, sourceBounds.bottom);
            int w = clamped.right - clamped.left;
            int h = clamped.bottom - clamped.top;
            if (w <= 0 || h <= 0) return true;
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
