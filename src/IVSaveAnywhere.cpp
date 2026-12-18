// IVSaveAnywhere - save GTA IV anywhere, and continue exactly where you saved.
//
// An ASI plugin for GTA IV / EFLC Complete Edition (1.2.0.x), loaded by the ASI loader that ships with FusionFix.
//
// Save: choose Save in the pause menu's Game tab, or press the save key (default F5) or the controller combo. The mod
//       records where you are (position, heading,
//       interior room, the vehicle you drive, health, armour, wanted level, weapon, clock, weather) and opens the
//       game's own save menu. When the game writes the save file, the mod stores that record next to it, tied to the
//       file by a hash of its contents.
// Load: when the game loads a save file (by hand or at startup) whose contents still match a record, the mod puts you
//       back where the record says, in your vehicle, once the game is playable.
//
// The game's own save file is never changed. If a save was made at a safehouse, or overwritten later, its contents no
// longer match the record and the game behaves exactly as without the mod.
//
// Game addresses are found by byte patterns, not fixed offsets, so a game update that moves code does not break the
// mod; if a pattern is not found, the mod logs it and turns itself off instead of crashing the game.
// Patterns and native hashes come from the open source GTAIV.EFLC.FusionFix (ThirteenAG, MIT) and IV-SDK (Zolika1351).

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace
{
// ---------------------------------------------------------------------------------------------------------------------
// Paths, settings, log
// ---------------------------------------------------------------------------------------------------------------------


std::wstring g_dir;        // folder of the .asi
std::wstring g_logPath;
std::wstring g_iniPath;
std::wstring g_gameSaveRoot; // Documents\Rockstar Games\GTA IV
std::wstring g_dataDir;      // Documents\Rockstar Games\GTA IV\IVSaveAnywhere
CRITICAL_SECTION g_logCs;

struct Config
{
    UINT saveVk = VK_F5;
    bool ctrl = false, alt = false, shift = false;
    WORD padMask = 0;        // XInput buttons that must all be held, 0 = off
    DWORD padHoldMs = 800;
    bool restoreVehicle = true;
    bool restoreWanted = true;
    bool restoreClockWeather = true;
    bool allowDuringMission = false;
    bool messages = true;
    bool menuEntry = true; // Save in the pause menu's Game tab
} g_cfg;

void Log(const char* fmt, ...)
{
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);

    EnterCriticalSection(&g_logCs);
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExW(g_logPath.c_str(), GetFileExInfoStandard, &fad) && fad.nFileSizeLow > 512 * 1024)
    {
        std::wstring old = g_logPath + L".old";
        DeleteFileW(old.c_str());
        MoveFileW(g_logPath.c_str(), old.c_str());
    }
    FILE* f = _wfopen(g_logPath.c_str(), L"ab");
    if (f)
    {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d  %s\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, msg);
        fclose(f);
    }
    LeaveCriticalSection(&g_logCs);
}

std::string Narrow(const std::wstring& w)
{
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring Widen(const std::string& s)
{
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

std::wstring Lower(std::wstring s)
{
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

std::wstring Trim(const std::wstring& s)
{
    size_t a = s.find_first_not_of(L" \t\r\n"), b = s.find_last_not_of(L" \t\r\n");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}

UINT VkFromName(const std::wstring& raw)
{
    std::wstring n = Lower(Trim(raw));
    if (n.empty()) return 0;
    if (n.size() > 2 && n[0] == L'0' && n[1] == L'x') return (UINT)wcstoul(n.c_str(), nullptr, 16);
    if (n.size() == 1 && ((n[0] >= L'a' && n[0] <= L'z') || (n[0] >= L'0' && n[0] <= L'9'))) return (UINT)towupper(n[0]);
    if (n[0] == L'f' && n.size() <= 3)
    {
        int k = _wtoi(n.c_str() + 1);
        if (k >= 1 && k <= 24) return VK_F1 + k - 1;
    }
    if (n.rfind(L"numpad", 0) == 0 && n.size() == 7 && iswdigit(n[6])) return VK_NUMPAD0 + (n[6] - L'0');
    struct { const wchar_t* name; UINT vk; } names[] = {
        {L"insert", VK_INSERT}, {L"delete", VK_DELETE}, {L"home", VK_HOME}, {L"end", VK_END},
        {L"pageup", VK_PRIOR}, {L"pagedown", VK_NEXT}, {L"pause", VK_PAUSE}, {L"scroll", VK_SCROLL},
        {L"scrolllock", VK_SCROLL}, {L"tab", VK_TAB}, {L"backspace", VK_BACK}, {L"enter", VK_RETURN},
        {L"space", VK_SPACE}, {L"mediastop", VK_MEDIA_STOP}, {L"mediaplaypause", VK_MEDIA_PLAY_PAUSE},
        {L"medianext", VK_MEDIA_NEXT_TRACK}, {L"mediaprev", VK_MEDIA_PREV_TRACK},
    };
    for (auto& e : names)
        if (n == e.name) return e.vk;
    return 0;
}

WORD PadButtonFromName(const std::wstring& raw)
{
    std::wstring n = Lower(Trim(raw));
    struct { const wchar_t* name; WORD bit; } names[] = {
        {L"dpadup", 0x0001}, {L"dpaddown", 0x0002}, {L"dpadleft", 0x0004}, {L"dpadright", 0x0008},
        {L"start", 0x0010}, {L"back", 0x0020}, {L"select", 0x0020}, {L"ls", 0x0040}, {L"l3", 0x0040},
        {L"rs", 0x0080}, {L"r3", 0x0080}, {L"lb", 0x0100}, {L"rb", 0x0200},
        {L"a", 0x1000}, {L"b", 0x2000}, {L"x", 0x4000}, {L"y", 0x8000},
    };
    for (auto& e : names)
        if (n == e.name) return e.bit;
    return 0;
}

std::wstring IniString(const wchar_t* key, const wchar_t* def)
{
    wchar_t buf[256];
    GetPrivateProfileStringW(L"IVSaveAnywhere", key, def, buf, 256, g_iniPath.c_str());
    // strip trailing comments
    std::wstring s = buf;
    size_t c = s.find(L';');
    if (c != std::wstring::npos) s = s.substr(0, c);
    return Trim(s);
}

bool IniBool(const wchar_t* key, bool def)
{
    std::wstring v = Lower(IniString(key, def ? L"1" : L"0"));
    return !(v == L"0" || v == L"false" || v == L"no" || v == L"off");
}

void LoadConfig()
{
    std::wstring key = IniString(L"SaveKey", L"F5");
    g_cfg.ctrl = g_cfg.alt = g_cfg.shift = false;
    g_cfg.saveVk = 0;
    size_t start = 0;
    while (true)
    {
        size_t plus = key.find(L'+', start);
        std::wstring part = Lower(Trim(key.substr(start, plus == std::wstring::npos ? std::wstring::npos : plus - start)));
        if (plus == std::wstring::npos)
        {
            g_cfg.saveVk = VkFromName(part);
            break;
        }
        if (part == L"ctrl" || part == L"control") g_cfg.ctrl = true;
        else if (part == L"alt") g_cfg.alt = true;
        else if (part == L"shift") g_cfg.shift = true;
        start = plus + 1;
    }
    if (!key.empty() && g_cfg.saveVk == 0)
    {
        Log("SaveKey '%s' not understood, using F5", Narrow(key).c_str());
        g_cfg.saveVk = VK_F5;
    }

    g_cfg.padMask = 0;
    std::wstring combo = IniString(L"ControllerCombo", L"");
    start = 0;
    while (!combo.empty())
    {
        size_t plus = combo.find(L'+', start);
        std::wstring part = combo.substr(start, plus == std::wstring::npos ? std::wstring::npos : plus - start);
        WORD bit = PadButtonFromName(part);
        if (!bit) Log("ControllerCombo button '%s' not understood", Narrow(Trim(part)).c_str());
        g_cfg.padMask |= bit;
        if (plus == std::wstring::npos) break;
        start = plus + 1;
    }
    g_cfg.padHoldMs = (DWORD)_wtoi(IniString(L"ControllerHoldMs", L"800").c_str());
    g_cfg.restoreVehicle = IniBool(L"RestoreVehicle", true);
    g_cfg.restoreWanted = IniBool(L"RestoreWantedLevel", true);
    g_cfg.restoreClockWeather = IniBool(L"RestoreClockAndWeather", true);
    g_cfg.allowDuringMission = IniBool(L"AllowDuringMission", false);
    g_cfg.messages = IniBool(L"Messages", true);
    g_cfg.menuEntry = IniBool(L"PauseMenuEntry", true);
    Log("Settings: PauseMenuEntry=%d SaveKey=%s ControllerCombo=%s RestoreVehicle=%d RestoreWantedLevel=%d RestoreClockAndWeather=%d AllowDuringMission=%d",
        g_cfg.menuEntry, Narrow(key).c_str(), Narrow(combo).c_str(), g_cfg.restoreVehicle, g_cfg.restoreWanted, g_cfg.restoreClockWeather,
        g_cfg.allowDuringMission);
}

// ---------------------------------------------------------------------------------------------------------------------
// Pattern scanning and patching
// ---------------------------------------------------------------------------------------------------------------------

struct Range { uint8_t* begin; uint8_t* end; };
std::vector<Range> g_codeRanges;
uint8_t* g_imageBase; // set by the pattern test, otherwise the game executable

void CollectCodeRanges()
{
    auto base = g_imageBase ? g_imageBase : (uint8_t*)GetModuleHandleW(nullptr);
    auto dos = (IMAGE_DOS_HEADER*)base;
    auto nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++)
        if (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)
            g_codeRanges.push_back({base + sec->VirtualAddress, base + sec->VirtualAddress + sec->Misc.VirtualSize});
}

std::vector<uint8_t*> FindAll(const char* pattern, size_t maxCount = 8)
{
    std::vector<int> bytes;
    for (const char* p = pattern; *p;)
    {
        if (*p == ' ') { p++; continue; }
        if (*p == '?') { bytes.push_back(-1); while (*p == '?') p++; continue; }
        bytes.push_back((int)strtoul(p, (char**)&p, 16));
    }
    std::vector<uint8_t*> out;
    if (bytes.empty() || bytes[0] < 0) return out;
    size_t n = bytes.size();
    for (auto& r : g_codeRanges)
    {
        for (uint8_t* p = r.begin; p + n <= r.end && out.size() < maxCount;)
        {
            p = (uint8_t*)memchr(p, bytes[0], (size_t)(r.end - n + 1 - p));
            if (!p) break;
            size_t i = 1;
            while (i < n && (bytes[i] < 0 || p[i] == bytes[i])) i++;
            if (i == n) out.push_back(p);
            p++;
        }
    }
    return out;
}

// First match of the first pattern that matches (patterns for different game versions)
uint8_t* FindFirst(std::initializer_list<const char*> patterns, size_t index = 0)
{
    for (const char* pat : patterns)
    {
        auto all = FindAll(pat, index + 1);
        if (all.size() > index) return all[index];
    }
    return nullptr;
}

template <typename T> T ReadAt(uint8_t* p) { T v; memcpy(&v, p, sizeof v); return v; }

void* ReplaceCall(uint8_t* callInstr, void* newTarget)
{
    void* oldTarget = callInstr + 5 + ReadAt<int32_t>(callInstr + 1);
    DWORD old;
    VirtualProtect(callInstr + 1, 4, PAGE_EXECUTE_READWRITE, &old);
    int32_t rel = (int32_t)((uint8_t*)newTarget - (callInstr + 5));
    memcpy(callInstr + 1, &rel, 4);
    VirtualProtect(callInstr + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), callInstr, 5);
    return oldTarget;
}

// Replace an import of the game executable, by name. Returns the previous function, or null.
void* HookImport(const char* dll, const char* func, void* hook)
{
    auto base = (uint8_t*)GetModuleHandleW(nullptr);
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return nullptr;
    for (auto imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); imp->Name; imp++)
    {
        if (_stricmp((char*)(base + imp->Name), dll) != 0 || !imp->OriginalFirstThunk) continue;
        auto names = (IMAGE_THUNK_DATA*)(base + imp->OriginalFirstThunk);
        auto iat = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; names++, iat++)
        {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            auto byName = (IMAGE_IMPORT_BY_NAME*)(base + names->u1.AddressOfData);
            if (strcmp((char*)byName->Name, func) != 0) continue;
            void* prev = (void*)iat->u1.Function;
            DWORD old;
            VirtualProtect(&iat->u1.Function, sizeof(void*), PAGE_READWRITE, &old);
            iat->u1.Function = (uintptr_t)hook;
            VirtualProtect(&iat->u1.Function, sizeof(void*), old, &old);
            return prev;
        }
    }
    return nullptr;
}

