#pragma once
#include "../aimbot/lagcomp.h"

namespace Prediction {
    using LagComp::Vec;
    struct Hull {
        Vec mins{},maxs{};
        bool Valid() const {
            const auto size=maxs-mins;
            return mins.Finite() && maxs.Finite() && size.x>0 && size.y>0 && size.z>0 &&
                size.x<=128 && size.y<=128 && size.z<=128;
        }
    };
    struct Hit {
        bool valid=false,solid=false;
        float fraction=1;
        Vec end{},normal{};
        bool Valid() const {
            return valid && !solid && std::isfinite(fraction) && fraction>=0 && fraction<=1 &&
                end.Finite() && (fraction==1 || (normal.Finite() &&
                std::abs(normal.LengthSquared()-1)<.05f));
        }
    };
    struct State {Vec origin{},velocity{};bool grounded=false;};
    struct Parameters {
        float gravity=800,standable=.7f;
        bool Valid() const {return std::isfinite(gravity) && gravity>=0 && gravity<=4000 &&
            std::isfinite(standable) && standable>0 && standable<=1;}
    };
    enum class LandingStatus {unavailable,snapshot,cvars,ascending,invalid,blocked,noGround,late,contact,fault};
    struct LandingReport {
        LandingStatus status=LandingStatus::unavailable;
        float travel=-1,ground=-1;
        Vec origin{},velocity{};
    };
    // test native ground categorisation at actual command times. Extending the
    // diagonal trajectory downward by two units distorts its time fraction;
    // checking only physical contact misses the native ground snap instead.
    template<class Sweep> std::optional<float> Landing(State state,Hull hull,Parameters p,Sweep sweep,
                                                      LandingReport* report=nullptr) {
        LandingReport local;auto& out=report?*report:local;
        out.origin=state.origin;out.velocity=state.velocity;out.status=LandingStatus::invalid;
        if(state.grounded || !state.origin.Finite() || !state.velocity.Finite() ||
           !hull.Valid() || hull.maxs.z-hull.mins.z<=4 || !p.Valid()) return {};
        if(state.velocity.z>0) {out.status=LandingStatus::ascending;return {};}
        auto velocity=state.velocity;velocity.z-=p.gravity*LagComp::Interval*.5f;
        const auto hit=sweep(state.origin,state.origin+velocity*LagComp::Interval,hull);
        out.travel=hit.fraction;
        if(!hit.Valid()) return {};
        if(hit.fraction<1 && hit.normal.z<p.standable) {out.status=LandingStatus::blocked;return {};}
        auto groundHull=hull;groundHull.maxs.z-=4;
        auto groundedAt=[&](int fraction) {
            const float dt=LagComp::Interval*(fraction/64.f);
            auto origin=state.origin+state.velocity*dt;
            origin.z-=p.gravity*dt*dt*.5f;
            // the physical sweep has already established a standable blocker.
            // movement beyond that time is clipped to its contact point.
            if(fraction/64.f>=hit.fraction) origin=hit.end;
            const auto ground=sweep(origin+Vec{0,0,4},origin-Vec{0,0,2},groundHull);
            out.ground=ground.fraction;
            return ground.Valid() && ground.fraction<1 && ground.normal.z>=p.standable;
        };
        if(!groundedAt(63)) {
            out.status=groundedAt(64)?LandingStatus::late:LandingStatus::noGround;return {};
        }
        int low=1,high=63;
        while(low<high) {
            const int mid=(low+high)/2;
            if(groundedAt(mid)) high=mid;else low=mid+1;
        }
        // confirm the chosen point; all emitted edges use this same native time.
        if(!groundedAt(low)) {out.status=LandingStatus::noGround;return {};}
        out.status=LandingStatus::contact;return low/64.f;
    }
}
