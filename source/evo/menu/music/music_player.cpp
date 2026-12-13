#include "music_player.h"
#include "../shared/widgets.h"
#include "../../features/music/player.h"
#include <Windows.h>
#include <d3d11.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace MusicDock {
namespace {
using Microsoft::WRL::ComPtr;
std::unique_ptr<Music::Player> player;
ComPtr<ID3D11Device> device;
ComPtr<ID3D11ShaderResourceView> artwork;
std::shared_ptr<const Music::Track> artworkTrack;
bool libraryOpen=false,dirty=false;
double saveAt=0;
std::string folderInput,query,notice;
std::shared_ptr<const Music::Library> filteredLibrary;
std::string filteredQuery;
std::vector<int> filtered;
float seekPreview=0;
std::string seekTrack;
bool seekDragging=false;

void Changed() { dirty=true; saveAt=ImGui::GetTime()+0.5; }
void Save() { if(dirty && player) { notice=Music::SavePreferences(player->Options())?"":"music preferences could not be saved"; dirty=false; } }
void LoadArtwork() {
    const auto current=player->View().current;
    if(current==artworkTrack) return;
    artworkTrack=current; artwork.Reset();
    if(!device || !current || current->cover.empty()) return;
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    {
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICBitmapScaler> scaler;
        ComPtr<IWICFormatConverter> converter;
        auto decode=[&] {
            if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))) return;
            if(FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory((BYTE*)current->cover.data(),(DWORD)current->cover.size()))) return;
            if(FAILED(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder)) || FAILED(decoder->GetFrame(0,&frame))) return;
            UINT w=0,h=0; if(FAILED(frame->GetSize(&w,&h)) || !w || !h || w>32768 || h>32768) return;
            float scale=std::min(1.0f,512.0f/std::max(w,h)); w=std::max(1u,(UINT)(w*scale)); h=std::max(1u,(UINT)(h*scale));
            if(FAILED(factory->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(frame.Get(),w,h,WICBitmapInterpolationModeFant))) return;
            if(FAILED(factory->CreateFormatConverter(&converter)) || FAILED(converter->Initialize(scaler.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) return;
            std::vector<BYTE> pixels(w*h*4); if(FAILED(converter->CopyPixels(nullptr,w*4,(UINT)pixels.size(),pixels.data()))) return;
            D3D11_TEXTURE2D_DESC desc{}; desc.Width=w; desc.Height=h; desc.MipLevels=desc.ArraySize=1;
            desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM; desc.SampleDesc.Count=1; desc.Usage=D3D11_USAGE_IMMUTABLE; desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA data{pixels.data(),w*4,0}; ComPtr<ID3D11Texture2D> texture;
            if(SUCCEEDED(device->CreateTexture2D(&desc,&data,&texture))) device->CreateShaderResourceView(texture.Get(),nullptr,&artwork);
        };
        decode();
    }
    if(SUCCEEDED(com)) CoUninitialize();
}
void ClippedText(ImVec2 p,float width,const char* text,ImU32 color) {
    auto* draw=ImGui::GetWindowDrawList(); draw->PushClipRect(p,ImVec2(p.x+width,p.y+16),true); VUI::PaintText(draw,p,color,text); draw->PopClipRect();
}
std::string Time(double seconds) {
    int s=(int)std::max(0.0,seconds); char text[32];
    if(s>=3600) std::snprintf(text,sizeof(text),"%d:%02d:%02d",s/3600,s/60%60,s%60);
    else std::snprintf(text,sizeof(text),"%d:%02d",s/60,s%60);
    return text;
}
void Cover(ImVec2 p,float size) {
    auto* draw=ImGui::GetWindowDrawList(); const ImVec2 end(p.x+size,p.y+size);
    if(artwork) VUI::Image(draw,ImTextureRef((ImTextureID)(intptr_t)artwork.Get()),p,end);
    else {
        VUI::Fill(draw,p,end,VUI::Color(ImGuiCol_FrameBg));
        auto color=VUI::Color(ImGuiCol_TextDisabled); float x=p.x+size*0.4f,y=p.y+size*0.3f;
        VUI::Line(draw,ImVec2(x,y),ImVec2(x,y+size*0.4f),color,2);
        VUI::Line(draw,ImVec2(x,y),ImVec2(x+size*0.24f,y-size*0.05f),color,2);
        VUI::Line(draw,ImVec2(x+size*0.24f,y-size*0.05f),ImVec2(x+size*0.24f,y+size*0.32f),color,2);
        draw->AddCircleFilled(ImVec2(x-3,y+size*0.4f),4,color);
        draw->AddCircleFilled(ImVec2(x+size*0.24f-3,y+size*0.32f),4,color);
    }
    VUI::Rect(draw,p,end,VUI::Color(ImGuiCol_Border));
}
enum class Icon { Previous, Play, Pause, Next, Shuffle, Repeat, Library };
void PixelLine(ImDrawList* draw,ImVec2 from,ImVec2 to,ImU32 color) {
    // filled pixels survive the menu's final vertex snapping. Thin diagonal
    // stroke quads can collapse when their fractional vertices are floored.
    int x=(int)std::floor(from.x),y=(int)std::floor(from.y);
    const int endX=(int)std::floor(to.x),endY=(int)std::floor(to.y);
    const int dx=std::abs(endX-x),dy=-std::abs(endY-y),sx=x<endX?1:-1,sy=y<endY?1:-1;
    int error=dx+dy;
    for(;;) {
        VUI::Fill(draw,ImVec2((float)x,(float)y),ImVec2((float)x+1,(float)y+1),color);
        if(x==endX && y==endY) break;
        const int twice=2*error;
        if(twice>=dy) { error+=dy; x+=sx; }
        if(twice<=dx) { error+=dx; y+=sy; }
    }
}
void MusicInput(const char* id,const char* hint,std::string& value) {
    // keep the border inside the input bounds, so the top edge remains a full
    // pixel after menu snapping instead of using ImGui's half-pixel stroke.
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0);
    VUI::InputTextWithHint(id,hint,&value);
    ImGui::PopStyleVar();
    const auto color=VUI::Color(ImGui::IsItemActive()?ImGuiCol_CheckMark:ImGui::IsItemHovered()?ImGuiCol_SeparatorHovered:ImGuiCol_Border);
    VUI::Rect(ImGui::GetWindowDrawList(),ImGui::GetItemRectMin(),ImGui::GetItemRectMax(),color);
}
bool IconButton(const char* id,const char* tooltip,Icon icon,bool active=false) {
    bool pressed=ImGui::InvisibleButton(id,ImVec2(26,24),ImGuiButtonFlags_EnableNav);
    auto a=ImGui::GetItemRectMin(); auto* d=ImGui::GetWindowDrawList();
    auto color=active?VUI::Color(ImGuiCol_CheckMark):ImGui::IsItemHovered()?VUI::Active():VUI::Color(ImGuiCol_Text);
    if(ImGui::IsItemHovered() || active) VUI::Fill(d,a,ImVec2(a.x+26,a.y+24),VUI::Color(ImGuiCol_ButtonHovered));
    float x=a.x+7,y=a.y+6;
    if(icon==Icon::Play) d->AddTriangleFilled(ImVec2(x+2,y),ImVec2(x+2,y+12),ImVec2(x+12,y+6),color);
    else if(icon==Icon::Pause) { VUI::Fill(d,ImVec2(x+1,y),ImVec2(x+5,y+12),color); VUI::Fill(d,ImVec2(x+9,y),ImVec2(x+13,y+12),color); }
    else if(icon==Icon::Previous || icon==Icon::Next) {
        bool next=icon==Icon::Next; float tip=next?x+11:x+2,base=next?x+2:x+11,bar=next?x+13:x;
        d->AddTriangleFilled(ImVec2(base,y),ImVec2(base,y+12),ImVec2(tip,y+6),color); VUI::Fill(d,ImVec2(bar,y),ImVec2(bar+2,y+12),color);
    } else if(icon==Icon::Library) {
        for(int i=0;i<3;++i) { VUI::Fill(d,ImVec2(x,y+i*5),ImVec2(x+2,y+2+i*5),color); VUI::Line(d,ImVec2(x+5,y+1+i*5),ImVec2(x+14,y+1+i*5),color); }
    } else if(icon==Icon::Shuffle) {
        for(int lane:{2,10}) {
            PixelLine(d,ImVec2(x,y+lane),ImVec2(x+3,y+lane),color);
            PixelLine(d,ImVec2(x+3,y+lane),ImVec2(x+11,y+12-lane),color);
            PixelLine(d,ImVec2(x+11,y+lane),ImVec2(x+14,y+lane),color);
            PixelLine(d,ImVec2(x+11,y+lane-2),ImVec2(x+14,y+lane),color);
            PixelLine(d,ImVec2(x+14,y+lane),ImVec2(x+11,y+lane+2),color);
        }
    } else {
        VUI::Line(d,ImVec2(x,y+3),ImVec2(x+13,y+3),color); VUI::Line(d,ImVec2(x+13,y+3),ImVec2(x+13,y+11),color);
        VUI::Line(d,ImVec2(x+13,y+11),ImVec2(x,y+11),color); VUI::Line(d,ImVec2(x,y+11),ImVec2(x,y+3),color);
        d->AddTriangleFilled(ImVec2(x+9,y),ImVec2(x+9,y+6),ImVec2(x+14,y+3),color);
        if(player->Options().repeat==Music::Repeat::One) VUI::PaintText(d,ImVec2(x+4,y+1),color,"1");
    }
    if(ImGui::IsItemHovered()) VUI::SetTooltip("%s",tooltip);
    return pressed;
}
void LibraryPanel(ImVec2 dock,float width) {
    const auto& view=player->View(); const auto* viewport=ImGui::GetMainViewport();
    float height=std::min(340.0f,std::max(100.0f,dock.y-viewport->WorkPos.y-12));
    ImGui::SetNextWindowPos(ImVec2(dock.x,dock.y-height-6),ImGuiCond_Always); ImGui::SetNextWindowSize(ImVec2(width,height),ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(10,8));
    ImGui::Begin("##music_library",nullptr,ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoCollapse|ImGuiWindowFlags_NoBackground);
    auto p=ImGui::GetWindowPos(); VUI::DrawWindow(ImGui::GetWindowDrawList(),p,ImVec2(p.x+width,p.y+height));
    VUI::Text("%s library",player->Provider().Name()); ImGui::SameLine(width-38);
    if(VUI::Button("x##music_close",ImVec2(24,20))) libraryOpen=false;
    ImGui::SetNextItemWidth(std::max(80.0f,width-152)); MusicInput("##music_folder","music folder...",folderInput);
    ImGui::SameLine(0,4); if(VUI::Button("scan",ImVec2(52,20))) { if(!folderInput.empty()) { player->Folder(folderInput); Changed(); } }
    ImGui::SameLine(0,4); if(VUI::Button("refresh",ImVec2(66,20))) player->Provider().Refresh(player->Options().folder);
    ImGui::SetNextItemWidth(-FLT_MIN); MusicInput("##music_search","search title, artist or album...",query);
    if(filteredLibrary!=view.library || filteredQuery!=query) {
        filteredLibrary=view.library; filteredQuery=query; filtered.clear();
        for(int i=0;i<(int)view.library->size();++i) if(Music::Matches((*view.library)[i],query)) filtered.push_back(i);
    }
    VUI::TextDisabled("%zu / %zu tracks%s",filtered.size(),view.library->size(),view.scanning?"  - scanning...":"");
    if(!view.libraryError.empty()) VUI::TextWrapped("%s",view.libraryError.c_str());
    if(!notice.empty()) VUI::TextWrapped("%s",notice.c_str());
    const float remaining=ImGui::GetContentRegionAvail().y;
    ImGui::BeginChild("##music_tracks",ImVec2(0,std::max(20.0f,remaining)),0,ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollbar);
    if(filtered.empty()) VUI::TextWrapped("%s",view.scanning?"reading your music folder...":view.library->empty()?"add mp3, flac, m4a, ogg or wav files to your music folder, then scan.":"no matching tracks");
    ImGuiListClipper clipper; clipper.Begin((int)filtered.size(),36+ImGui::GetStyle().ItemSpacing.y);
    while(clipper.Step()) for(int row=clipper.DisplayStart;row<clipper.DisplayEnd;++row) {
        auto& track=(*view.library)[filtered[row]]; ImGui::PushID(track.id.c_str());
        auto a=ImGui::GetCursorScreenPos(); float w=std::max(1.0f,ImGui::GetContentRegionAvail().x-9);
        bool chosen=view.current && view.current->id==track.id;
        if(ImGui::InvisibleButton("##track",ImVec2(w,36),ImGuiButtonFlags_EnableNav)) player->Play(track.id);
        const bool hovered=ImGui::IsItemHovered();
        const auto accent=VUI::Color(ImGuiCol_CheckMark);
        if(chosen || hovered) VUI::Fill(ImGui::GetWindowDrawList(),a,ImVec2(a.x+w,a.y+36),VUI::Color(ImGuiCol_HeaderHovered));
        ClippedText(ImVec2(a.x+6,a.y+3),w-12,track.title.c_str(),hovered?accent:chosen?VUI::Active():VUI::Color(ImGuiCol_Text));
        std::string detail=(track.artist.empty()?"unknown artist":track.artist)+" / "+(track.album.empty()?"unknown album":track.album);
        ClippedText(ImVec2(a.x+6,a.y+19),w-12,detail.c_str(),hovered?accent:VUI::Color(ImGuiCol_TextDisabled));
        if(hovered) VUI::SetTooltip("%s\n%s\n%s",track.title.c_str(),detail.c_str(),track.id.c_str());
        ImGui::PopID();
    }
    VUI::Scrollbar(); VUI::EndChild(); ImGui::End(); ImGui::PopStyleVar();
}
}
void Initialize(ID3D11Device* value) {
    Initialize(Music::MakeLocalSource(),Music::LoadPreferences(),value);
}
void Initialize(std::unique_ptr<Music::Source> source,Music::Preferences preferences,ID3D11Device* value) {
    Shutdown(); device=value; player=std::make_unique<Music::Player>(std::move(source),std::move(preferences)); folderInput=player->Options().folder;
}
void RenderSettings() {
    if(!VUI::MatchesSearch("music player library audio opacity size compact volume shuffle repeat auto advance")) return;
    if(VUI::BeginGroup("music player",ImVec2(0,308))) {
        if(player) {
            bool enabled=player->Options().enabled;
            if(VUI::Checkbox("enabled##music_feature",&enabled)) {
                player->SetEnabled(enabled);
                if(!enabled) { libraryOpen=false; seekDragging=false; }
                Changed();
            }
            if(!enabled) { VUI::EndGroup(); return; }
            bool showClosed=player->Options().showWhenMenuClosed;
            if(VUI::Checkbox("show with menu closed",&showClosed)) { player->ShowWhenMenuClosed(showClosed); Changed(); }
            float opacity=player->Options().dockOpacity;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if(VUI::SliderFloatPercent("dock opacity",&opacity,0.2f,1.0f)) { player->DockOpacity(opacity); Changed(); }
            float size=player->Options().dockSize;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if(VUI::SliderFloatPercent("dock size",&size,0.6f,1.2f)) { player->DockSize(size); Changed(); }
            if(ImGui::IsItemHovered()) VUI::SetTooltip("smaller sizes use a compact layout; text and controls stay readable");
            float volume=player->Options().volume;
            ImGui::BeginDisabled(!player->Provider().GetCapabilities().volume);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if(VUI::SliderFloatPercent("volume##music_settings",&volume,0,1)) { player->Volume(volume); Changed(); }
            ImGui::EndDisabled();
            bool shuffle=player->Options().shuffle;
            if(VUI::Checkbox("shuffle##music_settings",&shuffle)) { player->Shuffle(shuffle); Changed(); }
            bool advance=player->Options().autoAdvance;
            if(VUI::Checkbox("auto advance",&advance)) { player->AutoAdvance(advance); Changed(); }
            if(ImGui::IsItemHovered()) VUI::SetTooltip("play the next track automatically; turn off to stop after the current track, including repeat");
            const char* repeats[]={"off","all tracks","one track"};
            const int repeat=(int)player->Options().repeat;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if(VUI::BeginCombo("repeat##music_settings",repeats[repeat])) {
                for(int i=0;i<3;++i) if(VUI::Selectable(repeats[i],repeat==i)) { player->SetRepeat((Music::Repeat)i); Changed(); }
                VUI::EndCombo();
            }
            if(VUI::Button("open library##music_settings")) libraryOpen=true;
            if(!notice.empty()) VUI::TextWrapped("%s",notice.c_str());
        } else VUI::TextDisabled("music player unavailable");
    }
    VUI::EndGroup();
}
void Render(bool interactive) {
    if(!player) return;
    player->Update(); if(dirty && ImGui::GetTime()>=saveAt) Save();
    if(!player->Options().enabled) return;
    const auto& view=player->View();
    if(!interactive && (!view.current || !player->Options().showWhenMenuClosed)) return;
    LoadArtwork();
    auto* viewport=ImGui::GetMainViewport();
    const float scale=player->Options().dockSize;
    float width=std::floor(std::min(670.0f*scale,viewport->WorkSize.x-24));
    if(width<300) return;
    const bool compact=scale<0.85f;
    const float padding=std::max(8.0f,std::floor(10*scale));
    const float coverSize=std::max(32.0f,std::floor(48*scale));
    const float coverY=compact?8.0f:std::floor(14*scale);
    const float textX=padding+coverSize+std::max(8.0f,std::floor(10*scale));
    const float titleY=coverY-3;
    const float controlsY=compact?coverY+coverSize+8:std::floor(72*scale);
    const float height=std::max({104.0f,std::floor(128*scale),controlsY+50});
    auto p=VUI::Pixel(ImVec2(viewport->WorkPos.x+(viewport->WorkSize.x-width)/2,viewport->WorkPos.y+viewport->WorkSize.y-height-12));
    if(libraryOpen && interactive) {
        const float libraryWidth=std::min(std::max(520.0f,width),viewport->WorkSize.x-24);
        LibraryPanel(VUI::Pixel(ImVec2(viewport->WorkPos.x+(viewport->WorkSize.x-libraryWidth)/2,p.y)),libraryWidth);
    }
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha,ImGui::GetStyle().Alpha*player->Options().dockOpacity);
    ImGui::SetNextWindowPos(p,ImGuiCond_Always); ImGui::SetNextWindowSize(ImVec2(width,height),ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(padding,8));
    auto flags=ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoCollapse|ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollbar;
    if(!interactive) flags|=ImGuiWindowFlags_NoInputs;
    ImGui::Begin("##music_dock",nullptr,flags); VUI::DrawWindow(ImGui::GetWindowDrawList(),p,ImVec2(p.x+width,p.y+height));
    Cover(ImVec2(p.x+padding,p.y+coverY),coverSize);
    ClippedText(ImVec2(p.x+textX,p.y+titleY),width-textX-54,view.current?view.current->title.c_str():"your music, locally",VUI::Color(ImGuiCol_Text));
    std::string details=view.current?(view.current->artist.empty()?"unknown artist":view.current->artist)+" / "+(view.current->album.empty()?"unknown album":view.current->album):"open the library to choose a track";
    ClippedText(ImVec2(p.x+textX,p.y+(compact?coverY+coverSize-13:titleY+std::floor(18*scale))),width-textX-54,details.c_str(),VUI::Color(ImGuiCol_TextDisabled));
    ImGui::SetCursorPos(ImVec2(width-40,9)); if(IconButton("##library","music library",Icon::Library,libraryOpen)) libraryOpen=!libraryOpen;
    ImGui::SetCursorPos(ImVec2(textX,titleY+std::floor(38*scale)));
    std::string status=!view.error.empty()?view.error:view.state==Music::State::Loading?"loading track...":view.scanning?"scanning library...":std::string(player->Provider().Name())+" / "+(view.state==Music::State::Playing?"playing":view.state==Music::State::Paused?"paused":"ready");
    if(!compact) ClippedText(ImGui::GetCursorScreenPos(),width-textX-padding,status.c_str(),view.error.empty()?VUI::Color(ImGuiCol_TextDisabled):VUI::Error());
    if(view.current) { ImGui::SetCursorPos(ImVec2(padding,coverY)); ImGui::InvisibleButton("##track_info",ImVec2(width-padding-50,coverSize)); if(ImGui::IsItemHovered()) VUI::SetTooltip("%s\n%s\n%s",view.current->title.c_str(),details.c_str(),status.c_str()); }
    ImGui::SetCursorPos(ImVec2(padding,controlsY));
    ImGui::BeginDisabled(view.library->empty());
    if(IconButton("##previous","previous / restart track",Icon::Previous)) player->Previous(); ImGui::EndDisabled(); ImGui::SameLine(0,3);
    ImGui::BeginDisabled(view.library->empty() && !view.current);
    if(IconButton("##play",view.state==Music::State::Playing?"pause":"play",view.state==Music::State::Playing?Icon::Pause:Icon::Play)) player->Toggle(); ImGui::EndDisabled(); ImGui::SameLine(0,3);
    ImGui::BeginDisabled(view.library->empty());
    if(IconButton("##next","next track",Icon::Next)) player->Next(); ImGui::SameLine(0,7);
    if(IconButton("##shuffle","shuffle",Icon::Shuffle,player->Options().shuffle)) { player->Shuffle(!player->Options().shuffle); Changed(); } ImGui::SameLine(0,3);
    const char* repeats[]={"repeat: off","repeat: all","repeat: one"};
    if(IconButton("##repeat",repeats[(int)player->Options().repeat],Icon::Repeat,player->Options().repeat!=Music::Repeat::Off)) { player->SetRepeat((Music::Repeat)(((int)player->Options().repeat+1)%3)); Changed(); }
    ImGui::EndDisabled();
    const auto capabilities=player->Provider().GetCapabilities();
    ImGui::SetCursorPos(ImVec2(width-116,controlsY+2)); ImGui::SetNextItemWidth(106);
    ImGui::BeginDisabled(!capabilities.volume); float volume=player->Options().volume;
    if(VUI::SliderFloat("##music_volume",&volume,0,1,"%.2f",ImGuiSliderFlags_NoInput)) { player->Volume(volume); Changed(); }
    if(ImGui::IsItemHovered()) VUI::SetTooltip("volume: %.0f%%",volume*100); ImGui::EndDisabled();
    ClippedText(ImVec2(p.x+width-116,p.y+controlsY+19),106,"volume",VUI::Color(ImGuiCol_TextDisabled));
    float seekWidth=width-108;
    ImGui::SetCursorPos(ImVec2(54,height-21)); ImGui::SetNextItemWidth(seekWidth);
    if(!view.current || seekTrack!=view.current->id) { seekDragging=false; seekTrack=view.current?view.current->id:""; }
    if(!seekDragging) seekPreview=(float)view.position;
    ImGui::BeginDisabled(!capabilities.seek || view.duration<=0 || view.state==Music::State::Loading || view.state==Music::State::Error);
    bool changed=VUI::SliderFloat("##music_seek",&seekPreview,0,(float)std::max(1.0,view.duration),"%.1f",ImGuiSliderFlags_NoInput);
    if(ImGui::IsItemActive()) seekDragging=true;
    if((seekDragging && ImGui::IsItemDeactivatedAfterEdit()) || (changed && !ImGui::IsItemActive())) { player->Seek(seekPreview); seekDragging=false; }
    else if(seekDragging && !ImGui::IsItemActive()) seekDragging=false;
    ImGui::EndDisabled();
    ClippedText(ImVec2(p.x+10,p.y+height-24),42,Time(seekDragging?seekPreview:view.position).c_str(),VUI::Color(ImGuiCol_TextDisabled));
    ClippedText(ImVec2(p.x+width-48,p.y+height-24),40,Time(view.duration).c_str(),VUI::Color(ImGuiCol_TextDisabled));
    ImGui::End(); ImGui::PopStyleVar(2);
}
void Shutdown() { Save(); player.reset(); artwork.Reset(); artworkTrack.reset(); device.Reset(); filteredLibrary.reset(); filtered.clear(); libraryOpen=seekDragging=false; }
}
