#include "training_controller.h"
#include "config.h"
#include "../game/game_memory.h"
#include "../vendor/nlohmann/json.hpp"
#include <mutex>
#include <fstream>
#include <random>
#include <algorithm>
#include <cctype>
#include <cstring>

using json = nlohmann::json;

namespace GGST {

static std::mutex s_Mutex;
static std::mt19937 s_Rng{ std::random_device{}() };

// 설정 및 슬롯
static GuardConfig s_GuardCfg{};
static P1ControlOptions s_P1Opt{};
static P1Slot s_P1Slots[Offsets::MaxSlots];

// 가드 런타임 상태
static int s_BlockedHitCount = 0;
static bool s_PrevInBlockstun = false;
static bool s_PrevInGuardPre = false;
static int32_t s_PrevBlockstun = 0;
static int32_t s_PrevHitstop = 0;
static int32_t s_PrevAtkHitstop = 0;
static int32_t s_PrevActionTime = 0;
static int32_t s_DummyBlockstun = 0;
static int32_t s_DummyHitstop = 0;
static int32_t s_DummySlowdown = 0;
static uint32_t s_DummyCmnAct = 0;
static int s_BlockHitDebounce = 0;
static int s_NeutralFrames = 0;
static bool s_DummyInBlockstun = false;
static bool s_DummyInHitstun = false;
static bool s_DummyInKnockdown = false;
static bool s_PrevInKnockdown = false;
static bool s_PrevWakeupFlag = false;
static int s_WakeupHoldTimer = 0;
static bool s_ThreatDetected = false;
static int s_DummyFacing = 1;
static bool s_WakeupTriggerArmed = false;
static uint16_t s_ActiveGuardInput = 0;
static bool s_GuardOverrideActive = false;
static uint32_t s_PrevEnableFlag = 0;
static int32_t s_LastBattleFrame = 0;
static int32_t s_PrevOutFlagTarget = 0xFFFF;
static int s_GuardLogCount = 0;
static bool s_DebugLogging = false;
static constexpr int kMaxGuardLogLines = 200;

// 1P / 2P 제어 런타임 상태
static P1ControlState s_P1State = P1ControlState::Idle;
static int s_ActivePlaySlot = 0;
static bool s_LastPlayWasRandom = false;
static int s_PlayCursor = 0;
static int s_PlayStartFacing = 0;
static int s_LoopDelayCounter = 0;
static bool s_NeedRefreshStartFacing = false;
static uint16_t s_LiveHumanInput = 0;
static bool s_PendingSaveP1 = false;
static bool s_PrevBothResetNull = false;
static int s_ResetCooldown = 0;
static bool s_WasPlayingBefore2PKeep = false;
static std::string s_PendingToast;

static GuardDirMode NormalizeDirMode(GuardDirMode d) {
    if (d == GuardDirMode::AutoBack) {
        return GuardDirMode::AutoBack;
    }
    if (d == GuardDirMode::FixedLeft ||
        d == GuardDirMode::LockFlipOpposite ||
        d == GuardDirMode::OppositeFront) {
        return GuardDirMode::FixedLeft;
    }
    return GuardDirMode::FixedRight;
}

static GuardDirMode FlipDirMode(GuardDirMode d) {
    GuardDirMode m = NormalizeDirMode(d);
    if (m == GuardDirMode::AutoBack) {
        return GuardDirMode::AutoBack;
    }
    return (m == GuardDirMode::FixedLeft)
        ? GuardDirMode::FixedRight
        : GuardDirMode::FixedLeft;
}

static void NormalizeGuardConfigLocked(GuardConfig& cfg) {
    if (cfg.mode == GuardMode::WakeupCrossup) {
        cfg.mode = GuardMode::NthHitSwitch;
    }
    cfg.initialStep.dirMode = NormalizeDirMode(cfg.initialStep.dirMode);
    cfg.switchedStep.dirMode = NormalizeDirMode(cfg.switchedStep.dirMode);
    for (auto& st : cfg.sequence) {
        st.dirMode = NormalizeDirMode(st.dirMode);
    }
    for (auto& p : cfg.customPresets) {
        if (p.mode == GuardMode::WakeupCrossup) {
            p.mode = GuardMode::NthHitSwitch;
        }
        p.initialStep.dirMode = NormalizeDirMode(p.initialStep.dirMode);
        p.switchedStep.dirMode = NormalizeDirMode(p.switchedStep.dirMode);
        for (auto& st : p.sequence) {
            st.dirMode = NormalizeDirMode(st.dirMode);
        }
    }
}

static void ReadBBStateNameSEH(uintptr_t entityPtr, char outBuf[48]) {
    outBuf[0] = '\0';
    if (!entityPtr) return;
    __try {
        const char* cmd = *reinterpret_cast<const char* const*>(entityPtr + Offsets::EntFirstScriptCmd);
        if (!cmd) return;
        // bbscript::opcode::begin_state == 0
        uint32_t op = *reinterpret_cast<const uint32_t*>(cmd);
        if (op != 0) return;
        const char* name = cmd + 4;
        int i = 0;
        for (; i < 47; ++i) {
            unsigned char ch = static_cast<unsigned char>(name[i]);
            if (ch == 0) break;
            if (ch < 32 || ch > 126) {
                outBuf[0] = '\0';
                return;
            }
            outBuf[i] = static_cast<char>(ch);
        }
        outBuf[i] = '\0';
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        outBuf[0] = '\0';
    }
}

static bool IsNonAttackMovementState(const char* stateName) {
    if (!stateName || stateName[0] == '\0') return false;
    char lower[48];
    size_t i = 0;
    for (; i < 47 && stateName[i] != '\0'; ++i) {
        lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(stateName[i])));
    }
    lower[i] = '\0';

    // 공격 키워드가 포함되어 있으면 절대 차단하지 않음
    static const char* const kAttackKeywords[] = {
        "atk", "attack", "throw", "burst", "dust", "assault", "shot"
    };
    for (const char* kw : kAttackKeywords) {
        if (std::strstr(lower, kw) != nullptr) return false;
    }

    // 이동/부유/스탠스 대기 계열 키워드 제외
    static const char* const kMovementKeywords[] = {
        "float", "fly", "flight", "hover", "fuyu", "dash", "jump",
        "walk", "turn", "land", "semuke", "sniper", "step", "airmove"
    };
    for (const char* kw : kMovementKeywords) {
        if (std::strstr(lower, kw) != nullptr) return true;
    }
    return false;
}

static bool IsGuardCmnAct(uint32_t act) {
    return act >= ID_CmnActMidGuardPre && act <= ID_CmnActAirGuardEnd;
}

static bool IsHitstunCmnAct(uint32_t act) {
    // StriveFrameViewer v1.15 asw_player::is_in_hitstun() 정확 일치
    return (act >= 0x12 && act <= 0x20) || // NokezoriHigh/Low/Crouch Lv1~5
           (act >= 0x21 && act <= 0x23) || // BDownUpper/End/Down
           (act == 0x25) ||                // BDownLoop
           (act >= 0x27 && act <= 0x29) || // FDownUpper/End/Down
           (act == 0x2B) ||                // FDownLoop
           (act >= 0x2D && act <= 0x2F) || // VDownUpper/End/Down
           (act == 0x31) ||                // VDownLoop
           (act >= 0x32 && act <= 0x3F) || // Blowoff / Wall / Stagger
           (act >= 0x40 && act <= 0x51) || // Kizetsu / Korogari / Ukemi / Kirimomi
           (act >= 0x62 && act <= 0x65) || // LockWait / LockReject
           (act == 0x72 || act == 0x73) || // ExDamage / ExDamageLand
           (act == 0x8F || act == 0x90) || // RushRejectWait / RushFinishDamage
           (act >= 0x93 && act <= 0x98) || // NokezoriBottom Lv1~5 / FloatDamage
           (act == 0x9B);                  // GuardLanding
}

static bool IsGuardPreCmnAct(uint32_t act) {
    return act == ID_CmnActMidGuardPre || act == ID_CmnActHighGuardPre ||
           act == ID_CmnActCrouchGuardPre || act == ID_CmnActAirGuardPre;
}

static bool IsGuardCrushCmnAct(uint32_t act) {
    return act >= ID_CmnActHajikareStand && act <= ID_CmnActHajikareAir;
}