// ---------------------------------------------------------------------------------------------------------------------
// Game state and natives
// ---------------------------------------------------------------------------------------------------------------------

bool* g_userPause;
bool* g_scriptPause;
bool* g_menuActive;
uint8_t* g_loadscreenShown;
void** g_currentScriptThread;
void*(__stdcall* g_getNativeAddress)(uint32_t);
uint32_t* g_nativeTableSize;
uint32_t** g_natives;
void(__cdecl* g_origGameProcess)();
alignas(16) uint8_t g_dummyThread[0x400];

struct NativeCtx
{
    void* ret;
    uint32_t argc;
    void* args;
    uint32_t dataCount;
    void* orig[4];
    float temp[4][4];
    uint32_t stack[16];

    NativeCtx() : ret(stack), argc(0), args(stack), dataCount(0), orig{}, temp{}, stack{} {}
};
using NativeFn = void(__cdecl*)(NativeCtx*);

NativeFn LookupNative(uint32_t hash)
{
    static std::unordered_map<uint32_t, NativeFn> cache;
    auto it = cache.find(hash);
    if (it != cache.end()) return it->second;

    NativeFn fn = nullptr;
    if (g_getNativeAddress)
        fn = (NativeFn)g_getNativeAddress(hash);
    else if (g_nativeTableSize && g_natives && *g_nativeTableSize && *g_natives)
    {
        uint32_t size = *g_nativeTableSize;
        uint32_t* table = *g_natives;
        uint32_t index = hash % size, tmp = hash;
        for (uint32_t tries = 0; tries < size && table[2 * index]; tries++)
        {
            if (table[2 * index] == hash) { fn = (NativeFn)table[2 * index + 1]; break; }
            tmp = (tmp >> 1) + 1;
            index = (tmp + index) % size;
        }
    }
    if (fn) cache[hash] = fn;
    else Log("Native 0x%08X not found", hash);
    return fn;
}

template <typename T> void PushArg(NativeCtx& c, T v)
{
    static_assert(sizeof(T) <= 4, "native arguments are 4 bytes");
    uint32_t raw = 0;
    memcpy(&raw, &v, sizeof(T));
    c.stack[c.argc++] = raw;
}

bool g_nativeMissing;

template <typename R = void, typename... A> R Native(uint32_t hash, A... args)
{
    NativeCtx c;
    (PushArg(c, args), ...);
    NativeFn fn = LookupNative(hash);
    if (fn) fn(&c);
    else g_nativeMissing = true;
    if constexpr (!std::is_void_v<R>)
    {
        R r{};
        if (fn) memcpy(&r, c.stack, sizeof(R));
        return r;
    }
}

