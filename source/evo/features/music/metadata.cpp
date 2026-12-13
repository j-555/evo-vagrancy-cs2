#include "source.h"
#include <Windows.h>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <span>

namespace Music {
namespace {
using Bytes = std::vector<unsigned char>;
using View = std::span<const unsigned char>;
constexpr std::size_t limit = 16 * 1024 * 1024;
std::wstring Wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring out(n, 0);
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
    return out;
}
std::string Narrow(const std::wstring& s) {
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, 0);
    if (n) WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n, nullptr, nullptr);
    return out;
}
std::string Clean(std::string s) {
    for (char& c : s) if ((unsigned char)c < 32) c = ' ';
    const auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
std::uint32_t BE(View b) { std::uint32_t n=0; for (auto c:b) n=(n<<8)|c; return n; }
std::uint32_t LE(View b) { std::uint32_t n=0; for (std::size_t i=b.size();i>0;--i) n=(n<<8)|b[i-1]; return n; }
std::uint32_t Sync(View b) { std::uint32_t n=0; for(auto c:b) { if(c&128) return 0; n=(n<<7)|c; } return n; }
bool Eq(View b,const char* s,std::size_t n) { return b.size()>=n && std::memcmp(b.data(),s,n)==0; }
struct File {
    std::ifstream in;
    std::uint64_t size=0, budget=64*1024*1024;
    explicit File(const std::filesystem::path& p):in(p,std::ios::binary) {
        if(in) { in.seekg(0,std::ios::end); auto n=in.tellg(); if(n>=0) size=(std::uint64_t)n; }
    }
    Bytes Read(std::uint64_t pos,std::uint64_t n) {
        if(n>limit || n>budget || pos>size || n>size-pos) return {};
        budget-=n; Bytes b((std::size_t)n); in.clear(); in.seekg((std::streamoff)pos);
        if(n && !in.read((char*)b.data(),(std::streamsize)n)) return {}; return b;
    }
};
std::string Text(View b,int enc) {
    if(enc==1 || enc==2) {
        bool little=enc==1;
        if(b.size()>=2 && b[0]==0xff && b[1]==0xfe) { little=true; b=b.subspan(2); }
        else if(b.size()>=2 && b[0]==0xfe && b[1]==0xff) { little=false; b=b.subspan(2); }
        std::wstring w;
        for(std::size_t i=0;i+1<b.size();i+=2) {
            wchar_t c=little?(b[i]|(b[i+1]<<8)):((b[i]<<8)|b[i+1]);
            if(!c) break; w.push_back(c);
        }
        return Clean(Narrow(w));
    }
    auto end=std::find(b.begin(),b.end(),0); b=b.first(end-b.begin());
    if(enc==0) { std::wstring w; for(auto c:b) w.push_back(c); return Clean(Narrow(w)); }
    return Clean(std::string((const char*)b.data(),b.size()));
}
void Cover(Track& t,View b,bool want) { if(want && t.cover.empty() && !b.empty() && b.size()<=limit) t.cover.assign(b.begin(),b.end()); }
std::size_t Terminator(View b,int enc) {
    const std::size_t step=(enc==1 || enc==2)?2:1;
    for(std::size_t i=0;i+step<=b.size();i+=step) if(b[i]==0 && (step==1 || b[i+1]==0)) return i+step;
    return b.size();
}
Bytes Unsync(View b) { Bytes out; out.reserve(b.size()); for(std::size_t i=0;i<b.size();++i) { out.push_back(b[i]); if(b[i]==255 && i+1<b.size() && b[i+1]==0) ++i; } return out; }
void ID3(View input,Track& t,bool want) {
    if(!Eq(input,"ID3",3) || input.size()<10) return;
    int version=input[3]; if(version<2 || version>4) return;
    auto n=Sync(input.subspan(6,4)); if(n>input.size()-10) return;
    View b=input.subspan(10,n); Bytes decoded;
    if(version<4 && (input[5]&128)) { decoded=Unsync(b); b=decoded; }
    if(input[5]&64) {
        if(version==2 || b.size()<4) return;
        auto skip=version==4?Sync(b.first(4)):BE(b.first(4))+4;
        if(skip>b.size() || skip<4) return; b=b.subspan(skip);
    }
    const std::size_t header=version==2?6:10;
    for(std::size_t p=0;p+header<=b.size();) {
        View frame=b.subspan(p); if(!frame[0]) break;
        auto size=version==2?BE(frame.subspan(3,3)):version==4?Sync(frame.subspan(4,4)):BE(frame.subspan(4,4));
        if(size>b.size()-p-header) break;
        View data=frame.subspan(header,size); p+=header+size;
        if(data.empty()) continue;
        if(version==3 && (frame[9]&0xc0)) continue; // compressed/encrypted
        if(version==4 && (frame[9]&0x0c)) continue;
        Bytes payload;
        if(version==4 && ((input[5]&128) || (frame[9]&2))) { payload=Unsync(data); data=payload; }
        if(version==3 && (frame[9]&32)) { if(data.empty()) continue; data=data.subspan(1); }
        if(version==4 && (frame[9]&64)) { if(data.empty()) continue; data=data.subspan(1); }
        if(version==4 && (frame[9]&1)) { if(data.size()<4) continue; data=data.subspan(4); }
        if(data.empty()) continue;
        if(Eq(frame,"TIT2",4) || (version==2 && Eq(frame,"TT2",3))) t.title=Text(data.subspan(1),data[0]);
        else if(Eq(frame,"TPE1",4) || (version==2 && Eq(frame,"TP1",3))) t.artist=Text(data.subspan(1),data[0]);
        else if(Eq(frame,"TALB",4) || (version==2 && Eq(frame,"TAL",3))) t.album=Text(data.subspan(1),data[0]);
        else if(want && (Eq(frame,"APIC",4) || (version==2 && Eq(frame,"PIC",3)))) {
            int enc=data[0]; data=data.subspan(1);
            auto skip=version==2?3:Terminator(data,0);
            if(skip>=data.size()) continue; data=data.subspan(skip+1); // picture type
            data=data.subspan(Terminator(data,enc)); Cover(t,data,want);
        }
    }
}
void Picture(View b,Track& t,bool want) {
    if(b.size()<8) return; auto mime=BE(b.subspan(4,4)); b=b.subspan(8);
    if(mime>b.size()) return; b=b.subspan(mime);
    if(b.size()<4) return; auto desc=BE(b.first(4)); b=b.subspan(4);
    if(desc>b.size()) return; b=b.subspan(desc);
    if(b.size()<20) return; auto size=BE(b.subspan(16,4)); b=b.subspan(20);
    if(size<=b.size()) Cover(t,b.first(size),want);
}
Bytes Base64(const std::string& s) {
    Bytes out; std::uint32_t bits=0; int count=0;
    for(unsigned char c:s) {
        if(c=='=') break; int n=c>='A'&&c<='Z'?c-'A':c>='a'&&c<='z'?c-'a'+26:c>='0'&&c<='9'?c-'0'+52:c=='+'?62:c=='/'?63:-1;
        if(n<0) continue; bits=(bits<<6)|n; count+=6;
        if(count>=8) { count-=8; out.push_back((unsigned char)(bits>>count)); }
    }
    return out;
}
void Comments(View b,Track& t,bool want) {
    if(b.size()<4) return; auto vendor=LE(b.first(4)); b=b.subspan(4);
    if(vendor>b.size()) return; b=b.subspan(vendor);
    if(b.size()<4) return; auto count=LE(b.first(4)); b=b.subspan(4);
    for(std::uint32_t i=0;i<count && b.size()>=4;++i) {
        auto n=LE(b.first(4)); b=b.subspan(4); if(n>b.size()) return;
        std::string s((const char*)b.data(),n); b=b.subspan(n); auto eq=s.find('='); if(eq==s.npos) continue;
        auto key=Fold(s.substr(0,eq)),val=s.substr(eq+1);
        if(key=="title") t.title=Clean(val); else if(key=="artist") { if(t.artist.empty()) t.artist=Clean(val); }
        else if(key=="album") t.album=Clean(val);
        else if(want && key=="metadata_block_picture") Picture(Base64(val),t,want);
        else if(want && key=="coverart") Cover(t,Base64(val),want);
    }
}
void Flac(File& f,std::uint64_t p,Track& t,bool want) {
    p+=4;
    for(int i=0;i<1024;++i) {
        auto h=f.Read(p,4); if(h.size()!=4) break; auto n=BE(View(h).subspan(1,3));
        auto type=h[0]&127;
        if(type==4 || (want && type==6)) { auto b=f.Read(p+4,n); if(type==4) Comments(b,t,want); else Picture(b,t,want); }
        p+=4+n; if(h[0]&128) break;
    }
}
void Ogg(File& f,Track& t,bool want) {
    Bytes packet; std::uint64_t p=0; std::uint32_t serial=0;
    for(int page=0;page<4096 && p<limit;++page) {
        auto h=f.Read(p,27); if(h.size()!=27 || !Eq(h,"OggS",4)) break;
        auto id=LE(View(h).subspan(14,4)); if(page==0) serial=id;
        auto laces=f.Read(p+27,h[26]); std::size_t total=0; for(auto n:laces) total+=n;
        auto data=f.Read(p+27+laces.size(),total); if(data.size()!=total) break;
        p+=27+laces.size()+total; if(id!=serial) continue;
        std::size_t offset=0;
        for(auto n:laces) {
            if(packet.size()+n>limit) return;
            packet.insert(packet.end(),data.begin()+offset,data.begin()+offset+n); offset+=n;
            if(n<255) {
                if(packet.size()>=7 && packet[0]==3 && Eq(View(packet).subspan(1),"vorbis",6)) { Comments(View(packet).subspan(7),t,want); return; }
                packet.clear();
            }
        }
    }
}
void Mp4(File& f,std::uint64_t start,std::uint64_t end,Track& t,bool want,int depth=0,std::string key={}) {
    if(depth>8) return;
    for(auto p=start;p+8<=end;) {
        auto h=f.Read(p,8); if(h.size()!=8) return; std::uint64_t n=BE(View(h).first(4)),head=8;
        if(n==1) { auto x=f.Read(p+8,8); if(x.size()!=8) return; n=((std::uint64_t)BE(View(x).first(4))<<32)|BE(View(x).subspan(4)); head=16; }
        if(!n) n=end-p; if(n<head || n>end-p) return;
        std::string type((char*)h.data()+4,4);
        if(type=="moov" || type=="udta" || type=="ilst") Mp4(f,p+head,p+n,t,want,depth+1);
        else if(type=="meta" && n>=head+4) Mp4(f,p+head+4,p+n,t,want,depth+1);
        else if(type==std::string("\xa9" "nam",4) || type==std::string("\xa9" "ART",4) || type=="aART" || type==std::string("\xa9" "alb",4) || (want && type=="covr")) Mp4(f,p+head,p+n,t,want,depth+1,type);
        else if(type=="data" && n>=head+8 && !key.empty()) {
            auto b=f.Read(p+head+8,n-head-8);
            if(key=="covr") Cover(t,b,want);
            else { auto text=Text(b,3); if(key==std::string("\xa9" "nam",4)) t.title=text; else if(key==std::string("\xa9" "alb",4)) t.album=text; else if(t.artist.empty()) t.artist=text; }
        }
        p+=n;
    }
}
void Wav(File& f,Track& t,bool want) {
    for(std::uint64_t p=12;p+8<=f.size;) {
        auto h=f.Read(p,8); if(h.size()!=8) break; auto n=LE(View(h).subspan(4)); if(n>f.size-p-8) break;
        if(Eq(h,"id3 ",4) || Eq(h,"ID3 ",4)) ID3(f.Read(p+8,n),t,want);
        else if(Eq(h,"LIST",4)) {
            auto data=f.Read(p+8,n); View b=data;
            if(Eq(b,"INFO",4)) for(std::size_t i=4;i+8<=b.size();) {
                auto chunk=b.subspan(i); auto len=LE(chunk.subspan(4,4)); if(len>b.size()-i-8) break;
                auto text=Text(chunk.subspan(8,len),0);
                if(Eq(chunk,"INAM",4)) t.title=text; else if(Eq(chunk,"IART",4)) t.artist=text; else if(Eq(chunk,"IPRD",4)) t.album=text;
                i+=8+len+(len&1);
            }
        }
        p+=8+(std::uint64_t)n+(n&1);
    }
}
}
std::string Utf8(const std::filesystem::path& p) { return Narrow(p.wstring()); }
std::filesystem::path Path(const std::string& s) { return std::filesystem::path(Wide(s)); }
std::string Fold(const std::string& s) {
    auto w=Wide(s); int n=LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_LOWERCASE,w.data(),(int)w.size(),nullptr,0,nullptr,nullptr,0);
    std::wstring out(n,0); if(n) LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_LOWERCASE,w.data(),(int)w.size(),out.data(),n,nullptr,nullptr,0);
    return Narrow(out);
}
bool Matches(const Track& t,const std::string& query) { auto q=Fold(query); return q.empty() || Fold(t.title).find(q)!=std::string::npos || Fold(t.artist).find(q)!=std::string::npos || Fold(t.album).find(q)!=std::string::npos; }
bool IsAudioFile(const std::filesystem::path& p) { auto e=Fold(Utf8(p.extension())); return e==".mp3" || e==".flac" || e==".m4a" || e==".ogg" || e==".wav"; }
Track ReadMetadata(const std::filesystem::path& p,bool want) {
    Track t; t.id=Utf8(p); File f(p); auto h=f.Read(0,std::min<std::uint64_t>(12,f.size)); std::uint64_t offset=0;
    if(Eq(h,"ID3",3) && h.size()>=10) { auto n=Sync(View(h).subspan(6,4)); ID3(f.Read(0,10+(std::uint64_t)n),t,want); offset=10+(std::uint64_t)n; h=f.Read(offset,std::min<std::uint64_t>(12,offset<=f.size?f.size-offset:0)); }
    if(Eq(h,"fLaC",4)) Flac(f,offset,t,want);
    else if(Eq(h,"OggS",4)) Ogg(f,t,want);
    else if(Eq(h,"RIFF",4) && h.size()>=12 && Eq(View(h).subspan(8),"WAVE",4)) Wav(f,t,want);
    else if(Fold(Utf8(p.extension()))==".m4a") Mp4(f,0,f.size,t,want);
    if(f.size>=128) { auto v1=f.Read(f.size-128,128); if(Eq(v1,"TAG",3)) { if(t.title.empty()) t.title=Text(View(v1).subspan(3,30),0); if(t.artist.empty()) t.artist=Text(View(v1).subspan(33,30),0); if(t.album.empty()) t.album=Text(View(v1).subspan(63,30),0); } }
    if(t.title.empty()) t.title=Utf8(p.stem());
    return t;
}
}
