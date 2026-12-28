#include "service.h"
#include <wincred.h>

bool microphoneEnabled=false,systemAudioEnabled=false;
bool historyEnabled();
void historySetEnabled(bool);
namespace {
constexpr wchar_t key[]=L"Software\\BloodSnap";
HWND win=nullptr;
Service load() {
    Service config;
    auto read=[](const wchar_t* name) {
        wchar_t text[1024]{}; DWORD bytes=sizeof text;
        if(RegGetValueW(HKEY_CURRENT_USER,key,name,RRF_RT_REG_SZ,nullptr,text,&bytes)!=ERROR_SUCCESS) return std::wstring();
        return std::wstring(text);
    };
    config.url=read(L"Endpoint"); config.model=read(L"Model");
    auto lang=read(L"Language");
    LANGID id=GetUserDefaultUILanguage();
    config.language=lang.empty() ? (PRIMARYLANGID(id)==LANG_ENGLISH?2:id==0x0404 || id==0x0c04 || id==0x1404?1:0) : lang==L"2"?2:lang==L"1"?1:0;
    return config;
}
Service config=load();
bool store(const Service& s,const std::wstring& secret,bool remove) {
    if(!s.url.empty() && !validEndpoint(s.url)) return false;
    if(!secret.empty() || remove) {
        if(s.url.empty() || secret.find_first_of(L"\r\n")!=std::wstring::npos) return false;
        std::wstring name=L"BloodSnap/"+s.url;
        if(remove) {
            if(!CredDeleteW(name.c_str(),CRED_TYPE_GENERIC,0) && GetLastError()!=ERROR_NOT_FOUND) return false;
        } else {
            CREDENTIALW cred{}; cred.Type=CRED_TYPE_GENERIC; cred.TargetName=name.data();
            cred.Persist=CRED_PERSIST_LOCAL_MACHINE;
            cred.CredentialBlobSize=DWORD(secret.size()*sizeof(wchar_t));
            cred.CredentialBlob=(LPBYTE)secret.data();
            if(!CredWriteW(&cred,0)) return false;
        }
    }
    auto put=[](const wchar_t* name,const std::wstring& value) {
        return RegSetKeyValueW(HKEY_CURRENT_USER,key,name,REG_SZ,value.c_str(),DWORD((value.size()+1)*sizeof(wchar_t)))==ERROR_SUCCESS;
    };
    if(!put(L"Endpoint",s.url) || !put(L"Model",s.model) || !put(L"Language",std::to_wstring(s.language))) return false;
    config=s; return true;
}
LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
    case WM_CREATE: {
        auto control=[&](const wchar_t* cls,const wchar_t* text,int id,int x,int y,int width,DWORD style=0) {
            HWND child=CreateWindowW(cls,text,WS_CHILD|WS_VISIBLE|style,x,y,width,id==1?130:26,w,HMENU(INT_PTR(id)),nullptr,nullptr);
            SendMessageW(child,WM_SETFONT,WPARAM(GetStockObject(DEFAULT_GUI_FONT)),TRUE); return child;
        };
        control(L"STATIC",ui(L"设置和翻译窗口语言",L"設定和翻譯視窗語言",L"Settings and translation language"),0,18,18,245);
        auto lang=control(L"COMBOBOX",nullptr,1,270,16,240,CBS_DROPDOWNLIST);
        for(auto s:{L"简体中文",L"繁體中文",L"English"}) SendMessageW(lang,CB_ADDSTRING,0,LPARAM(s));
        SendMessageW(lang,CB_SETCURSEL,config.language,0);
        auto history=control(L"BUTTON",ui(L"本次运行记录识字文本（取消勾选会清空）",L"本次執行記錄辨識文字（取消勾選會清空）",L"Keep OCR history for this session (uncheck to clear)"),2,18,54,500,BS_AUTOCHECKBOX);
        SendMessageW(history,BM_SETCHECK,historyEnabled()?BST_CHECKED:BST_UNCHECKED,0);
        control(L"STATIC",ui(L"OpenAI 兼容翻译地址（完整 /v1/chat/completions，仅 HTTPS 或本机）",L"OpenAI 相容翻譯網址（完整 /v1/chat/completions，僅 HTTPS 或本機）",L"Full chat completions URL (HTTPS or loopback only)"),0,18,100,530);
        auto edit=[&](int id,int y,const wchar_t* text) {
            HWND e=control(L"EDIT",text,id,18,y,510,WS_BORDER|ES_AUTOHSCROLL|(id==5?ES_PASSWORD:0));
            SendMessageW(e,EM_SETLIMITTEXT,1000,0);
        };
        edit(3,126,config.url.c_str());
        control(L"STATIC",ui(L"模型名称",L"模型名稱",L"Model"),0,18,167,500); edit(4,192,config.model.c_str());
        control(L"STATIC",ui(L"密钥存入 Windows 凭据管理器，留空保留原值",L"金鑰存入 Windows 認證管理員，留空保留原值",L"Key in Windows Credential Manager (blank keeps existing key)"),0,18,233,510);
        edit(5,258,L"");
        control(L"BUTTON",ui(L"删除此地址的密钥",L"刪除此網址的金鑰",L"Delete key for this URL"),6,18,295,280,BS_AUTOCHECKBOX);
        control(L"BUTTON",ui(L"MP4 麦克风（本次运行）",L"MP4 麥克風（本次執行）",L"MP4 microphone (session)"),8,18,336,250,BS_AUTOCHECKBOX);
        control(L"BUTTON",ui(L"MP4 系统声音（本次运行）",L"MP4 系統聲音（本次執行）",L"MP4 desktop audio (session)"),9,275,336,260,BS_AUTOCHECKBOX);
        CheckDlgButton(w,8,microphoneEnabled?BST_CHECKED:BST_UNCHECKED);
        CheckDlgButton(w,9,systemAudioEnabled?BST_CHECKED:BST_UNCHECKED);
        control(L"BUTTON",ui(L"保存",L"儲存",L"Save"),7,408,380,120); return 0;
    }
    case WM_COMMAND:
        if(LOWORD(wp)==7) {
            Service s{readText(GetDlgItem(w,3)),readText(GetDlgItem(w,4)),int(SendDlgItemMessageW(w,1,CB_GETCURSEL,0,0))};
            auto secret=readText(GetDlgItem(w,5));
            bool saved=store(s,secret,IsDlgButtonChecked(w,6)==BST_CHECKED);
            SecureZeroMemory(secret.data(),secret.size()*sizeof(wchar_t));
            if(!saved) MessageBoxW(w,ui(L"保存失败，请检查服务地址和系统凭据权限。",L"儲存失敗，請檢查服務網址和認證權限。",L"Check the service URL and credential permissions."),L"BloodSnap",MB_ICONWARNING);
            else {
                microphoneEnabled=IsDlgButtonChecked(w,8)==BST_CHECKED;
                systemAudioEnabled=IsDlgButtonChecked(w,9)==BST_CHECKED;
                historySetEnabled(IsDlgButtonChecked(w,2)==BST_CHECKED); DestroyWindow(w);
            }
        }
        return 0;
    case WM_NCDESTROY: win=nullptr; break;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
}
const Service& settings(){ return config; }
const wchar_t* ui(const wchar_t* zh,const wchar_t* tw,const wchar_t* en) { return config.language==2?en:config.language==1?tw:zh; }
std::wstring readText(HWND control) {
    std::wstring value(GetWindowTextLengthW(control)+1,0);
    value.resize(GetWindowTextW(control,value.data(),int(value.size()))); return value;
}
void showSettings(HWND owner) {
    if(!win) {
        WNDCLASSW c{}; c.lpfnWndProc=proc; c.hInstance=GetModuleHandleW(nullptr); c.lpszClassName=L"BloodSnap.Settings";
        c.hCursor=LoadCursorW(nullptr,IDC_ARROW); c.hbrBackground=GetSysColorBrush(COLOR_WINDOW); RegisterClassW(&c);
        win=CreateWindowW(c.lpszClassName,ui(L"BloodSnap · 设置",L"BloodSnap · 設定",L"BloodSnap · Settings"),WS_CAPTION|WS_SYSMENU,CW_USEDEFAULT,CW_USEDEFAULT,570,480,owner,nullptr,c.hInstance,nullptr);
    }
    ShowWindow(win,SW_SHOWNORMAL); SetForegroundWindow(win);
}
