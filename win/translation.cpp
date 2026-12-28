#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include "text_workspace.h"
#include <chrono>
#include <thread>

namespace bloodsnap::text {
namespace {
bool copyWideText(HWND owner, const std::wstring& text) {
    if (text.empty()) return false;
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    bool ok = false;
    if (mem) {
        void* dst = GlobalLock(mem);
        if (dst) {
            std::memcpy(dst, text.c_str(), bytes);
            GlobalUnlock(mem);
            if (OpenClipboard(owner)) {
                ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem);
                CloseClipboard();
            }
        }
        if (!ok) GlobalFree(mem);
    }
    return ok;
}

const wchar_t* targetLanguageLabel(int idx) {
    switch (idx) {
    case 1: return L"简体中文";
    case 2: return L"繁體中文";
    case 3: return L"English";
    default: return ::ui(L"自动", L"自動", L"Auto");
    }
}

std::wstring targetLanguagePrompt(int idx) {
    switch (idx) {
    case 1: return L"Simplified Chinese";
    case 2: return L"Traditional Chinese";
    case 3: return L"English";
    default: return L"English if the text is Chinese, otherwise Simplified Chinese";
    }
}

void updateEditScrollBar(HWND edit) {
    if (!edit) return;
    RECT rc{};
    GetClientRect(edit, &rc);
    int h = rc.bottom - rc.top;
    if (h <= 0) return;
    HDC dc = GetDC(edit);
    if (!dc) return;
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(edit, WM_GETFONT, 0, 0));
    HGDIOBJ old = font ? SelectObject(dc, font) : nullptr;
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    if (old) SelectObject(dc, old);
    ReleaseDC(edit, dc);
    int lineH = (std::max)(1, static_cast<int>(tm.tmHeight + tm.tmExternalLeading));
    int lines = static_cast<int>(SendMessageW(edit, EM_GETLINECOUNT, 0, 0));
    ShowScrollBar(edit, SB_VERT, lines > (h - 4) / lineH);
}

void drawWorkspaceIconBtn(Gdiplus::Graphics& g, const Gdiplus::RectF& r, UINT dpi,
                          ui::Icon icon, bool hovered, bool pressed, bool active,
                          bool disabled, bool successFlash = false) {
    const float rad = ui::pxf(7.0f, dpi);
    Gdiplus::Color bg(0, 0, 0, 0);
    Gdiplus::Color border(0, 0, 0, 0);
    Gdiplus::Color fg = ui::gpColor(ui::colors::Accent);

    if (disabled) {
        fg = ui::gpColor(ui::colors::TextMuted, 125);
    } else if (successFlash) {
        bg = ui::gpColor(RGB(0xE8, 0xF8, 0xEE));
        fg = ui::gpColor(ui::colors::Success);
    } else if (active) {
        bg = pressed ? ui::gpColor(ui::colors::BlueBadge) : ui::gpColor(ui::colors::AccentSoft);
        border = ui::gpColor(ui::colors::BlueBorder);
        fg = ui::gpColor(ui::colors::Accent);
    } else if (pressed) {
        bg = ui::gpColor(ui::colors::ControlHover);
        fg = ui::gpColor(ui::colors::AccentPressed);
    } else if (hovered) {
        bg = ui::gpColor(ui::colors::AccentSoft);
        fg = ui::gpColor(ui::colors::Accent);
    }

    if (bg.GetAlpha() > 0) ui::fillRoundedRect(g, r, rad, bg);
    if (border.GetAlpha() > 0) ui::strokeRoundedRect(g, r, rad, border, 1.0f);

    const float side = (std::min)(r.Width, r.Height) * 0.62f;
    Gdiplus::RectF ir(r.X + (r.Width - side) * 0.5f, r.Y + (r.Height - side) * 0.5f, side, side);
    ui::drawIcon(g, successFlash ? ui::Icon::Check : icon, ir, fg);
}

