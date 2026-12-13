#include "menu.h"
#include "skinchanger/skinchanger_menu.h"
#include "settings/settings.h"
#include "music/music_player.h"
#include "../features/model_preview/model_preview.h"
#include "../config/config.h"
#include "../features/visuals/visuals_menu.h"
#include "../features/aimbot/aimbot_menu.h"
#include "../version/build_seed.h"
#include "../version/version.h"
#include "../features/movement/movement.h"
#include "../utils/crypto/strcrypt.h"
#include "../utils/log/log.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
namespace {
    void UpdateMenuCursor(bool open) {
        if(!ImGui::GetCurrentContext()) return;
        auto& io=ImGui::GetIO();
        io.MouseDrawCursor=open;
        if(open) io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        else io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    }
    bool menuPositionPending=false,menuDragStartValid=false;
    ImVec2 pendingMenuPosition{},dragStartMenuPosition{},dragStartMousePosition{};
    int transitionContentKey=-1;
    std::chrono::steady_clock::time_point transitionStartTime{};
    bool transitionRunning=false;
    constexpr float kTabTransitionDuration=0.24f;
    std::string ReadSteamPersonaName()
    {
        const HMODULE steamApi = GetModuleHandleA("steam_api64.dll");
        if (!steamApi)
            return {};

        using SteamFriendsAccessor = void* (*)();
        using PersonaNameGetter = const char* (*)(void*);
        const auto getPersonaName = reinterpret_cast<PersonaNameGetter>(
            GetProcAddress(steamApi, "SteamAPI_ISteamFriends_GetPersonaName"));
        if (!getPersonaName)
            return {};

        for (const char* exportName : { "SteamAPI_SteamFriends_v018", "SteamAPI_SteamFriends_v017", "SteamAPI_SteamFriends_v016" })
        {
            const auto getSteamFriends = reinterpret_cast<SteamFriendsAccessor>(GetProcAddress(steamApi, exportName));
            if (!getSteamFriends)
                continue;
            void* friends = getSteamFriends();
            if (!friends)
                continue;
            const char* persona = getPersonaName(friends);
            if (!persona || !*persona || std::strcmp(persona, "[unknown]") == 0)
                continue;

            std::string result(persona);
            for (char& character : result)
                if (static_cast<unsigned char>(character) < 0x20)
                    character = ' ';
            if (result.size() > 28)
            {
                std::size_t end = 28;
                while (end > 0 && (static_cast<unsigned char>(result[end]) & 0xC0) == 0x80)
                    --end;
                result.resize(end);
                result += "...";
            }
            return result;
        }
        return {};
    }


