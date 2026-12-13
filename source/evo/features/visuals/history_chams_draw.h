#pragma once
#include "../aimbot/lagcomp.h"
#include "chams_draw.h"
#include <array>
#include <cstring>
#include <memory>
#include <vector>
namespace Chams::History {
    struct Matrix {float value[3][4]{};};
    inline Matrix ToMatrix(const LagComp::Transform& t) {
        const float x=t.rotation[0],y=t.rotation[1],z=t.rotation[2],w=t.rotation[3],s=t.scale;
        return {{{s*(1-2*y*y-2*z*z),s*(2*x*y-2*z*w),s*(2*x*z+2*y*w),t.position.x},
            {s*(2*x*y+2*z*w),s*(1-2*x*x-2*z*z),s*(2*y*z-2*x*w),t.position.y},
            {s*(2*x*z-2*y*w),s*(2*y*z+2*x*w),s*(1-2*x*x-2*y*y),t.position.z}}};
    }
    struct SceneState {Matrix transform;Matrix* bones=nullptr;int count=0;};
    // the native upload worker reads these after DrawArray returns. Keep the
    // entire packet alive through HistoryUploadBoundary, never a stack pose.
    struct Packet {
        struct alignas(16) Mesh {
            std::array<std::byte,0x70> descriptor{};
            std::array<std::byte,0x60> cache{};
            std::array<float,512> weights{};
        };
        alignas(16) std::array<std::byte,0x150> scene{};
        alignas(16) std::array<Matrix,256> bones{};
        alignas(16) std::array<std::byte,128*64> attributes{};
        std::vector<std::unique_ptr<Mesh>> meshes;
        std::vector<Detail::Primitive> primitives;
        template<class T> static void Put(std::byte* bytes,int offset,T value) {
            std::memcpy(bytes+offset,&value,sizeof(value));
        }
        void CopyScene(const void* source) {
            std::memcpy(scene.data(),source,scene.size());
            Put<void*>(scene.data(),0x108,nullptr);
            Put<int>(scene.data(),0x118,0);
            Put<unsigned>(scene.data(),0x11c,0xc0000040u);
            Put<void*>(scene.data(),0x120,attributes.data());
        }
        static void CopyMesh(Mesh& mesh,const void* descriptor,const void* cache,Detail::Primitive& primitive) {
            std::memcpy(mesh.descriptor.data(),descriptor,0x68);
            std::memcpy(mesh.cache.data(),cache,mesh.cache.size());
            Put<std::uint64_t>(mesh.descriptor.data(),0x40,~0ull);
            std::memset(mesh.descriptor.data()+0x48,0,0xc);
            Put<void*>(mesh.descriptor.data(),0x60,mesh.cache.data());
            Put<int>(mesh.cache.data(),0x10,-1);Put<int>(mesh.cache.data(),0x20,-1);
            Put<int>(mesh.cache.data(),0x28,0);
            Put<void*>(mesh.cache.data(),0x30,mesh.weights.data());
            Put<int>(mesh.cache.data(),0x38,int(mesh.weights.size()));
            Put<unsigned>(mesh.cache.data(),0x3c,0x40000000u);
            Put<void*>(mesh.cache.data(),0x48,nullptr);Put<void*>(mesh.cache.data(),0x50,nullptr);
            // bind the owned mesh; preserve every other primitive field.
            auto owned=mesh.descriptor.data();std::memcpy(&primitive,&owned,sizeof(owned));
        }
        bool Pose(const SceneState& live,const LagComp::Record& record) {
            if(live.count<1 || live.count>256 || record.renderBones.size()!=std::size_t(live.count)) return false;
            for(int i=0;i<live.count;++i) {
                if(!record.renderBones[i].Finite()) return false;
                bones[i]=ToMatrix(record.renderBones[i]);
            }
            auto root=live.transform;
            root.value[0][3]=record.origin.x;root.value[1][3]=record.origin.y;root.value[2][3]=record.origin.z;
            std::memcpy(scene.data()+0x30,&root,sizeof(root));
            auto data=bones.data();std::memcpy(scene.data()+0xd8,&data,sizeof(data));
            return true;
        }
    };
}
