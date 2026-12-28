#include "service.h"
#include <winhttp.h>
#include <wincred.h>
#include <roapi.h>
#include <winstring.h>
#include <wrl/client.h>
#include <algorithm>
#include <memory>

namespace {
using Microsoft::WRL::ComPtr;
struct Endpoint {
    std::wstring host,path;
    INTERNET_PORT port=0;
    bool secure=false;
    bool parse(const std::wstring& url) {
        if(url.empty() || url.find_first_of(L"\r\n\t \\?#")!=std::wstring::npos) return false;
        URL_COMPONENTS u{}; u.dwStructSize=sizeof u;
        u.dwSchemeLength=u.dwHostNameLength=u.dwUserNameLength=u.dwPasswordLength=u.dwUrlPathLength=DWORD(-1);
        if(!WinHttpCrackUrl(url.c_str(),0,0,&u) || !u.dwHostNameLength || u.dwUserNameLength || u.dwPasswordLength || !u.dwUrlPathLength) return false;
        host.assign(u.lpszHostName,u.dwHostNameLength); path.assign(u.lpszUrlPath,u.dwUrlPathLength);
        port=u.nPort; secure=u.nScheme==INTERNET_SCHEME_HTTPS;
        return secure || (u.nScheme==INTERNET_SCHEME_HTTP && (host==L"localhost" || host==L"127.0.0.1" || host==L"::1"));
    }
};
}
// External linkage matters: implementations of these interfaces live in WinRT.
namespace BloodSnapJson {
struct Object;
struct Array : IInspectable { virtual HRESULT STDMETHODCALLTYPE GetObjectAt(UINT32,Object**)=0; };
struct Object : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetNamedValue()=0;
    virtual HRESULT STDMETHODCALLTYPE SetNamedValue()=0;
    virtual HRESULT STDMETHODCALLTYPE GetNamedObject(HSTRING,Object**)=0;
    virtual HRESULT STDMETHODCALLTYPE GetNamedArray(HSTRING,Array**)=0;
    virtual HRESULT STDMETHODCALLTYPE GetNamedString(HSTRING,HSTRING*)=0;
};
struct Parser : IInspectable { virtual HRESULT STDMETHODCALLTYPE Parse(HSTRING,Object**)=0; };
}
namespace {
using namespace BloodSnapJson;
struct String {
    HSTRING value=nullptr;
    explicit String(const wchar_t* s) { if(FAILED(WindowsCreateString(s,UINT32(wcslen(s)),&value))) throw L"内存不足"; }
    ~String(){ WindowsDeleteString(value); }
};
std::wstring decode(const std::string& bytes) {
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),nullptr,0);
    if(!n) throw L"翻译服务返回的文字编码无效。";
    std::wstring json(n,0);
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),int(bytes.size()),json.data(),n);
    constexpr IID id={0x2289f159,0x54de,0x45d8,{0xab,0xcc,0x22,0x60,0x3f,0xa0,0x66,0xa0}};
    ComPtr<Parser> parser; ComPtr<Object> root,choice,message; ComPtr<Array> choices;
    String result(L"");
    if(FAILED(RoGetActivationFactory(String(L"Windows.Data.Json.JsonObject").value,id,reinterpret_cast<void**>(parser.GetAddressOf()))) ||
       FAILED(parser->Parse(String(json.c_str()).value,&root)) ||
       FAILED(root->GetNamedArray(String(L"choices").value,&choices)) || FAILED(choices->GetObjectAt(0,&choice)) ||
       FAILED(choice->GetNamedObject(String(L"message").value,&message)) ||
       FAILED(message->GetNamedString(String(L"content").value,&result.value)) || !WindowsGetStringLen(result.value)) throw L"翻译服务响应格式错误或译文为空。";
    return WindowsGetStringRawBuffer(result.value,nullptr);
}
std::wstring quote(const std::wstring& s) {
    std::wstring out=L"\"";
    for(wchar_t ch:s) {
        if(ch<32) { wchar_t escaped[7]; swprintf_s(escaped,L"\\u%04x",unsigned(ch)); out+=escaped; }
        else { if(ch=='"' || ch=='\\') out+='\\'; out+=ch; }
    }
    return out+L"\"";
}
using Http=std::unique_ptr<void,decltype(&WinHttpCloseHandle)>;
std::wstring request(const Service& service,const std::wstring& source,const std::wstring& target) {
    Endpoint e;
    if(!e.parse(service.url)) throw L"翻译服务地址无效。";
    std::wstring payload=L"{\"model\":"+quote(service.model)+L",\"messages\":[{\"role\":\"system\",\"content\":"+
        quote(L"Translate the user's text into "+target+L". Return only the translation, retaining line breaks.")+
        L"},{\"role\":\"user\",\"content\":"+quote(source)+L"}]}";
    std::string body(payload.size()*4,0);
    body.resize(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,payload.data(),int(payload.size()),body.data(),int(body.size()),nullptr,nullptr));
    if(body.empty()) throw L"原文编码无效。";
    Http session(WinHttpOpen(L"BloodSnap/0.1",e.secure?WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY:WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,0),WinHttpCloseHandle);
    if(!session || !WinHttpSetTimeouts(session.get(),5000,5000,10000,30000)) throw L"网络初始化失败。";
    Http connection(WinHttpConnect(session.get(),e.host.c_str(),e.port,0),WinHttpCloseHandle);
    Http req(WinHttpOpenRequest(connection.get(),L"POST",e.path.c_str(),nullptr,nullptr,nullptr,e.secure?WINHTTP_FLAG_SECURE:0),WinHttpCloseHandle);
    DWORD disabled=WINHTTP_DISABLE_REDIRECTS|WINHTTP_DISABLE_COOKIES|WINHTTP_DISABLE_AUTHENTICATION;
    if(!req || !WinHttpSetOption(req.get(),WINHTTP_OPTION_DISABLE_FEATURE,&disabled,sizeof disabled)) throw L"无法初始化翻译请求。";
    std::wstring headers=L"Content-Type: application/json; charset=utf-8\r\n";
    PCREDENTIALW cred=nullptr;
    if(CredReadW((L"BloodSnap/"+service.url).c_str(),CRED_TYPE_GENERIC,0,&cred)) {
        headers+=L"Authorization: "; headers+=L"Bearer ";
        headers.append(reinterpret_cast<wchar_t*>(cred->CredentialBlob),cred->CredentialBlobSize/sizeof(wchar_t));
        CredFree(cred); headers+=L"\r\n";
    }
    BOOL sent=WinHttpSendRequest(req.get(),headers.c_str(),DWORD(-1),body.data(),DWORD(body.size()),DWORD(body.size()),0);
    SecureZeroMemory(headers.data(),headers.size()*sizeof(wchar_t));
    if(!sent || !WinHttpReceiveResponse(req.get(),nullptr)) throw L"连接翻译服务失败，请检查网络或地址。";
    DWORD status=0,length=sizeof status;
    WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&length,nullptr);
    if(status!=200) return L"翻译请求失败，HTTP "+std::to_wstring(status);
    std::string response;
    for(;;) {
        char chunk[8192]; DWORD count=0;
        if(!WinHttpReadData(req.get(),chunk,sizeof chunk,&count)) throw L"读取译文失败。";
        if(!count) break;
        if(response.size()+count>2097152) throw L"翻译响应超过 2 MiB。";
        response.append(chunk,count);
    }
    return decode(response);
}
}
std::wstring latestVersion() {
    // The release page redirects to /releases/tag/v1.2.3. This needs no API quota and sends no user data.
    Http session(WinHttpOpen(L"BloodSnap",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0),WinHttpCloseHandle);
    if(!session || !WinHttpSetTimeouts(session.get(),5000,5000,10000,10000)) return {};
    Http connection(WinHttpConnect(session.get(),L"github.com",INTERNET_DEFAULT_HTTPS_PORT,0),WinHttpCloseHandle);
    Http req(connection?WinHttpOpenRequest(connection.get(),L"HEAD",L"/margbug01/BloodSnap/releases/latest",nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE):nullptr,WinHttpCloseHandle);
    if(!req || !WinHttpSendRequest(req.get(),nullptr,0,nullptr,0,0,0) || !WinHttpReceiveResponse(req.get(),nullptr)) return {};
    wchar_t url[1024]{}; DWORD bytes=sizeof url-sizeof(wchar_t);
    if(!WinHttpQueryOption(req.get(),WINHTTP_OPTION_URL,url,&bytes)) return {};
    const std::wstring page=url, tag=L"/releases/tag/v";
    const auto at=page.find(tag);
    if(page.rfind(L"https://github.com/",0)!=0 || at==std::wstring::npos) return {};
    auto version=page.substr(at+tag.size());
    return newerVersion(version,L"0.0.0") ? version : std::wstring();
}
bool newerVersion(const std::wstring& candidate,const std::wstring& current) {
    unsigned a[3],b[3]; wchar_t rest;
    if(swscanf(candidate.c_str(),L"%5u.%5u.%5u%lc",a,a+1,a+2,&rest)!=3 || swscanf(current.c_str(),L"%5u.%5u.%5u%lc",b,b+1,b+2,&rest)!=3) return false;
    return std::lexicographical_compare(b,b+3,a,a+3);
}
bool validEndpoint(const std::wstring& url){ return Endpoint{}.parse(url); }
std::wstring translateText(Service service,std::wstring source,std::wstring target) {
    HRESULT hr=RoInitialize(RO_INIT_MULTITHREADED);
    if(FAILED(hr)) return L"无法初始化翻译组件。";
    std::wstring result;
    try { result=request(service,source,target); }
    catch(const wchar_t* error) { result=error; }
    catch(...) { result=L"翻译失败。"; }
    RoUninitialize(); return result;
}