namespace N
{
using Ped = int32_t;
using Veh = int32_t;
int32_t PlayerIndex() { return Native<int32_t>(0x5996315E /*CONVERT_INT_TO_PLAYERINDEX*/, Native<uint32_t>(0x62E319C6 /*GET_PLAYER_ID*/)); }
Ped PlayerPed(int32_t player) { Ped p = 0; Native(0x511454A9 /*GET_PLAYER_CHAR*/, player, &p); return p; }
bool IsPlayerPlaying(int32_t player) { return Native<bool>(0x08274BA4, player); }
bool IsPlayerControlOn(int32_t player) { return Native<bool>(0x30CD2F1F, player); }
bool IsCharDead(Ped p) { return Native<bool>(0x6A6B4F18, p); }
void GetCharCoords(Ped p, float& x, float& y, float& z) { Native(0x2B5C06E6, p, &x, &y, &z); }
float GetCharHeading(Ped p) { float h = 0; Native(0x057A3AC7, p, &h); return h; }
void SetCharCoordsNoOffset(Ped p, float x, float y, float z) { Native(0x57C758F0, p, x, y, z); }
void SetCharHeading(Ped p, float h) { Native(0x46B5523B, p, h); }
uint32_t GetCharHealth(Ped p) { uint32_t v = 0; Native(0x4B6C2256, p, &v); return v; }
void SetCharHealth(Ped p, uint32_t v) { Native(0x575E2880, p, v); }
uint32_t GetCharArmour(Ped p) { uint32_t v = 0; Native(0x3C756E54, p, &v); return v; }
void AddArmour(Ped p, uint32_t v) { Native(0x1C623537, p, v); }
bool IsCharInAnyCar(Ped p) { return Native<bool>(0x71184DA3, p); }
Veh CarCharIsUsing(Ped p) { Veh v = 0; Native(0x1B067237, p, &v); return v; }
Ped DriverOfCar(Veh v) { Ped p = 0; Native(0x22457083, v, &p); return p; }
uint32_t CarModel(Veh v) { uint32_t m = 0; Native(0x5FF84497, v, &m); return m; }
void GetCarCoords(Veh v, float& x, float& y, float& z) { Native(0x2D432EAB, v, &x, &y, &z); }
float GetCarHeading(Veh v) { float h = 0; Native(0x46803CFA, v, &h); return h; }
void SetCarHeading(Veh v, float h) { Native(0x75E40528, v, h); }
void SetCarCoords(Veh v, float x, float y, float z) { Native(0x567B6C56, v, x, y, z); }
void GetCarColours(Veh v, int32_t& a, int32_t& b) { Native(0x6CAC3D62, v, &a, &b); }
void GetExtraCarColours(Veh v, int32_t& a, int32_t& b) { Native(0x25B87BCA, v, &a, &b); }
void ChangeCarColour(Veh v, int32_t a, int32_t b) { Native(0x06441EAF, v, a, b); }
void SetExtraCarColours(Veh v, int32_t a, int32_t b) { Native(0x6CB14354, v, a, b); }
int32_t GetCarLivery(Veh v) { int32_t l = -1; Native(0x10237666, v, &l); return l; }
void SetCarLivery(Veh v, int32_t l) { Native(0x2E9E149D, v, l); }
uint32_t GetCarHealth(Veh v) { uint32_t h = 0; Native(0x4D417CD3, v, &h); return h; }
void SetCarHealth(Veh v, uint32_t h) { Native(0x49B6525C, v, h); }
float GetEngineHealth(Veh v) { return Native<float>(0x2B0A05E0, v); }
void SetEngineHealth(Veh v, float h) { Native(0x3F413561, v, h); }
float GetDirt(Veh v) { float d = 0; Native(0x571152F5, v, &d); return d; }
void SetDirt(Veh v, float d) { Native(0x02A57428, v, d); }
void RequestModel(uint32_t m) { Native(0x502B5185, m); }
bool HasModelLoaded(uint32_t m) { return Native<bool>(0x4E61480A, m); }
void MarkModelNoLongerNeeded(uint32_t m) { Native(0x00FA0E33, m); }
Veh CreateCar(uint32_t m, float x, float y, float z) { Veh v = 0; Native(0x2F1D6843, m, x, y, z, &v, true); return v; }
bool DoesVehicleExist(Veh v) { return Native<bool>(0x67A42263, v); }
void WarpIntoCar(Ped p, Veh v) { Native(0x73D3504A, p, v); }
void MarkCarNoLongerNeeded(Veh v) { Native(0x20C76FD1, &v); }
void SetEngineOn(Veh v) { Native(0x0CAA42D0, v, true, true); }
uint32_t RoomKey(Ped p) { uint32_t k = 0; Native(0x266D0801, p, &k); return k; }
void SetRoomByKey(Ped p, uint32_t k) { Native(0x620C26D8, p, k); }
void LoadScene(float x, float y, float z) { Native(0x39F62BFB, x, y, z); }
void RequestCollision(float x, float y, float z) { Native(0x12ED0BC9, x, y, z); }
void FreezeChar(Ped p, bool f) { Native(0x20266A86, p, f); }
void CamBehind(Ped p) { Native(0x48740598, p); }
void GetTime(uint32_t& h, uint32_t& m) { Native(0x384B3876, &h, &m); }
void SetTime(uint32_t h, uint32_t m) { Native(0x52100540, h, m); }
uint32_t GetWeather() { uint32_t w = 0; Native(0x27E421EA, &w); return w; }
void ForceWeatherNow(uint32_t w) { Native(0x63737D31, w); }
void ReleaseWeather() { Native(0x3A115D9D); }
uint32_t GetWanted(int32_t player) { uint32_t w = 0; Native(0x12AA6D71, player, &w); return w; }
void SetWanted(int32_t player, uint32_t w) { Native(0x60C80EC9, player, w); Native(0x705A6ED9, player); }
uint32_t GetWeapon(Ped p) { uint32_t w = 0; Native<bool>(0x5AB8289F, p, &w); return w; }
void SetWeapon(Ped p, uint32_t w) { Native(0x6CF44DD6, p, w, true); }
bool MissionFlag() { return Native<bool>(0x2BC64736); }
uint32_t Episode() { return Native<uint32_t>(0x7D7619D2); }
uint32_t Money(int32_t player) { uint32_t m = 0; Native(0x1E203014, player, &m); return m; }
bool IsNetworkSession() { return Native<int32_t>(0x6E2B38F3) != 0; }
bool IsScreenFadedOut() { return Native<bool>(0x59EE3A11); }
bool IsScreenFading() { return Native<bool>(0x73700561); }
void ActivateSaveMenu() { Native(0x78AC735F); }
void Print(const char* text, uint32_t ms = 4000)
{
    if (g_cfg.messages) Native(0x0CA539D6 /*PRINT_STRING_WITH_LITERAL_STRING_NOW*/, "STRING", text, ms, true);
}
} // namespace N

// ---------------------------------------------------------------------------------------------------------------------
// The record kept for each save
// ---------------------------------------------------------------------------------------------------------------------

struct Snapshot
{
    std::wstring saveFile; // full path of the game's save file
    uint64_t saveHash = 0;
    uint64_t saveSize = 0;
    std::string savedAt;

    uint32_t episode = 0, money = 0;
    float x = 0, y = 0, z = 0, heading = 0;
    uint32_t roomKey = 0;
    uint32_t health = 0, armour = 0, wanted = 0, weapon = 0;
    uint32_t hour = 0, minute = 0, weather = 0;

    bool inCar = false;
    uint32_t carModel = 0;
    float cx = 0, cy = 0, cz = 0, cheading = 0;
    int32_t col1 = 0, col2 = 0, col3 = 0, col4 = 0, livery = -1;
    uint32_t carHealth = 0;
    float engineHealth = 0, dirt = 0;
};

uint64_t HashFile(const std::wstring& path, uint64_t* sizeOut)
{
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return 0;
    uint64_t hash = 1469598103934665603ULL, size = 0;
    static uint8_t buf[64 * 1024];
    DWORD got = 0;
    while (ReadFile(h, buf, sizeof buf, &got, nullptr) && got)
    {
        for (DWORD i = 0; i < got; i++) hash = (hash ^ buf[i]) * 1099511628211ULL;
        size += got;
    }
    CloseHandle(h);
    if (sizeOut) *sizeOut = size;
    return hash;
}

std::wstring RecordPathFor(const std::wstring& saveFile)
{
    // Profiles\67283E65\SGTA412 -> Profiles_67283E65_SGTA412.ini
    std::wstring rel = saveFile;
    if (Lower(rel).rfind(Lower(g_gameSaveRoot), 0) == 0) rel = rel.substr(g_gameSaveRoot.size());
    for (auto& c : rel)
        if (c == L'\\' || c == L'/' || c == L':') c = L'_';
    while (!rel.empty() && rel[0] == L'_') rel.erase(0, 1);
    return g_dataDir + L"\\" + rel + L".ini";
}

