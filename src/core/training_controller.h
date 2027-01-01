#pragma once

#include "../game/ggst_types.h"
#include "recording_data.h"
#include <cstdint>
#include <string>
#include <vector>

namespace GGST {

enum class GuardMode : int {
    Off = 0,
    NthHitSwitch = 1,
    Sequence = 2,
    WakeupCrossup = 3,
};

enum class GuardStartTrigger : int {
    FromNeutral = 0, // 뉴트럴부터 바로 적용
    FromWakeup = 1,  // 다운 후 기상부터 적용
};

enum class GuardStance : int {
    Stand = 0,
    Crouch = 1,
    None = 2,
};

enum class GuardDirMode : int {
    AutoBack = 0,          // 정가드 (현재 시선 기준 뒤쪽)
    OppositeFront = 1,     // 반대방향 (현재 시선 기준 앞쪽)
    LockAtStartBack = 2,   // 방향고정 (연속가드/기상 시작 시점 뒤쪽 절대방향 고정)
    LockFlipOpposite = 3,  // 반대고정 (시작 시점 뒤쪽의 반대 절대방향 고정 — 역가드용)
    FixedLeft = 4,         // 절대 ← 고정
    FixedRight = 5,        // 절대 → 고정
};

struct GuardStep {
    GuardStance stance = GuardStance::Stand;
    GuardDirMode dirMode = GuardDirMode::FixedRight;
};

struct GuardPreset {
    std::string name;
    GuardMode mode = GuardMode::Sequence;
    int switchOnHit = 3;
    GuardStep initialStep{ GuardStance::Stand, GuardDirMode::FixedRight };
    GuardStep switchedStep{ GuardStance::Crouch, GuardDirMode::FixedRight };
    std::vector<GuardStep> sequence;
    int sequenceEndBehavior = 0;
};

struct GuardConfig {
    bool enabled = false;
    GuardMode mode = GuardMode::NthHitSwitch;
    GuardStartTrigger startTrigger = GuardStartTrigger::FromNeutral;
    int targetPlayer = 1; // 1 = 2P 더미, 0 = 1P
    bool preventWalkBack = true;
    int neutralResetFrames = 18;

    // N타째 전환 설정
    int switchOnHit = 3; // 2 ~ 20 (예: 3 = 1~2타 초기, 3타부터 전환)
    GuardStep initialStep{ GuardStance::Stand, GuardDirMode::FixedRight };
    GuardStep switchedStep{ GuardStance::Crouch, GuardDirMode::FixedRight };

    // 타수별 시퀀스 설정 (최대 16타)
    std::vector<GuardStep> sequence{
        { GuardStance::Stand, GuardDirMode::FixedRight },
        { GuardStance::Stand, GuardDirMode::FixedRight },
        { GuardStance::Crouch, GuardDirMode::FixedRight },
        { GuardStance::Stand, GuardDirMode::FixedRight },
    };
    int sequenceEndBehavior = 0; // 0 = 마지막 유지, 1 = 처음부터 반복, 2 = 가드 해제

    // 기상 역가드 프리셋 설정
    GuardStance wakeupStance = GuardStance::Stand; // Stand / Crouch
    int wakeupDirPreset = 0; // 0 = 기상 시점 뒤쪽 자동 고정, 1 = 절대 ← 고정, 2 = 절대 → 고정
    int wakeupHoldFrames = 45;
    bool chainToHitRuleAfterWakeup = false;
    int chainRuleMode = 0; // 0 = N타째 전환, 1 = 타수별 시퀀스

    // 사용자 저장 프리셋 목록
    std::vector<GuardPreset> customPresets;
};

enum class P1ControlState : int {
    Idle = 0,
    Recording1P = 1,
    Playing1P_Control2P = 2,
    Control2POnly = 3,
};

struct P1Slot {
    std::string title;
    int recordedFacing = 0; // 0 = 오른쪽, 1 = 왼쪽
    std::vector<uint16_t> frames;
    bool enabledForRandom = true;
};

struct P1ControlOptions {
    int selectedSlot = 0;
    bool randomPlayback = false;
    bool loopPlayback = false;
    int loopDelayFrames = 30;
    bool autoFlipFacing = true;
    bool trimLeadingNeutral = true;
    bool keep2PControlAfterPlay = true;
    bool restartOnReset = true;
};

// HUD / UI 표시용 스레드 안전 스냅샷
struct TrainingHudSnapshot {
    // 가드 상태
    bool guardEnabled = false;
    GuardMode guardMode = GuardMode::NthHitSwitch;
    int guardTargetPlayer = 1;
    int blockedHitCount = 0;
    int activeHitIndex = 0; // 다음에 대비할 타수 (1-based: 1, 2, 3...)
    bool dummyInBlockstun = false;
    bool dummyInHitstun = false;
    bool dummyInKnockdown = false;
    bool wakeupHoldActive = false;
    bool wakeupTriggerArmed = false;
    int wakeupHoldRemaining = 0;
    bool threatDetected = false;
    uint16_t activeGuardInput = 0;
    int dummyFacing = 1;
    uint16_t stringStartBackDir = RecFlg::L;
    bool stringDirLocked = false;
    uint16_t wakeupLockedDir = RecFlg::L;
    int32_t dummyBlockstun = 0;
    int32_t dummyHitstop = 0;
    int32_t dummySlowdown = 0;
    uint32_t dummyCmnAct = 0;
    GuardConfig guardConfigCopy;