static bool IsKnockdownCmnAct(uint32_t act) {
    return act == ID_CmnActBDownBound || act == ID_CmnActBDownLoop || act == ID_CmnActBDown2Stand ||
           act == ID_CmnActFDownBound || act == ID_CmnActFDownLoop || act == ID_CmnActFDown2Stand ||
           act == ID_CmnActVDownBound || act == ID_CmnActVDownLoop ||
           act == ID_CmnActQuickDown || act == ID_CmnActQuickDown2Stand;
}

static bool IsDown2StandCmnAct(uint32_t act) {
    return act == ID_CmnActBDown2Stand || act == ID_CmnActFDown2Stand || act == ID_CmnActQuickDown2Stand;
}

static uint16_t OppositeLR(uint16_t dir) {
    if (dir == RecFlg::L) return RecFlg::R;
    if (dir == RecFlg::R) return RecFlg::L;
    return dir;
}

static uint16_t FacingToBackDir(int facing) {
    // facing: 0 = 오른쪽 보고 있음 -> 뒤쪽은 왼쪽(L=0x4)
    // facing: 1 = 왼쪽 보고 있음 -> 뒤쪽은 오른쪽(R=0x8)
    return (facing == 0) ? RecFlg::L : RecFlg::R;
}

std::wstring TrainingController::GetGuardConfigPath() {
    return Config::GetModuleDirectory() + L"\\GuardConfig.json";
}

std::wstring TrainingController::GetP1RecordingsPath() {
    return Config::GetModuleDirectory() + L"\\P1Recordings.json";
}

void TrainingController::Initialize() {
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        for (int i = 0; i < Offsets::MaxSlots; ++i) {
            if (s_P1Slots[i].title.empty()) {
                s_P1Slots[i].title = "1P 슬롯 " + std::to_string(i + 1);
            }
        }
    }
    LoadGuardConfig();
    LoadP1Recordings();
}

void TrainingController::Shutdown() {
    SaveGuardConfig();
    if (s_PendingSaveP1) {
        SaveP1Recordings();
    }
}