void drawDropdownPill(Gdiplus::Graphics& g, HDC dc, const RECT& rc, UINT dpi,
                      const wchar_t* label, bool hovered, bool pressed, bool disabled) {
    Gdiplus::RectF r = ui::toRectF(rc);
    const float rad = ui::pxf(8.0f, dpi);
    COLORREF fill = disabled ? ui::colors::ControlBg
                  : pressed  ? RGB(0xDC, 0xE3, 0xEE)
                  : hovered  ? ui::colors::ControlHover
                             : ui::colors::CardBg;
    COLORREF border = hovered && !disabled ? ui::colors::CardBorderStrong : ui::colors::CardBorder;
    ui::fillRoundedRect(g, r, rad, ui::gpColor(fill));
    ui::strokeRoundedRect(g, r, rad, ui::gpColor(border), 1.0f);

    const float cx = r.X + r.Width - ui::pxf(14.0f, dpi);
    const float cy = r.Y + r.Height * 0.5f;
    const float dx = ui::pxf(3.2f, dpi);
    const float dy = ui::pxf(2.4f, dpi);
    const float gap = ui::pxf(1.8f, dpi);
    Gdiplus::Pen pen(ui::gpColor(disabled ? ui::colors::TextMuted : ui::colors::TextSecondary),
                     ui::pxf(1.3f, dpi));
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    Gdiplus::PointF up[3] = {
        {cx - dx, cy - gap}, {cx, cy - gap - dy}, {cx + dx, cy - gap}
    };
    Gdiplus::PointF dn[3] = {
        {cx - dx, cy + gap}, {cx, cy + gap + dy}, {cx + dx, cy + gap}
    };
    g.DrawLines(&pen, up, 3);
    g.DrawLines(&pen, dn, 3);

    RECT tr = rc;
    tr.left += ui::px(12, dpi);
    tr.right -= ui::px(24, dpi);
    ui::drawText(dc, tr, label, dpi, 13, FW_MEDIUM,
                 disabled ? ui::colors::TextMuted : ui::colors::TextPrimary,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

const wchar_t* family() {
    return ::ui(ui::uiFontFamily(), ui::uiFontFamily(), ui::latinFontFamily());
}

const wchar_t* sourceName(bool withImage) {
    return withImage ? ::ui(L"识别文字", L"辨識文字", L"Recognized text") : ::ui(L"原文", L"原文", L"Source");
}

const wchar_t* resultName() { return ::ui(L"译文", L"譯文", L"Translation"); }

RECT editArea(RECT panel, UINT dpi) {
    InflateRect(&panel, -ui::px(12, dpi), -ui::px(12, dpi));
    panel.top += ui::px(32, dpi);
    return panel;
}

void place(HWND control, const RECT& r) {
    MoveWindow(control, r.left, r.top, r.right - r.left, r.bottom - r.top, TRUE);
}

SIZE outerSize(int width, int height, UINT dpi) {
    RECT bounds{0, 0, ui::px(width, dpi), ui::px(height, dpi)};
    AdjustWindowRectExForDpi(&bounds, windowStyle, FALSE, 0, dpi);
    return {bounds.right - bounds.left, bounds.bottom - bounds.top};
}
} // namespace

void minimumBounds(HWND window, LPARAM lp, bool withImage) {
    auto size = outerSize(withImage ? 680 : 500, 392, ui::windowDpi(window));
    reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {size.cx, size.cy};
}

RECT initialBounds(HWND owner, bool withImage) {
    UINT dpi = ui::windowDpi(owner);
    RECT work{0, 0, 1280, 800};
    POINT cursor{};
    GetCursorPos(&cursor);
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    HMONITOR mon = owner ? MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST)
                         : MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    if (GetMonitorInfoW(mon, &mi)) work = mi.rcWork;
    auto size = outerSize(withImage ? 960 : bsui::workspaceWidth,
                          withImage ? 640 : bsui::workspaceHeight, dpi);
    const int gap = ui::px(32, dpi);
    LONG w = std::min(size.cx, work.right - work.left - gap);
    LONG h = std::min(size.cy, work.bottom - work.top - gap);
    LONG x = work.left + (work.right - work.left - w) / 2;
    LONG y = work.top + (work.bottom - work.top - h) / 2;
    return {x, y, x + w, y + h};
}

bool Workspace::create(HWND window) {
    hwnd = window;
    dpi = ui::windowDpi(window);
    ui::applyModernWindow(hwnd, ui::colors::WorkspaceBg, true, ui::colors::TextPrimary);
    HINSTANCE inst = GetModuleHandleW(nullptr);
    auto label = [&](const wchar_t* name) {
        return CreateWindowW(L"STATIC", name, WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE | SS_NOPREFIX | SS_ENDELLIPSIS,
                             0, 0, 0, 0, hwnd, nullptr, inst, nullptr);
    };
    auto subclass = [&](HWND child, WNDPROC& original) {
        if (!child) return false;
        SetWindowLongPtrW(child, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        original = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(child, GWLP_WNDPROC,
                                                              reinterpret_cast<LONG_PTR>(childProc)));
        return original != nullptr;
    };
    auto button = [&](int id) {
        buttons[id] = CreateWindowW(L"BUTTON", caption(id).c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                                    0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(INT_PTR(id)), inst, nullptr);
        return subclass(buttons[id], buttonProc);
    };
    // A real STATIC immediately preceding each EDIT supplies its accessible name.
    sourceLabel = label(sourceName(withImage));
    sourceEdit = ui::createFlatMultilineEdit(hwnd, withImage ? 101 : SourceEdit, withImage, inst);
    if (!sourceLabel || !subclass(sourceEdit, editProc)) return false;
    if (!button(withImage ? CtrlCollapseTrans : CtrlClearSource) || !button(CtrlCopySource)) return false;
    for (int id : {CtrlLangPicker, CtrlCopyBottom, CtrlSettings, CtrlTranslatePrimary})
        if (!button(id)) return false;
    resultLabel = label(resultName());
    resultEdit = ui::createFlatMultilineEdit(hwnd, withImage ? 102 : ResultEdit, true, inst);
    if (!resultLabel || !subclass(resultEdit, editProc)) return false;
    if (withImage && !button(CtrlOpenStandalone)) return false;
    if (!button(CtrlCopyResult)) return false;
    if (withImage) {
        for (int id : {CtrlToggleBoxes, CtrlHandTool, CtrlZoomOut, CtrlFitImage, CtrlZoomIn})
            if (!button(id)) return false;
    }
    statusLabel = label(L"");
    if (!statusLabel) return false;
    for (HWND edit : {sourceEdit, resultEdit}) SendMessageW(edit, EM_SETLIMITTEXT, 0, 0);
    startFonts();
    relayout();
    if (!withImage) reset();
    return true;
}

void Workspace::startFonts() {
    ui::FontGuard edit(dpi, 16, FW_NORMAL, family());
    ui::FontGuard title(dpi, 14, FW_SEMIBOLD, family());
    ui::FontGuard status(dpi, 13, FW_NORMAL, family());
    for (HWND control : {sourceEdit, resultEdit}) {
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(edit.handle), TRUE);
        ui::setEditPadding(control, dpi, 4);
    }
    for (HWND control : {sourceLabel, resultLabel})
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(title.handle), TRUE);
    SendMessageW(statusLabel, WM_SETFONT, reinterpret_cast<WPARAM>(status.handle), TRUE);
    editFont = std::move(edit);
    labelFont = std::move(title);
    statusFont = std::move(status);
}

