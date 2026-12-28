#include "service.h"
#include <cassert>
#include <cstdio>
int main(int argc,char** argv) {
    if(argc==1) { // Reads the real release page.
        auto latest=latestVersion();
        printf("latest %ls\n",latest.c_str());
        return latest.empty();
    }
    assert(argc==2);
    assert(newerVersion(L"0.1.10",L"0.1.9") && newerVersion(L"1.0.0",L"0.9.9"));
    assert(!newerVersion(L"0.1.4",L"0.1.4") && !newerVersion(L"0.1.3",L"0.1.4"));
    assert(!newerVersion(L"0.2.0-beta",L"0.1.4") && !newerVersion(L"0.2",L"0.1.4") && !newerVersion(L"",L"0.1.4"));
    assert(!validEndpoint(L"http://example.com/v1/chat/completions"));
    assert(!validEndpoint(L"https://user@example.com/path"));
    assert(validEndpoint(L"https://example.com/v1/chat/completions"));
    Service s{L"http://127.0.0.1:"+std::to_wstring(std::stoi(argv[1]))+L"/v1/chat/completions",L"local-test"};
    auto result=translateText(s,L"Hello \"world\"\n中文",L"English");
    if(result!=L"Testing 测试") { fwprintf(stderr,L"Response: %ls\n",result.c_str()); return 1; }
    assert(translateText(s,L"invalid",L"English")==L"翻译服务响应格式错误或译文为空。");
    assert(translateText(s,L"redirect",L"English")==L"翻译请求失败，HTTP 302");
    puts("PASS loopback chat completions, escaping, invalid response, redirect refusal");
}