bool TrainingController::ReadPlayerState(uintptr_t playerPtr, uint32_t& outCmnAct, int32_t& outBlockstun,
                                         int32_t& outHitstun, int32_t& outHitstop, int32_t& outActionTime,
                                         int32_t& outFacing, uint32_t& outEnableFlag, uint32_t& outFlags39C,
                                         int32_t& outSlowdown) {
    if (!playerPtr) return false;
    __try {
        outCmnAct     = *reinterpret_cast<uint32_t*>(playerPtr + Offsets::PlyCurCmnActionId);
        outBlockstun  = *reinterpret_cast<int32_t*>(playerPtr + Offsets::PlyBlockstun);
        outHitstun    = *reinterpret_cast<int32_t*>(playerPtr + Offsets::PlyHitstun);
        outHitstop    = *reinterpret_cast<int32_t*>(playerPtr + Offsets::EntHitstop);
        outActionTime = *reinterpret_cast<int32_t*>(playerPtr + Offsets::EntActionTime);
        outFacing     = *reinterpret_cast<int32_t*>(playerPtr + Offsets::EntFacing);
        outEnableFlag = *reinterpret_cast<uint32_t*>(playerPtr + Offsets::PlyEnableFlag);
        outFlags39C   = *reinterpret_cast<uint32_t*>(playerPtr + Offsets::EntFlags39C);
        outSlowdown   = *reinterpret_cast<int32_t*>(playerPtr + Offsets::PlySlowdownTimer);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool ReadAttackerTimingSEH(uintptr_t attackerPtr, int32_t& outHitstop, uint32_t& outCmnAct) {
    outHitstop = 0;
    outCmnAct = 0;
    if (!attackerPtr) return false;
    __try {
        outHitstop = *reinterpret_cast<int32_t*>(attackerPtr + Offsets::EntHitstop);
        outCmnAct  = *reinterpret_cast<uint32_t*>(attackerPtr + Offsets::PlyCurCmnActionId);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

int TrainingController::ReadPlayerFacingSafe(uintptr_t engine, int playerIndex, int fallback) {
    if (!engine || (playerIndex != 0 && playerIndex != 1)) return fallback;
    __try {
        uintptr_t ent = *reinterpret_cast<uintptr_t*>(
            engine + Offsets::EnginePlayersBase + playerIndex * Offsets::PlayerBlockStride + Offsets::PlayerBlockEntity);
        if (!ent) return fallback;
        int32_t f = *reinterpret_cast<int32_t*>(ent + Offsets::EntFacing);
        if (f == 0 || f == 1) return f;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return fallback;
}

bool TrainingController::DetectOpponentThreat(uintptr_t engine, int targetPlayer, uintptr_t attackerPtr) {
    if (!engine) return false;
    char bbState[48] = {};
    if (attackerPtr) {
        ReadBBStateNameSEH(attackerPtr, bbState);
    }
    __try {
        // 1. 상대 캐릭터가 활성 히트박스를 갖고 있으면 무조건 가드
        if (attackerPtr) {
            uint32_t atkEnable = *reinterpret_cast<uint32_t*>(attackerPtr + Offsets::PlyEnableFlag);
            int32_t atkHb = *reinterpret_cast<int32_t*>(attackerPtr + Offsets::EntHitboxCount);
            int32_t atkFollowHb = *reinterpret_cast<int32_t*>(attackerPtr + Offsets::EntFollowupHBCount);
            uint32_t atkCmn = *reinterpret_cast<uint32_t*>(attackerPtr + Offsets::PlyCurCmnActionId);
            if (atkHb > 0 || atkFollowHb > 0) return true;
            // 이동 계열 공통 액션(0x00~0x11, 0x61) 및 자토 부유 등 비공격 이동 BBState 제외
            // 정상 공격/가드 플래그가 모두 꺼진 특수 발동(0xFFFFFFFF) 또는 버스트(0x67) 시에만 선행 반응
            if ((atkEnable & (ENABLE_NORMALATTACK | ENABLE_GUARD)) == 0 && (atkCmn == 0xFFFFFFFF || atkCmn == 0x67)) {
                if (atkCmn == 0x67 || !IsNonAttackMovementState(bbState)) {
                    return true;
                }
            }
        }

        // 2. 상대측 활성 투사체/엔티티 히트박스 스캔
        int32_t entCount = *reinterpret_cast<int32_t*>(engine + Offsets::EngineEntityCount);
        if (entCount > Offsets::EngineMaxEntities) entCount = Offsets::EngineMaxEntities;
        if (entCount < 0) entCount = 0;
        uintptr_t* entities = reinterpret_cast<uintptr_t*>(engine + Offsets::EngineEntities);
        for (int i = 0; i < entCount; ++i) {
            uintptr_t e = entities[i];
            if (!e) continue;
            uint8_t active = *reinterpret_cast<uint8_t*>(e + Offsets::EntActive);
            if (!active) continue;
            uint8_t pIdx = *reinterpret_cast<uint8_t*>(e + Offsets::EntPlayerIndex);
            if (pIdx == static_cast<uint8_t>(targetPlayer)) continue;
            int32_t hb = *reinterpret_cast<int32_t*>(e + Offsets::EntHitboxCount);
            int32_t fhb = *reinterpret_cast<int32_t*>(e + Offsets::EntFollowupHBCount);
            if (hb > 0 || fhb > 0) return true;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return true; // 읽기 오류 시 안전하게 가드 허용
    }
    return false;
}

void TrainingController::ResetGuardRuntimeLocked() {
    s_BlockedHitCount = 0;
    s_PrevInBlockstun = false;
    s_PrevInGuardPre = false;
    s_PrevBlockstun = 0;
    s_PrevHitstop = 0;
    s_PrevAtkHitstop = 0;
    s_PrevActionTime = 0;
    s_DummyBlockstun = 0;
    s_DummyHitstop = 0;
    s_DummySlowdown = 0;
    s_DummyCmnAct = 0;
    s_BlockHitDebounce = 0;
    s_NeutralFrames = 0;
    s_DummyInBlockstun = false;
    s_DummyInHitstun = false;
    s_DummyInKnockdown = false;
    s_PrevInKnockdown = false;
    s_PrevWakeupFlag = false;
    s_WakeupHoldTimer = 0;
    s_ThreatDetected = false;
    s_ActiveGuardInput = 0;
    s_GuardOverrideActive = false;
    s_WakeupTriggerArmed = false;
}

void TrainingController::ResetGuardRuntime() {
    std::lock_guard<std::mutex> lock(s_Mutex);
    ResetGuardRuntimeLocked();
}

bool TrainingController::GetDebugLogging() {
    std::lock_guard<std::mutex> lock(s_Mutex);
    return s_DebugLogging;
}

void TrainingController::SetDebugLogging(bool enabled) {
    std::lock_guard<std::mutex> lock(s_Mutex);
    s_DebugLogging = enabled;
    if (enabled) s_GuardLogCount = 0;
}

uint16_t TrainingController::ResolveStepInput(const GuardStep& step, int dummyFacing, uint16_t /*startBackDir*/) {
    if (step.stance == GuardStance::None) return RecFlg::DIR_5;

    GuardDirMode m = NormalizeDirMode(step.dirMode);
    uint16_t dir = 0;
    if (m == GuardDirMode::AutoBack) {
        dir = FacingToBackDir(dummyFacing);
    } else if (m == GuardDirMode::FixedLeft) {
        dir = RecFlg::L;
    } else {
        dir = RecFlg::R;
    }
    if (step.stance == GuardStance::Crouch) {
        dir |= RecFlg::D;
    }
    return dir;
}

uint16_t TrainingController::ComputeGuardInputLocked(bool& outShouldOverride) {
    outShouldOverride = false;
    if (!s_GuardCfg.enabled || s_GuardCfg.mode == GuardMode::Off) return 0;

    // 기상부터 적용 모드: 다운/기상 전(뉴트럴)에는 가드 입력을 넣지 않음 (2K2D 등으로 눕힐 수 있음)
    if (s_GuardCfg.startTrigger == GuardStartTrigger::FromWakeup && !s_WakeupTriggerArmed) {
        return 0;
    }

    // 1. 현재 대비할 타수(1-based)와 적용할 GuardStep 계산
    int nextHit = s_BlockedHitCount + 1;

    GuardStep chosen{};
    auto selectNthHitStep = [&](int hitNum) -> GuardStep {
        return (hitNum < s_GuardCfg.switchOnHit) ? s_GuardCfg.initialStep : s_GuardCfg.switchedStep;
    };
    auto selectSequenceStep = [&](int hitNum) -> GuardStep {
        if (s_GuardCfg.sequence.empty()) return GuardStep{ GuardStance::Stand, GuardDirMode::FixedRight };
        int idx = hitNum - 1;
        int n = static_cast<int>(s_GuardCfg.sequence.size());
        if (idx < 0) idx = 0;
        if (idx >= n) {
            if (s_GuardCfg.sequenceEndBehavior == 0) {
                idx = n - 1; // 마지막 유지
            } else if (s_GuardCfg.sequenceEndBehavior == 1) {
                idx = idx % n; // 반복
            } else {
                return GuardStep{ GuardStance::None, GuardDirMode::FixedRight }; // 해제
            }
        }
        return s_GuardCfg.sequence[idx];
    };

    if (s_GuardCfg.mode == GuardMode::Sequence) {
        chosen = selectSequenceStep(nextHit);
    } else {
        chosen = selectNthHitStep(nextHit);
    }

    // 2. 대기 중 뒤로 걷기 방지 체크
    // - 연속가드 중(s_BlockedHitCount > 0), 기상 활성(s_WakeupTriggerArmed), BRC 슬로우다운(s_DummySlowdown > 0)이면 유지
    bool allowInject = true;
    if (s_GuardCfg.preventWalkBack) {
        bool stringActive = (s_BlockedHitCount > 0) || (s_DummySlowdown > 0);
        allowInject = stringActive || s_DummyInBlockstun || s_DummyInKnockdown ||
                      (s_WakeupHoldTimer > 0) || s_ThreatDetected ||
                      (s_GuardCfg.startTrigger == GuardStartTrigger::FromWakeup && s_WakeupTriggerArmed);
    }
    if (!allowInject) return 0;

    outShouldOverride = true;
    return ResolveStepInput(chosen, s_DummyFacing, 0);
}

static void ReadPlayerPairSEH(uintptr_t engine, int targetPlayer, uintptr_t& dummyPtr, uintptr_t& attackerPtr) {
    dummyPtr = 0;
    attackerPtr = 0;
    if (!engine) return;
    __try {
        dummyPtr = *reinterpret_cast<uintptr_t*>(
            engine + Offsets::EnginePlayersBase + targetPlayer * Offsets::PlayerBlockStride + Offsets::PlayerBlockEntity);
        attackerPtr = *reinterpret_cast<uintptr_t*>(
            engine + Offsets::EnginePlayersBase + (1 - targetPlayer) * Offsets::PlayerBlockStride + Offsets::PlayerBlockEntity);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        dummyPtr = 0;
        attackerPtr = 0;
    }
}

static bool ReadResetSignatureSEH(uintptr_t engine, uint32_t& p1Cmn, uint32_t& p1En, int32_t& p1Act,
                                  uint32_t& p2Cmn, uint32_t& p2En, int32_t& p2Act) {
    p1Cmn = p2Cmn = 0;
    p1En = p2En = 0;
    p1Act = p2Act = 0;
    if (!engine) return false;
    __try {
        uintptr_t p1 = *reinterpret_cast<uintptr_t*>(
            engine + Offsets::EnginePlayersBase + 0 * Offsets::PlayerBlockStride + Offsets::PlayerBlockEntity);
        uintptr_t p2 = *reinterpret_cast<uintptr_t*>(
            engine + Offsets::EnginePlayersBase + 1 * Offsets::PlayerBlockStride + Offsets::PlayerBlockEntity);
        if (!p1 || !p2) return false;
        p1Cmn = *reinterpret_cast<uint32_t*>(p1 + Offsets::PlyCurCmnActionId);
        p1En  = *reinterpret_cast<uint32_t*>(p1 + Offsets::PlyEnableFlag);
        p1Act = *reinterpret_cast<int32_t*>(p1 + Offsets::EntActionTime);
        p2Cmn = *reinterpret_cast<uint32_t*>(p2 + Offsets::PlyCurCmnActionId);
        p2En  = *reinterpret_cast<uint32_t*>(p2 + Offsets::PlyEnableFlag);
        p2Act = *reinterpret_cast<int32_t*>(p2 + Offsets::EntActionTime);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void TrainingController::OnBattleFrame(uintptr_t engine, int32_t gameFrame, bool resetTriggered) {
    // 훅 밖에서 메모리 읽기 수행 (SEH 보호, mutex 점유 시간 최소화)
    int targetPlayer = 1;
    bool guardEnabled = false;
    bool checkThreat = true;
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        targetPlayer = s_GuardCfg.targetPlayer;
        guardEnabled = s_GuardCfg.enabled && (s_GuardCfg.mode != GuardMode::Off);
        checkThreat = s_GuardCfg.preventWalkBack;
    }

    uintptr_t dummyPtr = 0;
    uintptr_t attackerPtr = 0;
    ReadPlayerPairSEH(engine, targetPlayer, dummyPtr, attackerPtr);

    uint32_t cmnAct = 0, enableFlag = 0, flags39C = 0;
    int32_t blockstun = 0, hitstun = 0, hitstop = 0, actionTime = 0, facing = 1, slowdown = 0;
    bool gotDummy = ReadPlayerState(dummyPtr, cmnAct, blockstun, hitstun, hitstop, actionTime, facing, enableFlag, flags39C, slowdown);
    int32_t atkHitstop = 0;
    uint32_t atkCmnAct = 0;
    ReadAttackerTimingSEH(attackerPtr, atkHitstop, atkCmnAct);
    bool threat = (guardEnabled && checkThreat) ? DetectOpponentThreat(engine, targetPlayer, attackerPtr) : false;

    int p1CurFacing = ReadPlayerFacingSafe(engine, 0, 0);

    uint32_t p1CmnR = 0, p1EnR = 0, p2CmnR = 0, p2EnR = 0;
    int32_t p1ActR = 0, p2ActR = 0;
    bool gotResetSig = ReadResetSignatureSEH(engine, p1CmnR, p1EnR, p1ActR, p2CmnR, p2EnR, p2ActR);

    bool saveNeeded = false;
    std::string guardLogLine;
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        s_LastBattleFrame = gameFrame;

        if (s_ResetCooldown > 0) s_ResetCooldown--;

        // 트레이닝 포지션 리셋 2프레임 시그니처 감지:
        // Frame N: P1/P2 모두 cmn == 0xFFFFFFFF && enable_flag == 0
        // Frame N+1: P1/P2 모두 cmn == 0 (Stand) && action_time <= 2 && enable_flag != 0
        bool bothNullNow = false;
        bool bothResetStandNow = false;
        if (gotResetSig) {
            bothNullNow = (p1CmnR == 0xFFFFFFFF && p1EnR == 0 && p2CmnR == 0xFFFFFFFF && p2EnR == 0);
            bothResetStandNow = s_PrevBothResetNull &&
                                (p1CmnR == 0 && p2CmnR == 0 && p1ActR <= 2 && p2ActR <= 2 && p1EnR != 0 && p2EnR != 0);
            s_PrevBothResetNull = bothNullNow;
        }

        bool effectiveReset = (resetTriggered || bothResetStandNow) && (s_ResetCooldown == 0);
        if (effectiveReset) {
            s_ResetCooldown = 20;
            ResetGuardRuntimeLocked();

            if (s_P1State == P1ControlState::Recording1P) {
                int idx = std::clamp(s_P1Opt.selectedSlot, 0, Offsets::MaxSlots - 1);
                auto& recSlot = s_P1Slots[idx];
                // 리셋 버튼 눌린 직후의 마지막 중립 프레임 1~2개 정리
                int trimmed = 0;
                while (!recSlot.frames.empty() && recSlot.frames.back() == 0 && trimmed < 2) {
                    recSlot.frames.pop_back();
                    trimmed++;
                }
                s_P1State = P1ControlState::Idle;
                s_WasPlayingBefore2PKeep = false;
                if (!recSlot.frames.empty()) {
                    s_PendingSaveP1 = true;
                    s_PendingToast = "리셋 감지: 1P 녹화 종료 및 저장 (슬롯 " + std::to_string(idx + 1) +
                                     ", " + std::to_string(recSlot.frames.size()) + "f)";
                } else {
                    s_PendingToast = "리셋 감지: 1P 녹화 취소됨 (입력 없음)";
                }
            } else if (s_P1Opt.restartOnReset &&
                       (s_P1State == P1ControlState::Playing1P_Control2P ||
                        (s_P1State == P1ControlState::Control2POnly && s_WasPlayingBefore2PKeep))) {
                bool wasRand = false;
                int picked = PickNextPlaySlotLocked(wasRand);
                if (picked >= 0) {
                    s_P1State = P1ControlState::Playing1P_Control2P;
                    s_WasPlayingBefore2PKeep = false;
                    s_ActivePlaySlot = picked;
                    s_LastPlayWasRandom = wasRand;
                    s_PlayCursor = 0;
                    s_LoopDelayCounter = 2;
                    s_PlayStartFacing = p1CurFacing;
                    s_NeedRefreshStartFacing = false;
                    s_PendingToast = "리셋 감지: 1P 슬롯 " + std::to_string(picked + 1) +
                                     (wasRand ? " [랜덤]" : "") + " 자동 재시작";
                }
            }
        }

        if (s_NeedRefreshStartFacing) {
            s_PlayStartFacing = p1CurFacing;
            s_NeedRefreshStartFacing = false;
        }

        if (gotDummy) {
            s_DummyFacing = (facing == 0 || facing == 1) ? facing : s_DummyFacing;
            // StriveFrameViewer v1.15 일치: cur_cmn_action_id 기반 판정
            // 단, 프리 가드(근접 가드 포즈: bs==0 && hs==0)를 실제 가드 히트로 오인하지 않도록 분리
            bool inAnyGuardPose = IsGuardCmnAct(cmnAct);
            bool inBlockstun = inAnyGuardPose && (blockstun > 0 || hitstop > 0);
            bool inGuardPre = IsGuardPreCmnAct(cmnAct);
            bool inHitstun = IsHitstunCmnAct(cmnAct);
            bool inGuardCrush = IsGuardCrushCmnAct(cmnAct);
            bool inKnockdown = IsKnockdownCmnAct(cmnAct);
            bool wakeupFlag = (flags39C & Offsets::EntWakeupBit) != 0 || IsDown2StandCmnAct(cmnAct);

            s_DummyInBlockstun = inAnyGuardPose || inGuardCrush;
            s_DummyInHitstun = inHitstun;
            s_DummyInKnockdown = inKnockdown;
            s_DummyBlockstun = blockstun;
            s_DummyHitstop = hitstop;
            s_DummySlowdown = slowdown;
            s_DummyCmnAct = cmnAct;
            s_PrevEnableFlag = enableFlag;
            s_ThreatDetected = threat;

            if (s_BlockHitDebounce > 0) s_BlockHitDebounce--;

            // 연속가드 타수 증가 감지 (디바운스 3프레임)
            // 실제 가드 경직/히트스톱(inBlockstun: bs>0 || hs>0)이 발생했을 때만 카운트
            bool newBlockedHit = false;
            if (inBlockstun && s_BlockHitDebounce == 0) {
                if (!s_PrevInBlockstun) {
                    newBlockedHit = true;
                } else if (hitstop > s_PrevHitstop) {
                    newBlockedHit = true;
                } else if (atkHitstop > s_PrevAtkHitstop && hitstop > 0) {
                    newBlockedHit = true;
                } else if (s_PrevInBlockstun && blockstun > s_PrevBlockstun) {
                    newBlockedHit = true;
                } else if (inGuardPre && (!s_PrevInGuardPre || (actionTime <= 1 && s_PrevActionTime > 1))) {
                    newBlockedHit = true;
                }
            }

            int prevHitCount = s_BlockedHitCount;
            if (newBlockedHit) {
                s_BlockedHitCount++;
                s_BlockHitDebounce = 3;
                s_NeutralFrames = 0;
            }

            // 다운/기상 진입 시 타수 리셋 & 기상 트리거 무장
            if ((inKnockdown && !s_PrevInKnockdown) || (wakeupFlag && !s_PrevWakeupFlag)) {
                s_BlockedHitCount = 0;
                s_WakeupTriggerArmed = true;
                s_WakeupHoldTimer = (std::max)(s_GuardCfg.wakeupHoldFrames, 45);
            } else if (s_WakeupHoldTimer > 0 && !inKnockdown && !inAnyGuardPose) {
                s_WakeupHoldTimer--;
            }

            // 중립 복귀 시 타수 카운트 및 기상 트리거 해제
            // 단, 프리 가드 포즈 / RC 플래시 / BRC 슬로우다운 / 히트스톱 중에는 중립 프레임 카운트를 일시정지
            bool timeFrozenOrSlow = (slowdown > 0) || (atkCmnAct == ID_CmnActRomanCancel) ||
                                    (hitstop > 0) || (atkHitstop > 0);
            if (!inAnyGuardPose && !inHitstun && !inGuardCrush) {
                if (!timeFrozenOrSlow) {
                    s_NeutralFrames++;
                    if (s_NeutralFrames >= s_GuardCfg.neutralResetFrames) {
                        s_BlockedHitCount = 0;
                        if (s_WakeupHoldTimer == 0 && !inKnockdown) {
                            s_WakeupTriggerArmed = false;
                        }
                    }
                }
            } else {
                s_NeutralFrames = 0;
            }

            bool hitResetJustNow = (prevHitCount > 0 && s_BlockedHitCount == 0);
            bool guardStateChanged = (inBlockstun != s_PrevInBlockstun);

            s_PrevInBlockstun = inBlockstun;
            s_PrevInGuardPre = inGuardPre;
            s_PrevBlockstun = blockstun;
            s_PrevHitstop = hitstop;
            s_PrevAtkHitstop = atkHitstop;
            s_PrevActionTime = actionTime;
            s_PrevInKnockdown = inKnockdown;
            s_PrevWakeupFlag = wakeupFlag;

            bool shouldOverride = false;
            s_ActiveGuardInput = ComputeGuardInputLocked(shouldOverride);
            s_GuardOverrideActive = shouldOverride;

            if (s_DebugLogging && s_GuardCfg.enabled && s_GuardLogCount < kMaxGuardLogLines &&
                (newBlockedHit || hitResetJustNow || guardStateChanged)) {
                char atkBB[48] = {};
                if (attackerPtr) ReadBBStateNameSEH(attackerPtr, atkBB);
                char buf[320];
                snprintf(buf, sizeof(buf),
                    "[GUARD] f=%d ev=%s hit=%d next=%d out=0x%X cmn=0x%X bs=%d hs=%d slow=%d fac=%d en=0x%X atkBB=%s",
                    gameFrame,
                    newBlockedHit ? "HIT" : (hitResetJustNow ? "RESET" : (inBlockstun ? "BLK_IN" : "BLK_OUT")),
                    s_BlockedHitCount, s_BlockedHitCount + 1,
                    s_GuardOverrideActive ? s_ActiveGuardInput : 0,
                    cmnAct, blockstun, hitstop, slowdown, s_DummyFacing, enableFlag,
                    atkBB[0] ? atkBB : "-");
                guardLogLine = buf;
                s_GuardLogCount++;
            }
        }

        if (s_PendingSaveP1 && s_P1State != P1ControlState::Recording1P) {
            s_PendingSaveP1 = false;
            saveNeeded = true;
        }
    }

    if (!guardLogLine.empty()) {
        GameMemory::WriteLog(guardLogLine);
    }
    if (saveNeeded) {
        SaveP1Recordings();
    }
}

int TrainingController::PickNextPlaySlotLocked(bool& outWasRandom) {
    outWasRandom = false;
    if (s_P1Opt.randomPlayback) {
        std::vector<int> candidates;
        for (int i = 0; i < Offsets::MaxSlots; ++i) {
            if (s_P1Slots[i].enabledForRandom && !s_P1Slots[i].frames.empty()) {
                candidates.push_back(i);
            }
        }
        if (!candidates.empty()) {
            std::uniform_int_distribution<size_t> dist(0, candidates.size() - 1);
            outWasRandom = true;
            return candidates[dist(s_Rng)];
        }
    }

    int sel = std::clamp(s_P1Opt.selectedSlot, 0, Offsets::MaxSlots - 1);
    if (!s_P1Slots[sel].frames.empty()) {
        return sel;
    }

    // 선택 슬롯이 비어있으면 데이터가 있는 첫 슬롯 자동 선택
    for (int i = 0; i < Offsets::MaxSlots; ++i) {
        if (!s_P1Slots[i].frames.empty()) {
            return i;
        }
    }
    return -1;
}

uint16_t TrainingController::ProcessPlayerInput(int playerIndex, uint16_t recFlag, uintptr_t engine) {
    bool saveNow = false;
    uint16_t result = recFlag;
    std::string ioLogLine;
    int p1Facing = 0;
    if (playerIndex == 0) {
        p1Facing = ReadPlayerFacingSafe(engine, 0, 0);
    }

    {
        std::lock_guard<std::mutex> lock(s_Mutex);

        if (playerIndex == 0) {
            // 항상 실시간 사람 입력을 기록해 2P 라우팅에 사용
            s_LiveHumanInput = recFlag;

            if (s_P1State == P1ControlState::Recording1P) {
                int idx = std::clamp(s_P1Opt.selectedSlot, 0, Offsets::MaxSlots - 1);
                auto& slot = s_P1Slots[idx];
                bool skipLeading = s_P1Opt.trimLeadingNeutral && slot.frames.empty() && recFlag == 0;
                if (!skipLeading) {
                    if (slot.frames.empty()) {
                        slot.recordedFacing = p1Facing;
                    }
                    slot.frames.push_back(recFlag);
                    if (static_cast<int>(slot.frames.size()) >= Offsets::MaxFrames) {
                        s_P1State = P1ControlState::Idle;
                        s_PendingSaveP1 = true;
                        saveNow = true;
                    }
                }
                result = recFlag;
            } else if (s_P1State == P1ControlState::Playing1P_Control2P) {
                if (s_LoopDelayCounter > 0) {
                    s_LoopDelayCounter--;
                    result = 0;
                } else {
                    auto& slot = s_P1Slots[std::clamp(s_ActivePlaySlot, 0, Offsets::MaxSlots - 1)];
                    if (slot.frames.empty()) {
                        s_WasPlayingBefore2PKeep = s_P1Opt.keep2PControlAfterPlay;
                        s_P1State = s_P1Opt.keep2PControlAfterPlay ? P1ControlState::Control2POnly : P1ControlState::Idle;
                        result = 0;
                    } else if (s_PlayCursor < static_cast<int>(slot.frames.size())) {
                        uint16_t frameIn = slot.frames[s_PlayCursor++];
                        if (s_P1Opt.autoFlipFacing && slot.recordedFacing != s_PlayStartFacing) {
                            frameIn = FlipHorizontalRecFlag(frameIn);
                        }
                        result = frameIn;
                    } else {
                        // 재생 완료
                        if (s_P1Opt.loopPlayback) {
                            bool wasRand = false;
                            int nextSlot = PickNextPlaySlotLocked(wasRand);
                            if (nextSlot >= 0) {
                                s_ActivePlaySlot = nextSlot;
                                s_LastPlayWasRandom = wasRand;
                                s_PlayCursor = 0;
                                s_PlayStartFacing = p1Facing;
                                s_LoopDelayCounter = (std::max)(0, s_P1Opt.loopDelayFrames);
                                result = 0;
                            } else {
                                s_WasPlayingBefore2PKeep = s_P1Opt.keep2PControlAfterPlay;
                                s_P1State = s_P1Opt.keep2PControlAfterPlay ? P1ControlState::Control2POnly : P1ControlState::Idle;
                                result = 0;
                            }
                        } else {
                            s_WasPlayingBefore2PKeep = s_P1Opt.keep2PControlAfterPlay;
                            s_P1State = s_P1Opt.keep2PControlAfterPlay ? P1ControlState::Control2POnly : P1ControlState::Idle;
                            result = 0;
                        }
                    }
                }
            } else if (s_P1State == P1ControlState::Control2POnly) {
                if (s_GuardCfg.enabled && s_GuardCfg.targetPlayer == 0 && s_GuardOverrideActive) {
                    result = s_ActiveGuardInput;
                } else {
                    result = 0;
                }
            } else {
                // Idle: 유저가 1P 조작 중
                result = recFlag;
            }
        } else if (playerIndex == 1) {
            if (s_P1State == P1ControlState::Playing1P_Control2P ||
                s_P1State == P1ControlState::Control2POnly) {
                // 실시간 사람 입력을 2P로 직접 라우팅
                result = s_LiveHumanInput;
            } else {
                // 유저가 1P 조작 중: 가드 제어 대상이 2P면 가드 입력 주입
                if (s_GuardCfg.enabled && s_GuardCfg.targetPlayer == 1 && s_GuardOverrideActive) {
                    result = s_ActiveGuardInput;
                } else {
                    result = recFlag;
                }
            }
        }

        if (s_DebugLogging && s_GuardCfg.enabled && playerIndex == s_GuardCfg.targetPlayer &&
            s_GuardLogCount < kMaxGuardLogLines && result != static_cast<uint16_t>(s_PrevOutFlagTarget)) {
            s_PrevOutFlagTarget = result;
            char buf[256];
            snprintf(buf, sizeof(buf),
                "[INPUT] f=%d p=%d in=0x%X out=0x%X hit=%d next=%d cmn=0x%X bs=%d hs=%d slow=%d fac=%d en=0x%X",
                s_LastBattleFrame, playerIndex, recFlag, result,
                s_BlockedHitCount, s_BlockedHitCount + 1,
                s_DummyCmnAct, s_DummyBlockstun, s_DummyHitstop, s_DummySlowdown, s_DummyFacing, s_PrevEnableFlag);
            ioLogLine = buf;
            s_GuardLogCount++;
        }
    }

    if (!ioLogLine.empty()) {
        GameMemory::WriteLog(ioLogLine);
    }
    if (saveNow) {
        SaveP1Recordings();
    }
    return result;
}

GuardConfig TrainingController::GetGuardConfig() {
    std::lock_guard<std::mutex> lock(s_Mutex);
    return s_GuardCfg;
}

void TrainingController::SetGuardConfig(const GuardConfig& cfg) {
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        s_GuardCfg = cfg;
        s_GuardCfg.switchOnHit = std::clamp(s_GuardCfg.switchOnHit, 2, 20);
        s_GuardCfg.neutralResetFrames = std::clamp(s_GuardCfg.neutralResetFrames, 4, 180);
        s_GuardCfg.wakeupHoldFrames = std::clamp(s_GuardCfg.wakeupHoldFrames, 10, 180);
        if (s_GuardCfg.sequence.size() > 16) {
            s_GuardCfg.sequence.resize(16);
        }
        NormalizeGuardConfigLocked(s_GuardCfg);
        ResetGuardRuntimeLocked();
    }
    SaveGuardConfig();
}

void TrainingController::FlipAllGuardDirections() {
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        s_GuardCfg.initialStep.dirMode = FlipDirMode(s_GuardCfg.initialStep.dirMode);
        s_GuardCfg.switchedStep.dirMode = FlipDirMode(s_GuardCfg.switchedStep.dirMode);
        for (auto& st : s_GuardCfg.sequence) {
            st.dirMode = FlipDirMode(st.dirMode);
        }
        ResetGuardRuntimeLocked();
    }
    SaveGuardConfig();
}

void TrainingController::ToggleGuardEnabled() {
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        s_GuardCfg.enabled = !s_GuardCfg.enabled;
        if (s_GuardCfg.enabled && s_GuardCfg.mode == GuardMode::Off) {
            s_GuardCfg.mode = GuardMode::NthHitSwitch;
        }
        ResetGuardRuntimeLocked();
    }
    SaveGuardConfig();
}

void TrainingController::ApplyGuardQuickPreset(int presetId) {
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        s_GuardCfg.enabled = true;
        switch (presetId) {
            case 0: // 3타째 앉기가드 (1~2타 6 → 3타부터 3)
                s_GuardCfg.mode = GuardMode::NthHitSwitch;
                s_GuardCfg.switchOnHit = 3;
                s_GuardCfg.initialStep = { GuardStance::Stand, GuardDirMode::FixedRight };
                s_GuardCfg.switchedStep = { GuardStance::Crouch, GuardDirMode::FixedRight };
                break;
            case 1: // 3타 후 역가드 (1~2타 6 → 3타부터 4)
                s_GuardCfg.mode = GuardMode::NthHitSwitch;
                s_GuardCfg.switchOnHit = 3;
                s_GuardCfg.initialStep = { GuardStance::Stand, GuardDirMode::FixedRight };
                s_GuardCfg.switchedStep = { GuardStance::Stand, GuardDirMode::FixedLeft };
                break;
            default:
                break;
        }
        ResetGuardRuntimeLocked();
    }
    SaveGuardConfig();
}

void TrainingController::SaveCustomGuardPreset(const std::string& name) {
    if (name.empty()) return;
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        GuardPreset p;
        p.name = name;
        p.mode = (s_GuardCfg.mode == GuardMode::Off) ? GuardMode::Sequence : s_GuardCfg.mode;
        p.switchOnHit = s_GuardCfg.switchOnHit;
        p.initialStep = s_GuardCfg.initialStep;
        p.switchedStep = s_GuardCfg.switchedStep;
        p.sequence = s_GuardCfg.sequence;
        p.sequenceEndBehavior = s_GuardCfg.sequenceEndBehavior;
        s_GuardCfg.customPresets.push_back(p);
    }
    SaveGuardConfig();
}

void TrainingController::LoadCustomGuardPreset(size_t index) {
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        if (index >= s_GuardCfg.customPresets.size()) return;
        const auto& p = s_GuardCfg.customPresets[index];
        s_GuardCfg.enabled = true;
        s_GuardCfg.mode = p.mode;
        s_GuardCfg.switchOnHit = p.switchOnHit;
        s_GuardCfg.initialStep = p.initialStep;
        s_GuardCfg.switchedStep = p.switchedStep;
        if (!p.sequence.empty()) s_GuardCfg.sequence = p.sequence;
        s_GuardCfg.sequenceEndBehavior = p.sequenceEndBehavior;
        ResetGuardRuntimeLocked();
    }
    SaveGuardConfig();
}

