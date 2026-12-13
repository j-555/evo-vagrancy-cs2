#pragma once
#include "strafe.h"
#include "../aimbot/usercmd.h"
#include <array>
namespace Movement {
    using namespace Aimbot::Cmd;
    inline constexpr std::uint64_t Jump=1ull<<1;
    inline bool ValidMoves(const Repeated<Subtick>& moves) {
        return moves.count>=0 && moves.count<=32 && moves.capacity>=moves.count && moves.capacity<=256 &&
            (moves.data?(moves.data->allocated>=moves.count && moves.data->allocated<=moves.capacity):moves.count==0);
    }
    inline bool Walking(std::uint8_t actualMoveType,float water) {
        return actualMoveType==2 && std::isfinite(water) && water<0.5f;
    }
    inline bool CvarBool(const void* value) {
        return *static_cast<const std::uint8_t*>(value)!=0;
    }
    inline bool JumpPressed(const UserCmd& cmd,bool nativeAutoHop=false) {
        return (cmd.buttons&cmd.changed&Jump)!=0 || (cmd.scroll&Jump)!=0 ||
            (nativeAutoHop && (cmd.buttons&Jump)!=0);
    }
    inline LagComp::Vec TakeoffVelocity(LagComp::Vec velocity,float maxSpeed,bool bunnyhoppingEnabled,float scale) {
        // native PreventBunnyJumping clamps the full vector before air movement.
        // match its opening velocity for planning; this never changes pawn velocity.
        const float bound=maxSpeed*scale;
        const float speed=std::hypot(velocity.x,velocity.y,velocity.z);
        if(!bunnyhoppingEnabled && bound>0 && std::isfinite(bound) && speed>bound)
            velocity=velocity*(bound/speed);
        return velocity;
    }
    inline bool AnalogStep(const Subtick& step) {return (step.fields&(8|16|64))!=0;}
    class TailWriter {
        int command_=-1,prefix_=0,count_=0;
        std::array<Subtick*,strafe::capacity> pointers_{};
        std::array<Subtick,strafe::capacity> saved_{};
        std::array<Subtick*,32> native_{},published_{};
        bool Matches(const UserCmd& cmd) const {
            const auto& moves=cmd.proto.base->moves;
            if(command_!=cmd.sequence || !count_ || moves.count!=prefix_+count_) return false;
            for(int i=0;i<moves.count;++i) if(moves.Get(i)!=published_[i]) return false;
            for(int i=0;i<count_;++i) {
                const auto step=pointers_[i];const auto& was=saved_[i];
                if(step!=pointers_[i] || !step || (step->fields&127)!=(was.fields&127) || step->button!=was.button ||
                   step->pressed!=was.pressed || step->when!=was.when || step->forward!=was.forward ||
                   step->left!=was.left || step->pitch!=was.pitch || step->yaw!=was.yaw) return false;
            }
            return true;
        }
    public:
        void Reset() {command_=-1;count_=0;}
        int Prefix(const UserCmd& cmd) const {return Matches(cmd)?prefix_:cmd.proto.base->moves.count;}
        void Remove(UserCmd& cmd) {
            if(Matches(cmd)) {
                auto& moves=cmd.proto.base->moves;
                for(int i=0;i<prefix_;++i) moves.data->entries[i]=native_[i];
                for(int i=0;i<count_;++i) moves.data->entries[prefix_+i]=pointers_[i];
                moves.count=prefix_;
            }
            Reset();
        }
        template<class Create,class Append>
        bool Write(UserCmd& cmd,int prefix,const strafe::Plan& plan,Create create,Append append) {
            Remove(cmd);
            auto& moves=cmd.proto.base->moves;
            if(!ValidMoves(moves) || prefix<0 || prefix>moves.count || plan.count>32-std::size_t(prefix)) return false;
            float previousTime=0;
            for(int i=0;i<prefix;++i) {
                const auto s=moves.Get(i);if(!s) return false;
                const float when=s->fields&4?s->when:0;
                if(!std::isfinite(when) || when<previousTime || when>1) return false;
                previousTime=when;
            }
            const int previousCount=moves.count;
            std::array<Subtick*,32> staged{};
            // reserve every arena-owned message before editing any active message.
            // allocation failure can grow unused capacity, but never publishes a partial plan.
            for(std::size_t i=0;i<plan.count;++i) {
                const int slot=prefix+int(i);
                if(moves.data && slot<moves.data->allocated) staged[i]=moves.data->entries[slot];
                else {
                    auto step=create(moves.arena);
                    if(!step) {moves.count=previousCount;return false;}
                    moves.count=moves.data?moves.data->allocated:0;
                    staged[i]=append(&moves,step);moves.count=previousCount;
                }
                if(!staged[i]) return false;
                for(std::size_t j=0;j<i;++j) if(staged[i]==staged[j]) return false;
                for(int j=0;j<prefix;++j) if(staged[i]==moves.Get(j)) return false;
            }
            for(std::size_t i=0;i<plan.count;++i) {
                auto& step=*staged[i];step.fields=(1ull<<2)|(1ull<<6);
                step.button=0;step.pressed=false;step.when=plan.turns[i].when;
                step.forward=step.left=step.pitch=0;step.yaw=plan.turns[i].yaw_delta;
                pointers_[i]=staged[i];saved_[i]=step;
            }
            // interleave our analog events with native button events by time.
            // a late attack/release must not force the entire strafe plan late,
            // or leave the repeated message array out of chronological order.
            for(int i=0;i<prefix;++i) native_[i]=moves.Get(i);
            int output=0,nativeIndex=0;
            for(std::size_t i=0;i<plan.count;++i) {
                while(nativeIndex<prefix && (!(native_[nativeIndex]->fields&4) ||
                      native_[nativeIndex]->when<=staged[i]->when))
                    published_[output++]=native_[nativeIndex++];
                published_[output++]=staged[i];
            }
            while(nativeIndex<prefix) published_[output++]=native_[nativeIndex++];
            for(int i=0;i<output;++i) moves.data->entries[i]=published_[i];
            // repeated subtick moves have no presence bit. Base bit 0 is the
            // optional CRC string; setting it here would advertise absent data.
            moves.count=prefix+int(plan.count);
            command_=cmd.sequence;prefix_=prefix;count_=int(plan.count);
            return true;
        }
    };
}
