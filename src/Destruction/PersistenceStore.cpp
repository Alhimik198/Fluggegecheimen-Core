#include "Destruction/PersistenceStore.h"

#include "Destruction/DestructionController.h"
#include "Destruction/GearDamage.h"

namespace Fluggegecheimen
{
    namespace
    {
        #ifdef FG_FULL
        inline constexpr std::uint32_t kUniqueId = 'SKFR';
#else
        inline constexpr std::uint32_t kUniqueId = 'FGCR';
#endif
        inline constexpr std::uint32_t kRecordDestroyed = 'DBRK';
        inline constexpr std::uint32_t kFormatVersion = 1;
        inline constexpr std::uint32_t kRecordBranches = 'BRCH';
        inline constexpr std::uint32_t kBranchVersion = 1;
        inline constexpr std::uint32_t kRecordDents = 'DENT';
        inline constexpr std::uint32_t kDentVersion = 1;
    }

    PersistenceStore& PersistenceStore::GetSingleton()
    {
        static PersistenceStore& instance = *new PersistenceStore();  // never destroyed: at exit the game and D3D are gone before our DLL
        return instance;
    }

    void PersistenceStore::RegisterSerializationCallbacks()
    {
        if (const auto* ser = SKSE::GetSerializationInterface()) {
            ser->SetUniqueID(kUniqueId);
            ser->SetSaveCallback(&PersistenceStore::OnSave);
            ser->SetLoadCallback(&PersistenceStore::OnLoad);
            ser->SetRevertCallback(&PersistenceStore::OnRevert);
            spdlog::info("PersistenceStore: registered SKSE serialization callbacks ('{}').", std::string_view(reinterpret_cast<const char*>(&kUniqueId), 4));
        } else {
            spdlog::warn("PersistenceStore: SKSE serialization interface unavailable.");
        }
    }

    void PersistenceStore::MarkDestroyed(const BrokenObjectRecord& record)
    {
        if (record.refFormID == 0) {
            return;
        }
        std::scoped_lock lock(mutex_);
        records_[record.refFormID] = record;
    }

    bool PersistenceStore::IsDestroyed(RE::FormID refFormID) const
    {
        std::scoped_lock lock(mutex_);
        return records_.find(refFormID) != records_.end();
    }

    std::vector<BrokenObjectRecord> PersistenceStore::GetAllRecords() const
    {
        std::scoped_lock lock(mutex_);
        std::vector<BrokenObjectRecord> out;
        out.reserve(records_.size());
        for (const auto& [id, rec] : records_) {
            out.push_back(rec);
        }
        return out;
    }

    std::size_t PersistenceStore::Count() const
    {
        std::scoped_lock lock(mutex_);
        return records_.size();
    }

    std::vector<RE::FormID> PersistenceStore::CollectExpiredRespawns(float currentDays, float respawnDays)
    {
        std::vector<RE::FormID> expired;
        if (respawnDays <= 0.0f) {
            return expired;
        }
        std::scoped_lock lock(mutex_);
        for (auto it = records_.begin(); it != records_.end();) {
            // The record is removed only once the object was really brought back (RemoveRecord): a ref in an
            // unloaded cell can't be looked up now and would otherwise stay disabled for good.
            if ((currentDays - it->second.brokenGameDay) >= respawnDays) {
                expired.push_back(it->first);
            }
            ++it;
        }
        return expired;
    }

    void PersistenceStore::Clear()
    {
        std::scoped_lock lock(mutex_);
        records_.clear();
        branches_.clear();
    }

    void PersistenceStore::SetBranchRecord(const BranchRecord& record)
    {
        if (record.refFormID == 0) {
            return;
        }
        std::scoped_lock lock(mutex_);
        branches_[record.refFormID] = record;
    }

    void PersistenceStore::RemoveBranchRecord(RE::FormID refFormID)
    {
        std::scoped_lock lock(mutex_);
        branches_.erase(refFormID);
    }

    bool PersistenceStore::GetBranchRecord(RE::FormID refFormID, BranchRecord& out) const
    {
        std::scoped_lock lock(mutex_);
        if (const auto it = branches_.find(refFormID); it != branches_.end()) {
            out = it->second;
            return true;
        }
        return false;
    }

    std::vector<BranchRecord> PersistenceStore::GetAllBranchRecords() const
    {
        std::scoped_lock lock(mutex_);
        std::vector<BranchRecord> out;
        out.reserve(branches_.size());
        for (const auto& [id, rec] : branches_) {
            out.push_back(rec);
        }
        return out;
    }

