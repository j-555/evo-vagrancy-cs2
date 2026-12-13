#include "theme.h"
#include "../../config/config.h"
#include "../external/json/json.hpp"
#include <Windows.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <map>
#include <stdexcept>
#include "../../utils/log/log.h"
#include "../../config/profile_root.h"

namespace {
    ThemePreset g_active;
    std::filesystem::path SharedRoot() {
        return ProfileRoot();
    }
    std::filesystem::path ModuleDir() {
        HMODULE module{};
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&ModuleDir), &module);
        wchar_t path[32768]{};
        GetModuleFileNameW(module, path, 32768);
        return std::filesystem::path(path).parent_path();
    }
    bool SafeName(const std::string& name) {
        return !name.empty() && name != "last_used" && name != "." && name != ".." &&
            name.find_first_of("/\\:<>|?*\"\r\n") == std::string::npos;
    }
    void Warn(const std::string& message) {
        const std::string line = "[vagrancy] skin warning: " + message;
        OutputDebugStringA(line.c_str());
        EvoLog::File("evo_theme.log", "%s", line.c_str());
    }
    std::filesystem::path PresetDir() {
        auto p = SharedRoot() / "imgui_presets";
        std::error_code ec;
        std::filesystem::create_directories(p, ec);
        return p;
    }
    std::vector<std::filesystem::path> PresetDirs() {
        return {PresetDir(), std::filesystem::current_path() / "imgui_presets", ModuleDir() / "imgui_presets"};
    }
}
const ThemePreset& ActiveTheme() { return g_active; }
void ThemePreset::FromCurrentStyle() {
    ImGuiStyle& s = ImGui::GetStyle();
    *this = ActiveTheme();
    alpha = s.Alpha;
    // keep imported legacy geometry while capturing the visible palette.
    aWin = s.Colors[ImGuiCol_WindowBg].w;
    aChild = s.Colors[ImGuiCol_ChildBg].w;
    aFrame = s.Colors[ImGuiCol_FrameBg].w;
    aTitle = s.Colors[ImGuiCol_TitleBg].w;
    aPopup = s.Colors[ImGuiCol_PopupBg].w;
    aMenu = s.Colors[ImGuiCol_MenuBarBg].w;

    framePadding = s.FramePadding;

    for (int i = 0; i < ImGuiCol_COUNT; ++i)
        colors[i] = s.Colors[i];

    // fontScale is a retained legacy key; Terminus always renders at 14 px.
}

void ThemePreset::ApplyToImGui() const {
    ImGuiStyle& s = ImGui::GetStyle();
    s.Alpha = alpha;

    // read and export legacy radii unchanged; this theme renders square geometry.
    s.WindowRounding = s.ChildRounding = s.FrameRounding = s.PopupRounding = 0;
    s.ScrollbarRounding = s.GrabRounding = s.TabRounding = 0;
    s.WindowBorderSize = s.ChildBorderSize = s.FrameBorderSize = s.PopupBorderSize = 1;
    s.ScrollbarSize = 2;
    s.WindowPadding = ImVec2(10, 10);
    s.ItemSpacing = ImVec2(6, 5);
    s.ItemInnerSpacing = ImVec2(5, 3);
    s.AntiAliasedLines = s.AntiAliasedLinesUseTex = s.AntiAliasedFill = false;
    s.FramePadding = framePadding;

    for (int i = 0; i < ImGuiCol_COUNT; ++i)
        s.Colors[i] = colors[i];

    s.Colors[ImGuiCol_WindowBg].w = aWin;
    s.Colors[ImGuiCol_ChildBg].w = aChild;
    s.Colors[ImGuiCol_FrameBg].w = aFrame;
    s.Colors[ImGuiCol_TitleBg].w = aTitle;
    s.Colors[ImGuiCol_TitleBgActive].w = aTitle;
    s.Colors[ImGuiCol_TitleBgCollapsed].w = aTitle;
    s.Colors[ImGuiCol_PopupBg].w = aPopup;
    s.Colors[ImGuiCol_MenuBarBg].w = aMenu;

    ImGuiIO& io = ImGui::GetIO();
    io.FontGlobalScale = 1.0f;
    g_active = *this;
}

