#include "training_ui.h"
#include "ui.h"
#include "../core/training_controller.h"
#include "../core/config.h"
#include "../core/dx11_hook.h"
#include "../game/game_memory.h"
#include "../game/battle_engine.h"
#include "../vendor/imgui/imgui.h"
#include <cstdio>
#include <cstring>
#include <algorithm>

namespace GGST {

static char s_PresetNameBuf[128] = "";
static char s_P1SlotTitleBufs[Offsets::MaxSlots][128] = {};
static bool s_P1SlotBufsInit = false;
static int s_ImportLibIndex = 0;

// 1P 슬롯 -> 로컬 보관함(Recordings.json) 저장 모달 상태
static bool s_ShowSaveP1Modal = false;
static int s_SaveP1SlotIdx = 0;
static char s_SaveP1TitleBuf[256] = "";
static char s_SaveP1CharBuf[128] = "";
static char s_SaveP1NoteBuf[512] = "";
static uint8_t s_SaveP1CharId = 0;

struct DirModeOption {
    GuardDirMode mode;
    const char* label;
    const char* tooltip;
};

static const DirModeOption kDirModeOptions[] = {
    {
        GuardDirMode::FixedRight,
        "항상 →(오른쪽) 가드",
        "무조건 화면 오른쪽(→ / ↘, 6 / 3) 방향을 입력합니다."
    },
    {
        GuardDirMode::FixedLeft,
        "항상 ←(왼쪽) 가드",
        "무조건 화면 왼쪽(← / ↙, 4 / 1) 방향을 입력합니다."
    },
    {
        GuardDirMode::AutoBack,
        "자동 가드 (정·역 전부 막음)",
        "상대가 반대로 넘어가도 현재 바라보는 방향의 뒤쪽을\n자동으로 입력해 정·역가드를 전부 막습니다."
    },
};

static const DirModeOption& FindDirModeOption(GuardDirMode mode) {
    if (mode == GuardDirMode::AutoBack) {
        return kDirModeOptions[2];
    }
    if (mode == GuardDirMode::FixedLeft ||
        mode == GuardDirMode::LockFlipOpposite ||
        mode == GuardDirMode::OppositeFront) {
        return kDirModeOptions[1];
    }
    return kDirModeOptions[0];
}

static bool DrawDirModeComboWithTooltip(const char* id, GuardDirMode& dirMode, float width = 205.0f) {
    bool changed = false;
    const auto& cur = FindDirModeOption(dirMode);
    ImGui::SetNextItemWidth(width);
    bool open = ImGui::BeginCombo(id, cur.label);
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(cur.tooltip);
        ImGui::EndTooltip();
    }
    if (open) {
        for (const auto& opt : kDirModeOptions) {
            bool isSelected = (cur.mode == opt.mode);
            if (ImGui::Selectable(opt.label, isSelected)) {
                dirMode = opt.mode;
                changed = true;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::BeginTooltip();
                ImGui::TextUnformatted(opt.tooltip);
                ImGui::EndTooltip();
            }
            if (isSelected) {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

static const char* kStanceLabels[] = { "서서 가드", "앉아 가드", "가드 안 함" };
static const char* kSeqEndLabels[] = { "마지막 단계 유지", "처음부터 반복", "가드 해제" };
static const char* kTargetLabels[] = { "1P 캐릭터", "2P 더미 (기본)" };

static void EnsureP1TitleBuffers() {
    if (s_P1SlotBufsInit) return;
    for (int i = 0; i < Offsets::MaxSlots; ++i) {
        auto slot = TrainingController::GetP1Slot(i);
        strncpy_s(s_P1SlotTitleBufs[i], slot.title.c_str(), sizeof(s_P1SlotTitleBufs[i]) - 1);
    }
    s_P1SlotBufsInit = true;
}

static bool DrawStepEditorRow(const char* idPrefix, GuardStep& step) {
    bool changed = false;
    ImGui::PushID(idPrefix);

    int stance = static_cast<int>(step.stance);
    ImGui::SetNextItemWidth(130);
    if (ImGui::Combo("##Stance", &stance, kStanceLabels, 3)) {
        step.stance = static_cast<GuardStance>(stance);
        changed = true;
    }

    ImGui::SameLine();
    if (DrawDirModeComboWithTooltip("##DirMode", step.dirMode, 210.0f)) {
        changed = true;
    }

    ImGui::PopID();
    return changed;
}

void TrainingUI::RenderGuardTab() {
    TrainingHudSnapshot snap = TrainingController::GetHudSnapshot();
    GuardConfig cfg = snap.guardConfigCopy;
    bool changed = false;

    if (!BattleEngine::IsHooked()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.35f, 1.0f));
        ImGui::TextWrapped("[경고] UpdateBattleInput 훅이 활성화되지 않았습니다. '오버레이 · 단축키 · 진단' 탭에서 로그/상태를 확인하세요.");
        ImGui::PopStyleColor();
        ImGui::Separator();
    }

    // 안내 배너
    ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.25f, 1.0f),
        "※ 필수 설정: 인게임 트레이닝 설정 → [상대 상태]를 '컨트롤러'로 변경하세요!");
    ImGui::TextColored(ImVec4(0.95f, 0.85f, 0.55f, 1.0f),
        "   ('더미' 상태에서는 게임 자체 상/하단 절대가드가 강제 작동합니다. '컨트롤러'로 두면 100%% 정확히 작동합니다.)");
    ImGui::Spacing();