void Workspace::relayout() {
    RECT client{};
    GetClientRect(hwnd, &client);
    layout(client);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void Workspace::layout(const RECT& client) {
    auto px = [&](int n) { return ui::px(n, dpi); };
    // Keep the generated gutters, header, action row and footer fixed in DIPs.
    // Only the two text cards share extra height, in their original proportions.
    const auto& slots = bsui::workspaceSlots;
    int dx = client.right - px(bsui::workspaceWidth);
    int dy = client.bottom - px(bsui::workspaceHeight);
    int split = MulDiv(dy, slots[1].h, slots[1].h + slots[3].h);
    auto row = [&](int i, int top, int bottom) {
        auto r = slots[i];
        return RECT{px(r.x), px(r.y) + top, px(r.x + r.w) + dx, px(r.y + r.h) + bottom};
    };
    header = row(0, 0, 0);
    sourceCard = row(1, 0, split);
    RECT actions = row(2, split, split);
    resultCard = row(3, split, dy);
    footer = row(4, dy, dy);
    int gap = px(8);
    auto tool = [&](int id, const RECT& panel, int index) {
        int x = panel.right - px(8 + 32 * index + 30);
        int y = panel.top + px(6);
        ctrlRects[id] = {x, y, x + px(30), y + px(30)};
    };
    if (withImage) {
        imagePanel = sourceCard;
        int width = sourceCard.right - sourceCard.left - px(16);
        imagePanel.right = imagePanel.left + std::max(px(260), MulDiv(width, 42, 100));
        imagePanel.bottom = resultCard.bottom;
        rcImageCard = editArea(imagePanel, dpi);
        sourceCard.left = actions.left = resultCard.left = imagePanel.right + px(16);
        int index = 0;
        for (int id : {CtrlZoomIn, CtrlFitImage, CtrlZoomOut, CtrlHandTool, CtrlToggleBoxes})
            tool(id, imagePanel, index++);
        if (!showTransPane) {
            sourceCard.bottom = resultCard.bottom;
            OffsetRect(&actions, 0, sourceCard.bottom - actions.bottom);
            sourceCard.bottom = actions.top - px(12);
        }
    }
    tool(CtrlCopySource, sourceCard, 0);
    tool(withImage ? CtrlCollapseTrans : CtrlClearSource, sourceCard, 1);
    tool(CtrlCopyResult, resultCard, 0);
    if (withImage) tool(CtrlOpenStandalone, resultCard, 1);
    if (!showTransPane) ctrlRects[CtrlCopyResult] = ctrlRects[CtrlOpenStandalone] = {};
    auto titleRect = [&](RECT r) {
        return RECT{r.left + px(24), r.top + px(6), r.right - px(76), r.top + px(36)};
    };
    sourceTitle = titleRect(sourceCard);
    resultTitle = titleRect(resultCard);
    int right = actions.right;
    auto action = [&](int id, int w) {
        ctrlRects[id] = {right - px(w), actions.top + px(2), right, actions.bottom - px(2)};
        right -= px(w) + gap;
    };
    action(CtrlTranslatePrimary, 124);
    action(CtrlSettings, 36);
    ctrlRects[CtrlCopyBottom] = {};
    if (right - actions.left >= px(260)) action(CtrlCopyBottom, 112);
    ctrlRects[CtrlLangPicker] = {actions.left, actions.top + px(2),
                                 std::min<LONG>(right, actions.left + px(152)), actions.bottom - px(2)};
    statusRect = hintRect = footer;
    hintRect.left = footer.right - std::min<LONG>(px(232), (footer.right - footer.left) * 2 / 5);
    statusRect.right = hintRect.left - gap;
    if (!hwnd) return;
    place(sourceLabel, sourceTitle);
    place(sourceEdit, editArea(sourceCard, dpi));
    updateEditScrollBar(sourceEdit);
    if (showTransPane) {
        place(resultLabel, resultTitle);
        place(resultEdit, editArea(resultCard, dpi));
        updateEditScrollBar(resultEdit);
    }
    for (HWND child : {resultLabel, resultEdit}) ShowWindow(child, showTransPane ? SW_SHOWNA : SW_HIDE);
    place(statusLabel, statusRect);
    for (int id = 1; id < CtrlCount; ++id) {
        HWND button = buttons[id];
        if (!button) continue;
        bool visible = !IsRectEmpty(&ctrlRects[id]);
        if (visible) place(button, ctrlRects[id]);
        else if (GetFocus() == button) SetFocus(sourceEdit);
        ShowWindow(button, visible ? SW_SHOWNA : SW_HIDE);
    }
    refreshActions();
}

bool Workspace::isCtrlEnabled(int id) const {
    switch (id) {
    case CtrlClearSource:
    case CtrlCopySource:
    case CtrlOpenStandalone: return sourceReady && (!hwnd || GetWindowTextLengthW(sourceEdit) > 0);
    case CtrlCopyBottom: return withImage ? isCtrlEnabled(CtrlCopySource) : isCtrlEnabled(CtrlCopyResult);
    case CtrlCopyResult: return result == Result::Success;
    case CtrlTranslatePrimary: return sourceReady && !translating;
    case CtrlLangPicker: return !translating;
    case CtrlSettings:
    case CtrlCollapseTrans: return true;
    default: return imageToolEnabled(id);
    }
}

const wchar_t* Workspace::ctrlTooltip(int id) const {
    switch (id) {
    case CtrlClearSource: return ::ui(L"清空原文", L"清空原文", L"Clear source");
    case CtrlToggleBoxes:    return imageToolActive(id) ? ::ui(L"隐藏识别框", L"隱藏辨識框", L"Hide outlines")
                                          : ::ui(L"显示识别框", L"顯示辨識框", L"Show outlines");
    case CtrlHandTool:       return ::ui(L"拖动原图", L"拖動原圖", L"Pan image");
    case CtrlZoomOut:        return ::ui(L"缩小原图", L"縮小原圖", L"Zoom out");
    case CtrlFitImage:       return ::ui(L"适应画布", L"適合畫布", L"Fit image");
    case CtrlZoomIn:         return ::ui(L"放大原图", L"放大原圖", L"Zoom in");
    case CtrlCollapseTrans:  return showTransPane ? ::ui(L"收起翻译面板", L"收起翻譯面板", L"Hide translation")
                                              : ::ui(L"展开翻译面板", L"展開翻譯面板", L"Show translation");
    case CtrlCopySource: return withImage ? ::ui(L"复制识别文字", L"複製辨識文字", L"Copy recognized text")
                                          : ::ui(L"复制原文", L"複製原文", L"Copy source");
    case CtrlOpenStandalone: return ::ui(L"在独立翻译窗口中打开", L"在獨立翻譯視窗中開啟", L"Open in translation window");
    case CtrlCopyResult: return ::ui(L"复制译文", L"複製譯文", L"Copy translation");
    case CtrlLangPicker: return ::ui(L"选择目标语言", L"選擇目標語言", L"Choose target language");
    case CtrlCopyBottom: return ctrlTooltip(withImage ? CtrlCopySource : CtrlCopyResult);
    case CtrlSettings: return ::ui(L"模型与服务设置", L"模型與服務設定", L"Model & service settings");
    default: return ::ui(L"Ctrl + Enter 快捷翻译", L"Ctrl + Enter 快捷翻譯", L"Ctrl + Enter to translate");
    }
}

std::wstring Workspace::caption(int id) const {
    if (id == CtrlLangPicker)
        return std::wstring(::ui(L"目标 · ", L"目標 · ", L"To · ")) + targetLanguageLabel(targetLang);
    if (id == CtrlTranslatePrimary) {
        if (translating) return ::ui(L"翻译中…", L"翻譯中…", L"Translating…");
        return result == Result::Success ? ::ui(L"重新翻译", L"重新翻譯", L"Retranslate") : ::ui(L"翻译", L"翻譯", L"Translate");
    }
    return ctrlTooltip(id);
}

void Workspace::refreshActions() {
    for (int id = 1; id < CtrlCount; ++id) {
        HWND button = buttons[id];
        if (!button) continue;
        bool enabled = isCtrlEnabled(id);
        if (!enabled && GetFocus() == button) SetFocus(sourceEdit);
        EnableWindow(button, enabled);
        if (id == CtrlTranslatePrimary || id == CtrlLangPicker || id == CtrlToggleBoxes || id == CtrlCollapseTrans)
            SetWindowTextW(button, caption(id).c_str());
        InvalidateRect(button, nullptr, FALSE);
    }
}

void Workspace::setStatus(const std::wstring& message, bool error) {
    statusText = message;
    statusIsError = error;
    if (statusLabel) SetWindowTextW(statusLabel, statusText.c_str());
}

void Workspace::setSource(const wchar_t* text) {
    programmaticEdit = true;
    SetWindowTextW(sourceEdit, text);
    programmaticEdit = false;
    updateEditScrollBar(sourceEdit);
}

void Workspace::setResultDisplay(const std::wstring& text, Result kind) {
    result = kind;
    SetWindowTextW(resultEdit, text.c_str());
    updateEditScrollBar(resultEdit);
    refreshActions();
}

void Workspace::reset() {
    KillTimer(hwnd, kTimerTranslate);
    pending = {};
    translating = false;
    copyFlashCtrl = CtrlNone;
    setResultDisplay(sourceReady ? ::ui(L"点击「翻译」后，译文将显示在这里。",
                                        L"點擊「翻譯」後，譯文將顯示在這裡。",
                                        L"Click Translate to see the translation here.") : L"", Result::Placeholder);
    if (sourceReady) setStatus(::ui(L"翻译前将请你确认发送原文的服务地址。",
                                    L"翻譯前將請你確認傳送原文的服務網址。",
                                    L"Confirm the service URL before sending text."));
}

void Workspace::startTranslate(bool automatic) {
    if (!sourceReady || translating || pending.valid()) return;
    if (!showTransPane) {
        showTransPane = true;
        relayout();
    }
    std::wstring source = readText(sourceEdit);
    if (source.empty()) {
        setResultDisplay(::ui(L"请输入原文。", L"請輸入原文。", L"Enter source text."), Result::Error);
        setStatus(::ui(L"请先输入需要翻译的原文", L"請先輸入需要翻譯的原文", L"Enter source text first"), true);
        SetFocus(sourceEdit);
        return;
    }
    Service service = settings();
    if (service.url.empty() || service.model.empty()) {
        setResultDisplay(
            ::ui(L"请先设置翻译服务地址和模型。", L"請先設定翻譯服務網址和模型。", L"Set the service URL and model first."),
            Result::Error);
        setStatus(::ui(L"尚未配置翻译服务", L"尚未設定翻譯服務", L"Configure translation service first"), true);
        if (!automatic) showSettings(GetWindow(hwnd, GW_OWNER));
        return;
    }
    std::wstring confirmation = std::wstring(::ui(
        L"将原文发送到以下服务？\n",
        L"將原文傳送到以下服務？\n",
        L"Send source text to this service?\n")) + service.url;
    if (MessageBoxW(hwnd, confirmation.c_str(), L"BloodSnap", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) {
        return;
    }
    std::wstring target = targetLanguagePrompt(targetLang);
    try {
        std::packaged_task<std::wstring(Service, std::wstring, std::wstring)> task(translateText);
        pending = task.get_future();
        if (!SetTimer(hwnd, kTimerTranslate, 100, nullptr)) throw L"timer";
        std::thread(std::move(task), std::move(service), std::move(source), std::move(target)).detach();
        translating = true;
        setStatus(::ui(L"正在翻译…", L"翻譯中…", L"Translating…"), false);
        setResultDisplay(::ui(L"翻译中…", L"翻譯中…", L"Translating…"), Result::Placeholder);
    } catch (...) {
        reset();
        setResultDisplay(::ui(L"无法启动翻译任务。", L"無法啟動翻譯任務。", L"Failed to start translation."),
                         Result::Error);
        setStatus(::ui(L"翻译启动失败", L"翻譯啟動失敗", L"Failed to start translation"), true);
    }
}

void Workspace::pollTranslate() {
    if (!pending.valid() || pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    KillTimer(hwnd, kTimerTranslate);
    translating = false;
    try {
        std::wstring output = pending.get();
        // The service currently reports errors as text. Avoid matching a normal
        // translation just because it starts with a word such as “翻译服务”.
        bool error = output.empty() || output.rfind(L"翻译请求失败，HTTP ", 0) == 0;
        for (auto message : {L"翻译服务返回的文字编码无效。", L"翻译服务响应格式错误或译文为空。", L"翻译服务地址无效。",
                             L"原文编码无效。", L"网络初始化失败。", L"无法初始化翻译请求。", L"连接翻译服务失败，请检查网络或地址。",
                             L"读取译文失败。", L"翻译响应超过 2 MiB。", L"无法初始化翻译组件。", L"翻译失败。", L"内存不足"})
            if (output == message) error = true;
        setResultDisplay(output.empty() ? L"译文为空。" : output, error ? Result::Error : Result::Success);
        setStatus(error ? ::ui(L"翻译未完成，请查看译文栏", L"翻譯未完成，請查看譯文欄", L"Check the result for details")
                        : ::ui(L"翻译完成", L"翻譯完成", L"Translation complete"), error);
    } catch (...) {
        setResultDisplay(::ui(L"翻译失败。", L"翻譯失敗。", L"Translation failed."), Result::Error);
        setStatus(::ui(L"翻译失败", L"翻譯失敗", L"Translation failed"), true);
    }
}

void Workspace::showLanguageMenu() {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    for (int i = 0; i < 4; ++i) {
        UINT flags = MF_STRING | (i == targetLang ? MF_CHECKED : 0);
        AppendMenuW(menu, flags, static_cast<UINT_PTR>(10 + i), targetLanguageLabel(i));
    }
    POINT pt{ctrlRects[CtrlLangPicker].left, ctrlRects[CtrlLangPicker].bottom};
    ClientToScreen(hwnd, &pt);
    int chosen = TrackPopupMenu(
        menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_LEFTBUTTON,
        pt.x, pt.y + ui::px(4, dpi), 0, hwnd, nullptr);
    DestroyMenu(menu);
    if (chosen >= 10 && chosen <= 13) {
        int nextLang = chosen - 10;
        if (nextLang != targetLang) {
            targetLang = nextLang;
            reset();
        }
    }
}

void Workspace::activateControl(int id) {
    if (!isCtrlEnabled(id)) return;
    switch (id) {
    case CtrlClearSource:
        setSource(L"");
        reset();
        SetFocus(sourceEdit);
        break;
    case CtrlCopyBottom:
    case CtrlCopyResult:
    case CtrlCopySource: {
        bool source = id == CtrlCopySource || (id == CtrlCopyBottom && withImage);
        if (copyWideText(hwnd, readText(source ? sourceEdit : resultEdit))) {
            setStatus(source ? ::ui(L"已复制原文", L"已複製原文", L"Copied source text")
                             : ::ui(L"已复制译文", L"已複製譯文", L"Copied translation"));
            if (copyFlashCtrl != CtrlNone) InvalidateRect(buttons[copyFlashCtrl], nullptr, FALSE);
            if (SetTimer(hwnd, kTimerCopyFlash, 1200, nullptr)) copyFlashCtrl = id;
            InvalidateRect(buttons[id], nullptr, FALSE);
        }
        break;
    }
    case CtrlCollapseTrans:
        showTransPane = !showTransPane;
        relayout();
        break;
    case CtrlLangPicker: showLanguageMenu(); break;
    case CtrlSettings: showSettings(GetWindow(hwnd, GW_OWNER)); break;
    case CtrlTranslatePrimary: startTranslate(); break;
    default: imageAction(id); break;
    }
}

void Workspace::drawAction(HDC dc, RECT rc, int id, UINT flags) const {
    ui::ButtonState st{};
    st.hovered = hoverCtrl == id;
    st.pressed = (flags & ODS_SELECTED) != 0;
    st.disabled = (flags & ODS_DISABLED) != 0 || !isCtrlEnabled(id);
    bool flashed = copyFlashCtrl == id;
    const bool action = id == CtrlLangPicker || id == CtrlCopyBottom || id == CtrlTranslatePrimary || id == CtrlSettings;
    Gdiplus::Graphics g(dc);
    ui::initGraphics(g);
    auto r = ui::toRectF(rc);
    Gdiplus::SolidBrush backdrop(ui::gpColor(action ? ui::colors::WorkspaceBg : ui::colors::CardBg));
    g.FillRectangle(&backdrop, r);
    if (id == CtrlLangPicker) {
        drawDropdownPill(g, dc, rc, dpi, caption(id).c_str(), st.hovered, st.pressed, st.disabled);
    } else if (action) {
        bool primary = id == CtrlTranslatePrimary;
        ui::drawButton(g, r, dpi, nullptr, primary ? ui::ButtonStyle::Primary : ui::ButtonStyle::Secondary,
                       st, id == CtrlSettings ? ui::Icon::Gear : ui::Icon::None, ui::pxf(10, dpi));
        if (id != CtrlSettings) {
            std::wstring text = caption(id);
            RECT label = rc;
            if (id == CtrlCopyBottom) {
                text = flashed ? ::ui(L"已复制", L"已複製", L"Copied") : withImage ? ::ui(L"复制文本", L"複製文字", L"Copy text")
                                                                              : ::ui(L"复制译文", L"複製譯文", L"Copy");
                int side = ui::px(17, dpi), gap = ui::px(6, dpi);
                int width = ui::measureTextWidth(dc, text.c_str(), dpi, 14, FW_SEMIBOLD, family());
                int x = rc.left + (rc.right - rc.left - side - gap - width) / 2;
                int y = rc.top + (rc.bottom - rc.top - side) / 2;
                ui::drawIcon(g, flashed ? ui::Icon::Check : ui::Icon::Copy,
                             ui::toRectF({x, y, x + side, y + side}),
                             ui::gpColor(st.disabled ? ui::colors::TextMuted : ui::colors::Accent));
                label.left += side + gap;
            }
            ui::drawText(dc, label, text.c_str(), dpi, 14, FW_SEMIBOLD,
                         primary ? ui::colors::TextOnAccent : st.disabled ? ui::colors::TextMuted : ui::colors::TextPrimary,
                         DT_CENTER | DT_VCENTER | DT_SINGLELINE, family());
        }
    } else {
        ui::Icon icon = ui::Icon::Copy;
        switch (id) {
        case CtrlClearSource: icon = ui::Icon::Trash; break;
        case CtrlToggleBoxes: icon = ui::Icon::Region; break;
        case CtrlHandTool: icon = ui::Icon::Hand; break;
        case CtrlZoomOut: icon = ui::Icon::ZoomOut; break;
        case CtrlFitImage: icon = ui::Icon::Fit; break;
        case CtrlZoomIn: icon = ui::Icon::ZoomIn; break;
        case CtrlCollapseTrans: icon = showTransPane ? ui::Icon::ChevronUp : ui::Icon::ChevronDown; break;
        case CtrlOpenStandalone: icon = ui::Icon::Translate; break;
        }
        drawWorkspaceIconBtn(g, r, dpi, icon, st.hovered, st.pressed, imageToolActive(id), st.disabled, flashed);
    }
    if (flags & ODS_FOCUS) {
        r.Inflate(-ui::pxf(3, dpi), -ui::pxf(3, dpi));
        ui::strokeRoundedRect(g, r, ui::pxf(7, dpi),
                              ui::gpColor(id == CtrlTranslatePrimary ? ui::colors::TextOnAccent : ui::colors::Accent),
                              ui::pxf(1.5f, dpi));
    }
}

bool Workspace::paint(HDC target, const RECT& client) {
    ui::DoubleBuffer buf(target, client);
    HDC dc = buf.dc();
    Gdiplus::Graphics g(dc);
    ui::initGraphics(g);
    if (g.Clear(ui::gpColor(ui::colors::WorkspaceBg)) != Gdiplus::Ok) return false;
    auto px = [&](int n) { return ui::px(n, dpi); };
    RECT badge = header;
    badge.right = badge.left + px(40);
    ui::drawIconBadge(g, ui::toRectF(badge), ui::pxf(12, dpi), ui::colors::BlueBadge,
                      withImage ? ui::Icon::Ocr : ui::Icon::Translate, ui::colors::Accent);
    RECT title = header;
    title.left = badge.right + px(12);
    auto heading = withImage ? ::ui(L"本地识字", L"本地辨識", L"Local OCR")
                             : ::ui(L"翻译工作区", L"翻譯工作區", L"Translation workspace");
    ui::drawText(dc, title, heading, dpi, 21, FW_BOLD, ui::colors::TextPrimary,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE, family());
    RECT engine = header;
    engine.left = engine.right - px(112);
    InflateRect(&engine, 0, -px(6));
    ui::fillRoundedRect(g, ui::toRectF(engine), ui::pxf(14, dpi), ui::gpColor(ui::colors::BlueBadge));
    ui::drawText(dc, engine, withImage ? L"Windows OCR" : ::ui(L"模型翻译", L"模型翻譯", L"Model translation"),
                 dpi, 12, FW_SEMIBOLD, ui::colors::AccentPressed,
                 DT_CENTER | DT_VCENTER | DT_SINGLELINE, withImage ? ui::latinFontFamily() : family());
    auto panel = [&](const RECT& card, HWND edit, COLORREF color) {
        auto rect = ui::toRectF(card);
        ui::drawInputFrame(g, rect, ui::pxf(14, dpi), edit && GetFocus() == edit);
        Gdiplus::RectF marker(rect.X + px(14), rect.Y + px(14), ui::pxf(4, dpi), ui::pxf(14, dpi));
        ui::fillRoundedRect(g, marker, ui::pxf(2, dpi), ui::gpColor(color));
    };
    if (withImage) {
        panel(imagePanel, nullptr, ui::colors::OrangeIcon);
        RECT imageTitle = imagePanel;
        imageTitle.left += px(24);
        imageTitle.top += px(6);
        imageTitle.bottom = imageTitle.top + px(30);
        imageTitle.right = ctrlRects[CtrlToggleBoxes].left;
        ui::drawText(dc, imageTitle, ::ui(L"原图", L"原圖", L"Image"), dpi, 14, FW_SEMIBOLD,
                     ui::colors::TextPrimary, DT_LEFT | DT_VCENTER | DT_SINGLELINE, family());
        if (RectVisible(target, &rcImageCard)) paintImage(g);
    }
    panel(sourceCard, sourceEdit, ui::colors::Accent);
    if (showTransPane) panel(resultCard, resultEdit, ui::colors::PurpleIcon);
    int hint = hoverCtrl;
    if (hwnd && hint == CtrlNone) {
        HWND focus = GetFocus();
        if (focus && GetParent(focus) == hwnd && focus != sourceEdit && focus != resultEdit) hint = GetDlgCtrlID(focus);
    }
    ui::drawText(dc, hintRect, ctrlTooltip(hint), dpi, 13, FW_NORMAL, ui::colors::TextSecondary,
                 DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS, family());
    if (!hwnd) {
        // Offline preview: the parent surfaces and owner-drawn buttons are the
        // production renderers. Only native STATIC and EDIT text needs a stand-in.
        result = Result::Success;
        auto field = [&](RECT titleRect, const wchar_t* name, RECT card, const wchar_t* value) {
            ui::drawText(dc, titleRect, name, dpi, 14, FW_SEMIBOLD, ui::colors::TextPrimary,
                         DT_LEFT | DT_VCENTER | DT_SINGLELINE, family());
            RECT body = editArea(card, dpi);
            InflateRect(&body, -px(4), 0);
            ui::drawText(dc, body, value, dpi, 16, FW_NORMAL, ui::colors::TextPrimary,
                         DT_LEFT | DT_WORDBREAK, family());
        };
        field(sourceTitle, sourceName(false), sourceCard,
              L"The library opens at nine on Saturday.\r\nMeet me by the window in the reading room.");
        field(resultTitle, resultName(), resultCard, L"图书馆周六上午九点开门。\r\n我们在阅览室靠窗的位置见。");
        ui::drawText(dc, statusRect, ::ui(L"翻译完成", L"翻譯完成", L"Translation complete"), dpi, 13,
                     FW_NORMAL, ui::colors::TextSecondary, DT_LEFT | DT_VCENTER | DT_SINGLELINE, family());
        for (int id = 1; id < CtrlCount; ++id)
            if (!IsRectEmpty(&ctrlRects[id])) drawAction(dc, ctrlRects[id], id, 0);
    }
    return g.GetLastStatus() == Gdiplus::Ok;
}

LRESULT CALLBACK Workspace::childProc(HWND child, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<Workspace*>(GetWindowLongPtrW(child, GWLP_USERDATA));
    bool edit = child == state->sourceEdit || child == state->resultEdit;
    WNDPROC original = edit ? state->editProc : state->buttonProc;
    if (msg == WM_SETFOCUS) state->lastFocus = child;
    if (edit) {
        if (msg == WM_GETDLGCODE && wp == VK_TAB && !state->composing)
            return CallWindowProcW(original, child, msg, wp, lp) & ~(DLGC_WANTALLKEYS | DLGC_WANTTAB);
        if (msg == WM_IME_STARTCOMPOSITION) state->composing = true;
        if (msg == WM_IME_ENDCOMPOSITION || msg == WM_KILLFOCUS) state->composing = false;
        // Consume the translated character once, not both WM_KEYDOWN and WM_CHAR.
        // Forward ordinary Enter, composition and all native selection messages.
        if (msg == WM_CHAR && !state->composing && (GetKeyState(VK_CONTROL) & 0x8000)) {
            if (wp == 1) {
                SendMessageW(child, EM_SETSEL, 0, -1);
                if (child == state->sourceEdit) state->syncBoxSelectionFromEdit();
                return 0;
            }
            if (wp == '\n' || wp == '\r') {
                if (!(lp & (1L << 30))) state->startTranslate();
                return 0;
            }
        }
    } else {
        int id = GetDlgCtrlID(child);
        if (msg == WM_KEYDOWN && wp == VK_RETURN) {
            if (!(lp & (1L << 30))) SendMessageW(child, BM_CLICK, 0, 0);
            return 0;
        }
        if (msg == WM_MOUSEMOVE && state->hoverCtrl != id) {
            TRACKMOUSEEVENT tme{sizeof tme, TME_LEAVE, child, 0};
            TrackMouseEvent(&tme);
            state->hoverCtrl = id;
            InvalidateRect(child, nullptr, FALSE);
            InvalidateRect(state->hwnd, &state->hintRect, FALSE);
        }
        if (msg == WM_MOUSELEAVE && state->hoverCtrl == id) {
            state->hoverCtrl = CtrlNone;
            InvalidateRect(child, nullptr, FALSE);
            InvalidateRect(state->hwnd, &state->hintRect, FALSE);
        }
    }
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) InvalidateRect(state->hwnd, nullptr, FALSE);
    LRESULT value = CallWindowProcW(original, child, msg, wp, lp);
    if ((msg == WM_LBUTTONUP || msg == WM_KEYUP) && edit && child == state->sourceEdit)
        state->syncBoxSelectionFromEdit();
    return value;
}

LRESULT Workspace::dispatch(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_DPICHANGED: {
        dpi = HIWORD(wp);
        const RECT& r = *reinterpret_cast<const RECT*>(lp);
        SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        [[fallthrough]];
    }
    case ui::fontChangedMessage:
        startFonts();
        relayout();
        return 0;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) relayout();
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT client{};
        GetClientRect(hwnd, &client);
        paint(dc, client);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DRAWITEM: {
        auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if (item.CtlType != ODT_BUTTON || item.CtlID >= CtrlCount) break;
        drawAction(item.hDC, item.rcItem, item.CtlID, item.itemState);
        return TRUE;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wp);
        HWND child = reinterpret_cast<HWND>(lp);
        COLORREF fg = ui::colors::TextPrimary;
        COLORREF bg = ui::colors::CardBg;
        if (child == statusLabel) {
            fg = statusIsError ? ui::colors::Danger : ui::colors::TextSecondary;
            bg = ui::colors::WorkspaceBg;
        } else if (child == resultEdit) {
            if (result == Result::Error) fg = ui::colors::Danger;
            if (result == Result::Placeholder) fg = ui::colors::TextSecondary;
        } else if (child == sourceEdit && !sourceReady) fg = ui::colors::TextSecondary;
        SetBkColor(dc, bg);
        SetDCBrushColor(dc, bg);
        SetTextColor(dc, fg);
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (reinterpret_cast<HWND>(lp) == sourceEdit && HIWORD(wp) == EN_CHANGE) {
            if (!programmaticEdit && sourceReady) {
                sourceChanged();
                updateEditScrollBar(sourceEdit);
                if (translating || result != Result::Placeholder || copyFlashCtrl != CtrlNone) reset();
                else {
                    bool hasText = GetWindowTextLengthW(sourceEdit) > 0;
                    if (hasText != !!IsWindowEnabled(buttons[CtrlCopySource])) refreshActions();
                }
            }
            return 0;
        }
        if (HIWORD(wp) == BN_CLICKED) {
            if (withImage && !lp && (id == 1 || id == 2)) id = id == 1 ? CtrlCopySource : CtrlOpenStandalone;
            if (id > 0 && id < CtrlCount && buttons[id]) activateControl(id);
        }
        return 0;
    }
    case WM_TIMER:
        if (wp == kTimerTranslate) pollTranslate();
        if (wp == kTimerCopyFlash) {
            KillTimer(hwnd, kTimerCopyFlash);
            if (copyFlashCtrl != CtrlNone) InvalidateRect(buttons[copyFlashCtrl], nullptr, FALSE);
            copyFlashCtrl = CtrlNone;
        }
        return 0;
    case WM_SETFOCUS:
        SetFocus(lastFocus && IsWindowVisible(lastFocus) && IsWindowEnabled(lastFocus) ? lastFocus : sourceEdit);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
} // namespace bloodsnap::text