    // 1P / 2P 제어 상태
    P1ControlState p1State = P1ControlState::Idle;
    int activePlaySlot = 0;
    std::string activePlaySlotTitle;
    bool lastPlayWasRandom = false;
    int playCursor = 0;
    int playTotalFrames = 0;
    int loopDelayRemaining = 0;
    int recordFrames = 0;
    bool waitingFirstInputToRecord = false;
    uint16_t liveHumanInput = 0;
    P1ControlOptions p1OptionsCopy;
};

class TrainingController {
public:
    static void Initialize();
    static void Shutdown();

    // 배틀 프레임 / 입력 훅 콜백 (BattleEngine에서 호출)
    static void OnBattleFrame(uintptr_t engine, int32_t gameFrame, bool resetTriggered);
    static uint16_t ProcessPlayerInput(int playerIndex, uint16_t recFlag, uintptr_t engine);

    // 가드 설정 제어
    static GuardConfig GetGuardConfig();
    static void SetGuardConfig(const GuardConfig& cfg);
    static void ToggleGuardEnabled();
    static void FlipAllGuardDirections();
    static void ApplyGuardQuickPreset(int presetId);
    static void SaveCustomGuardPreset(const std::string& name);
    static void LoadCustomGuardPreset(size_t index);
    static void DeleteCustomGuardPreset(size_t index);
    static void ResetGuardRuntime();
    static bool GetDebugLogging();
    static void SetDebugLogging(bool enabled);

    // 1P 녹화 / 재생 / 2P 조작 제어
    static P1ControlOptions GetP1Options();
    static void SetP1Options(const P1ControlOptions& opt);
    static P1Slot GetP1Slot(int slotIndex);
    static void SetP1SlotTitle(int slotIndex, const std::string& title);
    static void SetP1SlotRandomEnabled(int slotIndex, bool enabled);
    static void ClearP1Slot(int slotIndex);
    static bool ImportIntoP1Slot(int slotIndex, const RecordingItem& item);
    static bool ExportP1SlotToItem(int slotIndex, RecordingItem& outItem);

    static void ToggleP1Record();       // F9
    static void ToggleP1PlayWith2P();   // F10
    static void PlaySpecificP1Slot(int slotIndex);
    static void ToggleControl2POnly();  // F7
    static void StopAllP1Control();

    // 상태 스냅샷 및 영구 저장
    static TrainingHudSnapshot GetHudSnapshot();
    static std::string ConsumePendingToast();
    static bool LoadGuardConfig();
    static bool SaveGuardConfig();
    static bool LoadP1Recordings();
    static bool SaveP1Recordings();

    // 유틸리티 (UI 공통 라벨)
    static const char* GuardModeName(GuardMode m);
    static const char* GuardStanceName(GuardStance s);
    static const char* GuardStanceShort(GuardStance s);
    static const char* GuardDirModeName(GuardDirMode d);
    static const char* GuardDirModeShort(GuardDirMode d);
    static std::string FormatRecFlgDir(uint16_t flag);

private:
    static void ResetGuardRuntimeLocked();
    static bool ReadPlayerState(uintptr_t playerPtr, uint32_t& outCmnAct, int32_t& outBlockstun,
                                int32_t& outHitstun, int32_t& outHitstop, int32_t& outActionTime,
                                int32_t& outFacing, uint32_t& outEnableFlag, uint32_t& outFlags39C,
                                int32_t& outSlowdown);
    static bool DetectOpponentThreat(uintptr_t engine, int targetPlayer, uintptr_t attackerPtr);
    static uint16_t ComputeGuardInputLocked(bool& outShouldOverride);
    static uint16_t ResolveStepInput(const GuardStep& step, int dummyFacing, uint16_t startBackDir);
    static int PickNextPlaySlotLocked(bool& outWasRandom);
    static std::wstring GetGuardConfigPath();
    static std::wstring GetP1RecordingsPath();
    static int ReadPlayerFacingSafe(uintptr_t engine, int playerIndex, int fallback);
};

} // namespace GGST