void TrainingController::DeleteCustomGuardPreset(size_t index) {
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        if (index >= s_GuardCfg.customPresets.size()) return;
        s_GuardCfg.customPresets.erase(s_GuardCfg.customPresets.begin() + index);
    }
    SaveGuardConfig();
}

P1ControlOptions TrainingController::GetP1Options() {
    std::lock_guard<std::mutex> lock(s_Mutex);
    return s_P1Opt;
}

void TrainingController::SetP1Options(const P1ControlOptions& opt) {
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        s_P1Opt = opt;
        s_P1Opt.selectedSlot = std::clamp(s_P1Opt.selectedSlot, 0, Offsets::MaxSlots - 1);
        s_P1Opt.loopDelayFrames = std::clamp(s_P1Opt.loopDelayFrames, 0, 300);
    }
    SaveP1Recordings();
}

P1Slot TrainingController::GetP1Slot(int slotIndex) {
    std::lock_guard<std::mutex> lock(s_Mutex);
    if (slotIndex < 0 || slotIndex >= Offsets::MaxSlots) return P1Slot{};
    return s_P1Slots[slotIndex];
}

void TrainingController::SetP1SlotTitle(int slotIndex, const std::string& title) {
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        if (slotIndex < 0 || slotIndex >= Offsets::MaxSlots) return;
        s_P1Slots[slotIndex].title = title;
    }
    SaveP1Recordings();
}

