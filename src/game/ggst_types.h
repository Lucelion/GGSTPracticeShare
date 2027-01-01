#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace GGST {

#pragma pack(push, 1)
// 프랙티스 내장 녹화 슬롯 구조체 (sizeof == 0x1528 = 5,416 Bytes)
// RVA 0x11D6D30, 0xBD5F61, 0xBD1165 검증 완료
struct GGSTRecordingSlot {
    uint8_t  bHasData;            // +0x00: 데이터가 있으면 1, 비어있으면 0
    uint8_t  Pad01[3];            // +0x01: 패딩 (0)
    int32_t  RecordedFacingDir;   // +0x04: 녹화 시점 더미 시선 방향 (0 = 오른쪽/1P방향, 1 = 왼쪽/2P방향)
    int32_t  TotalFrameCount;     // +0x08: 마지막 녹화 프레임 인덱스 (비어있을 때 -1 / 0xFFFFFFFF, 유효할 때 > 4)
    int32_t  StartOffsetFrame;    // +0x0C: 시작 오프셋 프레임 (기본 0, 실제 재생 길이 = TotalFrameCount - StartOffsetFrame)
    uint16_t FrameInputs[2700];   // +0x10 ~ +0x1527: 최대 2700프레임 (45.0초 @ 60fps) 비트마스크 (0x1518 바이트)
};
#pragma pack(pop)
static_assert(sizeof(GGSTRecordingSlot) == 0x1528, "GGSTRecordingSlot size must be 0x1528 bytes");

// 입력 비트마스크 (RECFLG_ENUM)
namespace RecFlg {
    constexpr uint16_t TENKEY_MASK = 0x000F;
    constexpr uint16_t U = 0x0001;
    constexpr uint16_t D = 0x0002;
    constexpr uint16_t L = 0x0004;
    constexpr uint16_t R = 0x0008;

    constexpr uint16_t DIR_1 = D | L; // 0x6 (좌하)
    constexpr uint16_t DIR_2 = D;     // 0x2 (하)
    constexpr uint16_t DIR_3 = D | R; // 0xA (우하)
    constexpr uint16_t DIR_4 = L;     // 0x4 (좌)
    constexpr uint16_t DIR_5 = 0x0;   // 0x0 (중립)
    constexpr uint16_t DIR_6 = R;     // 0x8 (우)
    constexpr uint16_t DIR_7 = U | L; // 0x5 (좌상)
    constexpr uint16_t DIR_8 = U;     // 0x1 (상)
    constexpr uint16_t DIR_9 = U | R; // 0x9 (우상)

    constexpr uint16_t BTN_MASK = 0xFFF0;
    constexpr uint16_t P = 0x0010;
    constexpr uint16_t K = 0x0020;
    constexpr uint16_t S = 0x0040;
    constexpr uint16_t H = 0x0080;
    constexpr uint16_t D_BTN = 0x0100;
}

inline uint16_t FlipHorizontalRecFlag(uint16_t flag) {
    uint16_t buttons = flag & ~RecFlg::TENKEY_MASK;
    uint16_t dir = flag & RecFlg::TENKEY_MASK;
    uint16_t newDir = dir & ~(RecFlg::L | RecFlg::R);
    if (dir & RecFlg::L) newDir |= RecFlg::R;
    if (dir & RecFlg::R) newDir |= RecFlg::L;
    return buttons | newDir;
}

// asw_inputs 레이아웃 (StriveFrameViewer v1.15 arcsys.h 일치)
struct asw_inputs {
    uint16_t m_PreRecFlg;      // 0x00
    uint16_t m_CurRecFlg;      // 0x02
    uint16_t m_RecFlgList[30]; // 0x04
    uint16_t m_RecFlgTime[30]; // 0x40
    uint16_t m_CurIndex;       // 0x7C
};
static_assert(sizeof(asw_inputs) == 0x7E, "asw_inputs size must be 0x7E bytes");

// 배틀 이벤트 타입 (BOM_EVENT)
enum BOM_EVENT : int32_t {
    BOM_EVENT_RESET = 9,
    BOM_EVENT_BATTLE_START = 11,
    BOM_EVENT_DECISION = 16,
    BOM_EVENT_RESET_REMATCH = 22,
};

struct asw_event_info {
    int32_t type;
    int32_t p0;
    int32_t p1;
    int32_t p2;
};

