#include "dx11_hook.h"
#include "config.h"
#include "training_controller.h"
#include "../game/game_memory.h"
#include "../game/battle_engine.h"
#include "../ui/ui.h"
#include "../ui/training_ui.h"
#include "../vendor/minhook/include/MinHook.h"
#include "../vendor/imgui/imgui.h"
#include "../vendor/imgui/backends/imgui_impl_win32.h"
#include "../vendor/imgui/backends/imgui_impl_dx11.h"
#include <imm.h>
#include <cctype>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace GGST {

bool DX11Hook::s_Initialized = false;
bool DX11Hook::s_ShowMenu = false;
HotkeyTarget DX11Hook::s_WaitingTarget = HotkeyTarget::None;
HWND DX11Hook::s_Hwnd = nullptr;
WNDPROC DX11Hook::s_OriginalWndProc = nullptr;

ID3D11Device* DX11Hook::s_Device = nullptr;
ID3D11DeviceContext* DX11Hook::s_Context = nullptr;
ID3D11RenderTargetView* DX11Hook::s_RenderTargetView = nullptr;

DX11Hook::PresentFn DX11Hook::s_OriginalPresent = nullptr;
DX11Hook::ResizeBuffersFn DX11Hook::s_OriginalResizeBuffers = nullptr;

void DX11Hook::CreateRenderTarget(IDXGISwapChain* pSwapChain) {
    ID3D11Texture2D* pBackBuffer = nullptr;
    if (SUCCEEDED(pSwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (LPVOID*)&pBackBuffer))) {
        s_Device->CreateRenderTargetView(pBackBuffer, NULL, &s_RenderTargetView);
        pBackBuffer->Release();
    }
}

void DX11Hook::CleanupRenderTarget() {
    if (s_RenderTargetView) {
        s_RenderTargetView->Release();
        s_RenderTargetView = nullptr;
    }
}

bool DX11Hook::InitD3D11(IDXGISwapChain* pSwapChain) {
    if (FAILED(pSwapChain->GetDevice(__uuidof(ID3D11Device), (void**)&s_Device))) {
        return false;
    }
    s_Device->GetImmediateContext(&s_Context);

    DXGI_SWAP_CHAIN_DESC desc;
    pSwapChain->GetDesc(&desc);
    s_Hwnd = desc.OutputWindow;

    CreateRenderTarget(pSwapChain);

    s_OriginalWndProc = (WNDPROC)SetWindowLongPtr(s_Hwnd, GWLP_WNDPROC, (LONG_PTR)HookedWndProc);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    UI::Initialize();

    ImGui_ImplWin32_Init(s_Hwnd);
    ImGui_ImplDX11_Init(s_Device, s_Context);

    s_Initialized = true;
    return true;
}

