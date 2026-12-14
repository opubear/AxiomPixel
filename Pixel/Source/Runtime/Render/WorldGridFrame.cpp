#include "Dev/Debug/Performance/FrameProfiler.h"
#include "WorldGridFrame.h"
#include "ItemFrame.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

void WorldGridFrame::SetRegion(std::array<int64_t, 2> origin, uint32_t width, uint32_t height) {
    if (!width || !height || size_t(width) > std::numeric_limits<size_t>::max() / height / sizeof(uint32_t))
        throw std::invalid_argument("render region requires representable positive dimensions");
    if (origin == CellOrigin && width == Width && height == Height)
        return;

    const bool shapeChanged = width != Width || height != Height;
    if (shapeChanged) {
        pixel::memory::PageBuffer<uint32_t> cells;
        cells.assign(size_t(width) * height, Grid2D::MissingCell);
        pixel::memory::PageBuffer<uint32_t> wind;
        wind.assign(size_t(width) * height, WindSolidTexel);
        cells.swap(CellStorage);
        wind.swap(WindStorage);
    } else {
        std::fill(CellStorage.begin(), CellStorage.end(), Grid2D::MissingCell);
        std::fill(WindStorage.begin(), WindStorage.end(), WindSolidTexel);
    }
    Width = width;
    Height = height;
    CellOrigin = origin;
    SourceVersions.clear();
    Versions.clear();
    WindVersions.clear();
    WindSourceVersions.clear();
    WindRegionActive.clear();
    Lights.Enabled = false;
    Lights.RegionVersions.clear();
    if (shapeChanged) std::vector<pixel::render::LightTexel>().swap(Lights.Texels);
}

bool WorldGridFrame::PrepareRegionVersions(uint64_t signature) {
    const size_t count = size_t(RegionColumns()) * RegionRows();
    const bool changed = Versions.size() != count || signature != AppearanceSignature;
    if (changed) {
        SourceVersions.assign(count, UINT64_MAX);
        if (Versions.size() != count)
            Versions.assign(count, 0);
        AppearanceSignature = signature;
    }
    return changed;
}

void WorldGridFrame::SetSourceRegionVersion(size_t index, uint64_t version, bool contentsChanged) {
    SourceVersions.at(index) = version;
    if (contentsChanged)
        Versions.at(index) = NextVersion++;
}

void WorldGridFrame::MarkWindRegionChanged(size_t index) {
    const size_t count = size_t(RegionColumns()) * RegionRows();
    if (WindVersions.size() != count)
        WindVersions.assign(count, 0);
    if (WindRegionActive.size() != count)
        WindRegionActive.assign(count, 0);
    WindVersions.at(index) = NextVersion++;
}

bool WorldGridFrame::PrepareWindRegionVersions(uint64_t revision) {
    const size_t count = size_t(RegionColumns()) * RegionRows();
    const bool changed = WindSourceVersions.size() != count || WindRevision != revision;
    if (changed) {
        WindSourceVersions.assign(count, UINT64_MAX);
        WindRevision = revision;
    }
    if (WindVersions.size() != count)
        WindVersions.assign(count, 0);
    if (WindRegionActive.size() != count)
        WindRegionActive.assign(count, 0);
    return changed;
}

pixel::performance::MemoryUsage WorldGridFrame::GetMemoryUsage() const {
    return pixel::performance::MeasureObject(*this, CellStorage, WindStorage, SourceVersions, Versions,
        WindVersions, WindSourceVersions, WindRegionActive, GardenDraws, ActorDraws, MonsterDraws,
        DecorationDraws, ItemDraws, Lights.Texels, Lights.RegionVersions);
}

