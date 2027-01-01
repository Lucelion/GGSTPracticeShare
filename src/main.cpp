#include <windows.h>
#include "game/game_memory.h"
#include "game/battle_engine.h"
#include "core/config.h"
#include "core/training_controller.h"
#include "core/dx11_hook.h"
#include "vendor/minhook/include/MinHook.h"

static HMODULE g_hModule = NULL;

DWORD WINAPI ModInitThread(LPVOID lpParam) {
    // 1. 설정 로드
    GGST::Config::Load();
    GGST::GameMemory::WriteLog("=== GGSTPracticeShare starting ===");

    // 2. SteamStub 3.1 복호화 대기
    GGST::GameMemory::WaitForDecryption(30000);

    // 3. 게임 메모리 모듈 & 트레이닝 컨트롤러 초기화
    GGST::GameMemory::Initialize();
    GGST::TrainingController::Initialize();

    // 4. MinHook 단일 초기화 (BattleEngine & DX11Hook 공용)
    MH_STATUS mhStatus = MH_Initialize();
    if (mhStatus != MH_OK && mhStatus != MH_ERROR_ALREADY_INITIALIZED) {
        GGST::GameMemory::WriteLog("MH_Initialize failed in ModInitThread");
    }

    // 5. UpdateBattleInput 후킹 (StriveFrameViewer와 충돌 없음)
    GGST::BattleEngine::Initialize();

    // 6. DX11 Present 후킹 및 ImGui 초기화
    GGST::DX11Hook::Initialize();

    return 0;
}

BOOL WINAPI DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID lpReserved) {
    switch (ul_reason_for_call) {
    case DLL_PROCESS_ATTACH:
        g_hModule = hModule;
        DisableThreadLibraryCalls(hModule);
        GGST::Config::Initialize(hModule);
        CreateThread(NULL, 0, ModInitThread, NULL, 0, NULL);
        break;

    case DLL_PROCESS_DETACH:
        if (!lpReserved) {
            GGST::BattleEngine::Shutdown();
            GGST::TrainingController::Shutdown();
            GGST::DX11Hook::Shutdown();
        }
        break;
    }
    return TRUE;
}

// UE4SS C++ Mod 연동 인터페이스
static void __fastcall DummyVirtualMethod(void* /*self*/) {}

static void* s_FallbackVTable[32] = {
    (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod,
    (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod,
    (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod,
    (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod,
    (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod,
    (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod,
    (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod,
    (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod, (void*)&DummyVirtualMethod
};

extern "C" __declspec(dllexport) void* start_mod() {
    uint8_t* modInstance = new uint8_t[0x200]();

    HMODULE hUE4SS = GetModuleHandleW(L"UE4SS.dll");
    if (hUE4SS) {
        using CppUserModBaseCtorFn = void(__fastcall*)(void*);
        auto ctor = reinterpret_cast<CppUserModBaseCtorFn>(
            GetProcAddress(hUE4SS, "??0CppUserModBase@RC@@QEAA@XZ"));
        if (ctor) {
            ctor(modInstance);
            return modInstance;
        }
    }

    *reinterpret_cast<void***>(modInstance) = s_FallbackVTable;
    return modInstance;
}

extern "C" __declspec(dllexport) void uninstall_mod(void* mod) {
    GGST::BattleEngine::Shutdown();
    GGST::TrainingController::Shutdown();
    GGST::DX11Hook::Shutdown();
    if (mod) {
        HMODULE hUE4SS = GetModuleHandleW(L"UE4SS.dll");
        if (hUE4SS) {
            using CppUserModBaseDtorFn = void(__fastcall*)(void*);
            auto dtor = reinterpret_cast<CppUserModBaseDtorFn>(
                GetProcAddress(hUE4SS, "??1CppUserModBase@RC@@UEAA@XZ"));
            if (dtor) {
                dtor(mod);
            }
        }
        delete[] reinterpret_cast<uint8_t*>(mod);
    }
}