LRESULT CALLBACK DX11Hook::HookedWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    // 1. 단축키 변경 대기 중인 경우
    if (s_WaitingTarget != HotkeyTarget::None && (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN)) {
        DWORD vk = (DWORD)wParam;
        if (vk == VK_PROCESSKEY) {
            vk = ImmGetVirtualKey(hWnd);
        }
        if (vk == VK_ESCAPE) {
            s_WaitingTarget = HotkeyTarget::None;
        } else if (vk != 0 && vk != VK_HANGUL && vk != VK_RMENU && vk != VK_MENU) {
            Config::SetHotkey(s_WaitingTarget, vk);
            s_WaitingTarget = HotkeyTarget::None;
        }
        return 1;
    }

    // 2. 오버레이 토글 키 및 빠른 트레이닝 단축키 감지
    if ((uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN) && !(lParam & 0x40000000)) {
        DWORD vk = (wParam == VK_PROCESSKEY) ? ImmGetVirtualKey(hWnd) : (DWORD)wParam;

        if (vk == Config::GetToggleKey()) {
            s_ShowMenu = !s_ShowMenu;
            UI::ResetHangulState();
            if (s_ShowMenu) {
                ImmAssociateContext(hWnd, nullptr);
            }
            return 1;
        }

        // 텍스트 입력 중이 아닐 때 & 프랙티스 모드일 때만 트레이닝 빠른 단축키 동작
        bool textInputActive = s_ShowMenu && s_Initialized && ImGui::GetIO().WantTextInput;
        if (!textInputActive && GameMemory::IsPracticeMode()) {
            if (vk == Config::GetHotkey(HotkeyTarget::P1Play)) {
                TrainingController::ToggleP1PlayWith2P();
                auto snap = TrainingController::GetHudSnapshot();
                if (snap.p1State == P1ControlState::Playing1P_Control2P) {
                    UI::ShowToast("1P 재생 + 2P 조작 시작 (슬롯 " + std::to_string(snap.activePlaySlot + 1) + ")", 2.0f);
                } else {
                    UI::ShowToast("1P 재생 정지 (녹화된 슬롯이 없거나 정지됨)", 2.0f);
                }
                return 1;
            }
            if (vk == Config::GetHotkey(HotkeyTarget::P1Record)) {
                TrainingController::ToggleP1Record();
                auto snap = TrainingController::GetHudSnapshot();
                if (snap.p1State == P1ControlState::Recording1P) {
                    UI::ShowToast("1P 녹화 대기/진행 중 (슬롯 " + std::to_string(snap.p1OptionsCopy.selectedSlot + 1) + ")", 2.0f);
                } else {
                    UI::ShowToast("1P 녹화 완료 및 저장됨", 2.0f);
                }
                return 1;
            }
            if (vk == Config::GetHotkey(HotkeyTarget::GuardToggle)) {
                TrainingController::ToggleGuardEnabled();
                auto snap = TrainingController::GetHudSnapshot();
                UI::ShowToast(snap.guardEnabled ? "가드 제어: ON" : "가드 제어: OFF", 1.8f);
                return 1;
            }
            if (vk == Config::GetHotkey(HotkeyTarget::Control2P)) {
                TrainingController::ToggleControl2POnly();
                auto snap = TrainingController::GetHudSnapshot();
                UI::ShowToast(snap.p1State == P1ControlState::Control2POnly ? "2P 단독 조작: ON" : "2P 단독 조작: OFF", 1.8f);
                return 1;
            }
            if (vk == Config::GetHotkey(HotkeyTarget::HudToggle)) {
                Config::ToggleHudOverlay();
                UI::ShowToast(Config::GetShowHudOverlay() ? "상태 HUD 표시: ON" : "상태 HUD 표시: OFF", 1.5f);
                return 1;
            }
        }
    }

    // 3. ImGui 입력 및 내장 한글 오토마타 처리
    if (s_ShowMenu) {
        if (ImmGetContext(hWnd) != nullptr) {
            ImmAssociateContext(hWnd, nullptr);
        }

        if (uMsg == WM_LBUTTONDOWN || uMsg == WM_RBUTTONDOWN || uMsg == WM_MBUTTONDOWN) {
            UI::ResetHangulState();
        }

        if (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN) {
            bool isRepeat = (lParam & 0x40000000) != 0;
            DWORD realVk = (wParam == VK_PROCESSKEY) ? ImmGetVirtualKey(hWnd) : (DWORD)wParam;

            bool isHangulToggle = (realVk == VK_HANGUL) ||
                                  (realVk == VK_RMENU) ||
                                  (realVk == VK_MENU && (HIWORD(lParam) & KF_EXTENDED)) ||
                                  (realVk == VK_SPACE && (GetKeyState(VK_SHIFT) & 0x8000) != 0);
            if (isHangulToggle) {
                if (!isRepeat) {
                    UI::ToggleKoreanMode();
                }
                return 1;
            }

            if (realVk == VK_BACK && UI::IsKoreanMode() && UI::IsHangulComposing()) {
                UI::OnHangulBackspace();
                return 1;
            }

            if (realVk == VK_LEFT || realVk == VK_RIGHT || realVk == VK_UP || realVk == VK_DOWN ||
                realVk == VK_HOME || realVk == VK_END || realVk == VK_DELETE ||
                realVk == VK_RETURN || realVk == VK_TAB || realVk == VK_ESCAPE ||
                realVk == VK_PRIOR || realVk == VK_NEXT) {
                UI::ResetHangulState();
            }

            if (wParam == VK_PROCESSKEY && realVk >= 'A' && realVk <= 'Z' &&
                (GetKeyState(VK_CONTROL) & 0x8000) == 0 && (GetKeyState(VK_MENU) & 0x8000) == 0) {
                bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                char ch = shift ? (char)realVk : (char)std::tolower((int)realVk);
                if (UI::IsKoreanMode()) {
                    UI::OnHangulChar(ch);
                } else {
                    ImGui::GetIO().AddInputCharacter((unsigned int)ch);
                }
                return 1;
            }
        }

        if (uMsg == WM_CHAR) {
            if ((GetKeyState(VK_CONTROL) & 0x8000) == 0 && (GetKeyState(VK_MENU) & 0x8000) == 0) {
                if (UI::IsKoreanMode() && ((wParam >= 'a' && wParam <= 'z') || (wParam >= 'A' && wParam <= 'Z'))) {
                    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                    char ch = (char)std::tolower((int)wParam);
                    if (shift) ch = (char)std::toupper((int)ch);
                    UI::OnHangulChar(ch);
                    return 1;
                } else if (wParam >= 0x20) {
                    UI::ResetHangulState();
                }
            }
        }

        if (uMsg == WM_IME_COMPOSITION || uMsg == WM_IME_STARTCOMPOSITION ||
            uMsg == WM_IME_ENDCOMPOSITION || uMsg == WM_IME_CHAR) {
            return 1;
        }

        ImGui_ImplWin32_WndProcHandler(hWnd, uMsg, wParam, lParam);

        ImGuiIO& io = ImGui::GetIO();
        if (io.WantCaptureMouse && (uMsg >= WM_MOUSEFIRST && uMsg <= WM_MOUSELAST)) {
            return 1;
        }
        if (io.WantCaptureKeyboard && (uMsg >= WM_KEYFIRST && uMsg <= WM_KEYLAST)) {
            return 1;
        }
    }

    return CallWindowProc(s_OriginalWndProc, hWnd, uMsg, wParam, lParam);
}

