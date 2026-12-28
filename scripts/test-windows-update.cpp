#include "../win/updater.h"
#include <cassert>
#include <cstdio>
int main(int argc, char**) {
    assert(newerVersion(L"0.1.10", L"0.1.9") && newerVersion(L"1.0.0", L"0.9.9"));
    assert(!newerVersion(L"0.1.4", L"0.1.4") && !newerVersion(L"0.1.3", L"0.1.4"));
    assert(!newerVersion(L"0.2.0-beta", L"0.1.4") && !newerVersion(L"0.2", L"0.1.4") && !newerVersion(L"", L"0.1.4"));
    const std::string sums = "0000000000000000000000000000000000000000000000000000000000000000  other.zip\n"
                             "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  update.zip\n";
    assert(checksumMatches(sums, "update.zip", "abc"));
    assert(!checksumMatches(sums, "update.zip", "abd") && !checksumMatches(sums, "other.zip", "abc") &&
           !checksumMatches(sums, "date.zip", "abc") && !checksumMatches("", "update.zip", "abc"));
    std::puts("PASS version order and checksums");
    if (argc > 1) { // Reads the real release page.
        const auto found = findUpdate();
        std::printf("latest %ls\n", found.version.c_str());
        return found.state == Update::Offline;
    }
}