    // 마스터 ON/OFF 및 대상
    bool enabled = cfg.enabled;
    std::string toggleLabel = "가드 제어 활성화 (" + Config::GetHotkeyName(HotkeyTarget::GuardToggle) + ")";
    if (ImGui::Checkbox(toggleLabel.c_str(), &enabled)) {
        cfg.enabled = enabled;
        changed = true;
    }

    ImGui::SameLine(260);
    ImGui::Text("적용 대상:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160);
    int target = cfg.targetPlayer;
    if (ImGui::Combo("##GuardTarget", &target, kTargetLabels, 2)) {
        cfg.targetPlayer = target;
        changed = true;
    }

    ImGui::SameLine();
    if (ImGui::Checkbox("대기 중 뒤로 걷기 방지", &cfg.preventWalkBack)) {
        changed = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(
            "평소에는 항상 켜두세요!\n"
            "꺼두면 서서 가드 대기 중 2P가 뒤(6)를 계속 눌러\n"
            "공격하기도 전에 구석으로 뒷걸음질쳐 도망갑니다.\n\n"
            "켜두면 중립에서는 제자리에 서 있다가,\n"
            "공격·투사체·가드·다운·기상·청로망 시점에만 가드합니다.");
        ImGui::EndTooltip();
    }

    ImGui::Text("가드 시작 시점:");
    ImGui::SameLine();
    int startTrig = static_cast<int>(cfg.startTrigger);
    if (ImGui::RadioButton("뉴트럴부터 적용", &startTrig, (int)GuardStartTrigger::FromNeutral)) {
        cfg.startTrigger = GuardStartTrigger::FromNeutral;
        changed = true;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("기상부터 적용 (2K2D 등 다운 후 기상 시 활성)", &startTrig, (int)GuardStartTrigger::FromWakeup)) {
        cfg.startTrigger = GuardStartTrigger::FromWakeup;
        changed = true;
    }
    if (cfg.startTrigger == GuardStartTrigger::FromWakeup) {
        ImGui::TextColored(ImVec4(0.65f, 0.9f, 1.0f, 1.0f),
            "  → 뉴트럴에서는 맞아서 눕혀지고, 기상 순간부터 아래 가드 설정(앉기/서기/타수/역가드)이 적용됩니다.");
    }

    ImGui::SetNextItemWidth(180);
    if (ImGui::SliderInt("중립 타수 초기화 (프레임)", &cfg.neutralResetFrames, 4, 180)) {
        changed = true;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(가드 풀린 뒤 이 프레임 지나면 1타로 초기화)");

    ImGui::Separator();

    // 원클릭 퀵 프리셋 + 원버튼 방향 전체 반전
    ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f), "빠른 프리셋:");
    if (ImGui::Button("3타째 앉기가드", ImVec2(140, 28))) {
        TrainingController::ApplyGuardQuickPreset(0);
        UI::ShowToast("프리셋 적용: 3타째 앉기가드 (6→3)", 2.0f);
        return;
    }
    ImGui::SameLine();
    if (ImGui::Button("3타 후 역가드 (6→4)", ImVec2(165, 28))) {
        TrainingController::ApplyGuardQuickPreset(1);
        UI::ShowToast("프리셋 적용: 3타 후 역가드 (1~2타 6 → 3타 4)", 2.0f);
        return;
    }
    ImGui::SameLine(0.0f, 18.0f);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.45f, 0.72f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.55f, 0.86f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.14f, 0.38f, 0.62f, 1.0f));
    if (ImGui::Button("좌우 방향 전체 반전 (← ↔ →)", ImVec2(215, 28))) {
        TrainingController::FlipAllGuardDirections();
        UI::ShowToast("모든 가드 방향 반전 완료 (← ↔ →)", 2.0f);
        ImGui::PopStyleColor(3);
        return;
    }
    ImGui::PopStyleColor(3);
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(
            "1P / 2P 위치 전환용 원버튼 반전\n"
            "N타째 전환과 타수별 시퀀스에 설정된 모든\n"
            "'항상 →(오른쪽)' ↔ '항상 ←(왼쪽)'을 한 번에 바꿉니다.\n"
            "('자동 가드' 항목은 그대로 유지됩니다.)");
        ImGui::EndTooltip();
    }

    ImGui::Spacing();
    ImGui::Separator();

    // 모드 선택
    int modeInt = static_cast<int>(cfg.mode);
    if (ImGui::RadioButton("N번째 타수 전환", &modeInt, (int)GuardMode::NthHitSwitch)) {
        cfg.mode = GuardMode::NthHitSwitch; changed = true;
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("타수별 시퀀스 (최대 16타)", &modeInt, (int)GuardMode::Sequence)) {
        cfg.mode = GuardMode::Sequence; changed = true;
    }

    ImGui::Spacing();

    // === 모드별 상세 설정 ===
    if (cfg.mode == GuardMode::NthHitSwitch) {
        ImGui::BeginChild("NthHitPanel", ImVec2(0, 145), true);
        ImGui::TextColored(ImVec4(0.9f, 0.9f, 0.5f, 1.0f), "[N번째 타수 전환 설정]");
        ImGui::SetNextItemWidth(160);
        if (ImGui::InputInt("전환할 타수 (N타부터 변경)", &cfg.switchOnHit)) {
            cfg.switchOnHit = std::clamp(cfg.switchOnHit, 2, 20);
            changed = true;
        }
        ImGui::SameLine();
        ImGui::TextDisabled("예: 3 입력 → 1~2타는 초기 설정, 3타째부터 전환 설정");

        ImGui::Text("1 ~ %d타 가드:", cfg.switchOnHit - 1);
        ImGui::SameLine(130);
        if (DrawStepEditorRow("InitStep", cfg.initialStep)) changed = true;

        ImGui::Text("%d타 이후 가드:", cfg.switchOnHit);
        ImGui::SameLine(130);
        if (DrawStepEditorRow("SwitchStep", cfg.switchedStep)) changed = true;
        ImGui::EndChild();
    }

    if (cfg.mode == GuardMode::Sequence) {
        ImGui::BeginChild("SequencePanel", ImVec2(0, 260), true);
        ImGui::TextColored(ImVec4(0.9f, 0.9f, 0.5f, 1.0f), "[타수별 시퀀스 설정] (%zu / 16타)", cfg.sequence.size());
        ImGui::SameLine(280);
        if (ImGui::Button("+ 타수 추가") && cfg.sequence.size() < 16) {
            cfg.sequence.push_back({ GuardStance::Stand, GuardDirMode::FixedRight });
            changed = true;
        }
        ImGui::SameLine();
        ImGui::Text("종료 후:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(150);
        if (ImGui::Combo("##SeqEnd", &cfg.sequenceEndBehavior, kSeqEndLabels, 3)) {
            changed = true;
        }

        if (ImGui::BeginTable("GuardSeqTable", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0, 175))) {
            ImGui::TableSetupColumn("타수", ImGuiTableColumnFlags_WidthFixed, 60);
            ImGui::TableSetupColumn("가드 자세", ImGuiTableColumnFlags_WidthFixed, 145);
            ImGui::TableSetupColumn("가드 방향", ImGuiTableColumnFlags_WidthFixed, 215);
            ImGui::TableSetupColumn("편집", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();

            int removeIdx = -1;
            int swapA = -1, swapB = -1;
            for (int i = 0; i < (int)cfg.sequence.size(); ++i) {
                ImGui::TableNextRow();
                ImGui::PushID(i);

                ImGui::TableNextColumn();
                bool isCurrent = (snap.guardEnabled && snap.activeHitIndex == i + 1);
                if (isCurrent) {
                    ImGui::TextColored(ImVec4(0.3f, 1.0f, 0.45f, 1.0f), "▶ %d타", i + 1);
                } else {
                    ImGui::Text("%d타", i + 1);
                }

                ImGui::TableNextColumn();
                int st = (int)cfg.sequence[i].stance;
                ImGui::SetNextItemWidth(130);
                if (ImGui::Combo("##S", &st, kStanceLabels, 3)) {
                    cfg.sequence[i].stance = (GuardStance)st;
                    changed = true;
                }

                ImGui::TableNextColumn();
                if (DrawDirModeComboWithTooltip("##D", cfg.sequence[i].dirMode, 205.0f)) {
                    changed = true;
                }

                ImGui::TableNextColumn();
                if (i > 0 && ImGui::SmallButton("↑")) { swapA = i; swapB = i - 1; }
                ImGui::SameLine();
                if (i + 1 < (int)cfg.sequence.size() && ImGui::SmallButton("↓")) { swapA = i; swapB = i + 1; }
                ImGui::SameLine();
                if (cfg.sequence.size() > 1 && ImGui::SmallButton("삭제")) { removeIdx = i; }

                ImGui::PopID();
            }
            if (swapA >= 0 && swapB >= 0) {
                std::swap(cfg.sequence[swapA], cfg.sequence[swapB]);
                changed = true;
            }
            if (removeIdx >= 0) {
                cfg.sequence.erase(cfg.sequence.begin() + removeIdx);
                changed = true;
            }
            ImGui::EndTable();
        }

        // 커스텀 프리셋 저장
        ImGui::SetNextItemWidth(220);
        ImGui::InputTextWithHint("##PresetName", "프리셋 이름 입력...", s_PresetNameBuf, sizeof(s_PresetNameBuf));
        ImGui::SameLine();
        if (ImGui::Button("현재 설정 프리셋 저장") && s_PresetNameBuf[0] != '\0') {
            TrainingController::SetGuardConfig(cfg);
            TrainingController::SaveCustomGuardPreset(s_PresetNameBuf);
            UI::ShowToast(std::string("프리셋 저장: ") + s_PresetNameBuf, 2.0f);
            s_PresetNameBuf[0] = '\0';
            return;
        }
        ImGui::EndChild();
    }

    // 저장된 커스텀 프리셋 목록
    if (!cfg.customPresets.empty()) {
        ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f), "내 저장 프리셋:");
        for (size_t i = 0; i < cfg.customPresets.size(); ++i) {
            ImGui::PushID((int)i + 5000);
            if (ImGui::Button(cfg.customPresets[i].name.c_str())) {
                TrainingController::LoadCustomGuardPreset(i);
                UI::ShowToast("프리셋 불러옴: " + cfg.customPresets[i].name, 2.0f);
                ImGui::PopID();
                return;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) {
                TrainingController::DeleteCustomGuardPreset(i);
                ImGui::PopID();
                return;
            }
            if (i + 1 < cfg.customPresets.size()) ImGui::SameLine();
            ImGui::PopID();
        }
    }

    if (changed) {
        TrainingController::SetGuardConfig(cfg);
    }

    ImGui::Spacing();
    ImGui::Separator();

    // 실시간 상태 모니터
    ImGui::TextColored(ImVec4(0.6f, 1.0f, 0.7f, 1.0f), "[실시간 가드 상태]");
    ImGui::SameLine();
    ImGui::Text("가드 타수: %d타 (다음 대비: %d타) | 더미: %s%s%s | 출력: %s | 시선: %s | bs=%d hs=%d slow=%d act=0x%X",
        snap.blockedHitCount,
        snap.activeHitIndex,
        snap.dummyInBlockstun ? "[가드중]" : "",
        snap.dummyInKnockdown ? "[다운]" : (snap.wakeupHoldActive ? "[기상유지]" : ""),
        (!snap.dummyInBlockstun && !snap.dummyInKnockdown && !snap.wakeupHoldActive) ? "[중립]" : "",
        TrainingController::FormatRecFlgDir(snap.activeGuardInput).c_str(),
        (snap.dummyFacing == 0) ? "→(우)" : "←(좌)",
        snap.dummyBlockstun,
        snap.dummyHitstop,
        snap.dummySlowdown,
        snap.dummyCmnAct);
    ImGui::SameLine();
    if (ImGui::SmallButton("타수 리셋")) {
        TrainingController::ResetGuardRuntime();
    }
}

