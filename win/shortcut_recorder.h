#pragma once
#include "launcher_hotkey.h"
#include "ui_theme.h"
#include <imm.h>

namespace bloodsnap::launcher {

// Only capture keys while the recorder is active. A chord already registered
// by BloodSnap arrives as WM_HOTKEY on the launcher instead of WM_KEYDOWN.
struct ShortcutRecorder {
    HWND owner, home;
    Hotkey& target;
    Hotkey* bindings;
    size_t count;
    const wchar_t* (*name)(int);
    Chord draft = target.binding;
    std::wstring warning{};
    HWND dialog = nullptr;
    bool done = false;
    enum { Reset = 3, Clear = 4 };

    static UINT modifiers() {
        return (GetKeyState(VK_CONTROL)<0 ? MOD_CONTROL : 0) | (GetKeyState(VK_MENU)<0 ? MOD_ALT : 0) |
               (GetKeyState(VK_SHIFT)<0 ? MOD_SHIFT : 0) |
               (GetKeyState(VK_LWIN)<0 || GetKeyState(VK_RWIN)<0 ? MOD_WIN : 0);
    }
    // Some IMEs still send VK_PROCESSKEY (229). Recover the physical key
    // before TranslateMessage can turn it into composition text.
    static UINT recordedKey(const MSG& msg) {
        UINT vk = UINT(msg.wParam);
        if (vk != VK_PROCESSKEY) return vk;
        UINT scan = (msg.lParam >> 16) & 0xff;
        if (scan) {
            if (msg.lParam & (1L << 24)) scan |= 0xe000;
            vk = MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX);
        }
        if (!vk || vk == VK_PROCESSKEY) vk = ImmGetVirtualKey(msg.hwnd);
        return vk == VK_PROCESSKEY ? 0 : vk;
    }
    void choose(Chord value) {
        draft = value;
        warning.clear();
        if (!draft.valid()) warning = draft.key == VK_F12 ? L"Windows 为调试器保留了 F12，请换一个键。" :
            L"请搭配 Shift、Ctrl、Alt 或 Win，或使用功能键。";
        for (size_t i=0; draft.key && i<count; ++i) {
            if (&bindings[i]!=&target && bindings[i].binding==draft) {
                warning = std::wstring(L"已用于「") + name(bindings[i].action) + L"」，请换一个组合。";
                break;
            }
        }
        EnableWindow(GetDlgItem(dialog,IDOK),warning.empty());
        InvalidateRect(dialog,nullptr,FALSE);
    }
    void click(int id) {
        if (id==IDCANCEL) { done=true; return; }
        if (id==Reset) choose(target.original);
        if (id==Clear) choose({});
        if (id==IDOK && IsWindowEnabled(GetDlgItem(dialog,IDOK))) {
            auto result=target.change(home,draft);
            if (result==Hotkey::Result::Ok) { done=true; return; }
            warning=result==Hotkey::Result::SaveFailed ? L"保存失败，原快捷键已保留。" :
                L"系统或其他程序已占用这个组合，请换一个或重试。";
            InvalidateRect(dialog,nullptr,FALSE);
        }
        SetFocus(dialog);
    }
    void key(UINT vk,UINT mods) {
        if (!vk || vk==VK_PROCESSKEY || (vk>=VK_LSHIFT && vk<=VK_RMENU)) return;
        if (vk==VK_ESCAPE) { click(IDCANCEL); return; }
        if (!mods && vk==VK_RETURN) { click(IDOK); return; }
        if (!mods && (vk==VK_BACK || vk==VK_DELETE)) { choose({}); return; }
        if (vk==VK_SHIFT || vk==VK_CONTROL || vk==VK_MENU || vk==VK_LWIN || vk==VK_RWIN) return;
        choose({vk,mods});
    }
    void paint(HDC dc) const {
        const UINT dpi=ui::windowDpi(dialog);
        auto rect=[&](int x,int y,int w,int h){return ui::slotRect({x,y,w,h},dpi);};
        const auto field=rect(20,43,392,52);
        {
            Gdiplus::Graphics g(dc);
            ui::initGraphics(g,true);
            g.Clear(ui::gpColor(ui::colors::CanvasBg));
            ui::drawInputFrame(g,ui::toRectF(field),ui::pxf(8,dpi),true);
        }
        auto center=DT_CENTER|DT_VCENTER|DT_SINGLELINE;
        ui::drawText(dc,rect(20,8,392,31),L"直接按下新组合键，按回车应用，Esc 取消",dpi,13,FW_MEDIUM,ui::colors::TextPrimary,center);
        auto label=draft.key ? draft.label() : std::wstring(L"未设置");
        ui::drawText(dc,field,label.c_str(),dpi,18,FW_SEMIBOLD,ui::colors::Accent,center);
        const wchar_t* hint = draft.mods == MOD_SHIFT && draft.key >= '0' && draft.key <= 'Z'
            ? L"此组合也会在打字时触发，可能影响大写字母或符号输入。"
            : L"可搭配 Shift、Ctrl、Alt 或 Win。退格键可清除。";
        ui::drawText(dc,rect(10,98,412,31),warning.empty() ? hint : warning.c_str(),
                     dpi,12,FW_NORMAL,warning.empty() ? ui::colors::TextSecondary : ui::colors::Danger,center);
    }
    static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
        auto self=reinterpret_cast<ShortcutRecorder*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if (!self) return DefWindowProcW(w,msg,wp,lp);
        switch (msg) {
        case WM_COMMAND: if (HIWORD(wp)==BN_CLICKED) self->click(LOWORD(wp)); return 0;
        case WM_CLOSE: case WM_DESTROY: self->done=true; return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc=BeginPaint(w,&ps);
            RECT r{}; GetClientRect(w,&r);
            {
                ui::DoubleBuffer buffer(dc,r);
                self->paint(buffer.dc());
                buffer.present();
            }
            EndPaint(w,&ps);
            return 0;
        }
        }
        return DefWindowProcW(w,msg,wp,lp);
    }
    void run() {
        WNDCLASSW cls{};
        cls.lpfnWndProc=proc;
        cls.hInstance=GetModuleHandleW(nullptr);
        cls.lpszClassName=L"BloodSnap.Shortcut";
        cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        if (!RegisterClassW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        const UINT dpi=ui::windowDpi(owner);
        const DWORD style=WS_POPUP|WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN;
        RECT r=ui::slotRect({0,0,432,186},dpi), parent{};
        AdjustWindowRectExForDpi(&r,style,FALSE,0,dpi);
        GetWindowRect(owner,&parent);
        int w=r.right-r.left,h=r.bottom-r.top;
        auto title=std::wstring(L"快捷键 · ")+name(target.action);
        dialog=CreateWindowExW(0,cls.lpszClassName,title.c_str(),style,(parent.left+parent.right-w)/2,
                               (parent.top+parent.bottom-h)/2,w,h,owner,nullptr,cls.hInstance,nullptr);
        if (!dialog) return;
        SetWindowLongPtrW(dialog,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(this));
        ui::applyModernWindow(dialog);
        ui::FontGuard font(dpi,13);
        auto button=[&](int id,const wchar_t* label,int x,int width) {
            HWND b=CreateWindowW(L"BUTTON",label,WS_CHILD|WS_VISIBLE|WS_TABSTOP|(id==IDOK?BS_DEFPUSHBUTTON:BS_PUSHBUTTON),
                ui::px(x,dpi),ui::px(136,dpi),ui::px(width,dpi),ui::px(32,dpi),dialog,HMENU(INT_PTR(id)),cls.hInstance,nullptr);
            SendMessageW(b,WM_SETFONT,reinterpret_cast<WPARAM>(font.handle),FALSE);
            return b!=nullptr;
        };
        if (!button(Reset,L"恢复默认",20,90) || !button(Clear,L"清除",118,65) ||
            !button(IDCANCEL,L"取消",248,76) || !button(IDOK,L"应用",332,80)) { DestroyWindow(dialog); return; }
        // Limit IME suppression to this short-lived key recorder and its buttons.
        ImmAssociateContextEx(dialog,nullptr,IACE_CHILDREN);
        choose(draft);
        EnableWindow(owner,FALSE);
        ShowWindow(dialog,SW_SHOW);
        SetFocus(dialog);
        bool snapshotDown = false;
        MSG msg{};
        while (!done) {
            int status=GetMessageW(&msg,nullptr,0,0);
            if (status<=0) { if (!status) PostQuitMessage(int(msg.wParam)); break; }
            if (msg.hwnd==home && msg.message==WM_HOTKEY) {
                if (GetActiveWindow()==dialog) {
                    if (HIWORD(msg.lParam)==VK_SNAPSHOT) snapshotDown = true;
                    key(HIWORD(msg.lParam),LOWORD(msg.lParam));
                }
                continue;
            }
            if (msg.hwnd==dialog || IsChild(dialog,msg.hwnd)) {
                if (msg.message==WM_KEYDOWN || msg.message==WM_SYSKEYDOWN) {
                    const UINT vk = recordedKey(msg);
                    if (vk==VK_SNAPSHOT) snapshotDown = true;
                    UINT mods=modifiers();
                    if (vk==VK_F4 && mods==MOD_ALT) break;
                    if (vk==VK_TAB && !(mods & ~MOD_SHIFT)) {
                        HWND next=GetNextDlgTabItem(dialog,GetFocus()==dialog?nullptr:GetFocus(),mods==MOD_SHIFT);
                        if (next) SetFocus(next);
                    } else if (msg.hwnd!=dialog && !mods && (vk==VK_RETURN || vk==VK_SPACE)) {
                        click(GetDlgCtrlID(msg.hwnd));
                    } else if (!(msg.lParam & (1L<<30))) key(vk,mods);
                    continue;
                }
                if (msg.message==WM_SYSKEYUP || msg.message==WM_KEYUP) {
                    // Print Screen may only send a release message.
                    if (msg.wParam==VK_SNAPSHOT) {
                        if (!snapshotDown) key(VK_SNAPSHOT,modifiers());
                        snapshotDown = false;
                    }
                    continue;
                }
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (IsWindow(owner)) { EnableWindow(owner,TRUE); SetActiveWindow(owner); }
        if (IsWindow(dialog)) DestroyWindow(dialog);
    }
};
} // namespace bloodsnap::launcher
