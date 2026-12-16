#pragma once

#include "CellState.h"
#include "Core/Containers/Array.h"
#include "Core/Containers/Map.h"
#include "Core/Containers/StaticArray.h"
#include "Dev/Debug/Performance/MemoryUsage.h"
#include "WorldCoordinates.h"
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <unordered_set>

namespace pixel {
class WorldMap;
class WorldSnapshot;

struct WorldMapView {
    uint32_t Width = 0, Height = 0;
    CellCoord Origin;
    const WorldMap *Map = nullptr;
    const WorldSnapshot *Snapshot = nullptr;

    size_t CellCount() const { return size_t(Width) * Height; }
    bool IsValid() const { return (Map != nullptr || Snapshot != nullptr) && Width && Height; }
    std::optional<CellState> TryAtLocal(uint32_t x, uint32_t y) const;
    CellState AtLocal(uint32_t x, uint32_t y) const;
    CellState AtIndex(size_t index) const;
    CellTypeId MaterialAtIndex(size_t index) const;
    std::optional<memory::ChunkedGrid<ForceVector>::ConstRow> TryForceRow(CellCoord begin, uint32_t count) const;
    uint64_t RegionVersion(int64_t x, int64_t y) const;
    uint64_t Identity() const;
};

struct alignas(2) PackedDirection {
    int8_t X = 0, Y = 1;
};

struct MaterialMove {
    CellCoord Source, Destination;
    CellTypeId Type = CellTypeId::Dirt;
};

struct MaterialChange {
    CellCoord Cell;
    CellTypeId Before, After;
};

// Layout belongs to the shared field container. Each column has page-aligned
// storage; a quadtree leaf addresses exactly one contiguous storage tile.
struct alignas(memory::TileAlignment) ChunkPayload {
    memory::ChunkedGrid<CellTypeId> Materials{storage::ChunkEdge, storage::ChunkEdge};
    memory::ChunkedGrid<PackedDirection> Directions{storage::ChunkEdge, storage::ChunkEdge};
    memory::ChunkedGrid<ForceVector> BaseForces{storage::ChunkEdge, storage::ChunkEdge};
};
static_assert(decltype(ChunkPayload::Materials)::TileSize == storage::RegionEdge);

class WorldChunk {
  public:
    explicit WorldChunk(CellCoord coordinate);
    WorldChunk(const WorldChunk &) = default;
    WorldChunk &operator=(const WorldChunk &) = default;
    void ShareFrom(const WorldChunk &source);
    CellCoord Coordinate;
    bool Dirty = false;
    uint64_t Revision = 1;
    axiom::StaticArray<uint64_t, storage::RegionsPerChunk> RegionVersions{};
    axiom::StaticArray<uint64_t, storage::RegionsPerChunk> MaterialVersions{}, DirectionVersions{}, ForceVersions{};
    axiom::StaticArray<uint32_t, storage::RegionsPerChunk> MaterialCounts{};
    axiom::StaticArray<uint8_t, storage::RegionsPerChunk> Active{};

    ChunkPayload &Data();
    const ChunkPayload &Data() const { return *Payload; }
    const void *StorageIdentity() const { return Payload.get(); }
    bool SharesStorage() const { return Payload.use_count() > 1; }
    performance::MemoryUsage GetMemoryUsage() const;
    void Initialize(std::optional<int64_t> surface);
    void Recount();

  private:
    std::shared_ptr<ChunkPayload> Payload;
    uint64_t Generation = 0;
};

class WorldMap {
  public:
    WorldMap(uint32_t width, uint32_t height);
    WorldMap();
    WorldMap(const WorldMap &) = delete;
    void ShareFrom(const WorldMap &source);
    performance::MemoryUsage UniqueStorage(std::unordered_set<const void *> &seen) const;
    // The world reserves all affected copies before the first material changes.
    void SetWriteReservation(std::function<void(uint64_t, std::span<const CellCoord>)> reserve) { ReserveWrite = std::move(reserve); }
    void PrepareWrite(WorldRect bounds);
    WorldMap &operator=(const WorldMap &) = delete;
    ~WorldMap();