void TrainingUI::RenderP1ControlTab() {
    EnsureP1TitleBuffers();
    TrainingHudSnapshot snap = TrainingController::GetHudSnapshot();
    P1ControlOptions opt = snap.p1OptionsCopy;
    bool optChanged = false;

    if (!BattleEngine::IsHooked()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.35f, 1.0f));
        ImGui::TextWrapped("[경고] UpdateBattleInput 훅이 비활성 상태입니다. '오버레이 · 단축키 · 진단' 탭을 확인하세요.");
        ImGui::PopStyleColor();
        ImGui::Separator();
    }

    // 현재 상태 배지 + 주요 버튼
    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.4f, 1.0f),
        "※ [상대 상태]를 '컨트롤러' 또는 '더미(가드 안 함)'로 두세요.");
    const char* stateText = "대기 (유저: 1P 조작)";
    ImVec4 stateCol(0.75f, 0.85f, 1.0f, 1.0f);
    if (snap.p1State == P1ControlState::Recording1P) {
        stateText = snap.waitingFirstInputToRecord ? "1P 녹화 대기 중 (첫 입력부터 기록)" : "1P 녹화 중";
        stateCol = ImVec4(1.0f, 0.35f, 0.35f, 1.0f);
    } else if (snap.p1State == P1ControlState::Playing1P_Control2P) {
        stateText = "1P 재생 중 + 2P 직접 조작";
        stateCol = ImVec4(0.3f, 1.0f, 0.45f, 1.0f);
    } else if (snap.p1State == P1ControlState::Control2POnly) {
        stateText = "2P 단독 조작 중 (1P 정지)";
        stateCol = ImVec4(1.0f, 0.85f, 0.3f, 1.0f);
    }
    ImGui::TextColored(stateCol, "현재 상태: %s", stateText);

    std::string recBtn = (snap.p1State == P1ControlState::Recording1P ? "1P 녹화 정지 (" : "1P 녹화 시작 (") +
                         Config::GetHotkeyName(HotkeyTarget::P1Record) + ")";
    if (ImGui::Button(recBtn.c_str(), ImVec2(190, 34))) {
        TrainingController::ToggleP1Record();
    }
    ImGui::SameLine();

    std::string playBtn = (snap.p1State == P1ControlState::Playing1P_Control2P ? "재생 정지 (" : "1P 재생 + 2P 조작 (") +
                          Config::GetHotkeyName(HotkeyTarget::P1Play) + ")";
    if (ImGui::Button(playBtn.c_str(), ImVec2(220, 34))) {
        TrainingController::ToggleP1PlayWith2P();
    }
    ImGui::SameLine();

    std::string c2pBtn = (snap.p1State == P1ControlState::Control2POnly ? "2P 조작 해제 (" : "2P 단독 조작 (") +
                         Config::GetHotkeyName(HotkeyTarget::Control2P) + ")";
    if (ImGui::Button(c2pBtn.c_str(), ImVec2(190, 34))) {
        TrainingController::ToggleControl2POnly();
    }
    ImGui::SameLine();
    if (ImGui::Button("모두 정지 (1P 복귀)", ImVec2(150, 34))) {
        TrainingController::StopAllP1Control();
    }

    ImGui::Spacing();
    ImGui::Separator();

    // 재생 옵션
    if (ImGui::Checkbox("랜덤 재생 (체크된 슬롯)", &opt.randomPlayback)) optChanged = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("반복 재생 (루프)", &opt.loopPlayback)) optChanged = true;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(100);
    if (ImGui::InputInt("루프 대기(f)", &opt.loopDelayFrames)) {
        opt.loopDelayFrames = std::clamp(opt.loopDelayFrames, 0, 300);
        optChanged = true;
    }

    if (ImGui::Checkbox("좌우 방향 자동 보정", &opt.autoFlipFacing)) optChanged = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("녹화 시작 무입력 자동 제거", &opt.trimLeadingNeutral)) optChanged = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("재생 종료 후 2P 조작 유지", &opt.keep2PControlAfterPlay)) optChanged = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("리셋 시 자동 재시작", &opt.restartOnReset)) optChanged = true;

    ImGui::Spacing();

    // 5개 슬롯 테이블
    if (ImGui::BeginTable("P1SlotsTable", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("랜덤", ImGuiTableColumnFlags_WidthFixed, 50);
        ImGui::TableSetupColumn("선택/번호", ImGuiTableColumnFlags_WidthFixed, 85);
        ImGui::TableSetupColumn("슬롯 이름", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("길이", ImGuiTableColumnFlags_WidthFixed, 120);
        ImGui::TableSetupColumn("작업", ImGuiTableColumnFlags_WidthFixed, 235);
        ImGui::TableHeadersRow();

        for (int i = 0; i < Offsets::MaxSlots; ++i) {
            P1Slot slot = TrainingController::GetP1Slot(i);
            ImGui::TableNextRow();
            ImGui::PushID(i);

            ImGui::TableNextColumn();
            bool rEn = slot.enabledForRandom;
            if (ImGui::Checkbox("##Rnd", &rEn)) {
                TrainingController::SetP1SlotRandomEnabled(i, rEn);
            }

            ImGui::TableNextColumn();
            bool isSel = (opt.selectedSlot == i);
            char selLabel[32];
            snprintf(selLabel, sizeof(selLabel), "슬롯 %d", i + 1);
            if (ImGui::RadioButton(selLabel, isSel)) {
                opt.selectedSlot = i;
                optChanged = true;
            }

            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputText("##Title", s_P1SlotTitleBufs[i], sizeof(s_P1SlotTitleBufs[i]))) {
                TrainingController::SetP1SlotTitle(i, s_P1SlotTitleBufs[i]);
            }

            ImGui::TableNextColumn();
            if (slot.frames.empty()) {
                ImGui::TextDisabled("비어 있음");
            } else {
                ImGui::Text("%df (%.2fs)", (int)slot.frames.size(), (float)slot.frames.size() / 60.0f);
            }

            ImGui::TableNextColumn();
            if (ImGui::Button("재생")) {
                TrainingController::PlaySpecificP1Slot(i);
            }
            ImGui::SameLine();
            if (ImGui::Button("저장")) {
                if (slot.frames.empty()) {
                    UI::ShowToast("비어 있는 슬롯은 저장할 수 없습니다.", 2.0f);
                } else {
                    s_SaveP1SlotIdx = i;
                    strncpy_s(s_SaveP1TitleBuf, slot.title.c_str(), sizeof(s_SaveP1TitleBuf) - 1);
                    s_SaveP1NoteBuf[0] = '\0';
                    uint8_t p1c = 0, p2c = 0;
                    int32_t p1f = 0, p2f = 1;
                    if (GameMemory::GetBattlePlayerInfo(p1c, p1f, p2c, p2f)) {
                        const CharacterInfo* ci = FindCharacter(p1c);
                        if (ci) {
                            s_SaveP1CharId = p1c;
                            strncpy_s(s_SaveP1CharBuf, ci->nameKo, sizeof(s_SaveP1CharBuf) - 1);
                        } else {
                            s_SaveP1CharId = 0;
                            strncpy_s(s_SaveP1CharBuf, "미지정", sizeof(s_SaveP1CharBuf) - 1);
                        }
                    } else {
                        s_SaveP1CharId = 0;
                        strncpy_s(s_SaveP1CharBuf, "미지정", sizeof(s_SaveP1CharBuf) - 1);
                    }
                    s_ShowSaveP1Modal = true;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("비우기")) {
                TrainingController::ClearP1Slot(i);
                UI::ShowToast("1P 슬롯 " + std::to_string(i + 1) + " 초기화됨", 1.5f);
            }

            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    // 1P 슬롯 -> 로컬 보관함(Recordings.json) 저장 모달
    if (s_ShowSaveP1Modal) {
        ImGui::OpenPopup("1P 녹화를 보관함에 저장###SaveP1ToLibModal");
        s_ShowSaveP1Modal = false;
    }
    if (ImGui::BeginPopupModal("1P 녹화를 보관함에 저장###SaveP1ToLibModal", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        P1Slot srcSlot = TrainingController::GetP1Slot(s_SaveP1SlotIdx);
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.4f, 1.0f),
            "1P 슬롯 %d  |  길이: %d 프레임 (%.2f초)",
            s_SaveP1SlotIdx + 1, (int)srcSlot.frames.size(), (float)srcSlot.frames.size() / 60.0f);
        ImGui::Separator();

        ImGui::Text("제목:");
        ImGui::SetNextItemWidth(380);
        UI::InputTextWithHintKorean("##SaveP1Title", "예: 자토 2K2D 셋업", s_SaveP1TitleBuf, sizeof(s_SaveP1TitleBuf));

        ImGui::Text("캐릭터:");
        ImGui::SetNextItemWidth(380);
        UI::InputTextWithHintKorean("##SaveP1Char", "예: 자토", s_SaveP1CharBuf, sizeof(s_SaveP1CharBuf));

        ImGui::Text("메모 (선택):");
        ImGui::SetNextItemWidth(380);
        UI::InputTextWithHintKorean("##SaveP1Note", "권장 위치, 설명 등", s_SaveP1NoteBuf, sizeof(s_SaveP1NoteBuf));

        ImGui::Spacing();
        ImGui::Separator();

        auto buildItem = [&]() -> RecordingItem {
            RecordingItem item;
            TrainingController::ExportP1SlotToItem(s_SaveP1SlotIdx, item);
            item.title = (s_SaveP1TitleBuf[0] != '\0') ? s_SaveP1TitleBuf : ("1P 슬롯 " + std::to_string(s_SaveP1SlotIdx + 1));
            item.charId = s_SaveP1CharId;
            item.charName = (s_SaveP1CharBuf[0] != '\0') ? s_SaveP1CharBuf : "미지정";
            item.note = s_SaveP1NoteBuf;
            return item;
        };

        if (ImGui::Button("보관함에 저장", ImVec2(130, 34))) {
            RecordingItem item = buildItem();
            UI::AddToLibrary(item);
            UI::ShowToast("보관함에 저장됨: " + item.title, 2.5f);
            UI::ResetHangulState();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("보관함 저장 + 코드 복사", ImVec2(190, 34))) {
            RecordingItem item = buildItem();
            UI::AddToLibrary(item);
            std::string shareStr = RecordingManager::ExportToShareString(item);
            RecordingManager::SetClipboardText(shareStr);
            UI::ShowToast("보관함 저장 및 공유 코드 복사 완료!", 2.5f);
            UI::ResetHangulState();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("취소", ImVec2(80, 34))) {
            UI::ResetHangulState();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (optChanged) {
        TrainingController::SetP1Options(opt);
    }

    ImGui::Spacing();
    ImGui::Separator();

    // 기존 2P 로컬 보관함(Recordings.json) -> 1P 슬롯 가져오기
    const auto& lib = UI::GetLibrary();
    ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f), "기존 보관함(Recordings.json)에서 선택된 1P 슬롯(%d번)으로 불러오기:", opt.selectedSlot + 1);
    if (lib.empty()) {
        ImGui::TextDisabled("로컬 보관함에 저장된 녹화가 없습니다.");
    } else {
        if (s_ImportLibIndex >= (int)lib.size()) s_ImportLibIndex = 0;
        std::string preview = lib[s_ImportLibIndex].title + " (" + std::to_string(lib[s_ImportLibIndex].totalFrames) + "f)";
        ImGui::SetNextItemWidth(380);
        if (ImGui::BeginCombo("##ImportFromLib", preview.c_str())) {
            for (int i = 0; i < (int)lib.size(); ++i) {
                std::string label = lib[i].title + " [" + lib[i].charName + ", " + std::to_string(lib[i].totalFrames) + "f]";
                if (ImGui::Selectable(label.c_str(), i == s_ImportLibIndex)) {
                    s_ImportLibIndex = i;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("선택 1P 슬롯에 적용")) {
            if (TrainingController::ImportIntoP1Slot(opt.selectedSlot, lib[s_ImportLibIndex])) {
                strncpy_s(s_P1SlotTitleBufs[opt.selectedSlot], lib[s_ImportLibIndex].title.c_str(),
                          sizeof(s_P1SlotTitleBufs[opt.selectedSlot]) - 1);
                UI::ShowToast("1P 슬롯 " + std::to_string(opt.selectedSlot + 1) + "에 불러옴!", 2.0f);
            }
        }
    }
}

static void DrawHotkeyRow(const char* label, HotkeyTarget target, const char* desc) {
    ImGui::TableNextRow();
    ImGui::PushID((int)target);

    ImGui::TableNextColumn();
    ImGui::Text("%s", label);

    ImGui::TableNextColumn();
    bool waiting = (DX11Hook::GetWaitingHotkeyTarget() == target);
    if (waiting) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.85f, 0.65f, 0.1f, 0.9f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.1f, 0.1f, 0.1f, 1.0f));
        if (ImGui::Button("키 입력 대기 (ESC 취소)", ImVec2(170, 24))) {
            DX11Hook::CancelWaitingForHotkey();
        }
        ImGui::PopStyleColor(2);
    } else {
        std::string btn = "[" + Config::GetHotkeyName(target) + "] 변경";
        if (ImGui::Button(btn.c_str(), ImVec2(170, 24))) {
            DX11Hook::StartWaitingForHotkey(target);
        }
    }

    ImGui::TableNextColumn();
    ImGui::TextDisabled("%s", desc);

    ImGui::PopID();
}

void TrainingUI::RenderOverlaySettingsTab() {
    // 1. 단축키 설정
    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.4f, 1.0f), "[단축키 설정] (StriveFrameViewer 기본 키: F1 ~ F5 / Q,W,E,R)");
    if (ImGui::BeginTable("HotkeyTable", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
        ImGui::TableSetupColumn("기능", ImGuiTableColumnFlags_WidthFixed, 190);
        ImGui::TableSetupColumn("현재 키 / 변경", ImGuiTableColumnFlags_WidthFixed, 190);
        ImGui::TableSetupColumn("설명", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();

        DrawHotkeyRow("1P 녹화 시작/정지", HotkeyTarget::P1Record, "선택된 1P 슬롯 녹화 (기본 1)");
        DrawHotkeyRow("1P 재생 + 2P 조작", HotkeyTarget::P1Play, "1P 녹화 재생과 동시에 2P 조작 (기본 2)");
        DrawHotkeyRow("2P 단독 조작 ON/OFF", HotkeyTarget::Control2P, "1P 재생 없이 2P만 직접 조작 (기본 3)");
        DrawHotkeyRow("가드 제어 ON/OFF", HotkeyTarget::GuardToggle, "타수/시퀀스/역가드 제어 토글 (기본 4)");
        DrawHotkeyRow("상태 HUD 표시 ON/OFF", HotkeyTarget::HudToggle, "별도 상태 오버레이 표시/숨김 (기본 5)");
        DrawHotkeyRow("설정 메뉴 열기/닫기", HotkeyTarget::MenuToggle, "전체 설정창 (기본 F11)");
        ImGui::EndTable();
    }

    ImGui::Spacing();
    ImGui::Separator();

    // 2. 상태 HUD 오버레이 설정
    ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f), "[상시 상태 오버레이(HUD) 설정]");
    bool showHud = Config::GetShowHudOverlay();
    if (ImGui::Checkbox("메뉴(F11)를 닫아도 프랙티스 모드에서 상태 HUD 표시", &showHud)) {
        Config::SetShowHudOverlay(showHud);
    }
    bool lockPos = Config::GetHudLockPosition();
    if (ImGui::Checkbox("메뉴 닫힘 시 마우스 통과/위치 고정 (메뉴 열림 시 드래그 이동 가능)", &lockPos)) {
        Config::SetHudLockPosition(lockPos);
    }
    float opacity = Config::GetHudOpacity();
    ImGui::SetNextItemWidth(220);
    if (ImGui::SliderFloat("HUD 배경 투명도", &opacity, 0.25f, 1.0f, "%.2f")) {
        Config::SetHudOpacity(opacity);
    }
    float scale = Config::GetHudScale();
    ImGui::SetNextItemWidth(220);
    if (ImGui::SliderFloat("HUD 글자 크기 배율", &scale, 0.8f, 1.5f, "%.2f")) {
        Config::SetHudScale(scale);
    }
    if (ImGui::Button("HUD 위치 초기화 (좌상단)")) {
        Config::SetHudPos(20.0f, 20.0f, true);
    }

    ImGui::Spacing();
    ImGui::Separator();

    // 3. 진단 정보 (메모리 / 훅 상태)
    ImGui::TextColored(ImVec4(0.6f, 1.0f, 0.7f, 1.0f), "[메모리 / 훅 진단 정보]");
    MemoryDiagnostics d = GameMemory::GetDiagnostics();
    ImGui::Text("GWorld: %s (RVA 0x%llX) | SaveData: %s (RVA 0x%llX)",
        d.gWorldFound ? "AOB OK" : "FALLBACK", (unsigned long long)d.gWorldRVA,
        d.saveDataFound ? "AOB OK" : "FALLBACK", (unsigned long long)d.saveDataRVA);
    ImGui::Text("UpdateBattleInput 훅: %s (Addr 0x%llX)",
        d.battleInputHooked ? "OK (활성)" : "FAILED", (unsigned long long)d.updateBattleInputAddr);
    if (!d.battleInputHooked) {
        ImGui::SameLine();
        if (ImGui::SmallButton("훅 재시도")) {
            BattleEngine::TryLazyInitialize();
            if (BattleEngine::IsHooked()) {
                UI::ShowToast("UpdateBattleInput 훅 활성화 성공!", 2.5f);
            } else {
                UI::ShowToast("훅 재시도 실패 - GGSTPracticeShare.log 확인", 3.0f);
            }
        }
    }
    ImGui::Text("GameMode: %d (%s) | GameFrame: %d",
        (int)d.gameMode, d.inPractice ? "프랙티스" : "기타", d.gameFrame);
    ImGui::Text("Engine: 0x%llX | P1: 0x%llX (facing=%d) | P2: 0x%llX (facing=%d)",
        (unsigned long long)d.enginePtr,
        (unsigned long long)d.p1EntityPtr, d.p1Facing,
        (unsigned long long)d.p2EntityPtr, d.p2Facing);
    bool dbgLog = TrainingController::GetDebugLogging();
    if (ImGui::Checkbox("가드 상세 디버그 로그 기록 (GGSTPracticeShare.log)", &dbgLog)) {
        TrainingController::SetDebugLogging(dbgLog);
    }
    ImGui::TextDisabled("상세 로그 파일: GGSTPracticeShare\\GGSTPracticeShare.log");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.4f, 1.0f), "만든이 : 남양주빌런");
    ImGui::TextColored(ImVec4(0.65f, 0.85f, 1.0f, 1.0f), "Gemini Neon을 활용해 만든 모드입니다.");
}

