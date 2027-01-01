#pragma once

#include "ggst_types.h"
#include <windows.h>
#include <string>

namespace GGST {

struct MemoryDiagnostics {
    bool gWorldFound = false;
    bool saveDataFound = false;
    bool gameCommonFallbackFound = false;
    uintptr_t gWorldRVA = 0;
    uintptr_t saveDataRVA = 0;
    uintptr_t gameCommonRVA = 0;
    uintptr_t textBase = 0;
    size_t textSize = 0;
    uintptr_t updateBattleInputAddr = 0;
    bool battleInputHooked = false;
    uint8_t gameMode = 0xFF;
    bool inPractice = false;
    uintptr_t gameStatePtr = 0;
    uintptr_t enginePtr = 0;
    uintptr_t p1EntityPtr = 0;
    uintptr_t p2EntityPtr = 0;
    int32_t p1Facing = -1;
    int32_t p2Facing = -1;
    int32_t gameFrame = -1;
};

class GameMemory {
public:
    static bool Initialize();
    static bool WaitForDecryption(DWORD timeoutMs = 30000);
    static bool IsReady();

    // 프랙티스 모드 판별 (온라인 악용 차단 Hard-Lock)
    static bool IsPracticeMode();
    static uint8_t GetGameMode();
    static uint8_t GetMainPlayerSide(); // 0 = 1P, 1 = 2P

    // AOB 시그니처 스캔 (.text 섹션 동적 파싱)
    static uintptr_t FindPatternInText(const uint8_t* pattern, const char* mask);
    static uintptr_t GetTextBase() { return s_TextBase; }
    static size_t GetTextSize() { return s_TextSize; }

    // Ragna 패치 배틀 엔진 접근 헬퍼
    static uintptr_t GetGameState();
    static uintptr_t GetBattleEngine();
    static uintptr_t GetBattleState();
    static uintptr_t GetBattleEvents();
    static uintptr_t GetPlayerEntity(int playerIndex); // 0 = 1P, 1 = 2P
    static void* GetPlayerInputAnalyzer(int playerIndex); // 0 = inputs[0], 1 = inputs[3]

    // 슬롯 메모리 제어
    static uintptr_t GetSlotAddress(int slotIndex);
    static bool ReadSlot(int slotIndex, GGSTRecordingSlot& outSlot);
    static bool WriteSlot(int slotIndex, const GGSTRecordingSlot& inSlot);
    static bool ClearSlot(int slotIndex);

    // 현재 배틀 캐릭터 상태
    static bool GetBattlePlayerInfo(uint8_t& outP1Char, int32_t& outP1Facing,
                                    uint8_t& outP2Char, int32_t& outP2Facing);

    // 진단 및 로그
    static MemoryDiagnostics GetDiagnostics();
    static void SetBattleInputHookInfo(uintptr_t addr, bool hooked);
    static void WriteLog(const std::string& line);

    static uintptr_t GetImageBase() { return s_ImageBase; }

private:
    static bool ResolveTextSection();
    static uintptr_t GetGameCommonPtr();

    static uintptr_t s_ImageBase;
    static uintptr_t s_TextBase;
    static size_t s_TextSize;
    static uintptr_t s_GWorldRVA;
    static uintptr_t s_GGameCommonRVA;
    static uintptr_t s_GSaveDataManagerRVA;
    static bool s_IsInitialized;
    static bool s_FoundGWorld;
    static bool s_FoundSaveData;
    static bool s_FoundGameCommon;
    static bool s_SignaturesScanned;
    static int s_ScanAttempts;
    static uintptr_t s_UpdateBattleInputAddr;
    static bool s_BattleInputHooked;
};

} // namespace GGST