    void PersistenceStore::RemoveRecord(RE::FormID refFormID)
    {
        std::scoped_lock lock(mutex_);
        records_.erase(refFormID);
    }

    void PersistenceStore::OnSave(SKSE::SerializationInterface* a_intfc)
    {
        if (!a_intfc) {
            return;
        }
        const auto snapshot = GetSingleton().GetAllRecords();
        if (!a_intfc->OpenRecord(kRecordDestroyed, kFormatVersion)) {
            spdlog::error("PersistenceStore: failed to open save record.");
            return;
        }
        const std::uint32_t count = static_cast<std::uint32_t>(snapshot.size());
        a_intfc->WriteRecordData(&count, sizeof(count));
        for (const auto& rec : snapshot) {
            a_intfc->WriteRecordData(&rec.refFormID, sizeof(rec.refFormID));
            const auto kindRaw = static_cast<std::uint8_t>(rec.kind);
            a_intfc->WriteRecordData(&kindRaw, sizeof(kindRaw));
            a_intfc->WriteRecordData(&rec.brokenGameDay, sizeof(rec.brokenGameDay));
            const std::uint8_t stumpFlag = rec.hasStump ? 1 : 0;
            a_intfc->WriteRecordData(&stumpFlag, sizeof(stumpFlag));
            a_intfc->WriteRecordData(&rec.stumpCutZ, sizeof(rec.stumpCutZ));
            a_intfc->WriteRecordData(&rec.seed, sizeof(rec.seed));
        }
        spdlog::debug("PersistenceStore: saved {} broken object records.", count);

        const auto branches = GetSingleton().GetAllBranchRecords();
        if (!a_intfc->OpenRecord(kRecordBranches, kBranchVersion)) {
            spdlog::error("PersistenceStore: failed to open branch record.");
            return;
        }
        const std::uint32_t bcount = static_cast<std::uint32_t>(branches.size());
        a_intfc->WriteRecordData(&bcount, sizeof(bcount));
        for (const auto& rec : branches) {
            a_intfc->WriteRecordData(&rec.refFormID, sizeof(rec.refFormID));
            const auto kindRaw = static_cast<std::uint8_t>(rec.kind);
            a_intfc->WriteRecordData(&kindRaw, sizeof(kindRaw));
            a_intfc->WriteRecordData(&rec.meshSig, sizeof(rec.meshSig));
            a_intfc->WriteRecordData(&rec.pieceCount, sizeof(rec.pieceCount));
            const std::uint16_t n = static_cast<std::uint16_t>(rec.broken.size());
            a_intfc->WriteRecordData(&n, sizeof(n));
            if (n > 0) {
                a_intfc->WriteRecordData(rec.broken.data(), static_cast<std::uint32_t>(n * sizeof(std::uint16_t)));
            }
        }
        spdlog::info("PersistenceStore: saved {} broken records, {} trees with lost boughs.", count, bcount);
        GearDamage::GetSingleton().Save(a_intfc);
        const auto dents = DestructionController::GetSingleton().SnapshotDents();
        if (a_intfc->OpenRecord(kRecordDents, kDentVersion)) {
            const auto n = static_cast<std::uint32_t>(dents.size());
            a_intfc->WriteRecordData(&n, sizeof(n));
            for (const auto& [id, marks] : dents) {
                a_intfc->WriteRecordData(&id, sizeof(id));
                const auto m = static_cast<std::uint16_t>(std::min<std::size_t>(marks.size(), 64));
                a_intfc->WriteRecordData(&m, sizeof(m));
                for (std::uint16_t k = 0; k < m; ++k) {
                    const auto& d = marks[k];
                    const float f[7]{ d.point.x, d.point.y, d.point.z, d.dir.x, d.dir.y, d.dir.z, d.radius };
                    a_intfc->WriteRecordData(f, sizeof(f));
                }
            }
        }
    }

