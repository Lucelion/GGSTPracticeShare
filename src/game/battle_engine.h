#pragma once

#include <cstdint>

namespace GGST {

class BattleEngine {
public:
    static bool Initialize();
    static void TryLazyInitialize();
    static void PollPresentResetEvent();
    static void Shutdown();

    static bool IsHooked() { return s_Hooked; }
    static uintptr_t GetUpdateBattleInputAddress() { return s_UpdateBattleInputAddr; }

private:
    static void __fastcall HookedUpdateBattleInput(void* analyzer, uint16_t recFlag);

    using UpdateBattleInputFn = void(__fastcall*)(void* analyzer, uint16_t recFlag);
    static UpdateBattleInputFn s_OriginalUpdateBattleInput;
    static uintptr_t s_UpdateBattleInputAddr;
    static bool s_Hooked;
    static int32_t s_LastGameFrame;
};

} // namespace GGST
