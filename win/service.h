#pragma once
#define NOMINMAX
#include <windows.h>
#include <string>
struct Service {
    std::wstring url,model;
    int language=0;
};
const Service& settings();
void showSettings(HWND);
const wchar_t* ui(const wchar_t* zh,const wchar_t* tw,const wchar_t* en);
std::wstring readText(HWND control);
bool validEndpoint(const std::wstring& url);
std::wstring translateText(Service service,std::wstring source,std::wstring target);
