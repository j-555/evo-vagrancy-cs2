#pragma once
#include "lagcomp.h"
#include <cstddef>
#include <limits>
namespace Aimbot::Cmd {
    struct Message {void* vtable=nullptr;std::uint32_t arenaBits=0,pad=0;std::uint64_t fields=0;};
    struct Buttons : Message {std::uint64_t value=0,changed=0,scroll=0;};
    struct Subtick : Message {
        std::uint64_t button=0;bool pressed=false;std::uint8_t padding[3]{};
        float when=0,forward=0,left=0,pitch=0,yaw=0;
    };
    struct Angles : Message {LagComp::Vec value;};
    struct Vector : Message {LagComp::Vec value;float w=0;};
    struct ClientInterp : Message {float fraction=0;};
    struct ServerInterp : Message {
        float fraction=0;int source=0,destination=0;
        void Pin(int tick) {fraction=0;source=tick;destination=tick+1;fields|=7;}
    };
    struct History : Message {
        Angles* angles=nullptr;ClientInterp* client=nullptr;
        ServerInterp* server0=nullptr;ServerInterp* server1=nullptr;ServerInterp* player=nullptr;
        Vector* shootPosition=nullptr;Vector* targetHead=nullptr;Vector* targetOrigin=nullptr;
        Angles* targetAngles=nullptr;
        int renderTick=0;float renderFraction=0;int playerTick=0;float playerFraction=0;
        int frame=0,target=0;
        LagComp::Vec ShotAngles(LagComp::Vec fallback) const {
            return (fields&1) && angles && angles->value.Finite()?angles->value:fallback;
        }
        LagComp::Vec ShotOrigin(LagComp::Vec fallback) const {
            return (fields&(1ull<<5)) && shootPosition && shootPosition->value.Finite()?shootPosition->value:fallback;
        }
    };
    template<class T> struct Repeated {
        std::uint64_t arena=0;int count=0,capacity=0;
        struct Container {int allocated=0,pad=0;T* entries[1];}* data=nullptr;
        T* Get(int i) const {
            return data && count>=0 && count<=capacity && capacity<=256 && i>=0 && i<count &&
                data->allocated>=count?data->entries[i]:nullptr;
        }
    };
    struct Base : Message {
        Repeated<Subtick> moves;
        void* crc=nullptr;Buttons* buttons=nullptr;Angles* angles=nullptr;void* notes=nullptr;
        int number=0,tick=0;float forward=0,side=0,up=0;
    };
    struct Proto : Message {
        Repeated<History> history;Base* base=nullptr;
        bool leftHand=false,bodyFx=false,headFx=false,killFx=false;
        int attack1=-1,attack2=-1;
    };
    struct UserCmd {
        void* vtable=nullptr;int sequence=0,pad=0;Proto proto;
        void* buttonVtable=nullptr;std::uint64_t buttons=0,changed=0,scroll=0;
        std::uint64_t reserved=0;double realtime=0;float time=0;bool predicted=false;
        std::uint8_t tail[3]{};int previousFlags=0,currentFlags=0;
        History* Attack() const {return (proto.fields&(1ull<<5))?proto.history.Get(proto.attack1):nullptr;}
        bool SetBacktrack(int tick) {
            auto h=Attack();
            // validate every required submessage BEFORE mutating anything.
            if(tick<0 || tick>std::numeric_limits<int>::max()-2 || !h || !h->client || !h->server0 || !h->server1 || h->server0==h->server1) return false;
            h->client->fraction=0;h->client->fields|=1;
            // the server collapses each info to its effective endpoints before
            // checking their combined span. Two fraction-zero infos collapse
            // to [tick,tick] and force its default-time fallback (ed858b).
            // fractions must be in [0,1): the receive sanitizer resets 1 to 0
            // before rewind. Use two adjacent, canonical zero-fraction infos;
            // client fraction zero still selects the historical tick exactly.
            h->server0->Pin(tick);h->server1->Pin(tick+1);
            h->fields|=(1ull<<1)|(1ull<<2)|(1ull<<3);
            return true;
        }
    };
    static_assert(sizeof(Message)==0x18);
    static_assert(sizeof(Buttons)==0x30 && sizeof(Subtick)==0x38);
    static_assert(offsetof(Subtick,when)==0x24 && offsetof(Subtick,yaw)==0x34);
    static_assert(sizeof(History)==0x78);
    static_assert(sizeof(Proto)==0x48);
    static_assert(sizeof(UserCmd)==0x98);
    static_assert(offsetof(Proto,base)==0x30 && offsetof(Proto,attack1)==0x3c);
}
