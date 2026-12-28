#pragma once

#include "service.h"
#include "ui_theme.h"
#include "../ui/bloodui_layout.h"
#include <future>

namespace bloodsnap::text {

// Retain the standalone window's EDIT and legacy command IDs.
enum ControlId {
    CtrlNone = 0, SourceEdit, CtrlLangPicker, CtrlTranslatePrimary, ResultEdit,
    CtrlSettings, CtrlCopyBottom, CtrlClearSource, CtrlCopySource, CtrlCopyResult,
    CtrlToggleBoxes, CtrlHandTool, CtrlZoomOut, CtrlFitImage, CtrlZoomIn,
    CtrlCollapseTrans, CtrlOpenStandalone, CtrlCount
};

constexpr UINT_PTR kTimerOcr = 1;
constexpr UINT_PTR kTimerTranslate = 2;
constexpr UINT_PTR kTimerCopyFlash = 3;
constexpr DWORD windowStyle = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
RECT initialBounds(HWND owner, bool withImage);
void minimumBounds(HWND window, LPARAM lp, bool withImage);

// The same layout, painting and native controls back both workspaces. The OCR
// window adds a preview column and retains ownership of the capture and job.
struct Workspace {
    explicit Workspace(bool image = false) : withImage(image) {}
    virtual ~Workspace() = default;
    bool create(HWND window);
    LRESULT dispatch(UINT msg, WPARAM wp, LPARAM lp);
    bool paint(HDC target, const RECT& client);
    virtual void layout(const RECT& client);
    void setSource(const wchar_t* text);
    void setStatus(const std::wstring& message, bool error = false);
    virtual void reset();
    virtual void startTranslate(bool automatic = false);
    void refreshActions();

    HWND hwnd = nullptr, sourceEdit = nullptr, resultEdit = nullptr;
    UINT dpi = 96;
    const bool withImage;
    bool sourceReady = !withImage;
    bool showTransPane = true;
    RECT rcImageCard{};
    RECT ctrlRects[CtrlCount]{};

    virtual bool imageToolEnabled(int) const { return false; }
    virtual bool imageToolActive(int) const { return false; }
    virtual void imageAction(int) {}
    virtual void paintImage(Gdiplus::Graphics&) {}
    virtual void sourceChanged() {}
    virtual void syncBoxSelectionFromEdit() {}

protected:
    HWND sourceLabel = nullptr;
    int copyFlashCtrl = CtrlNone;
    virtual bool isCtrlEnabled(int id) const;
    virtual const wchar_t* ctrlTooltip(int id) const;
    virtual std::wstring caption(int id) const;

private:
    HWND resultLabel = nullptr, statusLabel = nullptr;
    HWND buttons[CtrlCount]{}, lastFocus = nullptr;
    WNDPROC editProc = nullptr, buttonProc = nullptr;
    ui::FontGuard editFont, labelFont, statusFont;
    RECT header{}, sourceCard{}, resultCard{}, imagePanel{}, footer{};
    RECT sourceTitle{}, resultTitle{}, statusRect{}, hintRect{};
    int hoverCtrl = CtrlNone, targetLang = 0;
    bool programmaticEdit = false, composing = false;
    std::future<std::wstring> pending;
    bool translating = false, statusIsError = false;
    std::wstring statusText;
    enum class Result { Placeholder, Success, Error } result = Result::Placeholder;

    void setResultDisplay(const std::wstring& text, Result kind);
    void pollTranslate();
    void showLanguageMenu();
    void activateControl(int id);
    void startFonts();
    void relayout();
    void drawAction(HDC dc, RECT rc, int id, UINT flags) const;
    static LRESULT CALLBACK childProc(HWND child, UINT msg, WPARAM wp, LPARAM lp);
};

} // namespace bloodsnap::text