ThemePreset MakeDefaultPreset() {
    ThemePreset t;
    auto rgba = [](int r, int g, int b, float a = 1.0f) { return ImVec4(r/255.0f, g/255.0f, b/255.0f, a); };
    const auto bg = rgba(19,19,19), group = rgba(17,17,17), border = rgba(46,46,46);
    const auto hover = rgba(58,58,58), text = rgba(154,154,154), dim = rgba(106,106,106);
    const auto accent = rgba(201,162,39);
    for (auto& c : t.colors) c = border;
    t.colors[ImGuiCol_WindowBg] = bg;
    t.colors[ImGuiCol_ChildBg] = t.colors[ImGuiCol_PopupBg] = group;
    t.colors[ImGuiCol_Text] = text;
    t.colors[ImGuiCol_TextDisabled] = dim;
    t.activeText = rgba(230,230,230);
    t.errorColor = rgba(190,90,80);
    t.imageTint = rgba(255,255,255);
    t.colors[ImGuiCol_FrameBg] = t.colors[ImGuiCol_Button] = group;
    t.colors[ImGuiCol_FrameBgHovered] = t.colors[ImGuiCol_ButtonHovered] = hover;
    t.colors[ImGuiCol_FrameBgActive] = t.colors[ImGuiCol_ButtonActive] = border;
    t.colors[ImGuiCol_Border] = t.colors[ImGuiCol_Separator] = border;
    t.colors[ImGuiCol_BorderShadow] = rgba(0,0,0,0);
    t.colors[ImGuiCol_CheckMark] = t.colors[ImGuiCol_SliderGrab] = t.colors[ImGuiCol_SliderGrabActive] = accent;
    t.colors[ImGuiCol_Header] = group;
    t.colors[ImGuiCol_HeaderHovered] = hover;
    t.colors[ImGuiCol_HeaderActive] = border;
    t.colors[ImGuiCol_ScrollbarBg] = group;
    t.colors[ImGuiCol_ScrollbarGrab] = border;
    t.colors[ImGuiCol_ScrollbarGrabHovered] = t.colors[ImGuiCol_ScrollbarGrabActive] = dim;
    t.colors[ImGuiCol_TextSelectedBg] = hover;
    t.colors[ImGuiCol_ModalWindowDimBg] = rgba(0,0,0,0.45f);
    t.colors[ImGuiCol_NavCursor] = dim;
    // text caret must stay visible on dark inputs (it defaults to border
    // color with everything else, which is near-invisible on FrameBg).
    t.colors[ImGuiCol_InputTextCursor] = rgba(230,230,230);
    return t;
}

// ----------------- Persistence -----------------
static bool WritePreset(std::ostream& out, const ThemePreset& T) {
    out << "alpha=" << T.alpha << "\n";
    out << "a_win=" << T.aWin << "\n";
    out << "a_child=" << T.aChild << "\n";
    out << "a_frame=" << T.aFrame << "\n";
    out << "a_title=" << T.aTitle << "\n";
    out << "a_popup=" << T.aPopup << "\n";
    out << "a_menu=" << T.aMenu << "\n";

    out << "r_win=" << T.rWin << "\n";
    out << "r_child=" << T.rChild << "\n";
    out << "r_frame=" << T.rFrame << "\n";
    out << "r_popup=" << T.rPopup << "\n";
    out << "r_scroll=" << T.rScroll << "\n";
    out << "r_grab=" << T.rGrab << "\n";
    out << "r_tab=" << T.rTab << "\n";

    out << "frame_padding_x=" << T.framePadding.x << "\n";
    out << "frame_padding_y=" << T.framePadding.y << "\n";

    for (int i = 0; i < ImGuiCol_COUNT; ++i) {
        const ImVec4& c = T.colors[i];
        out << "color[" << i << "]=" << c.x << "," << c.y << "," << c.z << "," << c.w << "\n";
    }

    out << "font_scale=" << T.fontScale << "\n";


    out << "label_centered=" << T.label_centered << "\ncheckbox_filled=" << T.checkbox_filled
        << "\nname_tab_notched=" << T.name_tab_notched << "\naccent_tick=" << T.accent_tick
        << "\nscanlines=" << T.scanlines << "\ntab_underline_px=" << T.tab_underline_px
        << "\ngradient_lift=" << T.gradient_lift << "\n";
    const auto extra = [&](const char* key, const ImVec4& c) {
        out << key << "=" << c.x << "," << c.y << "," << c.z << "," << c.w << "\n";
    };
    extra("active_text", T.activeText);
    extra("error_color", T.errorColor);
    extra("image_tint", T.imageTint);
    for (const auto& line : T.extensionLines) out << line << "\n";
    return out.good();
}