    void RenderWatermark() {
        static std::string name="steam";
        static double refresh=0;
        if(ImGui::GetTime()>=refresh) { auto value=ReadSteamPersonaName(); if(!value.empty()) name=std::move(value); refresh=ImGui::GetTime()+2; }
        const auto* viewport=ImGui::GetMainViewport();
        const auto label=VUI::Lower(name.c_str());
        const float titleWidth=ImGui::CalcTextSize("vagrancy").x;
        const float width=titleWidth+17+ImGui::CalcTextSize(label.c_str()).x+16;
        const ImVec2 a=VUI::Pixel(ImVec2(viewport->WorkPos.x+viewport->WorkSize.x-width-12,viewport->WorkPos.y+12));
        auto* draw=ImGui::GetForegroundDrawList();
        VUI::Fill(draw,a,ImVec2(a.x+width,a.y+24),VUI::Color(ImGuiCol_WindowBg));
        VUI::Rect(draw,a,ImVec2(a.x+width,a.y+24),VUI::Color(ImGuiCol_Border));
        VUI::PaintText(draw,ImVec2(a.x+8,a.y+5),VUI::Color(ImGuiCol_Text),"vagrancy");
        const float separator=a.x+8+titleWidth+8;
        VUI::Fill(draw,ImVec2(separator,a.y+6),ImVec2(separator+1,a.y+18),
            ImGui::GetColorU32(ActiveTheme().colors[ImGuiCol_CheckMark]));
        VUI::PaintText(draw,ImVec2(separator+9,a.y+5),VUI::Color(ImGuiCol_Text),label.c_str());
    }
}
Menu::Menu():showMenu(false),inputOpenState(false),activeTab(3) {}
bool Menu::init(HWND& window,ID3D11Device* device,ID3D11DeviceContext* context,ID3D11RenderTargetView*) {
    if(!window||!device||!context) return false;
    gameWindow=window;
    if(!ImGui::CreateContext()) return false;
    ImGui::GetIO().ConfigFlags=ImGuiConfigFlags_NoMouseCursorChange;
    if(!ImGui_ImplWin32_Init(window)) { ImGui::DestroyContext(); return false; }
    if(!ImGui_ImplDX11_Init(device,context)) { ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext(); return false; }
    if(!LoadFonts(false,14,14,14,14)) { ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext(); return false; }
    MakeDefaultPreset().ApplyToImGui(); RefreshSharedTheme(true);
    // publish legacy cwd presets as a visual snapshot for the standalone launcher.
    SaveLastUsedName(Config::ui.themePreset); PublishThemePreview(); MusicDock::Initialize(device); return true;
}
void Menu::CenterCursor()
{
    if (!gameWindow)
        return;

    RECT clientRect{};
    if (!GetClientRect(gameWindow, &clientRect))
        return;

    POINT center{ (clientRect.right - clientRect.left) / 2, (clientRect.bottom - clientRect.top) / 2 };
    if (!ClientToScreen(gameWindow, &center))
        return;

    SetCursorPos(center.x, center.y);
}


