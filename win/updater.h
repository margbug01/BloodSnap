#pragma once
#include <windows.h>
#include <string>

inline constexpr wchar_t releasePage[] = L"https://github.com/margbug01/BloodSnap/releases/latest";

struct Update {
    enum State { Offline, Current, Downloading, Failed, ReadOnly, Ready } state = Offline;
    std::wstring version;
};

bool newerVersion(const std::wstring& candidate, const std::wstring& current);
// `sums` is a SHA256SUMS file. False unless it lists `name` with the digest of `data`.
bool checksumMatches(const std::string& sums, const std::string& name, const std::string& data);
// These block on the network and disk. Call them from a worker thread.
Update findUpdate();
Update downloadUpdate(std::wstring version);
// Swaps in the downloaded files. On failure the running version stays in place.
bool installUpdate();
void discardUpdate();
bool startInstalledVersion();
void removeOldVersion();