    void PersistenceStore::OnLoad(SKSE::SerializationInterface* a_intfc)
    {
        if (!a_intfc) {
            return;
        }
        auto& store = GetSingleton();
        store.Clear();

        std::uint32_t type = 0;
        std::uint32_t version = 0;
        std::uint32_t length = 0;
        while (a_intfc->GetNextRecordInfo(type, version, length)) {
            if (GearDamage::GetSingleton().Load(a_intfc, type, version)) {
                continue;
            }
            if (type == kRecordDents && version == kDentVersion) {
                std::uint32_t n = 0;
                std::vector<std::pair<RE::FormID, std::vector<DentMark>>> dents;
                if (a_intfc->ReadRecordData(&n, sizeof(n))) {
                    for (std::uint32_t i = 0; i < n; ++i) {
                        RE::FormID    id = 0;
                        std::uint16_t m = 0;
                        if (!a_intfc->ReadRecordData(&id, sizeof(id)) || !a_intfc->ReadRecordData(&m, sizeof(m))) {
                            break;
                        }
                        std::vector<DentMark> marks;
                        bool                  ok = true;
                        for (std::uint16_t k = 0; k < m; ++k) {
                            float f[7];
                            if (!a_intfc->ReadRecordData(f, sizeof(f))) {
                                ok = false;
                                break;
                            }
                            marks.push_back({ { f[0], f[1], f[2] }, { f[3], f[4], f[5] }, f[6] });
                        }
                        if (!ok) {
                            break;
                        }
                        RE::FormID nid = 0;
                        if (a_intfc->ResolveFormID(id, nid) && nid) {
                            dents.emplace_back(nid, std::move(marks));
                        }
                    }
                }
                DestructionController::GetSingleton().RestoreDents(std::move(dents));
                continue;
            }
            if (type == kRecordBranches && version == kBranchVersion) {
                std::uint32_t bcount = 0;
                if (!a_intfc->ReadRecordData(&bcount, sizeof(bcount))) {
                    continue;
                }
                for (std::uint32_t i = 0; i < bcount; ++i) {
                    BranchRecord rec{};
                    RE::FormID oldId = 0;
                    std::uint8_t kindRaw = 0;
                    std::uint16_t n = 0;
                    if (!a_intfc->ReadRecordData(&oldId, sizeof(oldId)) ||
                        !a_intfc->ReadRecordData(&kindRaw, sizeof(kindRaw)) ||
                        !a_intfc->ReadRecordData(&rec.meshSig, sizeof(rec.meshSig)) ||
                        !a_intfc->ReadRecordData(&rec.pieceCount, sizeof(rec.pieceCount)) ||
                        !a_intfc->ReadRecordData(&n, sizeof(n))) {
                        break;
                    }
                    rec.broken.resize(n);
                    if (n > 0 && !a_intfc->ReadRecordData(rec.broken.data(), static_cast<std::uint32_t>(n * sizeof(std::uint16_t)))) {
                        break;
                    }
                    rec.kind = static_cast<Geom::DestructibleKind>(kindRaw);
                    RE::FormID newId = 0;
                    if (a_intfc->ResolveFormID(oldId, newId) && newId != 0) {
                        rec.refFormID = newId;
                        store.SetBranchRecord(rec);
                    }
                }
                continue;
            }
            if (type != kRecordDestroyed || version != kFormatVersion) {
                continue;
            }
            std::uint32_t count = 0;
            if (!a_intfc->ReadRecordData(&count, sizeof(count))) {
                break;
            }
            for (std::uint32_t i = 0; i < count; ++i) {
                RE::FormID oldId = 0;
                std::uint8_t kindRaw = 0;
                float brokenDay = 0.0f;
                std::uint8_t stumpFlag = 0;
                float stumpZ = 0.0f;
                std::uint64_t seed = 0;

                if (!a_intfc->ReadRecordData(&oldId, sizeof(oldId)) ||
                    !a_intfc->ReadRecordData(&kindRaw, sizeof(kindRaw)) ||
                    !a_intfc->ReadRecordData(&brokenDay, sizeof(brokenDay)) ||
                    !a_intfc->ReadRecordData(&stumpFlag, sizeof(stumpFlag)) ||
                    !a_intfc->ReadRecordData(&stumpZ, sizeof(stumpZ)) ||
                    !a_intfc->ReadRecordData(&seed, sizeof(seed))) {
                    break;
                }

                RE::FormID newId = 0;
                if (a_intfc->ResolveFormID(oldId, newId) && newId != 0) {
                    BrokenObjectRecord rec{};
                    rec.refFormID = newId;
                    rec.kind = static_cast<Geom::DestructibleKind>(kindRaw);
                    rec.brokenGameDay = brokenDay;
                    rec.hasStump = (stumpFlag != 0);
                    rec.stumpCutZ = stumpZ;
                    rec.seed = seed;
                    store.MarkDestroyed(rec);
                }
            }
        }
        spdlog::info("PersistenceStore: loaded {} persistent broken records, {} trees with lost boughs.", store.Count(),
                     store.GetAllBranchRecords().size());
    }

    void PersistenceStore::OnRevert(SKSE::SerializationInterface*)
    {
        GetSingleton().Clear();
        DestructionController::GetSingleton().RestoreDents({});
        GearDamage::GetSingleton().Clear();
    }
}