void Menu::render(bool liveGame) {
    Aimbot::Publish(showMenu);
    UpdateMenuCursor(showMenu);
    // ease toward the target each frame (~180ms full travel).
    const float target = showMenu ? 1.0f : 0.0f;
    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.05f);
    if (openAmount < target) openAmount = std::min(target, openAmount + dt / 0.18f);
    else if (openAmount > target) openAmount = std::max(target, openAmount - dt / 0.18f);
    const float ease = openAmount * openAmount * (3.0f - 2.0f * openAmount);
    if(showMenu && liveGame && Config::ui.darkenBackground && ease > 0.001f) {
        const auto* viewport=ImGui::GetMainViewport();
        const float amount=std::clamp(Config::ui.backgroundDarkness,0.0f,0.85f)*ease;
        ImGui::GetBackgroundDrawList()->AddRectFilled(viewport->Pos,
            ImVec2(viewport->Pos.x+viewport->Size.x,viewport->Pos.y+viewport->Size.y),
            ImGui::GetColorU32(ImVec4(0,0,0,amount)));
    }
    RefreshSharedTheme(); RenderWatermark(); if(openAmount <= 0.001f) { MusicDock::Render(false); return; }
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ease);
    if(menuPositionPending) { ImGui::SetNextWindowPos(VUI::Pixel(pendingMenuPosition),ImGuiCond_Always); menuPositionPending=false; }
    ImGui::SetNextWindowSize(ImVec2(670,532),ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(12,32));
    // during fade-out showMenu is already false, which would make Begin skip
    // the window entirely. Hold it open with a dummy flag instead.
    bool holdOpen = true;
    // window title carries the real build identity (version + per-build counter).
    static char menuTitle[64]{};
    if(!menuTitle[0])
        std::snprintf(menuTitle, sizeof(menuTitle), "vagrancy %s (build %lu)",
            EVO_VERSION_STRING, static_cast<unsigned long>(BuildSeed::kBuildCount));
    ImGui::Begin(menuTitle,showMenu ? &showMenu : &holdOpen,ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove);
    ImVec2 root=ImGui::GetWindowPos(); root.y += (1.0f-ease)*14.0f;
    const ImVec2 p(root.x,root.y+22);
    VUI::DrawWindow(ImGui::GetWindowDrawList(),p,ImVec2(p.x+670,p.y+510));
    VUI::NameTab(ImGui::GetForegroundDrawList(),p,670);
    if(centerCursorPending) { CenterCursor(); centerCursorPending=false; }
    RenderMenu(); ImGui::End(); ImGui::PopStyleVar(); ImGui::PopStyleVar(); MusicDock::Render(true); VUI::FinishFrame();
    Aimbot::Publish(showMenu);
    if(!showMenu) ModelPreview::Close();
}
void Menu::RenderMenu() {
    static char search[128]{};
    const int previousTab=activeTab; const ImVec2 root=ImGui::GetWindowPos(),p(root.x,root.y+22);
    static constexpr const char* tabs[]={"aimbot","visuals","movement","skins","misc","config"};
    for(int i=0;i<6;++i) { if(i) ImGui::SameLine(0,3); if(VUI::Tab(tabs[i],activeTab==i)) activeTab=i; }
    const float navigationEnd=ImGui::GetItemRectMax().x-p.x;
    ImGui::SameLine(); ImGui::SetCursorPosX(538); ImGui::SetNextItemWidth(120);
    VUI::InputTextWithHint("##global_search","search...",search,sizeof(search)); VUI::SetSearch(search);
    VUI::Line(ImGui::GetWindowDrawList(),ImVec2(p.x+1,p.y+43),ImVec2(p.x+669,p.y+43),VUI::Color(ImGuiCol_Border));
    // drag from the name plate or clear space in the top band. Navigation and
    // search remain interactive; tracking the mouse directly also works with NoMove.
    const auto& io=ImGui::GetIO();
    const float mx=io.MousePos.x-p.x,my=io.MousePos.y-p.y;
    const bool namePlate=mx>=264 && mx<406 && my>=-22 && my<0;
    const bool clearHeader=my>=0 && my<43 &&
        ((mx>=0 && mx<12) || (mx>=navigationEnd && mx<538) || (mx>=658 && mx<670));
    if(io.MouseClicked[ImGuiMouseButton_Left] && (namePlate || clearHeader) &&
        !ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId)) {
        dragStartMenuPosition=root; dragStartMousePosition=io.MousePos; menuDragStartValid=true;
    }
    if(menuDragStartValid && io.MouseDown[ImGuiMouseButton_Left]) {
        pendingMenuPosition=ImVec2(dragStartMenuPosition.x+io.MousePos.x-dragStartMousePosition.x,
            dragStartMenuPosition.y+io.MousePos.y-dragStartMousePosition.y); menuPositionPending=true;
    }
    if(menuDragStartValid && io.MouseReleased[ImGuiMouseButton_Left]) menuDragStartValid=false;
    ImGui::SetCursorPos(ImVec2(12,70));
    if(activeTab==3) {
        static constexpr const char* sections[]={"guns","knives","gloves","agents"};
        const int section=std::clamp(GetSkinCategory(),0,3);
        ImGui::PushID("cosmetics");
        for(int i=0;i<4;++i) {
            if(i) ImGui::SameLine(0,6);
            if(VUI::Tab(sections[i],section==i)) {
                if(section!=i) ModelPreview::Close();
                SetSkinCategory(i);
            }
        }
        ImGui::PopID();
    }
    const float contentY=activeTab==3?76.0f:50.0f;
    const float contentHeight=498.0f-contentY;
    ImGui::SetCursorPos(ImVec2(12,contentY+22));
    const ImVec2 a=ImGui::GetCursorScreenPos(),b(a.x+646,a.y+contentHeight);
    ImGui::BeginChild("##content",ImVec2(646,contentHeight),0,ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar);
    const int key=activeTab*10+(activeTab==3?GetSkinCategory():0);
    const bool changed=transitionContentKey>=0 && key!=transitionContentKey; transitionContentKey=key;
    if(activeTab==3) RenderSkinChangerMenu();
    else if(activeTab==4) {
        MenuUI::BeginTwoColumnGrid("##misc_columns");
        MusicDock::RenderSettings();
        MenuUI::NextGridColumn();
        if(VUI::BeginGroup("menu",ImVec2(0,120))) {
            VUI::Checkbox("darken background",&Config::ui.darkenBackground);
            ImGui::SetNextItemWidth(-1);
            VUI::SliderFloatPercent("darkness",&Config::ui.backgroundDarkness,0,0.85f);
        }
        VUI::EndGroup();
        MenuUI::EndTwoColumnGrid();
    }
    else if(activeTab==2) {
        MenuUI::BeginTwoColumnGrid("##movement_columns");
        if(VUI::BeginGroup("movement",ImVec2(0,154))) {
            VUI::Checkbox("autobhop",&Config::movement.autoBhop);
            VUI::Checkbox("autostrafe",&Config::movement.autoStrafe);
            static constexpr const char* modes[]={"wasd (movement keys)","directional"};
            Config::movement.strafeMode=std::clamp(Config::movement.strafeMode,0,1);
            ImGui::SetNextItemWidth(-1);
            if(VUI::BeginCombo("strafe mode",modes[Config::movement.strafeMode])) {
                for(int i=0;i<2;++i) if(VUI::Selectable(modes[i],Config::movement.strafeMode==i)) {
                    Config::movement.strafeMode=i;ImGui::CloseCurrentPopup();
                }
                VUI::EndCombo();
            }
            if((Config::movement.autoBhop || Config::movement.autoStrafe) && !Movement::ready.load())
                VUI::TextWrapped("%s",Movement::reason.load());
        }
        VUI::EndGroup();
        MenuUI::EndTwoColumnGrid();
    }
    else if(activeTab==5) RenderSettingsEditor();
    else if(activeTab==1) RenderVisualsSettings();
    else if(activeTab==0) RenderAimbotSettings();
    VUI::Scrollbar(); VUI::EndChild();
    // preserve the existing 240 ms content fade and after-render timing.
    if(changed) { transitionStartTime=std::chrono::steady_clock::now(); transitionRunning=true; }
    if(transitionRunning) {
        float t=std::clamp(std::chrono::duration<float>(std::chrono::steady_clock::now()-transitionStartTime).count()/kTabTransitionDuration,0.0f,1.0f);
        if(t>=1) transitionRunning=false; t=t*t*(3-2*t);
        auto* d=ImGui::GetForegroundDrawList(); d->PushClipRect(a,b,true);
        VUI::Fill(d,a,b,VUI::Color(ImGuiCol_WindowBg,(1-t)*155.0f/255.0f)); d->PopClipRect();
    }
    if(previousTab==3 && activeTab!=3) ModelPreview::Close();
}
extern std::atomic<int> g_logClosedFrames;
void Menu::toggleMenu()
{
    showMenu = !showMenu;
    inputOpenState.store(showMenu, std::memory_order_release);
    SetOpen(showMenu);
    // frame tracing retired: the close crash was stale-binary confusion,
    // proven by build-stamped lines. Keep the toggle breadcrumb + counter
    // mechanism (zero cost when idle) for future triage.
    if (!showMenu)
        g_logClosedFrames.store(0, std::memory_order_release);
    // breadcrumb for close-crash triage: last line names the fatal transition.
    EvoLog::File(CRYPT("evo_menu_toggle.log"),
        "%llu pid=%lu menu=%s tab=%d build=%lu seed=%llx",
        GetTickCount64(), GetCurrentProcessId(), showMenu ? "open" : "closed", activeTab,
        (unsigned long)BuildSeed::kBuildCount,
        (unsigned long long)BuildSeed::kSeed);
    UpdateMenuCursor(showMenu);
    centerCursorPending = showMenu;

    if (!showMenu)
        ModelPreview::Close();
}

