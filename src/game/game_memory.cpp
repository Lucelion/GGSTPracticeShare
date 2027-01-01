#include "game_memory.h"
#include "../core/config.h"
#include <cstring>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <ctime>

namespace GGST {

uintptr_t GameMemory::s_ImageBase = 0;
uintptr_t GameMemory::s_TextBase = 0;
size_t GameMemory::s_TextSize = 0;
uintptr_t GameMemory::s_GWorldRVA = Offsets::GWorld;
uintptr_t GameMemory::s_GGameCommonRVA = Offsets::GGameCommon;
uintptr_t GameMemory::s_GSaveDataManagerRVA = Offsets::GSaveDataManager;
bool GameMemory::s_IsInitialized = false;
bool GameMemory::s_FoundGWorld = false;
bool GameMemory::s_FoundSaveData = false;
bool GameMemory::s_FoundGameCommon = false;
bool GameMemory::s_SignaturesScanned = false;
int GameMemory::s_ScanAttempts = 0;
uintptr_t GameMemory::s_UpdateBattleInputAddr = 0;
bool GameMemory::s_BattleInputHooked = false;

static uintptr_t FindBytes(const uint8_t* base, size_t size, const uint8_t* pattern, const char* mask) {
    if (!base || !pattern || !mask) return 0;
    size_t patLen = std::strlen(mask);
    if (patLen == 0 || size < patLen) return 0;
    for (size_t i = 0; i <= size - patLen; ++i) {
        bool match = true;
        for (size_t j = 0; j < patLen; ++j) {
            if (mask[j] == 'x' && base[i + j] != pattern[j]) {
                match = false;
                break;
            }
        }
        if (match) return i;
    }
    return 0;
}

void GameMemory::WriteLog(const std::string& line) {
    try {
        std::wstring logPath = Config::GetModuleDirectory() + L"\\GGSTPracticeShare.log";
        std::ofstream ofs(logPath, std::ios::app);
        if (!ofs.is_open()) return;

        auto now = std::time(nullptr);
        tm lt{};
        localtime_s(&lt, &now);
        char timeBuf[32];
        snprintf(timeBuf, sizeof(timeBuf), "[%04d-%02d-%02d %02d:%02d:%02d] ",
                 lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday,
                 lt.tm_hour, lt.tm_min, lt.tm_sec);
        ofs << timeBuf << line << "\n";
    } catch (...) {
    }
}

bool GameMemory::ResolveTextSection() {
    if (s_TextBase && s_TextSize) return true;
    if (!s_ImageBase) return false;

    __try {
        auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(s_ImageBase);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
        auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(s_ImageBase + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

        auto* sec = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
            if (std::strncmp(reinterpret_cast<const char*>(sec->Name), ".text", 5) == 0) {
                s_TextBase = s_ImageBase + sec->VirtualAddress;
                s_TextSize = sec->Misc.VirtualSize ? sec->Misc.VirtualSize : sec->SizeOfRawData;
                return true;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}

uintptr_t GameMemory::FindPatternInText(const uint8_t* pattern, const char* mask) {
    if (!s_ImageBase) {
        s_ImageBase = (uintptr_t)GetModuleHandleW(L"GGST-Win64-Shipping.exe");
        if (!s_ImageBase) s_ImageBase = (uintptr_t)GetModuleHandleW(NULL);
    }
    if (!ResolveTextSection()) return 0;

    __try {
        uintptr_t off = FindBytes(reinterpret_cast<const uint8_t*>(s_TextBase), s_TextSize, pattern, mask);
        if (off) {
            return s_TextBase + off;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return 0;
}

static bool IsAddressExecutable(uintptr_t addr) {
    if (!addr) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    constexpr DWORD kExecMask = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return (mbi.Protect & kExecMask) != 0;
}

static bool CheckDecryptedSEH(uintptr_t textBase, size_t textSize, const uint8_t* patGW, const uint8_t* patUBI) {
    __try {
        uintptr_t gw = FindBytes(reinterpret_cast<const uint8_t*>(textBase), textSize, patGW, "xx?x?xxx????xxxx");
        uintptr_t ubi = FindBytes(reinterpret_cast<const uint8_t*>(textBase), textSize, patUBI, "xxxxxxxx");
        return (gw != 0 || ubi != 0);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void ScanSignaturesSEH(uintptr_t imageBase, uintptr_t textBase, size_t textSize,
                              bool& foundGW, uintptr_t& gwRVA,
                              bool& foundSD, uintptr_t& sdRVA,
                              bool& foundGC, uintptr_t& gcRVA) {
    __try {
        const uint8_t* textPtr = reinterpret_cast<const uint8_t*>(textBase);

        if (!foundGW) {
            const uint8_t patGW[] = { 0x0F, 0x2E, 0x00, 0x74, 0x00, 0x48, 0x8B, 0x1D, 0, 0, 0, 0, 0x48, 0x85, 0xDB, 0x74 };
            uintptr_t offGW = FindBytes(textPtr, textSize, patGW, "xx?x?xxx????xxxx");
            if (offGW) {
                uintptr_t instrAddr = textBase + offGW;
                int32_t disp = *reinterpret_cast<const int32_t*>(instrAddr + 8);
                uintptr_t resolved = instrAddr + 12 + disp;
                gwRVA = resolved - imageBase;
                foundGW = true;
            }
        }

        if (!foundSD) {
            const uint8_t patSD[] = { 0x48, 0x63, 0x43, 0x04, 0x48, 0x69, 0xC8, 0x28, 0x15, 0x00, 0x00, 0x48, 0x8B, 0x05, 0, 0, 0, 0, 0x48, 0x05, 0xD4, 0x84, 0x02, 0x00 };
            uintptr_t offSD = FindBytes(textPtr, textSize, patSD, "xxxxxxxxxxxxxx????xxxxxx");
            if (offSD) {
                uintptr_t instrAddr = textBase + offSD;
                int32_t disp = *reinterpret_cast<const int32_t*>(instrAddr + 14);
                uintptr_t resolved = instrAddr + 11 + 7 + disp;
                sdRVA = resolved - imageBase;
                foundSD = true;
            }
        }

        if (!foundGC) {
            const uint8_t patGC[] = { 0x48, 0x8B, 0x0D, 0, 0, 0, 0, 0xE8, 0, 0, 0, 0, 0x83, 0xF8, 0x17, 0x0F, 0x85 };
            uintptr_t offGC = FindBytes(textPtr, textSize, patGC, "xxx????x????xxxxx");
            if (offGC) {
                uintptr_t instrAddr = textBase + offGC;
                int32_t disp = *reinterpret_cast<const int32_t*>(instrAddr + 3);
                uintptr_t resolved = instrAddr + 7 + disp;
                gcRVA = resolved - imageBase;
                foundGC = true;
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool GameMemory::Initialize() {
    if (!s_ImageBase) {
        s_ImageBase = (uintptr_t)GetModuleHandleW(L"GGST-Win64-Shipping.exe");
        if (!s_ImageBase) {
            s_ImageBase = (uintptr_t)GetModuleHandleW(NULL);
        }
    }
    if (!s_ImageBase) return false;

    ResolveTextSection();

    if (!s_SignaturesScanned && s_ScanAttempts < 5 && s_TextBase && s_TextSize) {
        s_ScanAttempts++;
        ScanSignaturesSEH(s_ImageBase, s_TextBase, s_TextSize,
                          s_FoundGWorld, s_GWorldRVA,
                          s_FoundSaveData, s_GSaveDataManagerRVA,
                          s_FoundGameCommon, s_GGameCommonRVA);

        if (s_FoundGWorld && s_FoundSaveData && s_FoundGameCommon) {
            s_SignaturesScanned = true;
        }

        std::ostringstream oss;
        oss << "Init scan #" << s_ScanAttempts
            << " | .text=0x" << std::hex << s_TextBase << "+0x" << s_TextSize
            << " | GWorld=" << (s_FoundGWorld ? "OK" : "FALLBACK") << "(0x" << s_GWorldRVA << ")"
            << " | SaveData=" << (s_FoundSaveData ? "OK" : "FALLBACK") << "(0x" << s_GSaveDataManagerRVA << ")"
            << " | GameCommonFB=" << (s_FoundGameCommon ? "OK" : "FALLBACK") << "(0x" << s_GGameCommonRVA << ")";
        WriteLog(oss.str());
    }

    s_IsInitialized = true;
    return true;
}

bool GameMemory::WaitForDecryption(DWORD timeoutMs) {
    if (!s_ImageBase) {
        s_ImageBase = (uintptr_t)GetModuleHandleW(L"GGST-Win64-Shipping.exe");
        if (!s_ImageBase) s_ImageBase = (uintptr_t)GetModuleHandleW(NULL);
        if (!s_ImageBase) return false;
    }

    ResolveTextSection();

    // 복호화 완료 판정: GWorld 또는 UpdateBattleInput 시그니처가 .text에 나타날 때까지 대기
    const uint8_t patGW[] = { 0x0F, 0x2E, 0x00, 0x74, 0x00, 0x48, 0x8B, 0x1D, 0, 0, 0, 0, 0x48, 0x85, 0xDB, 0x74 };
    const uint8_t patUBI[] = { 0x0F, 0xB7, 0x41, 0x02, 0x44, 0x0F, 0xB7, 0xD2 };

    DWORD start = GetTickCount();
    while (GetTickCount() - start < timeoutMs) {
        if (ResolveTextSection() && s_TextBase && s_TextSize) {
            if (IsAddressExecutable(s_TextBase) && CheckDecryptedSEH(s_TextBase, s_TextSize, patGW, patUBI)) {
                Sleep(250);
                return true;
            }
        }
        Sleep(100);
    }
    WriteLog("WaitForDecryption timed out");
    return false;
}

bool GameMemory::IsReady() {
    if (!s_IsInitialized || (!s_FoundGWorld && s_ScanAttempts < 5)) {
        Initialize();
    }
    return s_IsInitialized;
}

uintptr_t GameMemory::GetGameCommonPtr() {
    if (!s_ImageBase) return 0;

    __try {
        // 우선순위 1: (*GWorld)->OwningGameInstance (+0x188) — Ragna 패치 v1.15 검증 경로
        uintptr_t pGWorld = *reinterpret_cast<uintptr_t*>(s_ImageBase + s_GWorldRVA);
        if (pGWorld) {
            uintptr_t pOwning = *reinterpret_cast<uintptr_t*>(pGWorld + Offsets::WorldToGameInstance);
            if (pOwning) return pOwning;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
    }

    __try {
        // 폴백: GGameCommon 전역 포인터
        uintptr_t pGameCommon = *reinterpret_cast<uintptr_t*>(s_ImageBase + s_GGameCommonRVA);
        if (pGameCommon) return pGameCommon;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
    }

    return 0;
}

uint8_t GameMemory::GetGameMode() {
    if (!IsReady()) return 0xFF;

    __try {
        uintptr_t pGameCommon = GetGameCommonPtr();
        if (!pGameCommon) return 0xFF;
        return *reinterpret_cast<uint8_t*>(pGameCommon + Offsets::GameModeOffset);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0xFF;
    }
}

uint8_t GameMemory::GetMainPlayerSide() {
    if (!IsReady()) return 0;

    __try {
        uintptr_t pGameCommon = GetGameCommonPtr();
        if (!pGameCommon) return 0;
        return *reinterpret_cast<uint8_t*>(pGameCommon + Offsets::MainSideOffset);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

uintptr_t GameMemory::GetGameState() {
    if (!IsReady()) return 0;

    __try {
        uintptr_t pGWorld = *reinterpret_cast<uintptr_t*>(s_ImageBase + s_GWorldRVA);
        if (!pGWorld) return 0;
        return *reinterpret_cast<uintptr_t*>(pGWorld + Offsets::WorldToGameState);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

uintptr_t GameMemory::GetBattleEngine() {
    uintptr_t pGameState = GetGameState();
    if (!pGameState) return 0;

    __try {
        return *reinterpret_cast<uintptr_t*>(pGameState + Offsets::GameStateToEngine);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

uintptr_t GameMemory::GetBattleState() {
    uintptr_t pGameState = GetGameState();
    if (!pGameState) return 0;

    __try {
        return *reinterpret_cast<uintptr_t*>(pGameState + Offsets::GameStateToState);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

uintptr_t GameMemory::GetBattleEvents() {
    uintptr_t pGameState = GetGameState();
    if (!pGameState) return 0;

    __try {
        return *reinterpret_cast<uintptr_t*>(pGameState + Offsets::GameStateToEvents);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

uintptr_t GameMemory::GetPlayerEntity(int playerIndex) {
    if (playerIndex != 0 && playerIndex != 1) return 0;
    uintptr_t engine = GetBattleEngine();
    if (!engine) return 0;

    __try {
        return *reinterpret_cast<uintptr_t*>(
            engine + Offsets::EnginePlayersBase + playerIndex * Offsets::PlayerBlockStride + Offsets::PlayerBlockEntity);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void* GameMemory::GetPlayerInputAnalyzer(int playerIndex) {
    if (playerIndex != 0 && playerIndex != 1) return nullptr;
    uintptr_t engine = GetBattleEngine();
    if (!engine) return nullptr;

    int inputIdx = (playerIndex == 0) ? 0 : 3;
    return reinterpret_cast<void*>(engine + Offsets::EngineInputs + inputIdx * sizeof(asw_inputs));
}

bool GameMemory::IsPracticeMode() {
    if (!IsReady()) return false;

    __try {
        uintptr_t pGameCommon = GetGameCommonPtr();
        if (!pGameCommon) return false;

        uint8_t gameMode = *reinterpret_cast<uint8_t*>(pGameCommon + Offsets::GameModeOffset);
        // 8 = 오프라인 프랙티스(Training Mode), 19 = 트레이닝 대기/미션 모드
        if (gameMode != 8 && gameMode != 19) {
            return false;
        }

        uintptr_t pGWorld = *reinterpret_cast<uintptr_t*>(s_ImageBase + s_GWorldRVA);
        if (!pGWorld) return false;

        uintptr_t pGameState = *reinterpret_cast<uintptr_t*>(pGWorld + Offsets::WorldToGameState);
        if (!pGameState) return false;

        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uintptr_t GameMemory::GetSlotAddress(int slotIndex) {
    if (!IsReady()) return 0;
    if (slotIndex < 0 || slotIndex >= Offsets::MaxSlots) return 0;

    __try {
        uintptr_t pSaveData = *reinterpret_cast<uintptr_t*>(s_ImageBase + s_GSaveDataManagerRVA);
        if (!pSaveData) return 0;

        return pSaveData + Offsets::SlotBaseOffset + (slotIndex * Offsets::SlotStride);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

bool GameMemory::ReadSlot(int slotIndex, GGSTRecordingSlot& outSlot) {
    if (!IsPracticeMode()) return false;

    uintptr_t slotAddr = GetSlotAddress(slotIndex);
    if (!slotAddr) return false;

    __try {
        const auto* src = reinterpret_cast<const GGSTRecordingSlot*>(slotAddr);
        std::memcpy(&outSlot, src, sizeof(GGSTRecordingSlot));
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool GameMemory::WriteSlot(int slotIndex, const GGSTRecordingSlot& inSlot) {
    if (!IsPracticeMode()) return false;

    uintptr_t slotAddr = GetSlotAddress(slotIndex);
    if (!slotAddr) return false;

    __try {
        DWORD oldProtect = 0;
        if (VirtualProtect(reinterpret_cast<void*>(slotAddr), sizeof(GGSTRecordingSlot), PAGE_EXECUTE_READWRITE, &oldProtect)) {
            auto* dst = reinterpret_cast<GGSTRecordingSlot*>(slotAddr);
            std::memcpy(dst, &inSlot, sizeof(GGSTRecordingSlot));
            VirtualProtect(reinterpret_cast<void*>(slotAddr), sizeof(GGSTRecordingSlot), oldProtect, &oldProtect);
            return true;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }

    return false;
}

bool GameMemory::ClearSlot(int slotIndex) {
    if (!IsPracticeMode()) return false;

    GGSTRecordingSlot emptySlot{};
    emptySlot.bHasData = 0;
    emptySlot.TotalFrameCount = -1;
    emptySlot.StartOffsetFrame = 0;
    emptySlot.RecordedFacingDir = 0;

    return WriteSlot(slotIndex, emptySlot);
}

bool GameMemory::GetBattlePlayerInfo(uint8_t& outP1Char, int32_t& outP1Facing,
                                     uint8_t& outP2Char, int32_t& outP2Facing) {
    if (!IsPracticeMode()) return false;

    outP1Char = 0;
    outP2Char = 0;
    outP1Facing = 0;
    outP2Facing = 1;

    bool gotAny = false;

    __try {
        // Ragna 패치 v1.15 검증 경로로 시선 방향 읽기
        uintptr_t p1 = GetPlayerEntity(0);
        uintptr_t p2 = GetPlayerEntity(1);
        if (p1 && p2) {
            outP1Facing = *reinterpret_cast<int32_t*>(p1 + Offsets::EntFacing);
            outP2Facing = *reinterpret_cast<int32_t*>(p2 + Offsets::EntFacing);
            gotAny = true;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
    }

    __try {
        // Rollback/BattleObjMgr에서 캐릭터 ID 읽기 (범위 체크 포함)
        uintptr_t pGameState = GetGameState();
        if (pGameState) {
            uintptr_t pObjMgr = *reinterpret_cast<uintptr_t*>(pGameState + Offsets::GameStateToRollback);
            if (pObjMgr) {
                uint8_t c1 = *reinterpret_cast<uint8_t*>(pObjMgr + Offsets::P1_CharId);
                uint8_t c2 = *reinterpret_cast<uint8_t*>(pObjMgr + Offsets::P2_CharId);
                if (FindCharacter(c1) && FindCharacter(c2)) {
                    outP1Char = c1;
                    outP2Char = c2;
                    if (!gotAny) {
                        outP1Facing = *reinterpret_cast<int32_t*>(pObjMgr + Offsets::P1_FacingDir);
                        outP2Facing = *reinterpret_cast<int32_t*>(pObjMgr + Offsets::P2_FacingDir);
                    }
                    gotAny = true;
                }
            }
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
    }

    return gotAny;
}

void GameMemory::SetBattleInputHookInfo(uintptr_t addr, bool hooked) {
    s_UpdateBattleInputAddr = addr;
    s_BattleInputHooked = hooked;
}

MemoryDiagnostics GameMemory::GetDiagnostics() {
    MemoryDiagnostics d{};
    d.gWorldFound = s_FoundGWorld;
    d.saveDataFound = s_FoundSaveData;
    d.gameCommonFallbackFound = s_FoundGameCommon;
    d.gWorldRVA = s_GWorldRVA;
    d.saveDataRVA = s_GSaveDataManagerRVA;
    d.gameCommonRVA = s_GGameCommonRVA;
    d.textBase = s_TextBase;
    d.textSize = s_TextSize;
    d.updateBattleInputAddr = s_UpdateBattleInputAddr;
    d.battleInputHooked = s_BattleInputHooked;
    d.gameMode = GetGameMode();
    d.inPractice = IsPracticeMode();
    d.gameStatePtr = GetGameState();
    d.enginePtr = GetBattleEngine();

    if (d.enginePtr) {
        __try {
            d.gameFrame = *reinterpret_cast<int32_t*>(d.enginePtr + Offsets::EngineGameFrame);
            d.p1EntityPtr = GetPlayerEntity(0);
            d.p2EntityPtr = GetPlayerEntity(1);
            if (d.p1EntityPtr) {
                d.p1Facing = *reinterpret_cast<int32_t*>(d.p1EntityPtr + Offsets::EntFacing);
            }
            if (d.p2EntityPtr) {
                d.p2Facing = *reinterpret_cast<int32_t*>(d.p2EntityPtr + Offsets::EntFacing);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    return d;
}

} // namespace GGST
