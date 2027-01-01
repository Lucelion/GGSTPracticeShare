#include "battle_engine.h"
#include "game_memory.h"
#include "ggst_types.h"
#include "../core/training_controller.h"
#include "../vendor/minhook/include/MinHook.h"
#include <windows.h>
#include <atomic>
#include <iomanip>
#include <sstream>

namespace GGST {

BattleEngine::UpdateBattleInputFn BattleEngine::s_OriginalUpdateBattleInput = nullptr;
uintptr_t BattleEngine::s_UpdateBattleInputAddr = 0;
bool BattleEngine::s_Hooked = false;
int32_t BattleEngine::s_LastGameFrame = -1;
static DWORD s_LastLazyRetryTick = 0;
static std::atomic<bool> s_LatchedReset{ false };
static int32_t s_LastRoundCount = -1;

static bool IsTargetExecutable(uintptr_t addr, DWORD& outProtect, DWORD& outState) {
    outProtect = 0;
    outState = 0;
    if (!addr) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) return false;
    outProtect = mbi.Protect;
    outState = mbi.State;
    if (mbi.State != MEM_COMMIT) return false;
    constexpr DWORD kExecMask = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return (mbi.Protect & kExecMask) != 0;
}

static void DumpBytesHexSEH(uintptr_t addr, uint8_t outBuf[16], bool& ok) {
    ok = false;
    __try {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(addr);
        for (int i = 0; i < 16; ++i) outBuf[i] = p[i];
        ok = true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static bool CheckResetEvent(uintptr_t eventsPtr) {
    if (!eventsPtr) return false;
    __try {
        uint32_t count = *reinterpret_cast<uint32_t*>(eventsPtr + Offsets::EventCount);
        if (count > 10) count = 10;
        const auto* arr = reinterpret_cast<const asw_event_info*>(eventsPtr + Offsets::EventsArray);
        for (uint32_t i = 0; i < count; ++i) {
            if (arr[i].type == BOM_EVENT_RESET ||
                arr[i].type == BOM_EVENT_BATTLE_START ||
                arr[i].type == BOM_EVENT_DECISION ||
                arr[i].type == BOM_EVENT_RESET_REMATCH) {
                return true;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}

static bool ReadEngineFrameAndAnalyzers(uintptr_t engine, int32_t& outGameFrame, void*& outP1, void*& outP2) {
    __try {
        outGameFrame = *reinterpret_cast<int32_t*>(engine + Offsets::EngineGameFrame);
        outP1 = reinterpret_cast<void*>(engine + Offsets::EngineInputs + 0 * sizeof(asw_inputs));
        outP2 = reinterpret_cast<void*>(engine + Offsets::EngineInputs + 3 * sizeof(asw_inputs));
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool ReadRoundCountSEH(uintptr_t statePtr, int32_t& outRoundCount) {
    if (!statePtr) return false;
    __try {
        outRoundCount = *reinterpret_cast<int32_t*>(statePtr + Offsets::StateRoundCount);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void BattleEngine::PollPresentResetEvent() {
    if (!GameMemory::IsPracticeMode()) return;

    if (CheckResetEvent(GameMemory::GetBattleEvents())) {
        s_LatchedReset.store(true);
        return;
    }

    int32_t rc = -1;
    if (ReadRoundCountSEH(GameMemory::GetBattleState(), rc)) {
        if (s_LastRoundCount >= 0 && rc != s_LastRoundCount) {
            s_LatchedReset.store(true);
        }
        s_LastRoundCount = rc;
    }
}

void __fastcall BattleEngine::HookedUpdateBattleInput(void* analyzer, uint16_t recFlag) {
    // Hard-Lock: 프랙티스 모드가 아니면 즉시 원본 호출 (온라인 대전 등 간섭 0%)
    if (!GameMemory::IsPracticeMode()) {
        s_OriginalUpdateBattleInput(analyzer, recFlag);
        return;
    }

    uintptr_t engine = GameMemory::GetBattleEngine();
    if (!engine) {
        s_OriginalUpdateBattleInput(analyzer, recFlag);
        return;
    }

    int32_t gameFrame = -1;
    void* p1Analyzer = nullptr;
    void* p2Analyzer = nullptr;
    if (!ReadEngineFrameAndAnalyzers(engine, gameFrame, p1Analyzer, p2Analyzer)) {
        s_OriginalUpdateBattleInput(analyzer, recFlag);
        return;
    }

    int playerIndex = -1;
    if (analyzer == p1Analyzer) playerIndex = 0;
    else if (analyzer == p2Analyzer) playerIndex = 1;
    else {
        s_OriginalUpdateBattleInput(analyzer, recFlag);
        return;
    }

    // 새 배틀 프레임(60fps)마다 1회 상태 업데이트
    if (gameFrame != s_LastGameFrame) {
        bool latched = s_LatchedReset.exchange(false);
        bool resetTriggered = latched || (gameFrame < s_LastGameFrame) || CheckResetEvent(GameMemory::GetBattleEvents());
        s_LastGameFrame = gameFrame;
        TrainingController::OnBattleFrame(engine, gameFrame, resetTriggered);
    }

    uint16_t outFlag = TrainingController::ProcessPlayerInput(playerIndex, recFlag, engine);
    s_OriginalUpdateBattleInput(analyzer, outFlag);
}

static bool InitializeInternal(uintptr_t& outAddr, bool& outHooked,
                               void* hookFn, void** origFn,
                               int maxAttempts, DWORD retryDelayMs) {
    if (outHooked) return true;

    if (!outAddr) {
        const uint8_t pat[] = { 0x0F, 0xB7, 0x41, 0x02, 0x44, 0x0F, 0xB7, 0xD2 };
        outAddr = GameMemory::FindPatternInText(pat, "xxxxxxxx");
    }

    if (!outAddr) {
        GameMemory::SetBattleInputHookInfo(0, false);
        GameMemory::WriteLog("BattleEngine: FAILED to find UpdateBattleInput signature");
        return false;
    }

    MH_STATUS mhInit = MH_Initialize();
    if (mhInit != MH_OK && mhInit != MH_ERROR_ALREADY_INITIALIZED) {
        GameMemory::SetBattleInputHookInfo(outAddr, false);
        GameMemory::WriteLog("BattleEngine: MH_Initialize failed");
        return false;
    }

    MH_STATUS st = MH_UNKNOWN;
    DWORD lastProtect = 0;
    DWORD lastState = 0;
    for (int attempt = 0; attempt < maxAttempts; ++attempt) {
        if (!IsTargetExecutable(outAddr, lastProtect, lastState)) {
            if (attempt + 1 < maxAttempts) Sleep(retryDelayMs);
            continue;
        }

        st = MH_CreateHook(reinterpret_cast<void*>(outAddr), hookFn, origFn);
        if (st == MH_OK || st == MH_ERROR_ALREADY_CREATED) {
            break;
        }
        if (st == MH_ERROR_NOT_EXECUTABLE && attempt + 1 < maxAttempts) {
            Sleep(retryDelayMs);
            continue;
        }
        break;
    }

    if (st != MH_OK && st != MH_ERROR_ALREADY_CREATED) {
        uint8_t bytes[16] = {};
        bool bytesOk = false;
        DumpBytesHexSEH(outAddr, bytes, bytesOk);

        std::ostringstream oss;
        oss << "BattleEngine: MH_CreateHook failed status=" << (int)st
            << " addr=0x" << std::hex << outAddr
            << " protect=0x" << lastProtect
            << " state=0x" << lastState;
        if (bytesOk) {
            oss << " bytes=";
            for (int i = 0; i < 16; ++i) {
                oss << std::setw(2) << std::setfill('0') << std::hex << (int)bytes[i] << " ";
            }
        }
        GameMemory::WriteLog(oss.str());
        GameMemory::SetBattleInputHookInfo(outAddr, false);
        return false;
    }

    st = MH_EnableHook(reinterpret_cast<void*>(outAddr));
    if (st != MH_OK && st != MH_ERROR_ENABLED) {
        std::ostringstream oss;
        oss << "BattleEngine: MH_EnableHook failed status=" << (int)st;
        GameMemory::WriteLog(oss.str());
        GameMemory::SetBattleInputHookInfo(outAddr, false);
        return false;
    }

    outHooked = true;
    GameMemory::SetBattleInputHookInfo(outAddr, true);

    std::ostringstream oss;
    oss << "BattleEngine: UpdateBattleInput hooked OK at 0x" << std::hex << outAddr
        << " (protect=0x" << lastProtect << ")";
    GameMemory::WriteLog(oss.str());
    return true;
}

bool BattleEngine::Initialize() {
    return InitializeInternal(s_UpdateBattleInputAddr, s_Hooked,
                              reinterpret_cast<void*>(&HookedUpdateBattleInput),
                              reinterpret_cast<void**>(&s_OriginalUpdateBattleInput),
                              20, 250);
}

void BattleEngine::TryLazyInitialize() {
    if (s_Hooked) return;
    DWORD now = GetTickCount();
    if (now - s_LastLazyRetryTick < 2000) return;
    s_LastLazyRetryTick = now;
    InitializeInternal(s_UpdateBattleInputAddr, s_Hooked,
                       reinterpret_cast<void*>(&HookedUpdateBattleInput),
                       reinterpret_cast<void**>(&s_OriginalUpdateBattleInput),
                       1, 0);
}

void BattleEngine::Shutdown() {
    if (s_Hooked && s_UpdateBattleInputAddr) {
        MH_DisableHook(reinterpret_cast<void*>(s_UpdateBattleInputAddr));
        MH_RemoveHook(reinterpret_cast<void*>(s_UpdateBattleInputAddr));
        s_Hooked = false;
        GameMemory::SetBattleInputHookInfo(s_UpdateBattleInputAddr, false);
    }
}

} // namespace GGST