static bool ParsePreset(ThemePreset& T, std::istream& in, const std::string& name) {
    ThemePreset candidate = MakeDefaultPreset(); // missing keys have stable defaults
    std::map<std::string, float*> floats = {
        {"alpha", &candidate.alpha}, {"a_win", &candidate.aWin}, {"a_child", &candidate.aChild},
        {"a_frame", &candidate.aFrame}, {"a_title", &candidate.aTitle}, {"a_popup", &candidate.aPopup},
        {"a_menu", &candidate.aMenu}, {"r_win", &candidate.rWin}, {"r_child", &candidate.rChild},
        {"r_frame", &candidate.rFrame}, {"r_popup", &candidate.rPopup}, {"r_scroll", &candidate.rScroll},
        {"r_grab", &candidate.rGrab}, {"r_tab", &candidate.rTab}, {"font_scale", &candidate.fontScale},
        {"frame_padding_x", &candidate.framePadding.x}, {"frame_padding_y", &candidate.framePadding.y},
        {"gradient_lift", &candidate.gradient_lift}
    };
    std::map<std::string, bool*> flags = {{"label_centered", &candidate.label_centered},
        {"checkbox_filled", &candidate.checkbox_filled}, {"name_tab_notched", &candidate.name_tab_notched},
        {"accent_tick", &candidate.accent_tick}, {"scanlines", &candidate.scanlines}};
    try {
        const auto scalar = [](const std::string& value) {
            size_t end = 0;
            const float f = std::stof(value, &end);
            if (!std::isfinite(f) || value.find_first_not_of(" \t\r", end) != std::string::npos)
                throw std::runtime_error("invalid numeric value");
            return f;
        };
        const auto color = [&](const std::string& value) {
            std::istringstream stream(value);
            ImVec4 c;
            float* parts[] = {&c.x, &c.y, &c.z, &c.w};
            std::string part;
            for (auto* f : parts) {
                if (!std::getline(stream, part, ',')) throw std::runtime_error("incomplete rgba");
                *f = scalar(part);
                if (*f < 0 || *f > 1) throw std::runtime_error("rgba out of range");
            }
            if (std::getline(stream, part, ',')) throw std::runtime_error("extra rgba values");
            return c;
        };
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty() || line == "\r" || line[0] == '#' || line[0] == ';') continue;
            const auto eq = line.find('=');
            if (eq == std::string::npos) throw std::runtime_error("missing equals sign");
            const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
            if (floats.count(key)) {
                const float f = scalar(value);
                if (f < 0 || f > 100 || ((key == "alpha" || key.starts_with("a_")) && f > 1))
                    throw std::runtime_error("style value out of range");
                *floats[key] = f;
            } else if (flags.count(key)) {
                const float f = scalar(value);
                if (f != 0 && f != 1) throw std::runtime_error("invalid flag");
                *flags[key] = f != 0;
            } else if (key == "tab_underline_px") {
                const float f = scalar(value);
                if (f < 1 || f > 4 || f != std::floor(f)) throw std::runtime_error("invalid underline");
                candidate.tab_underline_px = static_cast<int>(f);
            } else if (key == "active_text") candidate.activeText = color(value);
            else if (key == "error_color") candidate.errorColor = color(value);
            else if (key == "image_tint") candidate.imageTint = color(value);
            else if (key.starts_with("color[") && key.ends_with("]")) {
                const std::string index = key.substr(6, key.size()-7);
                const float f = scalar(index);
                if (f < 0 || f != std::floor(f)) throw std::runtime_error("invalid color index");
                if (f < static_cast<float>(ImGuiCol_COUNT)) candidate.colors[static_cast<int>(f)] = color(value);
                else candidate.extensionLines.push_back(line);
            } else candidate.extensionLines.push_back(line);
        }
        if (in.bad()) throw std::runtime_error("read failure");
        T = std::move(candidate); // commit only after the entire file validates
        return true;
    } catch (const std::exception& e) {
        Warn(name + ": " + e.what());
        return false;
    }
}

