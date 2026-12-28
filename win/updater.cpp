#include "updater.h"
#include "version.h"
#include <winhttp.h>
#include <bcrypt.h>
#include <algorithm>
#include <cwchar>
#include <memory>

namespace {
constexpr wchar_t repository[] = L"/margbug01/BloodSnap/releases/";
constexpr wchar_t program[] = L"BloodSnap.exe";

std::wstring self() {
    std::wstring path(32768, 0);
    path.resize(GetModuleFileNameW(nullptr, path.data(), DWORD(path.size())));
    return path;
}
std::wstring folder() { auto path = self(); return path.substr(0, path.find_last_of(L"\\/") + 1); }
// Next to the program, so that replacing it is a rename on one volume.
std::wstring stage() { return folder() + L".bloodsnap-update\\"; }

template<class Visit> void eachStaged(Visit visit) {
    WIN32_FIND_DATAW found{};
    HANDLE list = FindFirstFileW((stage() + L"*").c_str(), &found);
    if (list == INVALID_HANDLE_VALUE) return;
    do if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) visit(std::wstring(found.cFileName));
    while (FindNextFileW(list, &found));
    FindClose(list);
}

using Http = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
bool request(const wchar_t* verb, const std::wstring& path, std::string* body, std::wstring* finalUrl = nullptr) {
    Http session(WinHttpOpen(L"BloodSnap", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0), WinHttpCloseHandle);
    if (!session || !WinHttpSetTimeouts(session.get(), 5000, 5000, 10000, 15000)) return false;
    Http connection(WinHttpConnect(session.get(), L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0), WinHttpCloseHandle);
    Http req(connection ? WinHttpOpenRequest(connection.get(), verb, path.c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE)
                        : nullptr, WinHttpCloseHandle);
    if (!req || !WinHttpSendRequest(req.get(), nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(req.get(), nullptr))
        return false;
    DWORD status = 0, size = sizeof status;
    if (!WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr) ||
        status != 200) return false;
    if (finalUrl) {
        wchar_t url[1024]{};
        size = sizeof url - sizeof(wchar_t);
        if (!WinHttpQueryOption(req.get(), WINHTTP_OPTION_URL, url, &size)) return false;
        *finalUrl = url;
    }
    while (body) {
        char chunk[16384];
        DWORD count = 0;
        if (!WinHttpReadData(req.get(), chunk, sizeof chunk, &count)) return false;
        if (!count) break;
        if (body->size() + count > (64u << 20)) return false;
        body->append(chunk, count);
    }
    return true;
}

bool writeFile(const std::wstring& path, const std::string& data) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = WriteFile(file, data.data(), DWORD(data.size()), &written, nullptr) && written == data.size();
    return CloseHandle(file) && ok;
}

// Runs a program without a window and returns whether it exits with 0 in time.
bool run(const std::wstring& exe, const std::wstring& arguments) {
    std::wstring command = L"\"" + exe + L"\" " + arguments;
    STARTUPINFOW start{};
    start.cb = sizeof start;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process))
        return false;
    DWORD code = 1;
    if (WaitForSingleObject(process.hProcess, 30000) != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 1);
    else GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return code == 0;
}
} // namespace

bool newerVersion(const std::wstring& candidate, const std::wstring& current) {
    unsigned a[3], b[3];
    wchar_t rest;
    if (swscanf(candidate.c_str(), L"%5u.%5u.%5u%lc", a, a + 1, a + 2, &rest) != 3 ||
        swscanf(current.c_str(), L"%5u.%5u.%5u%lc", b, b + 1, b + 2, &rest) != 3) return false;
    return std::lexicographical_compare(b, b + 3, a, a + 3);
}

bool checksumMatches(const std::string& sums, const std::string& name, const std::string& data) {
    BYTE digest[32];
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
                   ULONG(data.size()), digest, sizeof digest) != 0) return false;
    std::string line;
    for (BYTE b : digest) { line += "0123456789abcdef"[b >> 4]; line += "0123456789abcdef"[b & 15]; }
    line += "  " + name + "\n";
    const auto at = sums.find(line);
    return at != std::string::npos && (!at || sums[at - 1] == '\n');
}

Update findUpdate() {
    // The release page redirects to /releases/tag/v1.2.3. This needs no API quota and sends no user data.
    std::wstring page;
    if (!request(L"HEAD", std::wstring(repository) + L"latest", nullptr, &page)) return {};
    const std::wstring tag = L"/releases/tag/v";
    const auto at = page.find(tag);
    if (page.rfind(L"https://github.com/", 0) != 0 || at == std::wstring::npos) return {};
    const auto version = page.substr(at + tag.size());
    if (!newerVersion(version, L"0.0.0")) return {};
    return {newerVersion(version, BLOODSNAP_VERSION) ? Update::Downloading : Update::Current, version};
}

Update downloadUpdate(std::wstring version) {
    discardUpdate();
    if (!CreateDirectoryW(stage().c_str(), nullptr)) return {Update::ReadOnly, version};
    SetFileAttributesW(stage().c_str(), FILE_ATTRIBUTE_HIDDEN);
    const std::wstring name = L"BloodSnap-" + version + L"-windows-x64-preview.zip";
    const std::wstring source = repository + (L"download/v" + version) + L"/";
    const std::wstring archive = stage() + L"update.zip";
    std::string sums, data;
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system, MAX_PATH);
    bool ok = request(L"GET", source + L"SHA256SUMS", &sums) && request(L"GET", source + name, &data) &&
              checksumMatches(sums, std::string(name.begin(), name.end()), data) && writeFile(archive, data) &&
              run(std::wstring(system) + L"\\tar.exe", L"-xf \"" + archive + L"\" -C \"" + stage() + L".\"") &&
              DeleteFileW(archive.c_str()) &&
              // A build that cannot start here must not replace the one that does.
              run(stage() + program, L"--self-test");
    if (!ok) discardUpdate();
    return {ok ? Update::Ready : Update::Failed, version};
}

bool installUpdate() {
    const auto target = self(), old = target + L".old";
    DeleteFileW(old.c_str());
    // Windows can rename a running program, but not overwrite it.
    if (!MoveFileExW(target.c_str(), old.c_str(), 0)) return false;
    if (!MoveFileExW((stage() + program).c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH)) {
        MoveFileExW(old.c_str(), target.c_str(), 0);
        return false;
    }
    // Refresh the documents only where they were kept.
    eachStaged([](const std::wstring& name) {
        const auto path = folder() + name;
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES)
            MoveFileExW((stage() + name).c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
    });
    discardUpdate();
    return true;
}

void discardUpdate() {
    eachStaged([](const std::wstring& name) { DeleteFileW((stage() + name).c_str()); });
    RemoveDirectoryW(stage().c_str());
}

bool startInstalledVersion() {
    const auto exe = self();
    std::wstring command = L"\"" + exe + L"\" --updated";
    STARTUPINFOW start{};
    start.cb = sizeof start;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &start, &process)) return false;
    AllowSetForegroundWindow(process.dwProcessId);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

void removeOldVersion() {
    // The previous process may need a moment to exit.
    const auto old = self() + L".old";
    for (int i = 0; i < 40 && !DeleteFileW(old.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND; ++i) Sleep(250);
}