namespace {
using namespace bloodsnap::text;
HWND windowHandle = nullptr;

LRESULT CALLBACK proc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    auto* state = reinterpret_cast<Workspace*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (msg == WM_GETMINMAXINFO) {
        minimumBounds(window, lp, false);
        return 0;
    }
    if (msg == WM_CREATE) {
        state = new (std::nothrow) Workspace;
        if (!state) return -1;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        return state->create(window) ? 0 : -1;
    }
    if (msg == WM_NCDESTROY) {
        windowHandle = nullptr;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        delete state;
    } else if (state) return state->dispatch(msg, wp, lp);
    return DefWindowProcW(window, msg, wp, lp);
}
} // namespace

void showTranslation(HWND owner, const wchar_t* text) {
    if (!windowHandle) {
        WNDCLASSW c{};
        c.lpfnWndProc = proc;
        c.hInstance = GetModuleHandleW(nullptr);
        c.hIcon = LoadIconW(c.hInstance, MAKEINTRESOURCEW(101));
        c.lpszClassName = L"BloodSnap.Translation";
        c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&c);
        RECT r = initialBounds(owner, false);
        windowHandle = CreateWindowW(
            c.lpszClassName,
            ::ui(L"BloodSnap · 翻译工作区", L"BloodSnap · 翻譯工作區", L"BloodSnap · Translation"),
            windowStyle, r.left, r.top, r.right - r.left, r.bottom - r.top, owner, nullptr, c.hInstance, nullptr);
    }
    if (windowHandle) {
        auto* state = reinterpret_cast<Workspace*>(GetWindowLongPtrW(windowHandle, GWLP_USERDATA));
        if (state && text) {
            state->setSource(text);
            state->reset();
        }
        ShowWindow(windowHandle, SW_SHOWNORMAL);
        SetForegroundWindow(windowHandle);
    }
}

bool renderWorkspacePreview(HDC dc, int dpi) {
    if (!dc || dpi <= 0) return false;
    Workspace preview;
    preview.dpi = dpi;
    RECT client{0, 0, bloodsnap::ui::px(bsui::workspaceWidth, dpi), bloodsnap::ui::px(bsui::workspaceHeight, dpi)};
    preview.layout(client);
    return preview.paint(dc, client);
}
