#pragma once

#include "Engine/RuntimeMeshBuilder.h"
#include "Geometry/RawMesh.h"

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace Fluggegecheimen
{
    // Visible wear on worn armour and shields: dents pressed into the mesh where blows land and small pieces
    // knocked out of it (they fly off as debris). The item stays on the actor.
    //  - skinned pieces (cuirass, gauntlets, boots, most helmets): a private copy of the skin partition whose
    //    vertices are moved and triangles dropped (technique of Procedural Armor Destruction by nozarashi001,
    //    GPL-3.0-or-later: private partition copy, own GPU buffers);
    //  - rigid pieces (shields, rigid helmet parts): the shape is replaced by a dented copy built by the engine.
    // The marks are kept per actor and item and pressed again when the actor's 3D is rebuilt.
    class GearVisuals
    {
    public:
        static GearVisuals& GetSingleton();

        // Main thread. The worn piece of armo nearest to hitWorld gets a dent there (strength 0..1); chips: knock a
        // small piece out and throw it. Returns false if the piece has no 3D that can be dented.
        bool Strike(RE::Actor* actor, RE::TESObjectARMO* armo, const Geom::Vec3& hitWorld, const Geom::Vec3& dirWorld,
                    float strength, bool chips);

        // Main thread: the point of armo nearest to probeWorld (to aim a blow), false if it has no readable 3D
        bool NearestPoint(RE::Actor* actor, RE::TESObjectARMO* armo, const Geom::Vec3& probeWorld, Geom::Vec3& outPoint, float& outDist);

        // Main thread: a random point on the piece (hits with no position, e.g. from the API)
        bool RandomPoint(RE::Actor* actor, RE::TESObjectARMO* armo, Geom::Vec3& outPoint);

        bool Repair(RE::FormID actor, RE::FormID armo);  // main thread: the piece looks whole again

        void Tick(float dt);  // main thread: presses the marks again on rebuilt 3D, lets go of unloaded actors
        void Clear();         // save load

        struct Mark
        {
            Geom::Vec3  center{};   // skinned: rest pose; rigid: the shape's own frame
            Geom::Vec3  dir{};      // direction of the blow, same frame
            float       radius{ 8.0f };
            float       depth{ 2.0f };
            float       hole{ 0.0f };  // radius of the knocked-out piece (0 = none)
            bool        rigid{ false };
            std::string shape;      // rigid: name of the shape it is on
        };

        // Saved with the game (PersistenceStore)
        struct SavedPiece
        {
            RE::FormID        actor{ 0 };
            RE::FormID        armo{ 0 };
            std::vector<Mark> marks;
        };
        std::vector<SavedPiece> Snapshot();
        void                    Restore(std::vector<SavedPiece>&& pieces);

    private:
        struct SkinGeo
        {
            RE::NiPointer<RE::BSGeometry>      geom;
            RE::NiPointer<RE::NiSkinInstance>  skin;
            RE::NiPointer<RE::NiSkinPartition> original;
            RE::NiPointer<RE::NiSkinPartition> ours;
            std::vector<Geom::Vec3>            rest;     // original vertex positions
            std::vector<std::uint8_t>          raw;      // current vertex bytes (all vertices)
            std::vector<std::vector<std::uint16_t>> tris;  // per partition, original triangles
            std::vector<std::vector<std::uint8_t>>  gone;  // per partition, dropped triangles
            std::uint32_t stride{ 0 };
            std::uint32_t posOff{ 0 };
            std::uint32_t normOff{ 0 };
            std::uint32_t skinOff{ 0 };
            std::uint32_t uvOff{ 0 };
            bool          f32{ true };
            bool          hasNormal{ false };
            bool          hasUV{ false };
            std::uint64_t looseTag{ 0 };  // material of the pieces knocked out of it
        };
        struct RigidGeo
        {
            RE::NiPointer<RE::BSGeometry> original;  // hidden while our copy is shown
            RE::NiPointer<RE::NiNode>     parent;
            Geom::RawMesh                 mesh;      // current (dented) mesh in the shape's frame
            Engine::BuiltShardVisual      shown;
            std::string                   name;
        };
        struct Piece
        {
            RE::FormID            actor{ 0 };
            RE::FormID            armo{ 0 };
            const RE::NiAVObject* root{ nullptr };  // the 3D the geos below belong to
            std::vector<SkinGeo>  skinned;
            std::vector<RigidGeo> rigid;
            std::vector<Mark>     marks;
            bool                  built{ false };
            bool                  told{ false };      // logged once what it is made of
            std::string           skipped;            // shapes that cannot be dented, and why
        };

        Piece* FindPiece(RE::FormID actor, RE::FormID armo);
        bool   Prepare(Piece& p, RE::Actor* actor, RE::TESObjectARMO* armo);
        void   Release(Piece& p);  // shows the originals again
        bool   ApplyMark(Piece& p, const Mark& m, RE::Actor* actor, bool chips, const Geom::Vec3& dirWorld);

        std::vector<Piece> pieces_;
        float              tickAcc_{ 0.0f };
        // partition copies taken off a shape: a frame being drawn may still use them, freed a few seconds later
        std::vector<std::pair<float, RE::NiPointer<RE::NiSkinPartition>>> retired_;
    };
}