bool WriteRecord(const Snapshot& s)
{
    CreateDirectoryW(g_dataDir.c_str(), nullptr);
    std::wstring path = RecordPathFor(s.saveFile), tmp = path + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return false;
    fprintf(f, "; IVSaveAnywhere record for %s - written by the mod, safe to delete\r\n", Narrow(s.saveFile).c_str());
    fprintf(f, "version=1\r\nsaveFile=%s\r\nsaveHash=%016llX\r\nsaveSize=%llu\r\nsavedAt=%s\r\n",
            Narrow(s.saveFile).c_str(), (unsigned long long)s.saveHash, (unsigned long long)s.saveSize, s.savedAt.c_str());
    fprintf(f, "episode=%u\r\nmoney=%u\r\nx=%.4f\r\ny=%.4f\r\nz=%.4f\r\nheading=%.3f\r\nroomKey=%u\r\n",
            s.episode, s.money, s.x, s.y, s.z, s.heading, s.roomKey);
    fprintf(f, "health=%u\r\narmour=%u\r\nwanted=%u\r\nweapon=%u\r\nhour=%u\r\nminute=%u\r\nweather=%u\r\n",
            s.health, s.armour, s.wanted, s.weapon, s.hour, s.minute, s.weather);
    fprintf(f, "inCar=%d\r\ncarModel=%u\r\ncx=%.4f\r\ncy=%.4f\r\ncz=%.4f\r\ncheading=%.3f\r\n",
            s.inCar ? 1 : 0, s.carModel, s.cx, s.cy, s.cz, s.cheading);
    fprintf(f, "col1=%d\r\ncol2=%d\r\ncol3=%d\r\ncol4=%d\r\nlivery=%d\r\ncarHealth=%u\r\nengineHealth=%.2f\r\ndirt=%.3f\r\n",
            s.col1, s.col2, s.col3, s.col4, s.livery, s.carHealth, s.engineHealth, s.dirt);
    fclose(f);
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

bool ReadRecord(const std::wstring& saveFile, Snapshot& s)
{
    FILE* f = _wfopen(RecordPathFor(saveFile).c_str(), L"rb");
    if (!f) return false;
    char line[1024];
    s = Snapshot{};
    while (fgets(line, sizeof line, f))
    {
        char* eq = strchr(line, '=');
        if (line[0] == ';' || !eq) continue;
        *eq = 0;
        std::string k = line, v = eq + 1;
        while (!v.empty() && (v.back() == '\r' || v.back() == '\n')) v.pop_back();
        auto u = [&] { return (uint32_t)strtoul(v.c_str(), nullptr, 10); };
        auto i = [&] { return (int32_t)strtol(v.c_str(), nullptr, 10); };
        auto fl = [&] { return (float)atof(v.c_str()); };
        if (k == "saveFile") s.saveFile = Widen(v);
        else if (k == "saveHash") s.saveHash = strtoull(v.c_str(), nullptr, 16);
        else if (k == "saveSize") s.saveSize = strtoull(v.c_str(), nullptr, 10);
        else if (k == "savedAt") s.savedAt = v;
        else if (k == "episode") s.episode = u();
        else if (k == "money") s.money = u();
        else if (k == "x") s.x = fl();
        else if (k == "y") s.y = fl();
        else if (k == "z") s.z = fl();
        else if (k == "heading") s.heading = fl();
        else if (k == "roomKey") s.roomKey = u();
        else if (k == "health") s.health = u();
        else if (k == "armour") s.armour = u();
        else if (k == "wanted") s.wanted = u();
        else if (k == "weapon") s.weapon = u();
        else if (k == "hour") s.hour = u();
        else if (k == "minute") s.minute = u();
        else if (k == "weather") s.weather = u();
        else if (k == "inCar") s.inCar = u() != 0;
        else if (k == "carModel") s.carModel = u();
        else if (k == "cx") s.cx = fl();
        else if (k == "cy") s.cy = fl();
        else if (k == "cz") s.cz = fl();
        else if (k == "cheading") s.cheading = fl();
        else if (k == "col1") s.col1 = i();
        else if (k == "col2") s.col2 = i();
        else if (k == "col3") s.col3 = i();
        else if (k == "col4") s.col4 = i();
        else if (k == "livery") s.livery = i();
        else if (k == "carHealth") s.carHealth = u();
        else if (k == "engineHealth") s.engineHealth = fl();
        else if (k == "dirt") s.dirt = fl();
    }
    fclose(f);
    return s.saveHash != 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// Shared state (game thread, file I/O hooks, watcher thread)
// ---------------------------------------------------------------------------------------------------------------------

CRITICAL_SECTION g_cs;

// Save in progress: set when the save menu is opened, cleared when the save file is written (or after a timeout)
bool g_savePending;
Snapshot g_pendingSnap;
uint64_t g_pendingSinceFt; // FILETIME (UTC) when the menu was opened
ULONGLONG g_pendingDeadline;
ULONGLONG g_ignoreReadsUntil;

const char* g_pendingFrom = "save key"; // what opened the save menu, for the log

// Save files the game read in full: candidates for "the save that was just loaded"
struct ReadEvent { std::wstring path; ULONGLONG tick; };
std::vector<ReadEvent> g_fullReads;

struct Candidate { Snapshot snap; ULONGLONG readTick; };
std::vector<Candidate> g_candidates; // records whose save file was read and still matches

ULONGLONG g_lastLoadscreenTick;
std::string g_messageForGame;

// Open handles to save files, for the read hook
struct TrackedFile { HANDLE h; std::wstring path; uint64_t bytes; bool reported; };
std::vector<TrackedFile> g_tracked;
CRITICAL_SECTION g_fileCs;

bool IsSaveFileName(const wchar_t* path)
{
    if (!path) return false;
    const wchar_t* name = wcsrchr(path, L'\\');
    const wchar_t* name2 = wcsrchr(path, L'/');
    if (name2 > name) name = name2;
    name = name ? name + 1 : path;
    return _wcsnicmp(name, L"SGTA", 4) == 0 && !wcschr(name, L'.');
}

using CreateFileW_t = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using CreateFileA_t = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using ReadFile_t = BOOL(WINAPI*)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
using CloseHandle_t = BOOL(WINAPI*)(HANDLE);
CreateFileW_t g_origCreateFileW = CreateFileW;
CreateFileA_t g_origCreateFileA = CreateFileA;
ReadFile_t g_origReadFile = ReadFile;
CloseHandle_t g_origCloseHandle = CloseHandle;

void TrackOpen(HANDLE h, const std::wstring& path, DWORD access)
{
    if (h == INVALID_HANDLE_VALUE || !(access & GENERIC_READ) || !IsSaveFileName(path.c_str())) return;
    EnterCriticalSection(&g_fileCs);
    for (auto& t : g_tracked)
        if (t.h == h) { t = {h, path, 0, false}; LeaveCriticalSection(&g_fileCs); return; }
    g_tracked.push_back({h, path, 0, false});
    LeaveCriticalSection(&g_fileCs);
}

// ---------------------------------------------------------------------------------------------------------------------
// Pause menu: a Save entry in the Game tab
//
// The pause menu is described by common\data\frontend_menus.xml (FusionFix ships its own copy in update\). When the
// game opens that file, it gets a copy with one more row at the top of the Game tab: "Save", with the game's own
// "resume" action, so choosing it closes the pause menu. The mod sees that the Save row was chosen (the menu closed
// with that row selected, by a select press) and opens the game's save screen, as the save key does. The file
// itself is never changed, so FusionFix updates keep working. (The save screen can't be opened from inside the pause
// menu: there it only loads.)
// ---------------------------------------------------------------------------------------------------------------------

bool IsMenuFile(const wchar_t* path)
{
    size_t n = wcslen(path), m = wcslen(L"frontend_menus.xml");
    return n >= m && _wcsicmp(path + n - m, L"frontend_menus.xml") == 0 &&
           (n == m || path[n - m - 1] == L'\\' || path[n - m - 1] == L'/');
}

const char kSaveEntry[] =
    "<options action=\"MENUOPT_RESUME\" label=\"MH_SAV\" value=\"PREF_NULL\" scaler=\"0\" displayValue=\"MENU_DISPLAY_NONE\" />";

std::wstring PatchedMenuFile(const std::wstring& path)
{
    static std::unordered_map<std::wstring, std::wstring> done;
    std::wstring key = Lower(path);
    EnterCriticalSection(&g_fileCs);
    auto it = done.find(key);
    if (it != done.end())
    {
        std::wstring r = it->second;
        LeaveCriticalSection(&g_fileCs);
        return r;
    }
    LeaveCriticalSection(&g_fileCs);

    std::wstring result;
    std::string xml;
    HANDLE h = g_origCreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE)
    {
        char buf[16384];
        DWORD got = 0;
        while (ReadFile(h, buf, sizeof buf, &got, nullptr) && got) xml.append(buf, got);
        CloseHandle(h);
    }

    size_t menu = xml.find("enum=\"SCR_GAME\"");
    size_t end = menu == std::string::npos ? std::string::npos : xml.find("</menu>", menu);
    if (xml.empty())
        ; // a path the game tries that isn't a file (update:\, the game falls back to the next one)
    else if (menu == std::string::npos || end == std::string::npos)
        Log("Pause menu: Game tab not found in %s - no Save entry", Narrow(path).c_str());
    else if (xml.substr(menu, end - menu).find("label=\"MH_SAV\"") != std::string::npos)
        Log("Pause menu: %s already has a Save entry", Narrow(path).c_str());
    else
    {
        // First line of the Game tab (before Load Game), with the same indentation
        size_t first = xml.find("<options", menu);
        if (first != std::string::npos && first < end)
        {
            size_t lineStart = xml.rfind('\n', first);
            lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
            std::string indent = xml.substr(lineStart, first - lineStart);
            bool crlf = xml.find("\r\n") != std::string::npos;
            xml.insert(lineStart, indent + kSaveEntry + (crlf ? "\r\n" : "\n"));

            wchar_t name[64];
            uint64_t hsh = 1469598103934665603ULL;
            for (wchar_t c : key) hsh = (hsh ^ (uint64_t)c) * 1099511628211ULL;
            swprintf(name, 64, L"\\frontend_menus_%08X.xml", (unsigned)(hsh ^ (hsh >> 32)));
            std::wstring dir = g_dataDir + L"\\menu";
            CreateDirectoryW(g_dataDir.c_str(), nullptr);
            CreateDirectoryW(dir.c_str(), nullptr);
            std::wstring out = dir + name;
            HANDLE w = CreateFileW(out.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            DWORD wrote = 0;
            if (w != INVALID_HANDLE_VALUE && WriteFile(w, xml.data(), (DWORD)xml.size(), &wrote, nullptr) && wrote == xml.size())
            {
                result = out;
                Log("Pause menu: added Save to the Game tab (%s)", Narrow(path).c_str());
            }
            else
                Log("Pause menu: could not write %s", Narrow(out).c_str());
            if (w != INVALID_HANDLE_VALUE) CloseHandle(w);
        }
    }

    EnterCriticalSection(&g_fileCs);
    done[key] = result;
    LeaveCriticalSection(&g_fileCs);
    return result;
}

bool MenuDetectionReady(); // the menu addresses the Save row needs (below)

bool WantsMenuPatch(const wchar_t* name, DWORD access)
{
    if (!name || !g_cfg.menuEntry || !(access & GENERIC_READ) || (access & GENERIC_WRITE) || !IsMenuFile(name)) return false;
    static bool warned = false;
    if (MenuDetectionReady()) return true;
    if (!warned) Log("Pause menu: the menu code was not found on this game version - no Save entry (the save key still works)");
    warned = true;
    return false;
}

HANDLE WINAPI HookCreateFileW(LPCWSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl)
{
    if (WantsMenuPatch(name, access))
    {
        std::wstring patched = PatchedMenuFile(name);
        if (!patched.empty()) return g_origCreateFileW(patched.c_str(), access, share, sa, disp, flags, tmpl);
    }
    HANDLE h = g_origCreateFileW(name, access, share, sa, disp, flags, tmpl);
    if (name) TrackOpen(h, name, access);
    return h;
}

HANDLE WINAPI HookCreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD flags, HANDLE tmpl)
{
    wchar_t w[MAX_PATH * 2];
    bool wide = name && MultiByteToWideChar(CP_ACP, 0, name, -1, w, MAX_PATH * 2);
    if (wide && WantsMenuPatch(w, access))
    {
        std::wstring patched = PatchedMenuFile(w);
        if (!patched.empty()) return g_origCreateFileW(patched.c_str(), access, share, sa, disp, flags, tmpl);
    }
    HANDLE h = g_origCreateFileA(name, access, share, sa, disp, flags, tmpl);
    if (wide) TrackOpen(h, w, access);
    return h;
}

BOOL WINAPI HookReadFile(HANDLE h, LPVOID buf, DWORD len, LPDWORD got, LPOVERLAPPED ov)
{
    BOOL r = g_origReadFile(h, buf, len, got, ov);
    if (!g_tracked.empty())
    {
        EnterCriticalSection(&g_fileCs);
        for (auto& t : g_tracked)
        {
            if (t.h != h) continue;
            t.bytes += len;
            if (!t.reported && t.bytes >= 256 * 1024)
            {
                t.reported = true;
                EnterCriticalSection(&g_cs);
                g_fullReads.push_back({t.path, GetTickCount64()});
                LeaveCriticalSection(&g_cs);
            }
            break;
        }
        LeaveCriticalSection(&g_fileCs);
    }
    return r;
}

BOOL WINAPI HookCloseHandle(HANDLE h)
{
    if (!g_tracked.empty())
    {
        EnterCriticalSection(&g_fileCs);
        for (size_t i = 0; i < g_tracked.size(); i++)
            if (g_tracked[i].h == h) { g_tracked.erase(g_tracked.begin() + i); break; }
        LeaveCriticalSection(&g_fileCs);
    }
    return g_origCloseHandle(h);
}

// ---------------------------------------------------------------------------------------------------------------------
// Watcher thread: finds the save file the game writes, and checks save files the game reads
// ---------------------------------------------------------------------------------------------------------------------

uint64_t NowFt()
{
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
}

std::string NowText()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    char b[32];
    snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return b;
}