bool SavePresetToFile(const ThemePreset& T, const std::string& name) {
    if (!SafeName(name)) return false;
    auto file=PresetDir()/(name+".style"), temp=file; temp += ".tmp";
    { std::ofstream out(temp); if(!out || !WritePreset(out,T)) { Warn(name+": write failed"); return false; } }
    if (!MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) { Warn(name+": could not commit preset"); return false; }
    return true;
}
bool LoadPresetFromFile(ThemePreset& T, const std::string& name) {
    if (name == "__DEFAULT__") { T = MakeDefaultPreset(); return true; }
    if (!SafeName(name)) return false;
    std::ifstream in;
    for (const auto& dir : PresetDirs()) {
        in.open(dir / (name + ".style"));
        if (in) break;
        in.clear();
    }
    if (!in) { if(name=="vagrancy") { T=MakeDefaultPreset(); return true; } return false; }
    return ParsePreset(T,in,name);
}
void PublishThemePreview() {
    std::ostringstream content; content << "#name=" << Config::ui.themePreset << "\n"; WritePreset(content,ActiveTheme());
    static std::string previous; const auto next=content.str(); if(next==previous) return;
    auto file=SharedRoot()/"ui_preview.style",temp=file; temp+=".tmp";
    { std::ofstream out(temp); if(!out) { Warn("cannot save visual preview"); return; } out << next; if(!out.good()) return; }
    if(MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) previous=next;
}

// ----------------- UI + Last Used Persistence -----------------
void ListPresetFiles(std::vector<std::string>& outNames) {
    outNames = {"vagrancy"};
    for (const auto& dir : PresetDirs()) {
        std::error_code ec;
        for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_regular_file(ec) && it->path().extension() == ".style" && it->path().stem() != "last_used") {
                const auto name = it->path().stem().string();
                ThemePreset check;
                if (LoadPresetFromFile(check, name)) outNames.push_back(name);
            }
        }
    }
    std::sort(outNames.begin(), outNames.end());
    outNames.erase(std::unique(outNames.begin(), outNames.end()), outNames.end());
}

static std::filesystem::path LastUsedPath() {
    return PresetDir() / "last_used.style"; // just a small text file with the name or token
}
void SaveLastUsedName(const std::string& name) {
    std::ofstream out(LastUsedPath(), std::ios::trunc);
    if (out)
        out << name;
}
bool LoadLastUsedName(std::string& outName) {
    std::ifstream in;
    for (const auto& dir : PresetDirs()) {
        in.open(dir / "last_used.style");
        if (in) break;
        in.clear();
    }
    if (!in) return false;
    std::getline(in, outName);
    return !outName.empty();
}

bool ApplyThemePresetByName(const std::string& name)
{
    ThemePreset theme;

    if (!LoadPresetFromFile(theme, name)) return false;

    theme.ApplyToImGui();

    Config::ui.themePreset = name;
    SaveLastUsedName(name);
    PublishThemePreview();
    return true;
}

void SetThemeAccent(const float* rgba) {
    ThemePreset t = ActiveTheme();
    ImVec4 accent(rgba[0], rgba[1], rgba[2], rgba[3]);
    t.colors[ImGuiCol_CheckMark] = t.colors[ImGuiCol_SliderGrab] = t.colors[ImGuiCol_SliderGrabActive] = accent;
    t.ApplyToImGui();
}