HRESULT WINAPI DX11Hook::HookedPresent(IDXGISwapChain* pSwapChain, UINT SyncInterval, UINT Flags) {
    if (!s_Initialized) {
        if (!InitD3D11(pSwapChain)) {
            return s_OriginalPresent(pSwapChain, SyncInterval, Flags);
        }
    }

    static bool s_WasInPractice = false;
    bool inPractice = GameMemory::IsPracticeMode();
    if (inPractice && !BattleEngine::IsHooked()) {
        BattleEngine::TryLazyInitialize();
    }
    if (inPractice) {
        BattleEngine::PollPresentResetEvent();
    }
    if (s_WasInPractice && !inPractice) {
        s_ShowMenu = false;
        s_WaitingTarget = HotkeyTarget::None;
    }
    s_WasInPractice = inPractice;

    bool showHud = inPractice && Config::GetShowHudOverlay();
    if ((s_ShowMenu || showHud) && s_RenderTargetView) {
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        ImGui::GetIO().MouseDrawCursor = s_ShowMenu;

        if (s_ShowMenu) {
            UI::Render();
        }
        if (showHud) {
            TrainingUI::RenderStatusOverlay(s_ShowMenu);
        }

        ImGui::Render();
        s_Context->OMSetRenderTargets(1, &s_RenderTargetView, NULL);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }

    return s_OriginalPresent(pSwapChain, SyncInterval, Flags);
}

HRESULT WINAPI DX11Hook::HookedResizeBuffers(IDXGISwapChain* pSwapChain, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags) {
    CleanupRenderTarget();
    HRESULT hr = s_OriginalResizeBuffers(pSwapChain, BufferCount, Width, Height, NewFormat, SwapChainFlags);
    if (s_Device) {
        CreateRenderTarget(pSwapChain);
    }
    return hr;
}

bool DX11Hook::Initialize() {
    MH_STATUS mhInit = MH_Initialize();
    if (mhInit != MH_OK && mhInit != MH_ERROR_ALREADY_INITIALIZED) {
        return false;
    }

    WNDCLASSEXW wc = { sizeof(WNDCLASSEXW), CS_CLASSDC, DefWindowProcW, 0L, 0L, GetModuleHandleW(NULL), NULL, NULL, NULL, NULL, L"GGSTDummyDX", NULL };
    RegisterClassExW(&wc);
    HWND dummyHwnd = CreateWindowExW(0, wc.lpszClassName, L"GGSTDummyDX", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, wc.hInstance, NULL);

    DXGI_SWAP_CHAIN_DESC scd = {};
    scd.BufferCount = 1;
    scd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.OutputWindow = dummyHwnd;
    scd.SampleDesc.Count = 1;
    scd.Windowed = TRUE;

    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };

    ID3D11Device* dummyDevice = nullptr;
    ID3D11DeviceContext* dummyContext = nullptr;
    IDXGISwapChain* dummySwapChain = nullptr;

    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        NULL,
        D3D_DRIVER_TYPE_HARDWARE,
        NULL,
        0,
        featureLevels,
        2,
        D3D11_SDK_VERSION,
        &scd,
        &dummySwapChain,
        &dummyDevice,
        &featureLevel,
        &dummyContext
    );

    if (FAILED(hr)) {
        DestroyWindow(dummyHwnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return false;
    }

    void** vtbl = *(void***)dummySwapChain;
    void* presentAddr = vtbl[8];
    void* resizeBuffersAddr = vtbl[13];

    MH_CreateHook(presentAddr, &HookedPresent, reinterpret_cast<void**>(&s_OriginalPresent));
    MH_CreateHook(resizeBuffersAddr, &HookedResizeBuffers, reinterpret_cast<void**>(&s_OriginalResizeBuffers));

    MH_EnableHook(presentAddr);
    MH_EnableHook(resizeBuffersAddr);

    dummySwapChain->Release();
    dummyContext->Release();
    dummyDevice->Release();
    DestroyWindow(dummyHwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    return true;
}

void DX11Hook::Shutdown() {
    MH_DisableHook(MH_ALL_HOOKS);
    MH_Uninitialize();

    if (s_OriginalWndProc && s_Hwnd) {
        SetWindowLongPtr(s_Hwnd, GWLP_WNDPROC, (LONG_PTR)s_OriginalWndProc);
    }

    if (s_Initialized) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        s_Initialized = false;
    }

    CleanupRenderTarget();

    if (s_Context) { s_Context->Release(); s_Context = nullptr; }
    if (s_Device) { s_Device->Release(); s_Device = nullptr; }
}

} // namespace GGST