void TrainingController::SetP1SlotRandomEnabled(int slotIndex, bool enabled) {
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        if (slotIndex < 0 || slotIndex >= Offsets::MaxSlots) return;
        s_P1Slots[slotIndex].enabledForRandom = enabled;
    }
    SaveP1Recordings();
}

void TrainingController::ClearP1Slot(int slotIndex) {
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        if (slotIndex < 0 || slotIndex >= Offsets::MaxSlots) return;
        s_P1Slots[slotIndex].frames.clear();
        s_P1Slots[slotIndex].recordedFacing = 0;
        if (s_P1State == P1ControlState::Playing1P_Control2P && s_ActivePlaySlot == slotIndex) {
            s_P1State = s_P1Opt.keep2PControlAfterPlay ? P1ControlState::Control2POnly : P1ControlState::Idle;
        }
    }
    SaveP1Recordings();
}

bool TrainingController::ImportIntoP1Slot(int slotIndex, const RecordingItem& item) {
    if (slotIndex < 0 || slotIndex >= Offsets::MaxSlots || item.inputs.empty()) return false;
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        auto& slot = s_P1Slots[slotIndex];
        slot.title = item.title.empty() ? ("1P 슬롯 " + std::to_string(slotIndex + 1)) : item.title;
        slot.recordedFacing = item.facingDir;
        slot.frames = item.inputs;
        if (static_cast<int>(slot.frames.size()) > Offsets::MaxFrames) {
            slot.frames.resize(Offsets::MaxFrames);
        }
        slot.enabledForRandom = true;
    }
    SaveP1Recordings();
    return true;
}

