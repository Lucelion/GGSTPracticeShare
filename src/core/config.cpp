#include "config.h"
#include <algorithm>
#include <cstdlib>

namespace GGST {

DWORD Config::s_ToggleKey = VK_F11;
std::string Config::s_ToggleKeyName = "F11";
DWORD Config::s_P1RecordKey = '1';
DWORD Config::s_P1PlayKey = '2';
DWORD Config::s_Control2PKey = '3';
DWORD Config::s_GuardToggleKey = '4';
DWORD Config::s_HudToggleKey = '5';

bool Config::s_ShowHudOverlay = true;
float Config::s_HudPosX = 20.0f;
float Config::s_HudPosY = 20.0f;
float Config::s_HudOpacity = 0.78f;
float Config::s_HudScale = 1.0f;
bool Config::s_HudLockPosition = true;

std::wstring Config::s_ModuleDir = L".";

void Config::Initialize(HMODULE hModule) {
    wchar_t path[2048] = {0};
    if (GetModuleFileNameW(hModule, path, 2048)) {
        std::wstring ws(path);
        size_t pos = ws.find_last_of(L"\\/");
        if (pos != std::wstring::npos) {
            std::wstring dir = ws.substr(0, pos);
            size_t subPos = dir.find_last_of(L"\\/");
            if (subPos != std::wstring::npos) {
                std::wstring folderName = dir.substr(subPos + 1);
                if (_wcsicmp(folderName.c_str(), L"dlls") == 0) {
                    dir = dir.substr(0, subPos);
                }
            }
            s_ModuleDir = dir;
        }
    }
}

std::wstring Config::GetConfigFilePath() {
    return s_ModuleDir + L"\\config.ini";
}

std::wstring Config::GetLibraryFilePath() {
    return s_ModuleDir + L"\\Recordings.json";
}

std::wstring Config::GetSetLibraryFilePath() {
    return s_ModuleDir + L"\\RecordingSets.json";
}

std::string Config::GetKeyDisplayName(DWORD vkCode) {
    if (vkCode >= VK_F1 && vkCode <= VK_F24) {
        return "F" + std::to_string(vkCode - VK_F1 + 1);
    }
    switch (vkCode) {
        case VK_ESCAPE:     return "ESC";
        case VK_TAB:        return "TAB";
        case VK_RETURN:     return "ENTER";
        case VK_SPACE:      return "SPACE";
        case VK_INSERT:     return "INSERT";
        case VK_DELETE:     return "DELETE";
        case VK_HOME:       return "HOME";
        case VK_END:        return "END";
        case VK_PRIOR:      return "PAGE UP";
        case VK_NEXT:       return "PAGE DOWN";
        case VK_PAUSE:      return "PAUSE";
        case VK_SNAPSHOT:   return "PRINT SCREEN";
        case VK_SCROLL:     return "SCROLL LOCK";
        case VK_OEM_3:      return "` (Tilde)";
        case VK_OEM_MINUS:  return "-";
        case VK_OEM_PLUS:   return "=";
        case VK_OEM_4:      return "[";
        case VK_OEM_6:      return "]";
        case VK_OEM_5:      return "\\";
        case VK_OEM_1:      return ";";
        case VK_OEM_7:      return "'";
        case VK_OEM_COMMA:  return ",";
        case VK_OEM_PERIOD: return ".";
        case VK_OEM_2:      return "/";
        default: break;
    }

    if ((vkCode >= 'A' && vkCode <= 'Z') || (vkCode >= '0' && vkCode <= '9')) {
        return std::string(1, (char)vkCode);
    }

    if (vkCode >= VK_NUMPAD0 && vkCode <= VK_NUMPAD9) {
        return "NUM " + std::to_string(vkCode - VK_NUMPAD0);
    }

    char hexBuf[16];
    snprintf(hexBuf, sizeof(hexBuf), "0x%02X", (unsigned int)vkCode);
    return std::string(hexBuf);
}

void Config::SetToggleKey(DWORD vkCode) {
    s_ToggleKey = vkCode;
    s_ToggleKeyName = GetKeyDisplayName(vkCode);
    Save();
}

DWORD Config::GetHotkey(HotkeyTarget target) {
    switch (target) {
        case HotkeyTarget::MenuToggle:  return s_ToggleKey;
        case HotkeyTarget::P1Play:      return s_P1PlayKey;
        case HotkeyTarget::P1Record:    return s_P1RecordKey;
        case HotkeyTarget::GuardToggle: return s_GuardToggleKey;
        case HotkeyTarget::Control2P:   return s_Control2PKey;
        case HotkeyTarget::HudToggle:   return s_HudToggleKey;
        default:                        return 0;
    }
}

std::string Config::GetHotkeyName(HotkeyTarget target) {
    if (target == HotkeyTarget::MenuToggle) return s_ToggleKeyName;
    return GetKeyDisplayName(GetHotkey(target));
}

void Config::SetHotkey(HotkeyTarget target, DWORD vkCode) {
    switch (target) {
        case HotkeyTarget::MenuToggle:
            s_ToggleKey = vkCode;
            s_ToggleKeyName = GetKeyDisplayName(vkCode);
            break;
        case HotkeyTarget::P1Play:      s_P1PlayKey = vkCode; break;
        case HotkeyTarget::P1Record:    s_P1RecordKey = vkCode; break;
        case HotkeyTarget::GuardToggle: s_GuardToggleKey = vkCode; break;
        case HotkeyTarget::Control2P:   s_Control2PKey = vkCode; break;
        case HotkeyTarget::HudToggle:   s_HudToggleKey = vkCode; break;
        default: return;
    }
    Save();
}

void Config::SetShowHudOverlay(bool v) { s_ShowHudOverlay = v; Save(); }
void Config::ToggleHudOverlay() { s_ShowHudOverlay = !s_ShowHudOverlay; Save(); }
void Config::SetHudPos(float x, float y, bool save) {
    s_HudPosX = x;
    s_HudPosY = y;
    if (save) Save();
}
void Config::SetHudOpacity(float v) { s_HudOpacity = std::clamp(v, 0.25f, 1.0f); Save(); }
void Config::SetHudScale(float v) { s_HudScale = std::clamp(v, 0.75f, 1.6f); Save(); }
void Config::SetHudLockPosition(bool v) { s_HudLockPosition = v; Save(); }

static float ReadIniFloat(const wchar_t* section, const wchar_t* key, float defVal, const wchar_t* path) {
    wchar_t buf[64] = {0};
    wchar_t defBuf[64] = {0};
    swprintf_s(defBuf, L"%.2f", defVal);
    GetPrivateProfileStringW(section, key, defBuf, buf, 64, path);
    return static_cast<float>(_wtof(buf));
}

void Config::Load() {
    std::wstring iniPath = GetConfigFilePath();

    // 기존 [Keybind] 섹션
    s_ToggleKey = GetPrivateProfileIntW(L"Keybind", L"ToggleKey", VK_F11, iniPath.c_str());
    wchar_t nameBuf[64] = {0};
    GetPrivateProfileStringW(L"Keybind", L"ToggleKeyName", L"F11", nameBuf, 64, iniPath.c_str());
    char mbName[64] = {0};
    WideCharToMultiByte(CP_UTF8, 0, nameBuf, -1, mbName, sizeof(mbName), NULL, NULL);
    s_ToggleKeyName = mbName;
    if (s_ToggleKeyName.empty()) {
        s_ToggleKeyName = GetKeyDisplayName(s_ToggleKey);
    }

    // [Hotkeys] 섹션
    s_P1RecordKey    = GetPrivateProfileIntW(L"Hotkeys", L"P1RecordKey", '1', iniPath.c_str());
    s_P1PlayKey      = GetPrivateProfileIntW(L"Hotkeys", L"P1PlayKey", '2', iniPath.c_str());
    s_Control2PKey   = GetPrivateProfileIntW(L"Hotkeys", L"Control2PKey", '3', iniPath.c_str());
    s_GuardToggleKey = GetPrivateProfileIntW(L"Hotkeys", L"GuardToggleKey", '4', iniPath.c_str());
    s_HudToggleKey   = GetPrivateProfileIntW(L"Hotkeys", L"HudToggleKey", '5', iniPath.c_str());

    // [HUD] 섹션
    s_ShowHudOverlay  = GetPrivateProfileIntW(L"HUD", L"ShowHudOverlay", 1, iniPath.c_str()) != 0;
    s_HudPosX         = ReadIniFloat(L"HUD", L"HudPosX", 20.0f, iniPath.c_str());
    s_HudPosY         = ReadIniFloat(L"HUD", L"HudPosY", 20.0f, iniPath.c_str());
    s_HudOpacity      = std::clamp(ReadIniFloat(L"HUD", L"HudOpacity", 0.78f, iniPath.c_str()), 0.25f, 1.0f);
    s_HudScale        = std::clamp(ReadIniFloat(L"HUD", L"HudScale", 1.0f, iniPath.c_str()), 0.75f, 1.6f);
    s_HudLockPosition = GetPrivateProfileIntW(L"HUD", L"HudLockPosition", 1, iniPath.c_str()) != 0;
}

static void WriteIniFloat(const wchar_t* section, const wchar_t* key, float val, const wchar_t* path) {
    wchar_t buf[64] = {0};
    swprintf_s(buf, L"%.2f", val);
    WritePrivateProfileStringW(section, key, buf, path);
}

void Config::Save() {
    std::wstring iniPath = GetConfigFilePath();

    // [Keybind]
    WritePrivateProfileStringW(L"Keybind", L"ToggleKey", std::to_wstring(s_ToggleKey).c_str(), iniPath.c_str());
    wchar_t wNameBuf[64] = {0};
    MultiByteToWideChar(CP_UTF8, 0, s_ToggleKeyName.c_str(), -1, wNameBuf, 64);
    WritePrivateProfileStringW(L"Keybind", L"ToggleKeyName", wNameBuf, iniPath.c_str());

    // [Hotkeys]
    WritePrivateProfileStringW(L"Hotkeys", L"P1PlayKey", std::to_wstring(s_P1PlayKey).c_str(), iniPath.c_str());
    WritePrivateProfileStringW(L"Hotkeys", L"P1RecordKey", std::to_wstring(s_P1RecordKey).c_str(), iniPath.c_str());
    WritePrivateProfileStringW(L"Hotkeys", L"GuardToggleKey", std::to_wstring(s_GuardToggleKey).c_str(), iniPath.c_str());
    WritePrivateProfileStringW(L"Hotkeys", L"Control2PKey", std::to_wstring(s_Control2PKey).c_str(), iniPath.c_str());
    WritePrivateProfileStringW(L"Hotkeys", L"HudToggleKey", std::to_wstring(s_HudToggleKey).c_str(), iniPath.c_str());

    // [HUD]
    WritePrivateProfileStringW(L"HUD", L"ShowHudOverlay", s_ShowHudOverlay ? L"1" : L"0", iniPath.c_str());
    WriteIniFloat(L"HUD", L"HudPosX", s_HudPosX, iniPath.c_str());
    WriteIniFloat(L"HUD", L"HudPosY", s_HudPosY, iniPath.c_str());
    WriteIniFloat(L"HUD", L"HudOpacity", s_HudOpacity, iniPath.c_str());
    WriteIniFloat(L"HUD", L"HudScale", s_HudScale, iniPath.c_str());
    WritePrivateProfileStringW(L"HUD", L"HudLockPosition", s_HudLockPosition ? L"1" : L"0", iniPath.c_str());
}

} // namespace GGST