struct FoundFile { std::wstring path; uint64_t mtime; uint64_t size; };

void FindSaveFiles(const std::wstring& dir, int depth, std::vector<FoundFile>& out)
{
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do
    {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        std::wstring p = dir + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            // Only the game's own save folders (Profiles\<id>, savegames\<id>), not copies next to them
            bool top = dir == g_gameSaveRoot;
            if (depth > 0 && (!top || !_wcsicmp(fd.cFileName, L"Profiles") || !_wcsicmp(fd.cFileName, L"savegames")))
                FindSaveFiles(p, depth - 1, out);
        }
        else if (IsSaveFileName(fd.cFileName))
            out.push_back({p, ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime,
                           ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow});
    } while (FindNextFileW(f, &fd));
    FindClose(f);
}

// The game has finished writing a save file: decide whether it is one of ours, and if so store the record
void OnSaveWritten(const FoundFile& f)
{
    ULONGLONG now = GetTickCount64();
    Snapshot s;
    const char* how = nullptr;
    std::string whyNot;
    EnterCriticalSection(&g_cs);
    if (g_savePending && f.mtime + 20000000ULL >= g_pendingSinceFt)
    {
        s = g_pendingSnap;
        g_savePending = false;
        how = g_pendingFrom;
        g_ignoreReadsUntil = now + 20000;
    }
    LeaveCriticalSection(&g_cs);

    if (!how)
    {
        Log("Game saved %s - normal save (safehouse or autosave), position not kept", Narrow(f.path).c_str());
        DeleteFileW(RecordPathFor(f.path).c_str()); // an older record for this slot no longer applies
        return;
    }

    uint64_t size = 0;
    uint64_t hash = HashFile(f.path, &size);
    s.saveFile = f.path;
    s.saveHash = hash;
    s.saveSize = size;
    s.savedAt = NowText();
    if (hash && WriteRecord(s))
    {
        Log("Saved (%s): %s (hash %016llX) at %.1f, %.1f, %.1f%s", how, Narrow(f.path).c_str(), (unsigned long long)hash, s.x, s.y,
            s.z, s.inCar ? " in a vehicle" : "");
        EnterCriticalSection(&g_cs);
        g_messageForGame = "Saved here. Loading this save continues from this spot.";
        LeaveCriticalSection(&g_cs);
    }
    else
        Log("Could not store the record for %s", Narrow(f.path).c_str());
}