// 공통 액션 ID (ID_CMNACT, Ragna 패치 v1.15 기준)
enum ID_CMNACT : uint32_t {
    ID_CmnActStand = 0x0,
    ID_CmnActCrouch = 0x3,
    ID_CmnActBDownBound = 0x24,
    ID_CmnActBDownLoop = 0x25,
    ID_CmnActBDown2Stand = 0x26,
    ID_CmnActFDownBound = 0x2A,
    ID_CmnActFDownLoop = 0x2B,
    ID_CmnActFDown2Stand = 0x2C,
    ID_CmnActVDownBound = 0x30,
    ID_CmnActVDownLoop = 0x31,
    ID_CmnActMidGuardPre = 0x52,
    ID_CmnActMidGuardLoop = 0x53,
    ID_CmnActMidGuardEnd = 0x54,
    ID_CmnActHighGuardPre = 0x55,
    ID_CmnActHighGuardLoop = 0x56,
    ID_CmnActHighGuardEnd = 0x57,
    ID_CmnActCrouchGuardPre = 0x58,
    ID_CmnActCrouchGuardLoop = 0x59,
    ID_CmnActCrouchGuardEnd = 0x5A,
    ID_CmnActAirGuardPre = 0x5B,
    ID_CmnActAirGuardLoop = 0x5C,
    ID_CmnActAirGuardEnd = 0x5D,
    ID_CmnActHajikareStand = 0x5E,
    ID_CmnActHajikareCrouch = 0x5F,
    ID_CmnActHajikareAir = 0x60,
    ID_CmnActRomanCancel = 0x68,
    ID_CmnActQuickDown = 0x91,
    ID_CmnActQuickDown2Stand = 0x92,
};

// 플레이어 활성화 플래그 (PLAYER_ENABLE_FLAG)
enum PLAYER_ENABLE_FLAG : uint32_t {
    ENABLE_NORMALATTACK = 0x1000,
    ENABLE_GUARD = 0x10000,
    ENABLE_PRE_GUARD = 0x20000000,
};

// 핵심 RVA 및 구조체 오프셋 정의 (Ragna 패치 v1.15 일치)
namespace Offsets {
    // 폴백 RVA (AOB 시그니처 스캔 실패 시에만 사용)
    constexpr uintptr_t GWorld            = 0x529B2E0;
    constexpr uintptr_t GGameCommon       = 0x50083E0;
    constexpr uintptr_t GSaveDataManager  = 0x4FE7800;
    constexpr uintptr_t GTrainingManager  = 0x4AD32E0;

    // 슬롯 메모리 오프셋
    constexpr uintptr_t SlotBaseOffset    = 0x284D4;
    constexpr uintptr_t SlotStride        = 0x1528;
    constexpr int       MaxSlots          = 5;
    constexpr int       MaxFrames         = 2700;

    // GameCommon 필드
    constexpr uintptr_t GameModeOffset    = 0x2F0; // 8 = 오프라인 프랙티스, 19 = 미션/트레이닝 대기
    constexpr uintptr_t MainSideOffset    = 0x2F4; // 0 = 1P, 1 = 2P

    // UWorld -> GameInstance / GameState
    constexpr uintptr_t WorldToGameState    = 0x130;
    constexpr uintptr_t WorldToGameInstance = 0x188; // UREDGameCommon*

    // AREDGameState_Battle 필드 (Ragna 패치 v1.15)
    constexpr uintptr_t GameStateToRollback = 0xC20;
    constexpr uintptr_t GameStateToEngine   = 0xC38; // asw_engine* (구버전 0xC20 -> 0xC38)
    constexpr uintptr_t GameStateToState    = 0xC50; // asw_state*
    constexpr uintptr_t GameStateToEvents   = 0xC58; // asw_events*
    constexpr uintptr_t StateRoundCount     = 0x118; // int32_t RoundCount

    // asw_events 필드
    constexpr uintptr_t EventsArray         = 0x08;
    constexpr uintptr_t EventCount          = 0xA8;

    // asw_engine 필드 (Ragna 패치 v1.15)
    constexpr uintptr_t EnginePlayersBase   = 0x0000;
    constexpr uintptr_t PlayerBlockStride   = 0x0198;
    constexpr uintptr_t PlayerBlockEntity   = 0x0008;
    constexpr uintptr_t EngineEntityCount   = 0x0910;
    constexpr uintptr_t EngineEntities      = 0x0C80; // asw_entity*[107]
    constexpr int       EngineMaxEntities   = 107;
    constexpr uintptr_t EngineInputs        = 0x3868; // asw_inputs[6] (P1=inputs[0], P2=inputs[3])
    constexpr uintptr_t EngineGameFrame     = 0x3E84; // int GameFrame