bool TrainingController::ExportP1SlotToItem(int slotIndex, RecordingItem& outItem) {
    std::lock_guard<std::mutex> lock(s_Mutex);
    if (slotIndex < 0 || slotIndex >= Offsets::MaxSlots) return false;
    const auto& slot = s_P1Slots[slotIndex];
    if (slot.frames.empty()) return false;

    outItem.title = slot.title;
    outItem.facingDir = slot.recordedFacing;
    outItem.totalFrames = static_cast<int32_t>(slot.frames.size());
    outItem.inputs = slot.frames;
    outItem.charId = 0;
    outItem.charName = "공용(1P)";
    outItem.note = "1P 녹화 슬롯에서 내보냄";
    return true;
}

void TrainingController::ToggleP1Record() {
    bool saveNow = false;
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        s_WasPlayingBefore2PKeep = false;
        if (s_P1State == P1ControlState::Recording1P) {
            s_P1State = P1ControlState::Idle;
            saveNow = true;
        } else {
            int idx = std::clamp(s_P1Opt.selectedSlot, 0, Offsets::MaxSlots - 1);
            s_P1Slots[idx].frames.clear();
            s_P1Slots[idx].recordedFacing = 0;
            s_P1State = P1ControlState::Recording1P;
            s_LoopDelayCounter = 0;
        }
    }
    if (saveNow) {
        SaveP1Recordings();
    }
}

void TrainingController::ToggleP1PlayWith2P() {
    std::lock_guard<std::mutex> lock(s_Mutex);
    s_WasPlayingBefore2PKeep = false;
    if (s_P1State == P1ControlState::Playing1P_Control2P) {
        s_P1State = P1ControlState::Idle;
        s_LoopDelayCounter = 0;
        return;
    }
    bool wasRand = false;
    int picked = PickNextPlaySlotLocked(wasRand);
    if (picked < 0) {
        // 모든 슬롯이 비어 있으면 재생 불가 -> 2P 단독 조작으로 전환하지 않고 Idle 유지
        return;
    }
    s_ActivePlaySlot = picked;
    s_LastPlayWasRandom = wasRand;
    s_PlayCursor = 0;
    s_LoopDelayCounter = 0;
    s_NeedRefreshStartFacing = true;
    s_P1State = P1ControlState::Playing1P_Control2P;
}

void TrainingController::PlaySpecificP1Slot(int slotIndex) {
    std::lock_guard<std::mutex> lock(s_Mutex);
    if (slotIndex < 0 || slotIndex >= Offsets::MaxSlots) return;
    if (s_P1Slots[slotIndex].frames.empty()) return;
    s_WasPlayingBefore2PKeep = false;
    s_P1Opt.selectedSlot = slotIndex;
    s_ActivePlaySlot = slotIndex;
    s_LastPlayWasRandom = false;
    s_PlayCursor = 0;
    s_LoopDelayCounter = 0;
    s_NeedRefreshStartFacing = true;
    s_P1State = P1ControlState::Playing1P_Control2P;
}