DWORD WINAPI WatcherThread(LPVOID)
{
    // Every save file's last write time and size; a change that holds still for one poll is a finished save
    using Stamp = std::pair<uint64_t, uint64_t>;
    std::unordered_map<std::wstring, Stamp> known, changing;
    bool primed = false;
    for (;;)
    {
        Sleep(400);
        ULONGLONG now = GetTickCount64();

        if (g_loadscreenShown && *g_loadscreenShown) g_lastLoadscreenTick = now;

        EnterCriticalSection(&g_cs);
        bool expired = g_savePending && now > g_pendingDeadline;
        if (expired) g_savePending = false;
        LeaveCriticalSection(&g_cs);
        if (expired) Log("Save menu closed without a save (no save file was written)");

        // 1. Save files the game wrote
        std::vector<FoundFile> files;
        FindSaveFiles(g_gameSaveRoot, 3, files);
        for (auto& f : files)
        {
            Stamp st{f.mtime, f.size};
            if (!primed) { known[f.path] = st; continue; }
            auto k = known.find(f.path);
            if (k != known.end() && k->second == st) { changing.erase(f.path); continue; }
            auto c = changing.find(f.path);
            if (c == changing.end() || c->second != st || f.size == 0) { changing[f.path] = st; continue; }
            changing.erase(c);
            known[f.path] = st;
            OnSaveWritten(f);
        }
        primed = true;

        // 2. Save files the game read in full: if one still matches its record, it is a candidate to resume
        std::vector<ReadEvent> reads;
        EnterCriticalSection(&g_cs);
        reads.swap(g_fullReads);
        bool ignore = g_savePending || now < g_ignoreReadsUntil;
        LeaveCriticalSection(&g_cs);
        for (auto& r : reads)
        {
            if (ignore)
            {
                Log("Game read %s while saving - ignored", Narrow(r.path).c_str());
                continue;
            }
            Snapshot s;
            if (!ReadRecord(r.path, s))
            {
                Log("Game loaded %s - no save-anywhere record for it", Narrow(r.path).c_str());
                continue;
            }
            uint64_t size = 0;
            uint64_t hash = HashFile(r.path, &size);
            if (hash != s.saveHash)
            {
                Log("Game loaded %s - it changed since the save-anywhere save (normal save or autosave), not resuming",
                    Narrow(r.path).c_str());
                continue;
            }
            Log("Game loaded %s - matches the save-anywhere record from %s", Narrow(r.path).c_str(), s.savedAt.c_str());
            EnterCriticalSection(&g_cs);
            g_candidates.push_back({s, r.tick});
            if (g_candidates.size() > 16) g_candidates.erase(g_candidates.begin());
            LeaveCriticalSection(&g_cs);
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Game thread: input, saving, resuming
// ---------------------------------------------------------------------------------------------------------------------

using XInputGetState_t = DWORD(WINAPI*)(DWORD, void*);
XInputGetState_t g_xinputGetState;

struct PadState { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };

bool GameHasFocus()
{
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

bool SavePressed()
{
    static bool keyWasDown = false;
    static ULONGLONG padSince = 0;
    static bool padFired = false;
    bool fire = false;
    bool focus = GameHasFocus();

    if (g_cfg.saveVk)
    {
        bool down = focus && (GetAsyncKeyState(g_cfg.saveVk) & 0x8000) &&
                    (!g_cfg.ctrl || (GetAsyncKeyState(VK_CONTROL) & 0x8000)) &&
                    (!g_cfg.alt || (GetAsyncKeyState(VK_MENU) & 0x8000)) &&
                    (!g_cfg.shift || (GetAsyncKeyState(VK_SHIFT) & 0x8000));
        if (down && !keyWasDown) fire = true;
        keyWasDown = down;
    }

    if (g_cfg.padMask && g_xinputGetState)
    {
        PadState st{};
        bool held = false;
        if (focus)
            for (DWORD i = 0; i < 4 && !held; i++)
                if (g_xinputGetState(i, &st) == 0 && (st.buttons & g_cfg.padMask) == g_cfg.padMask) held = true;
        ULONGLONG now = GetTickCount64();
        if (held)
        {
            if (!padSince) padSince = now;
            if (!padFired && now - padSince >= g_cfg.padHoldMs) { fire = true; padFired = true; }
        }
        else
        {
            padSince = 0;
            padFired = false;
        }
    }
    return fire;
}

float Dist(float ax, float ay, float az, float bx, float by, float bz)
{
    float dx = ax - bx, dy = ay - by, dz = az - bz;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// Why the player's spot can't be kept right now, or empty if it can
std::string WhyNotSavable(int32_t player, N::Ped ped)
{
    if (!ped || !N::IsPlayerPlaying(player) || N::IsCharDead(ped)) return "the player isn't playable";
    if (N::IsNetworkSession()) return "multiplayer";
    if (!N::IsPlayerControlOn(player)) return "the player has no control (cutscene or safehouse save)";
    if (N::MissionFlag() && !g_cfg.allowDuringMission) return "a mission is active";
    return {};
}

void CaptureSnapshot(int32_t player, N::Ped ped, Snapshot& s)
{
    s = Snapshot{};
    s.episode = N::Episode();
    s.money = N::Money(player);
    N::GetCharCoords(ped, s.x, s.y, s.z);
    s.heading = N::GetCharHeading(ped);
    s.roomKey = N::RoomKey(ped);
    s.health = N::GetCharHealth(ped);
    s.armour = N::GetCharArmour(ped);
    s.wanted = N::GetWanted(player);
    s.weapon = N::GetWeapon(ped);
    N::GetTime(s.hour, s.minute);
    s.weather = N::GetWeather();

    if (N::IsCharInAnyCar(ped))
    {
        N::Veh v = N::CarCharIsUsing(ped);
        if (v && N::DriverOfCar(v) == ped)
        {
            s.inCar = true;
            s.carModel = N::CarModel(v);
            N::GetCarCoords(v, s.cx, s.cy, s.cz);
            s.cheading = N::GetCarHeading(v);
            N::GetCarColours(v, s.col1, s.col2);
            N::GetExtraCarColours(v, s.col3, s.col4);
            s.livery = N::GetCarLivery(v);
            s.carHealth = N::GetCarHealth(v);
            s.engineHealth = N::GetEngineHealth(v);
            s.dirt = N::GetDirt(v);
        }
    }
}

// The pause menu's "Save" row: which menu screen is shown and which row is selected (patterns from FusionFix)
int32_t* g_menuScreen;          // the screen shown, 0 = the Game tab
uint8_t* g_menuScreens;         // the game's table of screens: header[16], options*, count, capacity (24 bytes each)
int32_t* g_menuId;
int(__cdecl* g_getSelectedItem)(int menuId);
std::atomic<bool> g_menuSaveRequested{false};
std::atomic<ULONGLONG> g_menuSaveRequestTick{0};

bool MenuDetectionReady()
{
    if (g_menuScreen && g_menuScreens && g_menuId && g_getSelectedItem) return true;
    static int attempts = 0;
    static ULONGLONG lastTry = 0;
    ULONGLONG now = GetTickCount64();
    if ((lastTry && now - lastTry < 1000) || ++attempts > 20) return false;
    lastTry = now;
    // FusionFix hooks the start of this function; the two addresses read here are further in
    uint8_t* p = FindFirst({"0F B7 14 CD ? ? ? ? 8B C2"});
    if (p)
    {
        p -= 0x15;
        g_menuScreens = ReadAt<uint8_t*>(p + 0x19) - 0x14;
        g_menuScreen = ReadAt<int32_t*>(p + 0x0E);
    }
    if ((p = FindFirst({"FF 35 ? ? ? ? E8 ? ? ? ? 83 C4 ? 85 C0 79", "8B 0D ? ? ? ? 53 51 E8 ? ? ? ? 83 C4 ? 84 C0"})))
        g_menuId = ReadAt<int32_t*>(p + 2);
    if ((p = FindFirst({"8B 44 24 ? 83 F8 ? 74 ? 8B 0C 85 ? ? ? ? 85 C9 74 ? 80 B8 ? ? ? ? ? 74 ? 8B 81 ? ? ? ? C3 B8",
                        "8B 4C 24 ? 83 F9 ? 74 ? 8B 04 8D ? ? ? ? 85 C0 74 ? 80 B9 ? ? ? ? ? 74 ? 8B 80 ? ? ? ? C3 B8"})))
        g_getSelectedItem = (decltype(g_getSelectedItem))p;
    bool ok = g_menuScreen && g_menuScreens && g_menuId && g_getSelectedItem;
    Log("Pause menu code: screen=%d screens=%d menuId=%d selectedItem=%d", g_menuScreen != nullptr, g_menuScreens != nullptr,
        g_menuId != nullptr, g_getSelectedItem != nullptr);
    return ok;
}

bool SelectHeld()
{
    if ((GetAsyncKeyState(VK_RETURN) & 0x8000) || (GetAsyncKeyState(VK_SPACE) & 0x8000) || (GetAsyncKeyState(VK_LBUTTON) & 0x8000))
        return true;
    if (g_xinputGetState)
        for (DWORD i = 0; i < 4; i++)
        {
            PadState st{};
            if (g_xinputGetState(i, &st) == 0 && (st.buttons & 0x1000)) return true; // A
        }
    return false;
}

std::string MenuRowLabel(int32_t screen, int32_t row)
{
    if (!g_menuScreens || screen < 0 || screen >= 73 || row < 0) return {};
    uint8_t* entry = g_menuScreens + 24 * screen;
    uint8_t* options;
    uint16_t count;
    memcpy(&options, entry + 16, sizeof options);
    memcpy(&count, entry + 20, sizeof count);
    if (!options || row >= count) return {};
    char label[17] = {};
    memcpy(label, options + 22 * row + 1, 16);
    return label;
}

// Every frame, paused or not: when the pause menu closes because its Save row was chosen, ask for a save
void TrackMenu(bool inMenu)
{
    static bool wasInMenu = false, selectWasHeld = false;
    static int32_t screen = -1, row = -1;
    static int32_t selectScreen = -1, selectRow = -1;
    static ULONGLONG selectTick = 0;
    ULONGLONG now = GetTickCount64();
    if (inMenu)
    {
        // The selected row is cleared while the menu closes: keep the last real one
        bool menuCode = g_menuScreen && g_menuScreens && g_menuId && g_getSelectedItem;
        int32_t s = menuCode ? *g_menuScreen : -1;
        int32_t r = menuCode && s >= 0 ? g_getSelectedItem(*g_menuId) : -1;
        if (s >= 0 && r >= 0) { screen = s; row = r; }
        // What was selected when a select button went down
        bool held = GameHasFocus() && SelectHeld();
        if (held && !selectWasHeld)
        {
            selectScreen = screen;
            selectRow = row;
            selectTick = now;
        }
        selectWasHeld = held;
    }
    else if (wasInMenu)
    {
        std::string label = MenuRowLabel(selectScreen, selectRow);
        // The game closes the menu 100-200 ms after the press that chose the row
        bool chosen = selectTick && now - selectTick < 400 && selectScreen == 0 && label == "MH_SAV";
        if (chosen || (selectScreen == 0 && label == "MH_SAV"))
            Log("Pause menu closed with Save selected %llu ms after a select press%s",
                selectTick ? (unsigned long long)(now - selectTick) : 0ULL, chosen ? " - opening the save screen" : " - not chosen, no save");
        if (chosen)
        {
            g_menuSaveRequested = true;
            g_menuSaveRequestTick = now;
        }
        // A save screen the mod opened has closed: the game has written the save by now, or it was cancelled
        EnterCriticalSection(&g_cs);
        if (g_savePending && g_pendingDeadline > now + 5000) g_pendingDeadline = now + 5000;
        LeaveCriticalSection(&g_cs);
        screen = row = selectScreen = selectRow = -1;
        selectTick = 0;
        selectWasHeld = false;
    }
    wasInMenu = inMenu;
}

// The game doesn't run its frame while a menu is open (pause menu, save screen), so menus are watched from a
// thread of its own
DWORD WINAPI MenuWatchThread(LPVOID)
{
    for (;;)
    {
        Sleep(10);
        if (!g_origGameProcess || !g_userPause) continue; // after the game code is ready
        if (g_cfg.menuEntry) MenuDetectionReady();
        bool inMenu = *g_userPause || (g_scriptPause && *g_scriptPause) || (g_menuActive && *g_menuActive);
        TrackMenu(inMenu);
    }
}

void TrySave(const char* from)
{
    int32_t player = N::PlayerIndex();
    N::Ped ped = N::PlayerPed(player);
    std::string why = WhyNotSavable(player, ped);
    if (why == "a mission is active")
    {
        N::Print("Can't save during a mission. GTA IV saves don't keep mission progress.");
        Log("Save refused: a mission is active");
        return;
    }
    if (!why.empty())
    {
        N::Print("Can't save right now.");
        Log("Save refused: %s", why.c_str());
        return;
    }

    Snapshot s;
    CaptureSnapshot(player, ped, s);
    if (g_nativeMissing)
    {
        N::Print("Save Anywhere can't read the game state on this game version. See IVSaveAnywhere.log.");
        Log("Save refused: some natives are missing on this game version");
        return;
    }

    EnterCriticalSection(&g_cs);
    g_pendingSnap = s;
    g_pendingFrom = from;
    g_savePending = true;
    g_pendingSinceFt = NowFt();
    g_pendingDeadline = GetTickCount64() + 10 * 60 * 1000;
    LeaveCriticalSection(&g_cs);

    Log("Save requested (%s) at %.1f, %.1f, %.1f (episode %u, room %08X%s) - opening the save menu", from, s.x, s.y, s.z, s.episode,
        s.roomKey, s.inCar ? ", in a vehicle" : "");
    N::ActivateSaveMenu();
}

// Resume state machine
enum class Restore { Idle, WaitModel, Done };
Restore g_restore = Restore::Idle;
Snapshot g_restoreSnap;
ULONGLONG g_restoreStepTick;
ULONGLONG g_playableSince;
ULONGLONG g_lastUnpausedFrame;
ULONGLONG g_gapStart, g_gapEnd; // last stretch without a playable frame (menus, loading)

void FinishRestore(N::Ped ped, int32_t player)
{
    const Snapshot& s = g_restoreSnap;
    if (s.health > 0) N::SetCharHealth(ped, s.health);
    uint32_t armour = N::GetCharArmour(ped);
    if (s.armour > armour) N::AddArmour(ped, s.armour - armour);
    if (s.weapon) N::SetWeapon(ped, s.weapon);
    if (g_cfg.restoreWanted && s.wanted > 0) N::SetWanted(player, s.wanted);
    if (g_cfg.restoreClockWeather)
    {
        N::SetTime(s.hour, s.minute);
        N::ForceWeatherNow(s.weather);
        N::ReleaseWeather();
    }
    N::FreezeChar(ped, false);
    N::CamBehind(ped);
    g_restore = Restore::Done;
    Log("Resumed at %.1f, %.1f, %.1f", s.x, s.y, s.z);
    N::Print("Continuing where you saved.", 3000);
}

void StartRestore(const Snapshot& s, N::Ped ped, int32_t player)
{
    g_restoreSnap = s;
    float x = s.inCar ? s.cx : s.x, y = s.inCar ? s.cy : s.y, z = s.inCar ? s.cz : s.z;
    Log("Resuming: moving the player to %.1f, %.1f, %.1f", x, y, z);
    N::FreezeChar(ped, true);
    N::RequestCollision(x, y, z);
    N::LoadScene(x, y, z);
    N::SetCharCoordsNoOffset(ped, s.x, s.y, s.z);
    N::SetCharHeading(ped, s.heading);
    if (s.roomKey) N::SetRoomByKey(ped, s.roomKey);

    if (s.inCar && s.carModel && g_cfg.restoreVehicle)
    {
        N::RequestModel(s.carModel);
        g_restore = Restore::WaitModel;
        g_restoreStepTick = GetTickCount64();
        return;
    }
    FinishRestore(ped, player);
}

void StepRestore(N::Ped ped, int32_t player)
{
    const Snapshot& s = g_restoreSnap;
    if (g_restore != Restore::WaitModel) return;
    if (!N::HasModelLoaded(s.carModel))
    {
        if (GetTickCount64() - g_restoreStepTick > 8000)
        {
            Log("Vehicle model %08X did not load, resuming on foot", s.carModel);
            FinishRestore(ped, player);
        }
        else
            N::RequestModel(s.carModel);
        return;
    }
    N::Veh v = N::CreateCar(s.carModel, s.cx, s.cy, s.cz);
    if (v && N::DoesVehicleExist(v))
    {
        N::SetCarCoords(v, s.cx, s.cy, s.cz);
        N::SetCarHeading(v, s.cheading);
        N::ChangeCarColour(v, s.col1, s.col2);
        N::SetExtraCarColours(v, s.col3, s.col4);
        if (s.livery >= 0) N::SetCarLivery(v, s.livery);
        if (s.carHealth) N::SetCarHealth(v, s.carHealth);
        N::SetEngineHealth(v, s.engineHealth);
        N::SetDirt(v, s.dirt);
        N::WarpIntoCar(ped, v);
        N::SetEngineOn(v);
        N::MarkCarNoLongerNeeded(v);
        Log("Vehicle restored (model %08X)", s.carModel);
    }
    else
        Log("Could not create vehicle model %08X, resuming on foot", s.carModel);
    N::MarkModelNoLongerNeeded(s.carModel);
    FinishRestore(ped, player);
}

void CheckResume(ULONGLONG now, int32_t player, N::Ped ped)
{
    if (g_restore == Restore::WaitModel)
    {
        StepRestore(ped, player);
        return;
    }

    EnterCriticalSection(&g_cs);
    // forget candidates that never turned into a load
    for (size_t i = 0; i < g_candidates.size();)
        if (now - g_candidates[i].readTick > 5 * 60 * 1000) g_candidates.erase(g_candidates.begin() + i);
        else i++;
    bool any = !g_candidates.empty();
    LeaveCriticalSection(&g_cs);
    if (!any) return;

    // Wait until the loaded game is playable and stable for a moment
    bool playable = ped && N::IsPlayerPlaying(player) && !N::IsCharDead(ped) && N::IsPlayerControlOn(player) &&
                    !N::IsScreenFadedOut() && !N::IsScreenFading();
    if (!playable) { g_playableSince = 0; return; }
    if (!g_playableSince) g_playableSince = now;
    if (now - g_playableSince < 1000) return;

    uint32_t episode = N::Episode(), money = N::Money(player);
    uint32_t hour, minute;
    N::GetTime(hour, minute);
    float px, py, pz;
    N::GetCharCoords(ped, px, py, pz);

    EnterCriticalSection(&g_cs);
    std::vector<Candidate> cands;
    cands.swap(g_candidates);
    LeaveCriticalSection(&g_cs);

    // newest read first
    const Candidate* pick = nullptr;
    for (auto& c : cands)
    {
        const Snapshot& s = c.snap;
        // The read must have happened while the game was loading (no playable frames, or the loading screen was up)
        bool duringLoad = (c.readTick >= g_gapStart && c.readTick <= g_gapEnd) || g_lastLoadscreenTick >= c.readTick;
        int clockDiff = std::abs((int)(hour * 60 + minute) - (int)(s.hour * 60 + s.minute));
        clockDiff = std::min(clockDiff, 24 * 60 - clockDiff);
        bool ok = duringLoad && s.episode == episode && s.money == money && clockDiff <= 60;
        Log("Candidate %s: duringLoad=%d episode %u/%u money %u/%u clock %02u:%02u/%02u:%02u -> %s", Narrow(s.saveFile).c_str(),
            duringLoad, s.episode, episode, s.money, money, s.hour, s.minute, hour, minute, ok ? "match" : "no match");
        if (ok && (!pick || c.readTick > pick->readTick)) pick = &c;
    }
    if (!pick) return;

    const Snapshot& s = pick->snap;
    if (Dist(px, py, pz, s.x, s.y, s.z) < 3.0f && (!s.inCar || N::IsCharInAnyCar(ped)))
    {
        Log("Player is already where the save was made, nothing to do");
        return;
    }
    StartRestore(s, ped, player);
}

void OnFrame()
{
    // The key is read every frame, so a press in a menu is not kept for later
    bool savePressed = SavePressed();
    bool userPause = !g_userPause || *g_userPause, scriptPause = !g_scriptPause || *g_scriptPause;
    bool menu = g_menuActive && *g_menuActive;
    if (savePressed && (userPause || scriptPause || menu))
        Log("Save key pressed while the game is paused or in a menu (pause=%d scriptPause=%d menu=%d) - ignored", userPause, scriptPause, menu);


    // Only while the game runs (no menu, no script pause): natives are safe to call
    if (userPause || scriptPause || menu) return;

    ULONGLONG now = GetTickCount64();
    if (now - g_lastUnpausedFrame >= 1500)
    {
        g_gapStart = g_lastUnpausedFrame;
        g_gapEnd = now;
    }
    g_lastUnpausedFrame = now;

    // Natives that make entities need a current script thread: give them an empty one, as IV-SDK does
    void* prevThread = nullptr;
    bool swapped = false;
    if (g_currentScriptThread && !*g_currentScriptThread)
    {
        prevThread = *g_currentScriptThread;
        *g_currentScriptThread = g_dummyThread;
        swapped = true;
    }

    int32_t player = N::PlayerIndex();
    N::Ped ped = N::PlayerPed(player);

    static bool announced = false;
    if (!announced && ped)
    {
        announced = true;
        Log("In game (episode %u)%s", N::Episode(), g_nativeMissing ? " - some natives are missing, saving is disabled" : "");
    }

    CheckResume(now, player, ped);

    if (savePressed) TrySave("save key");
    if (g_menuSaveRequested && now - g_menuSaveRequestTick >= 150)
    {
        // Shortly after the pause menu closed, once the game runs again
        g_menuSaveRequested = false;
        if (now - g_menuSaveRequestTick < 5000) TrySave("pause menu");
    }

    std::string msg;
    EnterCriticalSection(&g_cs);
    msg.swap(g_messageForGame);
    LeaveCriticalSection(&g_cs);
    if (!msg.empty()) N::Print(msg.c_str());

    if (swapped) *g_currentScriptThread = prevThread;
}

void __cdecl GameProcessHook()
{
    OnFrame();
    g_origGameProcess();
}

// ---------------------------------------------------------------------------------------------------------------------
// Startup
// ---------------------------------------------------------------------------------------------------------------------

// Addresses inside code the game decrypts at startup: only found once it has run for a moment
bool FindGamePatterns()
{
    uint8_t* p = FindFirst({"0F B6 0D ? ? ? ? 0F B6 C0 0B C1"});
    if (p)
    {
        g_userPause = ReadAt<bool*>(p + 3);
        g_scriptPause = ReadAt<bool*>(p + 15);
    }
    else if ((p = FindFirst({"0F B6 0D ? ? ? ? 0F B6 15 ? ? ? ? 33 C0 0B C1"})))
    {
        g_userPause = ReadAt<bool*>(p + 3);
        g_scriptPause = ReadAt<bool*>(p + 10);
    }
    if (!g_menuActive)
        if ((p = FindFirst({"80 3D ? ? ? ? ? 74 4B E8 ? ? ? ? 84 C0"}))) g_menuActive = ReadAt<bool*>(p + 2);
    return g_userPause != nullptr;
}

bool InstallGameHooks()
{
    uint8_t* p = FindFirst({"56 8B 35 ? ? ? ? 85 F6 75 06"}, 1);
    if (p) g_getNativeAddress = (decltype(g_getNativeAddress))p;
    p = FindFirst({"8B 35 ? ? ? ? 85 F6 75 06 33 C0 5E C2 04 00 53 57 8B 7C 24 10", "8B 3D ? ? ? ? 85 FF 75 04 33 C0 5F C3"});
    if (p) g_nativeTableSize = ReadAt<uint32_t*>(p + 2);
    p = FindFirst({"8B 1D ? ? ? ? 8B CF 8B 04 D3 3B C7 74 19 8D 64 24 00 85 C0", "8B 1D ? ? ? ? 8B CE 8B 04 D3 3B C6 74 17 85 C0"});
    if (p) g_natives = ReadAt<uint32_t**>(p + 2);
    p = FindFirst({"80 3D ? ? ? ? ? 53 56 8A FA", "80 3D ? ? ? ? ? 53 8A 5C 24 1C"});
    if (p) g_loadscreenShown = ReadAt<uint8_t*>(p + 2);
    p = FindFirst({"8B 35 ? ? ? ? 8B 47 ? FF 77", "89 3D ? ? ? ? E8 ? ? ? ? 83 7D"});
    if (p) g_currentScriptThread = ReadAt<void**>(p + 2);

    uint8_t* process = FindFirst({"E8 ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? B9 ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? E8 ? ? ? ? B9"});

    Log("Patterns: pause=%d natives=%d/%d/%d menu=%d loadscreen=%d scriptThread=%d gameProcess=%d", g_userPause != nullptr,
        g_getNativeAddress != nullptr, g_nativeTableSize != nullptr, g_natives != nullptr, g_menuActive != nullptr,
        g_loadscreenShown != nullptr, g_currentScriptThread != nullptr, process != nullptr);

    if (!g_userPause || !process || (!g_getNativeAddress && !(g_nativeTableSize && g_natives)))
    {
        Log("This game version is not supported (required code not found) - the mod is off. The game runs normally.");
        return false;
    }
    g_origGameProcess = (void(__cdecl*)())ReplaceCall(process, (void*)GameProcessHook);
    if (g_cfg.menuEntry) MenuDetectionReady();
    Log("Ready. Save key: %s", Narrow(IniString(L"SaveKey", L"F5")).c_str());
    return true;
}

DWORD WINAPI WaitForGameCode(LPVOID)
{
    // As FusionFix does: wait for the game to decrypt its code, then hook it
    ULONGLONG start = GetTickCount64();
    while (!FindGamePatterns())
    {
        if (GetTickCount64() - start > 180000)
        {
            Log("Game code never became ready - the mod is off");
            return 0;
        }
        Sleep(5);
    }
    InstallGameHooks();
    return 0;
}

void Init()
{
    CollectCodeRanges();

    // File hooks first, so the save the game loads at startup is seen
    if (void* prev = HookImport("KERNEL32.dll", "CreateFileW", (void*)HookCreateFileW)) g_origCreateFileW = (CreateFileW_t)prev;
    if (void* prev = HookImport("KERNEL32.dll", "CreateFileA", (void*)HookCreateFileA)) g_origCreateFileA = (CreateFileA_t)prev;
    if (void* prev = HookImport("KERNEL32.dll", "ReadFile", (void*)HookReadFile)) g_origReadFile = (ReadFile_t)prev;
    else Log("ReadFile import not found - loads can't be detected");
    if (void* prev = HookImport("KERNEL32.dll", "CloseHandle", (void*)HookCloseHandle)) g_origCloseHandle = (CloseHandle_t)prev;

    HMODULE xi = LoadLibraryW(L"xinput1_4.dll");
    if (!xi) xi = LoadLibraryW(L"xinput1_3.dll");
    if (!xi) xi = LoadLibraryW(L"xinput9_1_0.dll");
    if (xi) g_xinputGetState = (XInputGetState_t)GetProcAddress(xi, "XInputGetState");

    CloseHandle(CreateThread(nullptr, 0, WatcherThread, nullptr, 0, nullptr));
    CloseHandle(CreateThread(nullptr, 0, MenuWatchThread, nullptr, 0, nullptr));

    if (FindGamePatterns()) InstallGameHooks();
    else CloseHandle(CreateThread(nullptr, 0, WaitForGameCode, nullptr, 0, nullptr));
}

} // namespace

#ifndef IVSA_NO_DLLMAIN
BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID)
{
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(inst);

    InitializeCriticalSection(&g_logCs);
    InitializeCriticalSection(&g_cs);
    InitializeCriticalSection(&g_fileCs);

    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(inst, buf, MAX_PATH);
    g_dir = buf;
    g_dir = g_dir.substr(0, g_dir.find_last_of(L"\\/"));
    g_logPath = g_dir + L"\\IVSaveAnywhere.log";
    g_iniPath = g_dir + L"\\IVSaveAnywhere.ini";

    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, 0, buf)))
    {
        g_gameSaveRoot = std::wstring(buf) + L"\\Rockstar Games\\GTA IV";
        g_dataDir = g_gameSaveRoot + L"\\IVSaveAnywhere";
    }

    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    Log("IVSaveAnywhere 1.0 loaded into %s", Narrow(exe).c_str());
    if (g_gameSaveRoot.empty())
    {
        Log("Documents folder not found - the mod is off");
        return TRUE;
    }
    LoadConfig();
    Init();
    return TRUE;
}
#endif
