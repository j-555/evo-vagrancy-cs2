#pragma once
#include "command_writer.h"
#include <cstdint>
namespace Movement::bhop {
    enum class Action {native,release,press};
    struct Frame {
        int command=-1,tick=-1;
        bool held=false,grounded=false;
        float penalty=0;
        double nativePress=-std::numeric_limits<double>::infinity();
    };
    class Controller {
        int command_=-1,lastTick_=-1;
        double lastAttempt_=-std::numeric_limits<double>::infinity(),beforeAttempt_=lastAttempt_;
    public:
        void Reset() {
            command_=lastTick_=-1;
            lastAttempt_=beforeAttempt_=-std::numeric_limits<double>::infinity();
        }
        template<class Publish> Action Run(const Frame& f,Publish publish) {
            if(f.command<0 || f.tick<0 || !std::isfinite(f.penalty) || f.penalty<0 || f.penalty>10 ||
               std::isnan(f.nativePress) || f.nativePress==std::numeric_limits<double>::infinity()) {
                Reset();return Action::native;
            }
            if(f.command<command_ || f.tick<lastTick_) Reset();
            // re-prediction replaces this command's decision from its original
            // checkpoint; it must not count our earlier write as another press.
            if(f.command!=command_) {beforeAttempt_=lastAttempt_;command_=f.command;}
            lastAttempt_=beforeAttempt_;lastTick_=f.tick;
            Action action=f.held?Action::release:Action::native;
            // gate against the engine's actual timestamp, including its fraction.
            // local publication only reserves an opening press until prediction
            // observes it. A forecast is not proof of a processed jump/contact.
            const double now=f.tick*double(LagComp::Interval);
            const double previous=std::max(lastAttempt_,f.nativePress);
            if(f.held && f.grounded && now-previous>f.penalty) action=Action::press;
            if(publish(action) && action==Action::press) lastAttempt_=now;
            return action;
        }
    };
    class PacketWriter {
        struct Edit {
            Subtick* step=nullptr;
            std::uint64_t button=0,fields=0,writtenButton=0,writtenFields=0;
            bool pressed=false,writtenPressed=false;
        };
        Base* base_=nullptr;int sequence_=-1,count_=0;
        std::array<std::uint64_t,3> native_{},protobuf_{};
        std::array<Edit,32> edits_{};
        std::uint64_t state_=0;
        bool Matches(const UserCmd& cmd) const {
            if(!base_ || base_!=cmd.proto.base || sequence_!=cmd.sequence || !base_->buttons ||
               !ValidMoves(base_->moves)) return false;
            const auto& b=*base_->buttons;
            const std::array<std::uint64_t,6> bits={cmd.buttons,cmd.changed,cmd.scroll,b.value,b.changed,b.scroll};
            for(int i=0;i<6;++i)
                if((bits[i]&Jump)!=((state_&(1ull<<(i%3)))?Jump:0)) return false;
            for(int i=0;i<count_;++i) {
                const auto& edit=edits_[i];bool present=false;
                for(int j=0;j<base_->moves.count;++j) present|=base_->moves.Get(j)==edit.step;
                if(!present || edit.step->button!=edit.writtenButton ||
                   (edit.step->fields&3)!=edit.writtenFields || edit.step->pressed!=edit.writtenPressed) return false;
            }
            return true;
        }
    public:
        void Reset() {base_=nullptr;sequence_=-1;count_=0;}
        void Remove(UserCmd& cmd) {
            if(Matches(cmd)) {
                auto restore=[](std::uint64_t& target,std::uint64_t bit){target=(target&~Jump)|bit;};
                restore(cmd.buttons,native_[0]);restore(cmd.changed,native_[1]);restore(cmd.scroll,native_[2]);
                auto& b=*base_->buttons;
                restore(b.value,protobuf_[0]);restore(b.changed,protobuf_[1]);restore(b.scroll,protobuf_[2]);
                for(int i=0;i<count_;++i) {
                    const auto& edit=edits_[i];edit.step->button=edit.button;edit.step->pressed=edit.pressed;
                    edit.step->fields=(edit.step->fields&~3ull)|edit.fields;
                }
            }
            Reset();
        }
        bool Write(UserCmd& cmd,Action action) {
            Remove(cmd);
            if(action==Action::native || !(cmd.buttons&Jump)) return true;
            auto base=cmd.proto.base;
            if(!base || !base->buttons || !ValidMoves(base->moves)) return false;
            // validate before touching any active message. No arena allocation,
            // event insertion or pointer-order changes are needed for bhop.
            for(int i=0;i<base->moves.count;++i) if(!base->moves.Get(i)) return false;
            base_=base;sequence_=cmd.sequence;count_=0;
            native_={cmd.buttons&Jump,cmd.changed&Jump,cmd.scroll&Jump};
            auto& b=*base->buttons;protobuf_={b.value&Jump,b.changed&Jump,b.scroll&Jump};
            // native scroll-press state 7 normalizes to an accepted opening
            // press for either prior held state, in both button paths. State 0
            // between attempts does not refresh jump's last-press timestamp.
            // unlike the old zero-time edge pair, this uses summary processing
            // and cannot exhaust the strafer's shared subtick message budget.
            state_=action==Action::press?7:0;
            auto set=[&](std::uint64_t& target,int index){target=(target&~Jump)|((state_&(1ull<<index))?Jump:0);};
            set(cmd.buttons,0);set(cmd.changed,1);set(cmd.scroll,2);
            set(b.value,0);set(b.changed,1);set(b.scroll,2);b.fields|=7;base->fields|=2;
            // retain every non-jump button and analog/mouse field; a late native
            // jump event must not re-press during a release/cooldown command.
            for(int i=0;i<base->moves.count;++i) {
                auto step=base->moves.Get(i);if(!(step->button&Jump)) continue;
                auto& edit=edits_[count_++];edit.step=step;edit.button=step->button;
                edit.fields=step->fields&3;edit.pressed=step->pressed;
                step->button&=~Jump;
                if(!step->button) {step->fields&=~3ull;step->pressed=false;}
                edit.writtenButton=step->button;edit.writtenFields=step->fields&3;edit.writtenPressed=step->pressed;
            }
            return true;
        }
    };
}