    bool IsFinite() const { return Finite; }
    WorldRect Bounds() const { return Extent; }
    bool Contains(CellCoord cell) const;
    WorldMapView View(WorldRect bounds) const { return {bounds.Width, bounds.Height, {bounds.X, bounds.Y}, this}; }
    WorldMapView Read() const { return View(Extent); }
    std::optional<CellState> TryGet(CellCoord cell) const;
    std::optional<CellTypeId> TryGetMaterial(CellCoord cell) const;
    CellState Get(CellCoord cell) const;
    ForceVector GetForce(CellCoord cell) const;
    void Set(CellCoord coordinate, CellState cell);
    void SetMaterial(CellCoord coordinate, CellTypeId type);
    void CommitMaterialMoves(std::span<const MaterialMove> moves, std::span<const MaterialChange> changes = {});
    void SetForce(CellCoord coordinate, ForceVector force);
    void Fill(WorldRect region, CellState cell);
    void FillForce(WorldRect region, ForceVector force);
    void FillDirection(WorldRect region, ForceDirection direction);
    void Invalidate(WorldRect region);
    void Wake(WorldRect region);
    void WakeNeighbours(CellCoord cell);
    void Clear();
    void ResetInfinite() {
        Clear();
        Finite = false;
        Extent = {0, 0, storage::DefaultWindowEdge, storage::DefaultWindowEdge};
    }
    void GenerateTerrain(int64_t surface);
    uint64_t RegionVersion(CellCoord cell) const;
    uint64_t MaterialVersion(CellCoord cell) const;
    void ForEachRegion(WorldRect bounds, const std::function<void(WorldRect, uint64_t)> &visitor) const;
    axiom::Array<WorldRect> TakeActiveRegions(WorldRect bounds, WorldRect dynamicForces = {});
    memory::ChunkedGrid<CellTypeId>::ConstRow MaterialRow(CellCoord begin, uint32_t count) const;
    memory::ChunkedGrid<ForceVector>::ConstRow ForceRow(CellCoord begin, uint32_t count) const;

    WorldChunk *FindChunk(CellCoord chunk);
    const WorldChunk *FindChunk(CellCoord chunk) const;
    void Insert(std::unique_ptr<WorldChunk> chunk);
    std::unique_ptr<WorldChunk> Remove(CellCoord chunk);
    axiom::Array<CellCoord> ChunkCoordinates() const;
    size_t ChunkCount() const { return Chunks.size(); }
    uint64_t GetIdentity() const { return Identity; }
    uint64_t GetVersion() const { return Version; }
    uint64_t GetResidencyVersion() const { return ResidencyVersion; }
    performance::MemoryUsage GetMemoryUsage() const;
    performance::MemoryUsage GetForceMemoryUsage() const;
    static uint64_t ChunkIndexReservation();

  private:
    struct Node;
    std::unique_ptr<Node> Root;
    axiom::Map<CellCoord, std::unique_ptr<WorldChunk>, CellCoordLess> Chunks;
    WorldRect Extent;
    bool Finite = false;
    uint64_t Version = 1;
    uint64_t ResidencyVersion = 1;
    uint64_t Identity = 0;
    std::function<void(uint64_t, std::span<const CellCoord>)> ReserveWrite;
    void PrepareChunks(std::span<const CellCoord> coordinates);
    static size_t Index(CellCoord cell);
    static size_t RegionIndex(CellCoord cell);
    void Changed(WorldChunk &chunk, CellCoord cell, bool material);
    void RebuildIndex();
    void RequireResident(WorldRect region) const;
};

class WorldSnapshot {
  public:
    explicit WorldSnapshot(uint32_t width = 0, uint32_t height = 0) : Extent{0, 0, width, height} {}
    void Update(const WorldMap &map, WorldRect bounds);
    WorldMapView Read() const { return {Extent.Width, Extent.Height, {Extent.X, Extent.Y}, nullptr, this}; }
    std::optional<CellState> TryGet(CellCoord cell) const;
    uint64_t RegionVersion(CellCoord cell) const;
    performance::MemoryUsage GetMemoryUsage() const;
    uint64_t GetMapIdentity() const { return MapIdentity; }

  private:
    struct Region {
        uint64_t Version = 0;
        memory::ChunkedGrid<CellState> Cells;
    };
    WorldRect Extent;
    uint64_t MapIdentity = 0;
    std::optional<WorldRect> MapExtent;
    axiom::Map<CellCoord, Region, CellCoordLess> Regions;
};
} // namespace pixel