void RefreshSharedTheme(bool force) {
    static auto next=std::chrono::steady_clock::time_point{};
    auto now=std::chrono::steady_clock::now(); if(!force && now<next) return; next=now+std::chrono::seconds(1);
    std::string name; LoadLastUsedName(name);
    std::string config; std::ifstream last(SharedRoot()/"configs"/"last_used_config.txt"); std::getline(last,config);
    std::filesystem::path configPath; nlohmann::json ui;
    if(SafeName(config) && config!="__DEFAULT__") {
        configPath=SharedRoot()/"configs"/(config+".json");
        try {
            std::ifstream in(configPath); if(in) {
                nlohmann::json root; in>>root;
                if(root.contains("ui") && root["ui"].is_object()) ui=root["ui"];
                else if(root.contains("ui.theme") && root["ui.theme"].is_string()) ui["theme"]=root["ui.theme"];
                if(name.empty() && ui.contains("theme") && ui["theme"].is_string()) name=ui["theme"].get<std::string>();
            }
        } catch(const std::exception& e) { Warn(std::string("shared config: ")+e.what()); }
    }
    if(name.empty()) name="vagrancy";
    if(!SafeName(name)) { Warn("invalid shared preset name"); name="vagrancy"; }
    const auto stamp=[](const std::filesystem::path& p) { std::error_code ec; auto time=std::filesystem::last_write_time(p,ec); return ec?std::filesystem::file_time_type::min():time; };
    auto previewPath=SharedRoot()/"ui_preview.style";
    auto configTime=stamp(configPath),previewTime=stamp(previewPath);
    auto presetTime=std::filesystem::file_time_type::min();
    for(const auto& dir:PresetDirs()) presetTime=std::max(presetTime,stamp(dir/(name+".style")));
    static std::string previous; static std::filesystem::file_time_type previousConfig{},previousPreview{},previousPreset{};
    if(!force && name==previous && configTime==previousConfig && previewTime==previousPreview && presetTime==previousPreset) return;
    ThemePreset t; if(!LoadPresetFromFile(t,name)) t=MakeDefaultPreset();
    // read only the visual portion of config. The last-selected preset keeps its
    // original precedence, matching menu switching without a feature-config save.
    if(ui.contains("theme") && ui["theme"].is_string() && ui["theme"].get<std::string>()==name && ui.contains("accent") && ui["accent"].is_array() && (ui["accent"].size()==3 || ui["accent"].size()==4)) {
        auto c=t.colors[ImGuiCol_CheckMark]; float* parts[]={&c.x,&c.y,&c.z,&c.w}; bool valid=true;
        c.w=1.0f; // three-channel configs predate the opacity picker.
        for(std::size_t i=0;i<ui["accent"].size();++i) { if(!ui["accent"][i].is_number()) {valid=false;break;} float f=ui["accent"][i].get<float>(); if(!std::isfinite(f)) {valid=false;break;} *parts[i]=std::clamp(f,0.0f,1.0f); }
        if(valid) t.colors[ImGuiCol_CheckMark]=t.colors[ImGuiCol_SliderGrab]=t.colors[ImGuiCol_SliderGrabActive]=c;
    }
    if(previewTime>=configTime && previewTime>=presetTime) {
        std::ifstream in(previewPath); std::string header; std::getline(in,header);
        if(header=="#name="+name) { ThemePreset candidate; if(ParsePreset(candidate,in,"visual preview")) t=std::move(candidate); }
    }
    // migrate the pre-fix default after every source (default, preset file,
    // live preview) has been merged: every channel started as border
    // (46,46,46), which leaves an invisible text caret. Only the exact
    // old-broken value is touched; custom colors are kept.
    {
        const auto& cur = t.colors[ImGuiCol_InputTextCursor];
        const auto isOld = [](float v){ return std::fabs(v - 46.0f/255.0f) < 0.002f; };
        if (isOld(cur.x) && isOld(cur.y) && isOld(cur.z) && cur.w > 0.5f)
            t.colors[ImGuiCol_InputTextCursor] = ImVec4(230.0f/255.0f, 230.0f/255.0f, 230.0f/255.0f, 1.0f);
    }
    t.ApplyToImGui(); Config::ui.themePreset=name;
    previous=name; previousConfig=configTime; previousPreview=previewTime; previousPreset=presetTime;
}