    // asw_entity / asw_player 필드 (Ragna 패치 v1.15)
    constexpr uintptr_t EntActive           = 0x0018; // bool
    constexpr uintptr_t EntIsPlayer         = 0x0020; // bool
    constexpr uintptr_t EntPlayerIndex      = 0x004C; // uint8_t
    constexpr uintptr_t EntHitboxCount      = 0x0118; // int
    constexpr uintptr_t EntFollowupHBCount  = 0x015C; // int
    constexpr uintptr_t EntActionTime       = 0x01CC; // int
    constexpr uintptr_t EntHitstop          = 0x0288; // int
    constexpr uintptr_t EntFlags39C         = 0x039C; // bit 0x40 = wakeup
    constexpr uintptr_t EntWakeupBit        = 0x0040;
    constexpr uintptr_t EntFacing           = 0x03AC; // int32_t (0 = 오른쪽, 1 = 왼쪽)
    constexpr uintptr_t EntPosX             = 0x03B0; // int32_t
    constexpr uintptr_t EntFirstScriptCmd   = 0x1340; // char* (opcode 0 = begin_state, state_name at +4)
    constexpr uintptr_t PlyAttackFlag       = 0x636C; // int32_t
    constexpr uintptr_t PlyEnableFlag       = 0x6370; // uint32_t
    constexpr uintptr_t PlyBlockstun        = 0x6390; // int32_t
    constexpr uintptr_t PlyHitstun          = 0x9B58; // int32_t
    constexpr uintptr_t PlyCurCmnActionId   = 0xC55C; // uint32_t (ID_CMNACT)
    constexpr uintptr_t PlySlowdownTimer    = 0xD298; // int32_t (BRC/로망 캔슬 슬로우다운)

    // 기존 호환용 배틀 오브젝트 캐릭터 ID 오프셋 (asw_rollback/objmgr 기준 폴백)
    constexpr uintptr_t P1_CharId           = 0x274DDE;
    constexpr uintptr_t P1_FacingDir        = 0x27B0AC;
    constexpr uintptr_t PlayerStride        = 0xADB80;
    constexpr uintptr_t P2_CharId           = P1_CharId + PlayerStride;
    constexpr uintptr_t P2_FacingDir        = P1_FacingDir + PlayerStride;
}

// 캐릭터 정보 구조체
struct CharacterInfo {
    uint8_t id;
    const char* code;
    const char* nameKo;
    const char* nameEn;
};

// 33명 캐릭터 정보 테이블 (0 ~ 32, Ragna 포함)
inline const CharacterInfo CharacterTable[] = {
    {  0, "SOL", "솔 배드가이", "Sol Badguy" },
    {  1, "KYK", "카이 키스크", "Ky Kiske" },
    {  2, "MAY", "메이", "May" },
    {  3, "AXL", "액슬 로우", "Axl Low" },
    {  4, "CHP", "치프 자너프", "Chipp Zanuff" },
    {  5, "POT", "포템킨", "Potemkin" },
    {  6, "FAU", "파우스트", "Faust" },
    {  7, "MLL", "밀리아 레이지", "Millia Rage" },
    {  8, "ZAT", "자토-ONE", "Zato-1" },
    {  9, "RAM", "램리썰 밸런타인", "Ramlethal Valentine" },
    { 10, "LEO", "레오 화이트팽", "Leo Whitefang" },
    { 11, "NAG", "나고리유키", "Nagoriyuki" },
    { 12, "GIO", "지오바나", "Giovanna" },
    { 13, "ANJ", "미토 안지", "Anji Mito" },
    { 14, "INO", "이노", "I-No" },
    { 15, "GLD", "골드루이스 디킨슨", "Goldlewis Dickinson" },
    { 16, "JKO", "잭오", "Jack-O'" },
    { 17, "COS", "해피 케이오스", "Happy Chaos" },
    { 18, "BKN", "바이켄", "Baiken" },
    { 19, "TST", "테스타먼트", "Testament" },
    { 20, "BGT", "브리짓", "Bridget" },
    { 21, "SIN", "신 키스크", "Sin Kiske" },
    { 22, "BED", "베드맨?", "Bedman?" },
    { 23, "ASK", "아스카 R#", "Asuka R#" },
    { 24, "JHN", "조니", "Johnny" },
    { 25, "ELP", "엘페르트 밸런타인", "Elphelt Valentine" },
    { 26, "ABA", "아바", "A.B.A" },
    { 27, "SLY", "슬레이어", "Slayer" },
    { 28, "DZY", "퀸 디지", "Queen Dizzy" },
    { 29, "VEN", "베놈", "Venom" },
    { 30, "UNI", "유니카", "Unika" },
    { 31, "LUC", "루시", "Lucy" },
    { 32, "RAG", "라그나", "Ragna" },
};

inline const CharacterInfo* FindCharacter(uint8_t id) {
    if (id < sizeof(CharacterTable) / sizeof(CharacterTable[0])) {
        return &CharacterTable[id];
    }
    return nullptr;
}

inline std::string FormatCharacterName(uint8_t id) {
    const CharacterInfo* info = FindCharacter(id);
    if (info) {
        return std::string(info->nameKo) + " (" + info->nameEn + ")";
    }
    return "알 수 없는 캐릭터 (" + std::to_string(id) + ")";
}

} // namespace GGST