void TrainingController::ToggleControl2POnly() {
    std::lock_guard<std::mutex> lock(s_Mutex);
    s_WasPlayingBefore2PKeep = false;
    if (s_P1State == P1ControlState::Control2POnly) {
        s_P1State = P1ControlState::Idle;
    } else {
        s_P1State = P1ControlState::Control2POnly;
        s_LoopDelayCounter = 0;
    }
}

void TrainingController::StopAllP1Control() {
    bool saveNow = false;
    {
        std::lock_guard<std::mutex> lock(s_Mutex);
        s_WasPlayingBefore2PKeep = false;
        if (s_P1State == P1ControlState::Recording1P) {
            saveNow = true;
        }
        s_P1State = P1ControlState::Idle;
        s_LoopDelayCounter = 0;
    }
    if (saveNow) {
        SaveP1Recordings();
    }
}

std::string TrainingController::ConsumePendingToast() {
    std::lock_guard<std::mutex> lock(s_Mutex);
    std::string out = std::move(s_PendingToast);
    s_PendingToast.clear();
    return out;
}

TrainingHudSnapshot TrainingController::GetHudSnapshot() {
    std::lock_guard<std::mutex> lock(s_Mutex);
    TrainingHudSnapshot snap;
    snap.guardEnabled = s_GuardCfg.enabled;
    snap.guardMode = s_GuardCfg.mode;
    snap.guardTargetPlayer = s_GuardCfg.targetPlayer;
    snap.blockedHitCount = s_BlockedHitCount;
    snap.activeHitIndex = s_BlockedHitCount + 1;
    snap.dummyInBlockstun = s_DummyInBlockstun;
    snap.dummyInHitstun = s_DummyInHitstun;
    snap.dummyInKnockdown = s_DummyInKnockdown;
    snap.wakeupHoldActive = (s_WakeupHoldTimer > 0);
    snap.wakeupTriggerArmed = s_WakeupTriggerArmed;
    snap.wakeupHoldRemaining = s_WakeupHoldTimer;
    snap.threatDetected = s_ThreatDetected;
    snap.activeGuardInput = s_GuardOverrideActive ? s_ActiveGuardInput : 0;
    snap.dummyFacing = s_DummyFacing;
    snap.stringStartBackDir = RecFlg::R;
    snap.stringDirLocked = false;
    snap.wakeupLockedDir = RecFlg::R;
    snap.dummyBlockstun = s_DummyBlockstun;
    snap.dummyHitstop = s_DummyHitstop;
    snap.dummySlowdown = s_DummySlowdown;
    snap.dummyCmnAct = s_DummyCmnAct;
    snap.guardConfigCopy = s_GuardCfg;

    snap.p1State = s_P1State;
    snap.activePlaySlot = s_ActivePlaySlot;
    int playIdx = std::clamp(s_ActivePlaySlot, 0, Offsets::MaxSlots - 1);
    snap.activePlaySlotTitle = s_P1Slots[playIdx].title;
    snap.lastPlayWasRandom = s_LastPlayWasRandom;
    snap.playCursor = s_PlayCursor;
    snap.playTotalFrames = static_cast<int>(s_P1Slots[playIdx].frames.size());
    snap.loopDelayRemaining = s_LoopDelayCounter;

    int recIdx = std::clamp(s_P1Opt.selectedSlot, 0, Offsets::MaxSlots - 1);
    snap.recordFrames = static_cast<int>(s_P1Slots[recIdx].frames.size());
    snap.waitingFirstInputToRecord = (s_P1State == P1ControlState::Recording1P && s_P1Opt.trimLeadingNeutral && s_P1Slots[recIdx].frames.empty());
    snap.liveHumanInput = s_LiveHumanInput;
    snap.p1OptionsCopy = s_P1Opt;
    return snap;
}

bool TrainingController::LoadGuardConfig() {
    try {
        std::ifstream ifs(GetGuardConfigPath());
        if (!ifs.is_open()) return false;
        json j;
        ifs >> j;

        std::lock_guard<std::mutex> lock(s_Mutex);
        s_GuardCfg.enabled = j.value("enabled", false);
        s_GuardCfg.mode = static_cast<GuardMode>(j.value("mode", (int)GuardMode::NthHitSwitch));
        s_GuardCfg.startTrigger = static_cast<GuardStartTrigger>(std::clamp(j.value("startTrigger", 0), 0, 1));
        s_GuardCfg.targetPlayer = std::clamp(j.value("targetPlayer", 1), 0, 1);
        s_GuardCfg.preventWalkBack = j.value("preventWalkBack", true);
        s_GuardCfg.neutralResetFrames = std::clamp(j.value("neutralResetFrames", 18), 4, 180);
        s_GuardCfg.switchOnHit = std::clamp(j.value("switchOnHit", 3), 2, 20);

        if (j.contains("initialStep")) {
            s_GuardCfg.initialStep.stance = static_cast<GuardStance>(j["initialStep"].value("stance", 0));
            s_GuardCfg.initialStep.dirMode = static_cast<GuardDirMode>(j["initialStep"].value("dirMode", 0));
        }
        if (j.contains("switchedStep")) {
            s_GuardCfg.switchedStep.stance = static_cast<GuardStance>(j["switchedStep"].value("stance", 1));
            s_GuardCfg.switchedStep.dirMode = static_cast<GuardDirMode>(j["switchedStep"].value("dirMode", 0));
        }
        if (j.contains("sequence") && j["sequence"].is_array()) {
            s_GuardCfg.sequence.clear();
            for (const auto& sj : j["sequence"]) {
                if (s_GuardCfg.sequence.size() >= 16) break;
                GuardStep st;
                st.stance = static_cast<GuardStance>(sj.value("stance", 0));
                st.dirMode = static_cast<GuardDirMode>(sj.value("dirMode", 0));
                s_GuardCfg.sequence.push_back(st);
            }
        }
        s_GuardCfg.sequenceEndBehavior = std::clamp(j.value("sequenceEndBehavior", 0), 0, 2);
        s_GuardCfg.wakeupStance = static_cast<GuardStance>(j.value("wakeupStance", 0));
        s_GuardCfg.wakeupDirPreset = std::clamp(j.value("wakeupDirPreset", 0), 0, 2);
        s_GuardCfg.wakeupHoldFrames = std::clamp(j.value("wakeupHoldFrames", 45), 10, 180);
        s_GuardCfg.chainToHitRuleAfterWakeup = j.value("chainToHitRuleAfterWakeup", false);
        s_GuardCfg.chainRuleMode = std::clamp(j.value("chainRuleMode", 0), 0, 1);

        s_GuardCfg.customPresets.clear();
        if (j.contains("customPresets") && j["customPresets"].is_array()) {
            for (const auto& pj : j["customPresets"]) {
                GuardPreset p;
                p.name = pj.value("name", "프리셋");
                p.mode = static_cast<GuardMode>(pj.value("mode", (int)GuardMode::Sequence));
                p.switchOnHit = pj.value("switchOnHit", 3);
                if (pj.contains("initialStep")) {
                    p.initialStep.stance = static_cast<GuardStance>(pj["initialStep"].value("stance", 0));
                    p.initialStep.dirMode = static_cast<GuardDirMode>(pj["initialStep"].value("dirMode", 0));
                }
                if (pj.contains("switchedStep")) {
                    p.switchedStep.stance = static_cast<GuardStance>(pj["switchedStep"].value("stance", 1));
                    p.switchedStep.dirMode = static_cast<GuardDirMode>(pj["switchedStep"].value("dirMode", 0));
                }
                if (pj.contains("sequence") && pj["sequence"].is_array()) {
                    for (const auto& sj : pj["sequence"]) {
                        GuardStep st;
                        st.stance = static_cast<GuardStance>(sj.value("stance", 0));
                        st.dirMode = static_cast<GuardDirMode>(sj.value("dirMode", 0));
                        p.sequence.push_back(st);
                    }
                }
                p.sequenceEndBehavior = pj.value("sequenceEndBehavior", 0);
                s_GuardCfg.customPresets.push_back(p);
            }
        }
        NormalizeGuardConfigLocked(s_GuardCfg);
        return true;
    } catch (...) {
        return false;
    }
}

