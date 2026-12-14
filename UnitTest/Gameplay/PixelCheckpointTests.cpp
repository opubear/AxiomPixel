#include "Runtime/Gameplay/Persistence/SessionStore.h"
#include "../Support/TestAccess.h"
#include "../Support/CheckpointFiles.h"
#include "../Support/PlayerProfileFixture.h"
#include "Runtime/Gameplay/Persistence/GameplaySaveData.h"
#include "Runtime/Gameplay/UI/GameMenuUI.h"
#include "Runtime/Gameplay/UI/InventoryUI.h"
#include "Runtime/Simulation/World/WorldStorageError.h"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

namespace {
using namespace pixel;
using namespace pixel::items;
namespace process = formula::process;
void Check(bool condition, const char *message) { if (!condition) throw std::runtime_error(message); }
struct EnvironmentVariable {
    std::string Name;
    std::optional<std::string> Previous;
    static void Set(const std::string &name, const char *value) {
#if defined(_WIN32)
        _putenv_s(name.c_str(), value ? value : "");
#else
        if (value) setenv(name.c_str(), value, 1); else unsetenv(name.c_str());
#endif
    }
    EnvironmentVariable(std::string name, const std::string &value) : Name(std::move(name)) {
        if (const auto *old = std::getenv(Name.c_str())) Previous = old;
        Set(Name, value.c_str());
    }
    ~EnvironmentVariable() { Set(Name, Previous ? Previous->c_str() : nullptr); }
};
struct SaveRoot {
    std::filesystem::path Path = std::filesystem::temp_directory_path()
        / ("pixel-checkpoint-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    EnvironmentVariable Root{"PIXEL_SAVE_ROOT", Path.string()}, Window{"PIXEL_SIMULATION_WINDOW", "256"};
    ~SaveRoot() { std::filesystem::remove_all(Path); }
};
void Step(GameSession &session) {
    session.BeginFrame();
    Check(session.Control(NativeCaller::Driver, api::StepSimulation{}).Succeeded(), "step rejected");
    session.Tick(1.f / 60, {});
}
void Save(GameSession &session) {
    const auto result = session.Control(NativeCaller::Driver, api::SaveWorld{});
    if (!result.Succeeded()) throw std::runtime_error("save failed: " + result.Message);
}
void Stock(GameSession &session, ItemId item, uint32_t quantity) {
    auto &inventory = testing::SessionAccess::Inventory(session);
    const std::array amounts{ItemAmount{item, quantity}};
    Check(inventory.Add(inventory.Reference(session.PlayerInventory()), amounts) == Result::Applied, "stock failed");
}
DeviceSnapshot Device(GameSession &session, uint64_t id) { return session.GetDevices().Find(id)->Value; }
uint64_t BuildEmitter(GameSession &session) {
    Stock(session, ItemId::Stone, 4); Stock(session, ItemId::CopperOre, 2); Stock(session, ItemId::Coal, 3);
    const auto placed = session.Execute(NativeCaller::Driver, api::PlaceDevice{{500, 470}});
    Check(placed.Applied(), "device placement failed");
    auto device = std::get<api::DeviceChanged>(placed.Result).Device;
    Check(session.Execute(NativeCaller::Driver, api::SupplyDevice{device.Ref, 3}).Applied(), "supply failed");
    device = Device(session, device.Ref.Id);
    Check(session.Execute(NativeCaller::Driver, api::SetDeviceEnabled{device.Ref, true}).Applied(), "enable failed");
    Step(session);
    return device.Ref.Id;
}
process::ProgramArtifact Program(std::string_view text) {
    auto compiled = process::Compile("checkpoint-test", text);
    if (const auto *error = std::get_if<process::Diagnostic>(&compiled)) throw std::runtime_error(error->Message);
    return std::get<process::ProgramArtifact>(compiled);
}

void LaunchOverridesAndSavedWorld() {
    SaveRoot files;
    EnvironmentVariable budget("PIXEL_WORLD_BUDGET_MIB", "256");
    EnvironmentVariable seed("PIXEL_WORLD_SEED", "37"), kind("PIXEL_WORLD_GENERATOR", "flat");
    EnvironmentVariable profile("PIXEL_PLAYER_PROFILE", "normal");
    const auto start = LaunchSettings::FromEnvironment();
    Check(start.Generation.Seed == 37 && start.Generation.Kind == WorldGeneratorKind::Flat
        && start.PlayerProfile == "normal", "launch lost seed, generator or player profile");
    {
        EnvironmentVariable negativeSeed("PIXEL_WORLD_SEED", " -1");
        bool rejected = false;
        try { (void)LaunchSettings::ReadGeneration(); }
        catch (const std::invalid_argument &) { rejected = true; }
        Check(rejected, "leading whitespace allowed a negative unsigned seed");
    }
    {
        EnvironmentVariable maximumSeed("PIXEL_WORLD_SEED", " +18446744073709551615");
        Check(LaunchSettings::ReadGeneration().Seed == UINT64_MAX, "valid unsigned seed was truncated");
    }
#if !defined(_WIN32)
    // The Windows CRT removes variables when an empty value is assigned.
    {
        EnvironmentVariable emptySeed("PIXEL_WORLD_SEED", "");
        Check(LaunchSettings::ReadGeneration().Seed == 0, "explicit empty seed changed legacy world generation");
    }
    {
        EnvironmentVariable emptyKind("PIXEL_WORLD_GENERATOR", "");
        bool rejected = false;
        try { (void)LaunchSettings::ReadGeneration(); }
        catch (const std::invalid_argument &error) { rejected = std::string_view(error.what()).find("PIXEL_WORLD_GENERATOR") != std::string_view::npos; }
        Check(rejected, "explicit empty generator did not identify the invalid setting");
    }
#endif
    { GameSession newWorld(SessionMode::Persistent, start.Generation); }
    for (const auto *setting : {static_cast<const char *>(nullptr), "", "128"}) {
        EnvironmentVariable::Set("PIXEL_SIMULATION_WINDOW", setting);
        EnvironmentVariable::Set("PIXEL_WORLD_BUDGET_MIB", setting ? (*setting ? "384" : "") : nullptr);
        GameSession loaded(SessionMode::Persistent, {WorldGeneratorKind::Natural, 1, 99});
        const auto &stream = loaded.GetWorld().GetStreamer()->Settings();
        const bool overridden = setting && *setting;
        Check(stream.WindowEdge == (overridden ? 128u : 256u)
            && stream.BudgetBytes == (overridden ? 384u : 256u) * 1024 * 1024
            && stream.Generation == start.Generation, "stream override changed saved generation or ignored precedence");
    }
    for (const char *name : {"PIXEL_SIMULATION_WINDOW", "PIXEL_WORLD_BUDGET_MIB"}) {
        EnvironmentVariable invalid(name, "32oops");
        bool rejected = false;
        try { GameSession invalidSession(true); }
        catch (const std::invalid_argument &error) { rejected = std::string(error.what()).find(name) != std::string::npos; }
        Check(rejected, "invalid streaming option did not identify the setting");
    }
}

void LaunchLanguageSelection() {
    EnvironmentVariable locale("PIXEL_UI_LOCALE", "en");
    auto reference = std::make_shared<ui::NativeText>(PIXEL_TEST_CONTENT);
    ui::GameMenuUI referenceMenu(reference);
    referenceMenu.Toggle();
    const auto englishMenu = referenceMenu.Paint().Pixels;
    referenceMenu.ToggleLanguage();
    const auto chineseMenu = referenceMenu.Paint().Pixels;
    Check(englishMenu != chineseMenu, "reference English and Chinese menus are identical");

    const auto check = [&](const char *value, std::string_view expected) {
        EnvironmentVariable::Set("PIXEL_UI_LOCALE", value);
        auto text = std::make_shared<ui::NativeText>(PIXEL_TEST_CONTENT);
        EnvironmentVariable::Set("PIXEL_UI_LOCALE", "fr");
        const bool chinese = expected == "zh" || expected.starts_with("zh-");
        Check(text->Locale() == expected && text->IsChineseLocale() == chinese,
              "startup language was not captured and canonicalized before the first paint");
        ui::GameMenuUI menu(text);
        menu.Toggle();
        Check(menu.Paint().Pixels == (chinese ? chineseMenu : englishMenu) && text->Locale() == expected,
              "first menu paint changed the canonical language or painted the wrong labels");
        menu.ToggleLanguage();
        Check(menu.Paint().Pixels == (chinese ? englishMenu : chineseMenu), "menu toggle disagreed with the initial language");
    };
    check("zh", "zh");
    check("zh-CN", "zh-CN");
    check("zh_CN.UTF-8", "zh-CN");
    check("ZH_hant_tw.utf8@pinyin", "zh-Hant-TW");
    check("en_US.UTF-8", "en-US");
    check("fr_FR.UTF-8", "fr-FR");
    check("zhx", "zhx");
    for (const char *value : {static_cast<const char *>(nullptr), "", "C", "C.UTF-8",
                              "zh_CN.", "zh--CN", "zh@bad modifier"}) check(value, "en");
}

void HistoricalGameplayCheckpoints() {
    SaveRoot files;
    SessionStore store(files.Path);
    std::filesystem::path directory, base;
    { GameSession first(true); directory = first.GetSaveDirectory(); base = store.ResolveCheckpoint(directory); }
    auto metadata = store.ReadMetadata(base);
    metadata.Player = WorldPosition::FromCells(511, 508);
    for (unsigned version = 1; version <= 6; ++version) {
        const auto fixture = std::filesystem::path(__FILE__).parent_path().parent_path() / "Fixtures" / "Gameplay"
            / ("v" + std::to_string(version) + ".state");
        std::ifstream file(fixture, std::ios::binary);
        Check(bool(file), "missing historical gameplay fixture");
        std::string bytes{std::istreambuf_iterator<char>(file), {}};
        store.PublishCheckpoint(directory, base, metadata, bytes);
        GameSession loaded(true);
        const auto state = testing::SessionAccess::CaptureGameplay(loaded);
        Check(state.Actors.Records.front().Id.Value == 18 && state.Actors.NextId == 19
            && loaded.GetFormulaRuntime().ActiveProcess().Identity().Resource == "legacy/tool",
            "historical player or program identity changed");
        Check(state.Garden.HomeGrowth == (version >= 2 ? 9u : 0u)
            && state.Authority.Grants.Intervene == (version < 3), "historical garden or authority state changed");
        Check((version < 4 || state.Actors.Records.front().Health->Current == 23)
            && state.Inventory.Containers.front().Instances.size() == (version < 6 ? 1u : 0u),
            "legacy actor health or stick migration changed");
        Save(loaded);
        const auto upgraded = store.ReadGameplayState(store.ResolveCheckpoint(directory));
        Check(upgraded.starts_with("PixelGameplay 7\n"), "historical save did not upgrade");
        GameSession reopened(true);
        Check(reopened.GetActors().PlayerSnapshot()->Id.Value == 18, "upgraded player could not be restored");
    }
}

void InvalidHandheldBlocks() {
    GameSession session;
    auto wire = EncodeGameplayState(testing::SessionAccess::CaptureGameplay(session));
    const auto offset = wire.rfind("HandheldItems 2 ");
    Check(offset != std::string::npos, "missing versioned handheld block");
    for (const auto *suffix : {"HandheldItems 3 1\n0", "HandheldItems 2 9000000\n",
                               "HandheldItems 1 10\n1 2", "HandheldItems 1 12\n1 2 0\n0\n0\n??"}) {
        bool rejected = false;
        try { (void)DecodeGameplayState(wire.substr(0, offset) + suffix); }
        catch (const WorldStorageError &) { rejected = true; }
        Check(rejected, "accepted unknown, truncated, oversized or invalid handheld block");
    }
}

void ActiveDomainsResumeOnce() {
    SaveRoot files;
    DeviceSnapshot savedDevice;
    items::ContainerSnapshot savedBag;
    ActorsState savedActors;
    std::vector<FieldSourceSnapshot> savedSources;
    std::vector<ProcessInspection> savedProcesses;
    uint64_t id, tick;
    size_t pending;
    std::filesystem::path directory;
    {
        GameSession session(true);
        auto &world = testing::SessionAccess::World(session);
        id = BuildEmitter(session);
        const auto actor = testing::SessionAccess::Actors(session).Spawn(ActorKind::Resident, WorldPosition::FromCells(550, 450));
        Check(actor.has_value(), "resident spawn failed");
        auto &actors = testing::SessionAccess::Actors(session);
        const auto discarded = actors.Spawn(ActorKind::Resident, WorldPosition::FromCells(560, 450));
        Check(discarded && actors.Remove(*discarded), "retired actor setup failed");
        auto &inventory = testing::SessionAccess::Inventory(session);
        const auto retiredContainer = inventory.Create(64);
        auto &devices = testing::SessionAccess::Devices(session);
        const auto retiredDevice = devices.Create(540, 470, actors.PlayerSnapshot()->Id.Value, retiredContainer);
        devices.Remove(retiredDevice);
        inventory.Destroy(retiredContainer);
        Step(session);
        auto &bridge = testing::SessionAccess::Runtime(session);
        const auto program = Program("process 1; emit dig(cells(0)); wait ticks(1); emit bolt(1, speed(60), ticks(12)); "
                                     "await hit within ticks(15); emit dig(cells(0));");
        bridge.ApplyProcess(program);
        ProcessCarrier carrier;
        carrier.Kind = ProcessCarrierKind::Player;
        carrier.Subject = session.GetActors().PlayerSnapshot()->Id.Value;
        carrier.Origin = WorldPosition::FromCells(450.5, 450.5);
        carrier.Scope = world.GetSimulationBounds();
        world.SetCell(450, 450, {CellTypeId::Stone});
        Check(bridge.CastCarrier(world, carrier), "checkpoint process failed");
        Step(session); // Launch from already committed empty terrain, preserving batch collision rules.
        world.SetCell(450, 450, {CellTypeId::CopperOre}); // Would disappear if activation replayed.
        Save(session); // Bolt receipt is queued, not yet delivered.
        savedDevice = Device(session, id);
        savedBag = session.GetInventory().Inspect(session.PlayerInventory());
        savedActors = session.GetActors().CaptureState();
        const auto sources = world.GetEnvironment().GetFieldSources().Sources();
        savedSources.assign(sources.begin(), sources.end());
        savedProcesses = bridge.InspectProcesses();
        pending = bridge.ProcessStats().PendingEvents;
        tick = session.CurrentCommit().Tick;
        directory = session.GetSaveDirectory();
        const auto &metrics = session.LastCheckpointMetrics();
        std::cout << "checkpoint capture_us=" << metrics.CaptureMicroseconds << " write_us=" << metrics.WriteMicroseconds
                  << " total_pause_us=" << metrics.TotalMicroseconds << " payload_bytes=" << metrics.PayloadBytes << '\n';
    }
    GameSession loaded(true);
    const auto player = loaded.GetActors().PlayerSnapshot()->Id;
    Check(!loaded.GetActors().Find(player)->Formula, "checkpoint re-equipped a formula on the player");
    Check(loaded.CurrentCommit().Tick == tick && Device(loaded, id).Instance == savedDevice.Instance
        && Device(loaded, id).Cycles == savedDevice.Cycles && Device(loaded, id).Fuel == savedDevice.Fuel
        && loaded.GetInventory().Inspect(loaded.PlayerInventory()) == savedBag, "checkpoint replayed device resources");
    Check(loaded.GetFormulaRuntime().ProcessStats().PendingEvents == pending
        && loaded.GetFormulaRuntime().Projectiles().size() == 1
        && loaded.GetWorld().GetCell(450, 450).Type == CellTypeId::CopperOre, "queued work lost or activation replayed");
    for (const auto &actor : savedActors.Records) {
        const auto restored = loaded.GetActors().Find(actor.Id);
        const auto original = actor.Body.CaptureState();
        Check(restored && restored->Kind == actor.Kind && restored->Body.CaptureState().VerticalSpeed == original.VerticalSpeed
            && restored->Body.GetWorldPosition().Local == original.Position.Local, "actor momentum or identity lost");
    }
    const auto sources = loaded.GetWorld().GetEnvironment().GetFieldSources().Sources();
    Check(sources.size() == savedSources.size() && sources[0].Handle == savedSources[0].Handle
        && sources[0].Remaining == savedSources[0].Remaining, "field identity/lifetime changed");
    const auto restoredProcesses = loaded.GetFormulaRuntime().InspectProcesses();
    Check(restoredProcesses.size() == savedProcesses.size(), "missing program instance");
    for (size_t i = 0; i < savedProcesses.size(); ++i)
        Check(restoredProcesses[i].State.Id == savedProcesses[i].State.Id
            && restoredProcesses[i].State.Instruction == savedProcesses[i].State.Instruction
            && restoredProcesses[i].Credits == savedProcesses[i].Credits, "program continuation changed");
    auto &actors = testing::SessionAccess::Actors(loaded);
    const auto newActor = actors.Spawn(ActorKind::Resident, WorldPosition::FromCells(560, 450));
    Check(newActor && actors.Require(*newActor).Id.Value == savedActors.NextId, "retired actor ID was reused");
    auto &inventory = testing::SessionAccess::Inventory(loaded);
    const auto newContainer = inventory.Create(64);
    Check(newContainer.Value == 5, "retired container ID was reused");
    const auto newDevice = testing::SessionAccess::Devices(loaded).Create(540, 470, actors.PlayerSnapshot()->Id.Value, newContainer);
    Check(newDevice.Id == 3, "retired device ID was reused");
    Step(loaded);
    Check(Device(loaded, id).Cycles == 1 && Device(loaded, id).Fuel == 2
        && loaded.GetWorld().GetCell(450, 450).Type == CellTypeId::CopperOre,
        "first resumed step replayed payment or mining");
    for (int i = 0; i < 27; ++i) Step(loaded);
    Check(Device(loaded, id).Cycles == 2 && Device(loaded, id).Fuel == 1,
        "saved device did not finish exactly its prepaid cycle");
    Save(loaded);
    Check(testing::CheckpointDirectory(directory) != directory, "save did not publish a generation");
}

void FrozenAndUnloadedChangesAreAtomic() {
    SaveRoot files;
    SessionStore store(files.Path);
    std::filesystem::path directory, previous;
    uint64_t deviceId, sourceId, remaining;
    {
        GameSession session(true);
        auto &world = testing::SessionAccess::World(session);
        deviceId = BuildEmitter(session);
        world.SetCell(450, 450, {CellTypeId::GoldOre});
        Save(session);
        directory = session.GetSaveDirectory();
        previous = store.ResolveCheckpoint(directory);
        world.SetCell(450, 450, {CellTypeId::TungstenOre});
        world.Save(); // Flushed working chunk is later unloaded, never overwrites previous.
        testing::SessionAccess::SetPlayerPosition(session, WorldPosition::FromCells(8192, 508));
        world.LoadSimulationNow();
        testing::SessionAccess::PublishFixtureChanges(session);
        testing::WorldAccess::Map(world).Remove(ChunkOf({450, 450}));
        Check(!world.TryGetCell(450, 450), "dirty fixture was not unloaded");
        const auto source = world.GetEnvironment().GetFieldSources().Sources()[0];
        sourceId = source.Handle.Id;
        remaining = source.Remaining;
        Check(source.Suspended && Device(session, deviceId).State == DeviceState::OutsideActiveArea, "device not frozen");
        for (int i = 0; i < 3; ++i) Step(session);
        std::filesystem::create_directory(directory / "checkpoint.current.tmp");
        Check(!session.Control(NativeCaller::Driver, api::SaveWorld{}).Succeeded()
            && store.ResolveCheckpoint(directory) == previous && session.IsReady(), "interrupted save published partial generation");
        {
            GameSession old(true);
            Check(old.GetWorld().GetCell(450, 450).Type == CellTypeId::GoldOre
                && Device(old, deviceId).Cycles == 1 && Device(old, deviceId).Fuel == 2,
                "failed save modified old generation domain or block data");
        }
        std::filesystem::remove(directory / "checkpoint.current.tmp");
        Save(session);
    }
    GameSession loaded(true);
    auto &world = testing::SessionAccess::World(loaded);
    const auto frozen = world.GetEnvironment().GetFieldSources().Sources()[0];
    Check(frozen.Handle.Id == sourceId && frozen.Remaining == remaining && frozen.Suspended
        && !world.TryGetCell(450, 450), "frozen checkpoint aged or loaded remote program");
    testing::SessionAccess::SetPlayerPosition(loaded, WorldPosition::FromCells(511, 508));
    world.LoadSimulationNow();
    testing::SessionAccess::PublishFixtureChanges(loaded);
    Check(world.GetCell(450, 450).Type == CellTypeId::TungstenOre
        && world.GetEnvironment().GetFieldSources().Sources()[0].Handle.Id == sourceId
        && !world.GetEnvironment().GetFieldSources().Sources()[0].Suspended
        && Device(loaded, deviceId).Cycles == 1 && Device(loaded, deviceId).Fuel == 2,
        "unloaded working block or frozen continuation failed to restore");
    Save(loaded);
    Check(store.ResolveCheckpoint(directory) != previous, "retry failed to publish new generation");
}

void InvalidDomainLinksFailExplicitly() {
    SaveRoot files;
    SessionStore store(files.Path);
    std::filesystem::path directory, checkpoint;
    {
        GameSession session(true);
        BuildEmitter(session);
        Save(session);
        directory = session.GetSaveDirectory();
        checkpoint = store.ResolveCheckpoint(directory);
    }
    const auto original = DecodeGameplayState(store.ReadGameplayState(checkpoint));
    auto invalid = original;
    invalid.Devices.Records[0].Value.Instance += 100;
    store.PublishCheckpoint(directory, checkpoint, store.ReadMetadata(checkpoint), EncodeGameplayState(invalid));
    bool rejected = false;
    try { GameSession loaded(true); }
    catch (const WorldStorageError &) { rejected = true; }
    Check(rejected, "missing program carrier silently restarted");
    invalid = original;
    auto &device = invalid.Devices.Records[0];
    auto fuel = std::find_if(invalid.Inventory.Containers.begin(), invalid.Inventory.Containers.end(),
        [&](const auto &container) { return container.Ref.Id == device.FuelContainer; });
    fuel->Stacks.clear();
    fuel->Instances = {ItemInstance{{ItemId::WoodenStick, 1}, 1, Program("formula 2; run nothing();")}};
    fuel->Quantity = device.Value.Fuel = 1;
    invalid.Inventory.NextInstance = 2;
    store.PublishCheckpoint(directory, checkpoint, store.ReadMetadata(checkpoint), EncodeGameplayState(invalid));
    rejected = false;
    try { GameSession loaded(true); }
    catch (const WorldStorageError &) { rejected = true; }
    Check(rejected, "wooden stick was accepted as device fuel");
    store.PublishCheckpoint(directory, checkpoint, store.ReadMetadata(checkpoint), EncodeGameplayState(original));
    GameSession repaired(true);
    Check(repaired.GetDevices().Count() == 1, "valid checkpoint could not load after explicit repair");
}

void SessionStartingInventory() {
    SaveRoot files;
    const auto checkNormal = [](const GameSession &session) {
        const auto bag = session.GetInventory().Inspect(session.PlayerInventory());
        Check(bag.Stacks == std::vector{Stack{ItemId::Torch, 8}} && bag.Instances.empty(),
              "a session without an explicit profile did not receive the normal starting inventory");
    };
    {
        GameSession session(SessionMode::Temporary);
        checkNormal(session);
        Stock(session, ItemId::Stone, 1);
        Check(session.Control(NativeCaller::Driver, api::ResetWorld{}).Succeeded(), "temporary reset failed");
        checkNormal(session);
    }
    {
        GameSession session(true);
        checkNormal(session);
    }
    {
        GameSession session(false);
        Check(session.GetInventory().Inspect(session.PlayerInventory()).Quantity == 0, "finite fixture received a starter bag");
    }
    {
        GameSession session(SessionMode::Temporary, {}, {}, {});
        Check(session.GetInventory().Inspect(session.PlayerInventory()).Quantity == 0, "explicit empty profile received stock");
    }
}

void RestoredToolsKeepConfiguredBindings() {
    SaveRoot files;
    ItemRef firstOwned, ground;
    {
        GameSession session(SessionMode::Persistent, {}, {}, testing::ReadPlayerProfile("normal"));
        for (int x = 495; x < 503; ++x)
            Check(session.Execute(NativeCaller::Input, api::UseHeldItem{ItemRef{ItemId::Torch}, {{x, 511}, {0, 0}}}).Applied(),
                  "could not place the normal starting torches");
        // Leave the oldest instance farther ahead. It will still be on the ground at save time.
        for (int i = 0; i < 16; ++i) session.Tick(1.f / 60, {1, false});
        Check(session.DropWoodenStick(NativeCaller::Debug).Succeeded(), "could not leave a tool on the ground");
        ground = session.GetDroppedItems().front().Item;
        for (int i = 0; i < 16; ++i) session.Tick(1.f / 60, {-1, false});
        Check(session.DropWoodenStick(NativeCaller::Debug).Succeeded(), "could not drop first tool");
        firstOwned = session.GetDroppedItems().back().Item;
        Check(session.DropWoodenStick(NativeCaller::Debug).Succeeded(), "could not drop second tool");
        for (int i = 0; i < 16; ++i) session.Tick(1.f / 60, {1, false});
        for (int i = 0; i < 40 && session.GetDroppedItems().size() > 1; ++i) session.Tick(1.f / 60, {});
        Check(session.GetInventory().Inspect(session.PlayerInventory()).Instances.size() == 2, "two tools must be in the saved bag");
        Check(session.GetDroppedItems().size() == 1 && session.GetDroppedItems().front().Item == ground,
              "the oldest tool must stay on the ground until after load");
        Save(session);
    }
    {
        GameSession loaded(SessionMode::Persistent, {}, {}, testing::ReadPlayerProfile("debug"));
        ui::InventoryUI ui(loaded.GetPlayerProfile());
        auto committed = loaded.CreateReadView();
        const auto publish = [&] {
            loaded.RefreshReadView(*committed, {480, 480, 64, 64});
            ui.Publish(&committed->Gameplay(), loaded.PlayerInventory());
        };
        publish();
        Check(ui.Read().Selected == 0 && ui.HeldItem() == firstOwned && !ui.Read().QuickSlots[1].Item,
              "tools restored from a checkpoint stole the selected slot or torch binding");
        Check(loaded.Execute(NativeCaller::Input, api::MineRegion{{495, 511}}).Applied(), "could not recover a saved torch");
        publish();
        const auto &torch = ui.Read().BagSlots[1];
        Check(torch.Item == ItemId::Torch && torch.Quantity == 1 && ui.Read().QuickSlots[1] == torch,
              "the configured torch key did not recover with its inventory stack");
    }
    {
        GameSession loaded(SessionMode::Persistent, {}, {}, testing::ReadPlayerProfile("debug"));
        for (int i = 0; i < 16; ++i) loaded.Tick(1.f / 60, {1, false});
        for (int i = 0; i < 40 && !loaded.GetDroppedItems().empty(); ++i) loaded.Tick(1.f / 60, {});
        Check(loaded.GetInventory().ContainsItem(loaded.PlayerInventory(), ground), "checkpoint ground tool was not picked up");
        ui::InventoryUI ui(loaded.GetPlayerProfile());
        auto committed = loaded.CreateReadView();
        loaded.RefreshReadView(*committed, {480, 480, 64, 64});
        ui.Publish(&committed->Gameplay(), loaded.PlayerInventory());
        Check(ui.HeldItem() == ground && ui.Read().QuickSlots[0].Reference() == firstOwned,
              "a ground tool acquired before the first publication did not auto-equip alongside the restored tool");
    }
}

void PlacedTorchesSurviveCheckpoint() {
    SaveRoot files;
    constexpr api::Cell lit{504, 511}, unlit{505, 511};
    items::ContainerSnapshot expected;
    {
        GameSession session(SessionMode::Persistent, {}, {}, testing::ReadPlayerProfile("debug"));
        for (const auto position : {lit, unlit})
            Check(session.Execute(NativeCaller::Input, api::UseHeldItem{ItemRef{ItemId::Torch}, {position, {0, 0}}}).Applied(),
                "could not place starting torch");
        Check(session.Execute(NativeCaller::Input, api::ToggleTorch{unlit}).Applied(), "could not extinguish second torch");
        expected = session.GetInventory().Inspect(session.PlayerInventory());
        Save(session);
    }
    GameSession loaded(SessionMode::Persistent, {}, {}, testing::ReadPlayerProfile("normal"));
    Check(loaded.GetWorld().GetCell(lit.X, lit.Y).Type == CellTypeId::LitTorch
        && loaded.GetWorld().GetCell(unlit.X, unlit.Y).Type == CellTypeId::UnlitTorch
        && loaded.GetInventory().Inspect(loaded.PlayerInventory()) == expected,
        "switching profile on load changed the saved bag or lost the placed torches");
    Check(loaded.Control(NativeCaller::Driver, api::ResetWorld{}).Succeeded(), "could not start a normal character");
    const auto fresh = loaded.GetInventory().Inspect(loaded.PlayerInventory());
    Check(fresh.Quantity == 8 && fresh.Instances.empty() && fresh.Stacks == std::vector{Stack{ItemId::Torch, 8}},
        "a new normal character inherited debug supplies or duplicated the normal starting stock");
}

void MigratedWorldNeverFallsBackSilently() {
    SaveRoot files;
    std::filesystem::path directory;
    {
        GameSession initial(true);
        directory = initial.GetSaveDirectory();
    }
    testing::ExportLegacyFixture(directory);
    {
        GameSession imported(true);
        Stock(imported, ItemId::GoldOre, 7);
        Save(imported);
    }
    std::filesystem::remove(directory / "checkpoint.current");
    bool rejected = false;
    try { GameSession lostPointer(true); }
    catch (const WorldStorageError &) { rejected = true; }
    Check(rejected, "missing migrated pointer silently restored legacy empty inventory");
    Check(std::filesystem::exists(directory / "world.meta"), "migration destroyed original legacy metadata");
}
}
int main() {
    try {
        LaunchOverridesAndSavedWorld();
        LaunchLanguageSelection();
        HistoricalGameplayCheckpoints();
        InvalidHandheldBlocks();
        SessionStartingInventory();
        RestoredToolsKeepConfiguredBindings();
        PlacedTorchesSurviveCheckpoint();
        ActiveDomainsResumeOnce();
        FrozenAndUnloadedChangesAreAtomic();
        InvalidDomainLinksFailExplicitly();
        MigratedWorldNeverFallsBackSilently();
#if defined(__unix__) || defined(__APPLE__)
        rusage usage{};
        getrusage(RUSAGE_SELF, &usage);
#if defined(__APPLE__)
        std::cout << "process_peak_rss_bytes=" << usage.ru_maxrss << '\n';
#else
        std::cout << "process_peak_rss_bytes=" << usage.ru_maxrss * 1024 << '\n';
#endif
#endif
        std::cout << "Atomic multi-domain checkpoint and continuation tests passed\n";
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
