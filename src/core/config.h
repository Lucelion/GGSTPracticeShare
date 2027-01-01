#pragma once

#include <windows.h>
#include <string>

namespace GGST {

enum class HotkeyTarget : int {
    None = 0,
    MenuToggle = 1,
    P1Play = 2,
    P1Record = 3,
    GuardToggle = 4,
    Control2P = 5,
    HudToggle = 6,
};

class Config {
public:
    static void Initialize(HMODULE hModule);
    static void Load();
    static void Save();

    // 기존 F11 메뉴 토글 키 (하위 호환 유지)
    static DWORD GetToggleKey() { return s_ToggleKey; }
    static void SetToggleKey(DWORD vkCode);
    static const std::string& GetToggleKeyName() { return s_ToggleKeyName; }

    // 확장 단축키 (StriveFrameViewer F1~F5와 충돌 없는 기본값)
    static DWORD GetHotkey(HotkeyTarget target);
    static std::string GetHotkeyName(HotkeyTarget target);
    static void SetHotkey(HotkeyTarget target, DWORD vkCode);

    // 상태 HUD 오버레이 설정
    static bool GetShowHudOverlay() { return s_ShowHudOverlay; }
    static void SetShowHudOverlay(bool v);
    static void ToggleHudOverlay();
    static float GetHudPosX() { return s_HudPosX; }
    static float GetHudPosY() { return s_HudPosY; }
    static void SetHudPos(float x, float y, bool save = false);
    static float GetHudOpacity() { return s_HudOpacity; }
    static void SetHudOpacity(float v);
    static float GetHudScale() { return s_HudScale; }
    static void SetHudScale(float v);
    static bool GetHudLockPosition() { return s_HudLockPosition; }
    static void SetHudLockPosition(bool v);

    static std::string GetKeyDisplayName(DWORD vkCode);
    static const std::wstring& GetModuleDirectory() { return s_ModuleDir; }
    static std::wstring GetConfigFilePath();
    static std::wstring GetLibraryFilePath();
    static std::wstring GetSetLibraryFilePath();

private:
    static DWORD s_ToggleKey;
    static std::string s_ToggleKeyName;
    static DWORD s_P1PlayKey;
    static DWORD s_P1RecordKey;
    static DWORD s_GuardToggleKey;
    static DWORD s_Control2PKey;
    static DWORD s_HudToggleKey;

    static bool s_ShowHudOverlay;
    static float s_HudPosX;
    static float s_HudPosY;
    static float s_HudOpacity;
    static float s_HudScale;
    static bool s_HudLockPosition;

    static std::wstring s_ModuleDir;
};

} // namespace GGST