bool TrainingController::SaveGuardConfig() {
    try {
        json j;
        {
            std::lock_guard<std::mutex> lock(s_Mutex);
            j["enabled"] = s_GuardCfg.enabled;
            j["mode"] = static_cast<int>(s_GuardCfg.mode);
            j["startTrigger"] = static_cast<int>(s_GuardCfg.startTrigger);
            j["targetPlayer"] = s_GuardCfg.targetPlayer;
            j["preventWalkBack"] = s_GuardCfg.preventWalkBack;
            j["neutralResetFrames"] = s_GuardCfg.neutralResetFrames;
            j["switchOnHit"] = s_GuardCfg.switchOnHit;
            j["initialStep"] = { { "stance", (int)s_GuardCfg.initialStep.stance }, { "dirMode", (int)s_GuardCfg.initialStep.dirMode } };
            j["switchedStep"] = { { "stance", (int)s_GuardCfg.switchedStep.stance }, { "dirMode", (int)s_GuardCfg.switchedStep.dirMode } };
            j["sequence"] = json::array();
            for (const auto& st : s_GuardCfg.sequence) {
                j["sequence"].push_back({ { "stance", (int)st.stance }, { "dirMode", (int)st.dirMode } });
            }
            j["sequenceEndBehavior"] = s_GuardCfg.sequenceEndBehavior;
            j["wakeupStance"] = static_cast<int>(s_GuardCfg.wakeupStance);
            j["wakeupDirPreset"] = s_GuardCfg.wakeupDirPreset;
            j["wakeupHoldFrames"] = s_GuardCfg.wakeupHoldFrames;
            j["chainToHitRuleAfterWakeup"] = s_GuardCfg.chainToHitRuleAfterWakeup;
            j["chainRuleMode"] = s_GuardCfg.chainRuleMode;

            j["customPresets"] = json::array();
            for (const auto& p : s_GuardCfg.customPresets) {
                json pj;
                pj["name"] = p.name;
                pj["mode"] = (int)p.mode;
                pj["switchOnHit"] = p.switchOnHit;
                pj["initialStep"] = { { "stance", (int)p.initialStep.stance }, { "dirMode", (int)p.initialStep.dirMode } };
                pj["switchedStep"] = { { "stance", (int)p.switchedStep.stance }, { "dirMode", (int)p.switchedStep.dirMode } };
                pj["sequence"] = json::array();
                for (const auto& st : p.sequence) {
                    pj["sequence"].push_back({ { "stance", (int)st.stance }, { "dirMode", (int)st.dirMode } });
                }
                pj["sequenceEndBehavior"] = p.sequenceEndBehavior;
                j["customPresets"].push_back(pj);
            }
        }
        std::ofstream ofs(GetGuardConfigPath());
        if (!ofs.is_open()) return false;
        ofs << j.dump(2);
        return true;
    } catch (...) {
        return false;
    }
}

bool TrainingController::LoadP1Recordings() {
    try {
        std::ifstream ifs(GetP1RecordingsPath());
        if (!ifs.is_open()) return false;
        json j;
        ifs >> j;

        std::lock_guard<std::mutex> lock(s_Mutex);
        if (j.contains("options")) {
            const auto& oj = j["options"];
            s_P1Opt.selectedSlot = std::clamp(oj.value("selectedSlot", 0), 0, Offsets::MaxSlots - 1);
            s_P1Opt.randomPlayback = oj.value("randomPlayback", false);
            s_P1Opt.loopPlayback = oj.value("loopPlayback", false);
            s_P1Opt.loopDelayFrames = std::clamp(oj.value("loopDelayFrames", 30), 0, 300);
            s_P1Opt.autoFlipFacing = oj.value("autoFlipFacing", true);
            s_P1Opt.trimLeadingNeutral = oj.value("trimLeadingNeutral", true);
            s_P1Opt.keep2PControlAfterPlay = oj.value("keep2PControlAfterPlay", true);
            s_P1Opt.restartOnReset = oj.value("restartOnReset", true);
        }
        if (j.contains("slots") && j["slots"].is_array()) {
            for (int i = 0; i < Offsets::MaxSlots && i < (int)j["slots"].size(); ++i) {
                const auto& sj = j["slots"][i];
                s_P1Slots[i].title = sj.value("title", "1P 슬롯 " + std::to_string(i + 1));
                s_P1Slots[i].recordedFacing = sj.value("recordedFacing", 0);
                s_P1Slots[i].enabledForRandom = sj.value("enabledForRandom", true);
                s_P1Slots[i].frames.clear();
                if (sj.contains("frames") && sj["frames"].is_array()) {
                    for (const auto& fv : sj["frames"]) {
                        if ((int)s_P1Slots[i].frames.size() >= Offsets::MaxFrames) break;
                        s_P1Slots[i].frames.push_back(static_cast<uint16_t>(fv.get<int>()));
                    }
                }
            }
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool TrainingController::SaveP1Recordings() {
    try {
        json j;
        {
            std::lock_guard<std::mutex> lock(s_Mutex);
            j["options"] = {
                { "selectedSlot", s_P1Opt.selectedSlot },
                { "randomPlayback", s_P1Opt.randomPlayback },
                { "loopPlayback", s_P1Opt.loopPlayback },
                { "loopDelayFrames", s_P1Opt.loopDelayFrames },
                { "autoFlipFacing", s_P1Opt.autoFlipFacing },
                { "trimLeadingNeutral", s_P1Opt.trimLeadingNeutral },
                { "keep2PControlAfterPlay", s_P1Opt.keep2PControlAfterPlay },
                { "restartOnReset", s_P1Opt.restartOnReset },
            };
            j["slots"] = json::array();
            for (int i = 0; i < Offsets::MaxSlots; ++i) {
                json sj;
                sj["title"] = s_P1Slots[i].title;
                sj["recordedFacing"] = s_P1Slots[i].recordedFacing;
                sj["enabledForRandom"] = s_P1Slots[i].enabledForRandom;
                sj["frames"] = s_P1Slots[i].frames;
                j["slots"].push_back(sj);
            }
        }
        std::ofstream ofs(GetP1RecordingsPath());
        if (!ofs.is_open()) return false;
        ofs << j.dump();
        return true;
    } catch (...) {
        return false;
    }
}

const char* TrainingController::GuardModeName(GuardMode m) {
    switch (m) {
        case GuardMode::Off:           return "꺼짐";
        case GuardMode::NthHitSwitch:  return "N타째 전환";
        case GuardMode::Sequence:      return "타수별 시퀀스";
        case GuardMode::WakeupCrossup: return "기상 역가드 프리셋";
        default:                       return "?";
    }
}

const char* TrainingController::GuardStanceName(GuardStance s) {
    switch (s) {
        case GuardStance::Stand:  return "서서 가드";
        case GuardStance::Crouch: return "앉아 가드";
        case GuardStance::None:   return "가드 안 함";
        default:                  return "?";
    }
}

const char* TrainingController::GuardStanceShort(GuardStance s) {
    switch (s) {
        case GuardStance::Stand:  return "서";
        case GuardStance::Crouch: return "앉";
        case GuardStance::None:   return "X";
        default:                  return "?";
    }
}

const char* TrainingController::GuardDirModeName(GuardDirMode d) {
    GuardDirMode m = NormalizeDirMode(d);
    if (m == GuardDirMode::AutoBack) {
        return "자동 가드 (정·역 전부 막음)";
    }
    if (m == GuardDirMode::FixedLeft) {
        return "항상 ←(왼쪽) 가드";
    }
    return "항상 →(오른쪽) 가드";
}

const char* TrainingController::GuardDirModeShort(GuardDirMode d) {
    GuardDirMode m = NormalizeDirMode(d);
    if (m == GuardDirMode::AutoBack) {
        return "자동";
    }
    if (m == GuardDirMode::FixedLeft) {
        return "←";
    }
    return "→";
}

std::string TrainingController::FormatRecFlgDir(uint16_t flag) {
    uint16_t dir = flag & RecFlg::TENKEY_MASK;
    switch (dir) {
        case RecFlg::DIR_1: return "1 (↙)";
        case RecFlg::DIR_2: return "2 (↓)";
        case RecFlg::DIR_3: return "3 (↘)";
        case RecFlg::DIR_4: return "4 (←)";
        case RecFlg::DIR_5: return "5 (중립)";
        case RecFlg::DIR_6: return "6 (→)";
        case RecFlg::DIR_7: return "7 (↖)";
        case RecFlg::DIR_8: return "8 (↑)";
        case RecFlg::DIR_9: return "9 (↗)";
        default:            return "5";
    }
}

} // namespace GGST