void ValidateGridTextureCatalog(const GridTextureCatalog &catalog) {
    const auto maximum = std::numeric_limits<size_t>::max();
    if (!catalog.Width || !catalog.Height || !catalog.Layers || !catalog.CellsPerTile || catalog.CellsPerTile > 4096 || size_t(catalog.Width) > maximum / 4 / catalog.Height / catalog.Layers || catalog.Pixels.size() != size_t(catalog.Width) * catalog.Height * catalog.Layers * 4)
        throw std::invalid_argument("texture catalog requires equal-sized, tightly packed RGBA8 layers");
}
std::array<float, 2> LocalGridPixelOrigin(const WorldGridFrameView &frame) {
    std::array<float, 2> origin{};
    for (size_t axis = 0; axis < 2; ++axis) {
        const int64_t a = frame.View.WorldOriginCells[axis], b = frame.CellOrigin[axis];
        if ((b > 0 && a < INT64_MIN + b) || (b < 0 && a > INT64_MAX + b))
            throw std::invalid_argument("render region is too far from the camera reference");
        const int64_t difference = a - b;
        const double pixels = frame.View.OriginPixels[axis] + double(difference) * frame.View.CellSizePixels[axis];
        if (!std::isfinite(pixels) || pixels < INT32_MIN || pixels > INT32_MAX)
            throw std::invalid_argument("render region is too far from the camera reference");
        origin[axis] = float(pixels);
    }
    return origin;
}
void ValidateWorldGridFrame(const WorldGridFrameView &frame, uint32_t layers, uint32_t width, uint32_t height) {
    PIXEL_PROFILE_SCOPE(Validation);
    if (!frame.Width || !frame.Height || frame.Cells.size() != size_t(frame.Width) * frame.Height || !layers || !width || !height)
        throw std::invalid_argument("grid frame requires a complete region and a drawable viewport");
    if (!pixel::IsValidLogicalPixelSize(frame.View.CellSizePixels))
        throw std::invalid_argument("logical pixel must project to a square of 1 to 64 framebuffer pixels per side");
    const auto localOrigin = LocalGridPixelOrigin(frame);
    const size_t regionCount = size_t((frame.Width - 1) / Grid2D::RegionSize + 1) * ((frame.Height - 1) / Grid2D::RegionSize + 1);
    if ((!frame.RegionVersions.empty() && frame.RegionVersions.size() != regionCount) || (!frame.WindRegionVersions.empty() && frame.WindRegionVersions.size() != regionCount))
        throw std::invalid_argument("render region version count differs from grid dimensions");
    if (const auto samples = frame.Lights.SamplesPerCell) {
        if (samples > 2 || frame.Width > 2048 || frame.Height > 2048 || frame.DisplayMode != GridDisplayMode::Materials
            || frame.Lights.Texels.size() != frame.Cells.size() * samples * samples
            || (!frame.Lights.RegionVersions.empty() && frame.Lights.RegionVersions.size() != regionCount)
            || !std::ranges::all_of(frame.Lights.Tint, [](float value) { return std::isfinite(value); }))
            throw std::invalid_argument("invalid lightmap snapshot");
    }
    constexpr auto maximum = std::numeric_limits<int32_t>::max();
    const std::array<uint32_t, 2> world{frame.Width, frame.Height};
    const std::array<uint32_t, 2> extent{width, height};
    for (size_t axis = 0; axis < 2; ++axis) {
        const auto size = frame.View.CellSizePixels[axis];
        if (!size || double(size) * world[axis] > maximum || extent[axis] > uint32_t(maximum) || int64_t(localOrigin[axis]) + extent[axis] - 1 > maximum)
            throw std::invalid_argument("grid view dimensions or origin exceed integer pixel coordinates");
    }
    if (frame.View.Background[3] != 1 || std::any_of(frame.View.Background.begin(), frame.View.Background.end(), [](float v) { return !std::isfinite(v) || v < 0 || v > 1; }) || std::any_of(frame.Post.Values.begin(), frame.Post.Values.end(), [](float v) { return !std::isfinite(v); }))
        throw std::invalid_argument("grid background must be opaque and rendering parameters finite");
    if (std::any_of(frame.BiomeWeights.begin(), frame.BiomeWeights.end(), [](float v) { return !std::isfinite(v) || v < 0 || v > 1; })
        || std::abs(frame.BiomeWeights[0] + frame.BiomeWeights[1] + frame.BiomeWeights[2] - 1) > .0001f)
        throw std::invalid_argument("background biome weights must form a normalized blend");
    if (uint32_t(frame.Wind.Mode) > uint32_t(WindVisualMode::AirRefraction) || !std::isfinite(frame.Wind.Opacity) || frame.Wind.Opacity < 0 || frame.Wind.Opacity > 1 || !std::isfinite(frame.Wind.RefractionPixels) || frame.Wind.RefractionPixels < 0 || frame.Wind.RefractionPixels > 12 || !std::isfinite(frame.Wind.MotionScale) || frame.Wind.MotionScale < 0 || frame.Wind.MotionScale > 2 || !std::isfinite(frame.WindTimeSeconds) || frame.WindTimeSeconds < 0 || frame.WindTimeSeconds >= 4096 || (frame.HasWind && frame.WindCells.size() != frame.Cells.size()))
        throw std::invalid_argument("invalid wind visual snapshot or parameters");
    if (frame.Character) {
        const auto &character = *frame.Character;
        const auto finite = [](const auto &values) {
            return std::all_of(values.begin(), values.end(), [](float value) { return std::isfinite(value); });
        };
        const auto validColor = [&](const auto &color) {
            return finite(color) && color[3] == 1 && std::all_of(color.begin(), color.end(), [](float value) { return value >= 0 && value <= 1; });
        };
        if (!finite(character.Bounds) || character.Bounds[2] <= 0 || character.Bounds[3] <= 0 ||
            !std::isfinite(character.Bounds[0] + character.Bounds[2]) || !std::isfinite(character.Bounds[1] + character.Bounds[3]) ||
            !validColor(character.HeadColor) || !validColor(character.BodyColor) || !finite(character.Parameters) ||
            character.Parameters[0] < 0 || character.Parameters[0] > 1)
            throw std::invalid_argument("character geometry and opaque colours must be finite and valid");
        if (!finite(character.Sprite) || character.Sprite[0] < 0 || character.Sprite[0] > 8 ||
            std::floor(character.Sprite[0]) != character.Sprite[0] ||
            (character.Sprite[1] != 0 && character.Sprite[1] != 1) || !finite(character.FrameTexels))
            throw std::invalid_argument("invalid character sprite parameters");
        if (character.Sprite[0] > 0) {
            for (const auto value : character.FrameTexels)
                if (value < 0 || value > 4096 || std::floor(value) != value)
                    throw std::invalid_argument("character frame requires bounded integer texels");
            if (character.FrameTexels[2] == 0 || character.FrameTexels[3] == 0)
                throw std::invalid_argument("character sprite frame cannot be empty");
        }
    }
    const auto validateShape = [](const auto &geometry, const auto &color) {
        if (std::any_of(geometry.begin(), geometry.end(), [](float value) { return !std::isfinite(value); }) ||
            geometry[2] <= 0 || geometry[3] <= 0 ||
            !std::isfinite(geometry[0] - geometry[2]) || !std::isfinite(geometry[0] + geometry[2]) ||
            !std::isfinite(geometry[1] - geometry[3]) || !std::isfinite(geometry[1] + geometry[3]) ||
            color[3] != 1 || std::any_of(color.begin(), color.end(), [](float value) { return !std::isfinite(value) || value < 0 || value > 1; }))
            throw std::invalid_argument("scene shapes require finite geometry and opaque colours");
    };
    for (const auto &draw : frame.FormulaDraws)
        validateShape(draw.CenterRadius, draw.Color);
    for (const auto &draw : frame.DeviceDraws) {
        validateShape(draw.CenterRadius, draw.Color);
        validateShape(draw.OutputCenterRadius, draw.OutputColor);
    }
    for (const auto &draw : frame.GardenDraws)
        validateShape(draw.CenterRadius, draw.Color);
    for (const auto &draw : frame.ActorDraws)
        validateShape(draw.CenterRadius, draw.Color);
    if (frame.ItemDraws.size() > pixel::MaximumItemDraws) throw std::invalid_argument("too many item draws");
    for (const auto &draw : frame.ItemDraws)
        validateShape(draw.CenterRadius, draw.Color);
    if (frame.DecorationDraws.size() > 256) throw std::invalid_argument("too many biome decoration draws");
    for (const auto &draw : frame.DecorationDraws)
        validateShape(draw.CenterRadius, draw.Color);
    if (frame.MonsterDraws.size() > 256) throw std::invalid_argument("too many monster draws");
    for (const auto &draw : frame.MonsterDraws) {
        const auto &b = draw.Bounds;
        validateShape(std::array{b[0] + b[2] * .5f, b[1] + b[3] * .5f, b[2] * .5f, b[3] * .5f}, std::array{1.f, 1.f, 1.f, 1.f});
    }
    switch (frame.DisplayMode) {
    case GridDisplayMode::Materials:
        if (std::any_of(frame.Cells.begin(), frame.Cells.end(), [layers](uint32_t id) {
                const auto layer = id & Grid2D::MaterialLayerMask;
                return id != Grid2D::MissingCell && id != Grid2D::LitTorchCell && id != Grid2D::UnlitTorchCell
                    && (layer >= layers || ((id & Grid2D::SurfaceCellFlag) && !layer) ||
                       ((id & Grid2D::SurfaceStripMask) && !(id & Grid2D::SurfaceCellFlag)));
            }))
            throw std::invalid_argument("grid TextureId exceeds the texture catalog");
        break;
    case GridDisplayMode::ForceField:
        if (std::any_of(frame.Cells.begin(), frame.Cells.end(), [](uint32_t color) { return color != Grid2D::MissingCell && color > 0xFFFFFF; }))
            throw std::invalid_argument("force-field color must be packed RGB8");
        break;
    default:
        throw std::invalid_argument("unknown grid display mode");
    }
}
