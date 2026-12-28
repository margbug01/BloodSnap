// Use actual Win32 controls and input dispatch without reserving desktop keys
// or touching the user's registry. Test failures at both stages of a rebind.
#include "ui_theme.h"
#include <cassert>
#include <cstdio>
#include <map>

static std::map<int,LPARAM> claimed;
static std::map<std::wstring,DWORD> settings;
static bool locked=false;
static BOOL claim(HWND,int id,UINT mods,UINT key) {
    assert(mods & MOD_NOREPEAT);
    return key!='X' && claimed.emplace(id,MAKELPARAM(mods & ~MOD_NOREPEAT,key)).second;
}
static BOOL unclaim(HWND,int id) { return claimed.erase(id)==1; }
static LSTATUS readShortcut(HKEY,LPCWSTR,LPCWSTR name,DWORD,LPDWORD,PVOID data,LPDWORD bytes) {
    assert(*bytes==sizeof(DWORD));
    auto it=settings.find(name);
    if (it==settings.end()) return ERROR_FILE_NOT_FOUND;
    *static_cast<DWORD*>(data)=it->second;
    return ERROR_SUCCESS;
}
static LSTATUS writeShortcut(HKEY,LPCWSTR,LPCWSTR name,DWORD type,LPCVOID data,DWORD bytes) {
    assert(type==REG_DWORD && bytes==sizeof(DWORD));
    if (locked) return ERROR_ACCESS_DENIED;
    settings[name]=*static_cast<const DWORD*>(data);
    return ERROR_SUCCESS;
}
#define RegisterHotKey claim
#define UnregisterHotKey unclaim
#define RegGetValueW readShortcut
#define RegSetKeyValueW writeShortcut
#include "shortcut_recorder.h"
#undef RegSetKeyValueW
#undef RegGetValueW
#undef UnregisterHotKey
#undef RegisterHotKey

using namespace bloodsnap::launcher;
static const wchar_t* name(int id) { return id==10 ? L"区域截图" : L"全屏截图"; }
static ShortcutRecorder* active;
static int step;
static void CALLBACK drive(HWND,UINT,UINT_PTR timer,DWORD) {
    HWND w=active->dialog;
    assert(IsWindow(w));
    bool enabled=IsWindowEnabled(GetDlgItem(w,IDOK));
    switch (step++) {
    case 0: PostMessageW(w,WM_KEYDOWN,'A',0); break;
    case 1:
        assert(!enabled && !active->warning.empty());
        PostMessageW(active->home,WM_HOTKEY,0,MAKELPARAM(MOD_ALT|MOD_SHIFT,'A'));
        break;
    case 2:
        assert(!enabled && active->warning.find(name(11))!=std::wstring::npos);
        PostMessageW(w,WM_KEYDOWN,VK_F8,0);
        break;
    case 3:
        assert(enabled && active->draft.key==VK_F8);
        PostMessageW(w,WM_KEYDOWN,VK_RETURN,0);
        break;
    case 4: SendDlgItemMessageW(w,ShortcutRecorder::Clear,BM_CLICK,0,0); break;
    case 5:
        assert(!active->draft.key && enabled);
        PostMessageW(w,WM_KEYDOWN,VK_ESCAPE,0);
        break;
    case 6: SendDlgItemMessageW(w,ShortcutRecorder::Reset,BM_CLICK,0,0); break;
    case 7:
        assert(active->draft==active->target.original && enabled);
        SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
        break;
    case 8: PostMessageW(w,WM_KEYUP,VK_SNAPSHOT,0); break;
    case 9:
        assert(enabled && active->draft.key==VK_SNAPSHOT);
        PostMessageW(w,WM_KEYDOWN,VK_ESCAPE,0);
        break;
    case 10: {
        BYTE state[256]{};
        state[VK_SHIFT]=128;
        assert(SetKeyboardState(state));
        PostMessageW(w,WM_KEYDOWN,VK_PROCESSKEY,MapVirtualKeyW('A',MAPVK_VK_TO_VSC)<<16);
        break;
    }
    case 11: {
        assert(enabled && active->draft.label()==L"Shift+A");
        BYTE state[256]{};
        assert(SetKeyboardState(state));
        PostMessageW(w,WM_KEYDOWN,VK_RETURN,0);
        break;
    }
    default: std::abort();
    }
    if (step==4 || step==6 || step==8 || step==10 || step==12) KillTimer(nullptr,timer);
}
int main() {
    Gdiplus::GdiplusStartupInput init;
    ULONG_PTR token=0;
    assert(Gdiplus::GdiplusStartup(&token,&init,nullptr)==Gdiplus::Ok);
    HWND owner=CreateWindowW(L"STATIC",L"",WS_POPUP,0,0,600,400,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    assert(owner);
    Hotkey keys[]={{10,{'A',MOD_ALT}},{11,{'A',MOD_ALT|MOD_SHIFT}},{12,{}}};
    auto& area=keys[0];
    settings[L"10"]=MOD_CONTROL|MOD_ALT;
    area.load();
    assert(area.binding.label()==L"Ctrl+Alt+A");
    for (auto& hk:keys) assert(hk.retry(owner));
    assert(!keys[2].unavailable() && claimed.size()==2);
    auto old=claimed;
    assert(area.change(owner,{'X',MOD_CONTROL})==Hotkey::Result::Unavailable);
    assert(area.change(owner,{VK_F12,0})==Hotkey::Result::Invalid);
    assert(area.change(owner,{'A',0})==Hotkey::Result::Invalid);
    locked=true;
    assert(area.change(owner,{'B',MOD_CONTROL|MOD_ALT})==Hotkey::Result::SaveFailed);
    assert(claimed==old && area.registered && area.binding.key=='A');
    locked=false;
    assert(area.change(owner,{'B',MOD_CONTROL|MOD_ALT})==Hotkey::Result::Ok);
    assert(claimed.size()==2 && claimed.count(area.binding.id()));
    assert(keys[2].change(owner,{VK_SPACE,MOD_WIN|MOD_ALT})==Hotkey::Result::Ok);
    assert(keys[2].change(owner,{})==Hotkey::Result::Ok && !keys[2].registered);
    Hotkey loaded{10,area.original}; loaded.load(); assert(loaded.binding==area.binding);
    Hotkey cleared{12,{'Z',MOD_ALT}}; cleared.load(); assert(!cleared.binding.key);
    for (int expected : {4,6,8,10,12}) {
        ShortcutRecorder recorder{owner,owner,area,keys,std::size(keys),name};
        active=&recorder;
        assert(SetTimer(nullptr,0,40,drive));
        recorder.run();
        assert(step==expected && IsWindowEnabled(owner));
        assert(area.binding.key==(expected>=8 ? 'A' : VK_F8));
    }
    loaded.load();
    assert(area.registered && area.binding.label()==L"Shift+A" && loaded.binding==area.binding);
    assert(area.change(owner,area.original)==Hotkey::Result::Ok);
    for (auto& hk:keys) hk.release(owner);
    assert(claimed.empty());
    DestroyWindow(owner);
    Gdiplus::GdiplusShutdown(token);
    std::puts("PASS Shift+A from IME VK_PROCESSKEY, recorder, duplicate and reserved keys, apply, cancel, reset, disable, legacy reload and registration/storage rollback");
}
