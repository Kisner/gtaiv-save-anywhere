// Checks that every pattern the mod needs is found in a GTAIV.exe on disk, without running the game.
// Build: i686-w64-mingw32-clang++ -std=c++20 -O1 tools/pattern_test.cpp -o build/pattern_test.exe -lshell32 -luser32
// Run:   build\pattern_test.exe "D:\...\GTAIV\GTAIV.exe"
#define IVSA_NO_DLLMAIN
#include "../src/IVSaveAnywhere.cpp"

int wmain(int argc, wchar_t** argv)
{
    if (argc < 2) { wprintf(L"usage: pattern_test <GTAIV.exe>\n"); return 2; }
    HMODULE m = LoadLibraryExW(argv[1], nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!m) { wprintf(L"cannot map %ls (%lu)\n", argv[1], GetLastError()); return 2; }
    g_imageBase = (uint8_t*)((uintptr_t)m & ~(uintptr_t)3);
    CollectCodeRanges();
    struct { const char* name; std::initializer_list<const char*> pats; size_t index; } checks[] = {
        {"pause (CE)", {"0F B6 0D ? ? ? ? 0F B6 C0 0B C1"}, 0},
        {"getNativeAddress", {"56 8B 35 ? ? ? ? 85 F6 75 06"}, 1},
        {"nativeTableSize", {"8B 35 ? ? ? ? 85 F6 75 06 33 C0 5E C2 04 00 53 57 8B 7C 24 10", "8B 3D ? ? ? ? 85 FF 75 04 33 C0 5F C3"}, 0},
        {"natives", {"8B 1D ? ? ? ? 8B CF 8B 04 D3 3B C7 74 19 8D 64 24 00 85 C0", "8B 1D ? ? ? ? 8B CE 8B 04 D3 3B C6 74 17 85 C0"}, 0},
        {"menuActive", {"80 3D ? ? ? ? ? 74 4B E8 ? ? ? ? 84 C0"}, 0},
        {"loadscreen", {"80 3D ? ? ? ? ? 53 56 8A FA", "80 3D ? ? ? ? ? 53 8A 5C 24 1C"}, 0},
        {"scriptThread", {"8B 35 ? ? ? ? 8B 47 ? FF 77", "89 3D ? ? ? ? E8 ? ? ? ? 83 7D"}, 0},
        {"gameProcess", {"E8 ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? B9 ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? B9"}, 0},
    };
    int bad = 0;
    for (auto& c : checks)
    {
        size_t total = 0;
        for (const char* p : c.pats) total += FindAll(p, 16).size();
        uint8_t* hit = FindFirst(c.pats, c.index);
        printf("%-18s %s  (matches: %zu)  rva %08X\n", c.name, hit ? "OK  " : "MISSING", total, hit ? (unsigned)(hit - g_imageBase) : 0);
        if (!hit) bad++;
    }
    return bad;
}