void TrainingUI::RenderStatusOverlay(bool menuOpen) {
    std::string pendingToast = TrainingController::ConsumePendingToast();
    if (!pendingToast.empty()) {
        UI::ShowToast(pendingToast, 2.5f);
    }
    TrainingHudSnapshot snap = TrainingController::GetHudSnapshot();
    float opacity = Config::GetHudOpacity();
    float scale = Config::GetHudScale();

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar |
                             ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoNav;

    if (!menuOpen && Config::GetHudLockPosition()) {
        flags |= ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove;
    } else if (!menuOpen) {
        flags |= ImGuiWindowFlags_NoInputs;
    }

    ImGui::SetNextWindowPos(ImVec2(Config::GetHudPosX(), Config::GetHudPosY()), menuOpen ? ImGuiCond_FirstUseEver : ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(opacity);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    if (ImGui::Begin("##GGSTTrainingStatusHUD", nullptr, flags)) {
        ImGui::SetWindowFontScale(scale);

        // 메뉴 열림 중 드래그 이동 시 좌표 저장
        if (menuOpen) {
            ImVec2 p = ImGui::GetWindowPos();
            if (p.x != Config::GetHudPosX() || p.y != Config::GetHudPosY()) {
                Config::SetHudPos(p.x, p.y, false);
            }
            ImGui::TextDisabled("[드래그해서 HUD 이동 가능]");
        }

        // === 가드 상태 줄 ===
        if (snap.guardEnabled) {
            ImGui::TextColored(ImVec4(0.35f, 1.0f, 0.5f, 1.0f), "가드 ON");
            if (snap.guardConfigCopy.startTrigger == GuardStartTrigger::FromWakeup) {
                ImGui::SameLine();
                ImGui::TextColored(snap.wakeupTriggerArmed ? ImVec4(1.0f, 0.85f, 0.3f, 1.0f) : ImVec4(0.65f, 0.75f, 0.85f, 1.0f),
                    snap.wakeupTriggerArmed ? "[기상활성]" : "[기상대기]");
            }
            ImGui::SameLine();
            ImGui::Text("| %s | %d타 가드 (다음 %d타) | 출력: %s",
                TrainingController::GuardModeName(snap.guardMode),
                snap.blockedHitCount, snap.activeHitIndex,
                TrainingController::FormatRecFlgDir(snap.activeGuardInput).c_str());

            const auto& cfg = snap.guardConfigCopy;
            if (snap.guardMode == GuardMode::NthHitSwitch) {
                bool switched = (snap.activeHitIndex >= cfg.switchOnHit);
                ImGui::TextColored(switched ? ImVec4(1.0f, 0.78f, 0.3f, 1.0f) : ImVec4(0.85f, 0.9f, 1.0f, 1.0f),
                    "  초기[%s/%s] → %d타부터[%s/%s] %s",
                    TrainingController::GuardStanceShort(cfg.initialStep.stance),
                    TrainingController::GuardDirModeShort(cfg.initialStep.dirMode),
                    cfg.switchOnHit,
                    TrainingController::GuardStanceShort(cfg.switchedStep.stance),
                    TrainingController::GuardDirModeShort(cfg.switchedStep.dirMode),
                    switched ? "(전환됨!)" : "");
            } else if (snap.guardMode == GuardMode::Sequence && !cfg.sequence.empty()) {
                ImGui::Text(" ");
                for (int i = 0; i < (int)cfg.sequence.size(); ++i) {
                    ImGui::SameLine(0.0f, 4.0f);
                    bool cur = (snap.activeHitIndex == i + 1);
                    char chip[32];
                    snprintf(chip, sizeof(chip), "%s[%d:%s/%s]",
                        cur ? "▶" : "", i + 1,
                        TrainingController::GuardStanceShort(cfg.sequence[i].stance),
                        TrainingController::GuardDirModeShort(cfg.sequence[i].dirMode));
                    ImGui::TextColored(cur ? ImVec4(1.0f, 0.85f, 0.25f, 1.0f) : ImVec4(0.75f, 0.8f, 0.9f, 1.0f), "%s", chip);
                }
            }
        } else {
            ImGui::TextDisabled("가드 OFF (%s)", Config::GetHotkeyName(HotkeyTarget::GuardToggle).c_str());
        }

        ImGui::Separator();

        // === 1P / 2P 제어 줄 ===
        bool controlling2P = (snap.p1State == P1ControlState::Playing1P_Control2P ||
                              snap.p1State == P1ControlState::Control2POnly);
        ImGui::TextColored(controlling2P ? ImVec4(1.0f, 0.8f, 0.3f, 1.0f) : ImVec4(0.65f, 0.85f, 1.0f, 1.0f),
            "조작: %s", controlling2P ? "2P" : "1P");
        ImGui::SameLine();

        if (snap.p1State == P1ControlState::Recording1P) {
            if (snap.waitingFirstInputToRecord) {
                ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.4f, 1.0f), "| ● 1P 녹화 대기 (슬롯 %d)", snap.p1OptionsCopy.selectedSlot + 1);
            } else {
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "| ● 1P 녹화중 %df", snap.recordFrames);
            }
        } else if (snap.p1State == P1ControlState::Playing1P_Control2P) {
            ImGui::TextColored(ImVec4(0.35f, 1.0f, 0.5f, 1.0f), "| ▶ 1P 슬롯 %d%s (%d/%df)",
                snap.activePlaySlot + 1,
                snap.lastPlayWasRandom ? "[랜덤]" : "",
                snap.playCursor, snap.playTotalFrames);
            if (snap.playTotalFrames > 0) {
                float frac = std::clamp((float)snap.playCursor / (float)snap.playTotalFrames, 0.0f, 1.0f);
                ImGui::ProgressBar(frac, ImVec2(260.0f, 6.0f), "");
            }
        } else if (snap.p1State == P1ControlState::Control2POnly) {
            ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "| 2P 단독 조작중");
        } else {
            ImGui::TextDisabled("| 1P 녹화 대기");
        }

        // 하단 단축키 요약
        ImGui::TextDisabled("%s:녹화  %s:재생  %s:2P조작  %s:가드  %s:HUD  %s:설정",
            Config::GetHotkeyName(HotkeyTarget::P1Record).c_str(),
            Config::GetHotkeyName(HotkeyTarget::P1Play).c_str(),
            Config::GetHotkeyName(HotkeyTarget::Control2P).c_str(),
            Config::GetHotkeyName(HotkeyTarget::GuardToggle).c_str(),
            Config::GetHotkeyName(HotkeyTarget::HudToggle).c_str(),
            Config::GetHotkeyName(HotkeyTarget::MenuToggle).c_str());

        ImGui::SetWindowFontScale(1.0f);
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
}

} // namespace GGST
