#include "GameSession.h"

namespace pixel {
const api::CalendarEvents &GameSession::GetCalendarEvents() const {
    if (!CalendarEvents) CalendarEvents.emplace();
    return *CalendarEvents;
}

api::CommitStamp GameSession::CurrentCommit() const {
    if (DeferredPublication && Worker && !Worker->IsCurrent()) return PublishedCommit;
    const auto worldId = TemporaryWorld ? TemporaryWorld->Path().filename().string()
        : SaveDirectory.empty() ? "finite-world-" + std::to_string(Epoch) : SaveDirectory.filename().string();
    return {worldId,
            Epoch, Simulation.Tick(), Simulation.Revision()};
}

std::shared_ptr<CommittedWorldView> GameSession::CreateReadView() {
    auto &world = GameWorld;
    const auto lifetime = world.PublicationLifetime();
    auto view = std::shared_ptr<CommittedWorldView>(new CommittedWorldView,
        [&world, lifetime](CommittedWorldView *value) {
            if (!lifetime.expired()) world.ReleasePublication(value);
            delete value;
        });
    ReadViews.push_back(view);
    return view;
}

void GameSession::RefreshReadView(CommittedWorldView &view, WorldRect bounds) {
    if (Worker && !Worker->IsCurrent())
        return Worker->Invoke([&] { RefreshReadView(view, bounds); });
    if (bounds.X > INT64_MAX - bounds.Width || bounds.Y > INT64_MAX - bounds.Height
        || bounds.X < INT64_MIN + storage::RegionEdge || bounds.Y < INT64_MIN + storage::RegionEdge)
        throw std::invalid_argument("committed read bounds exceed coordinate range");
    if (bounds.Empty() || bounds.Width > 2048 || bounds.Height > 2048)
        throw std::invalid_argument("committed read bounds must be in [1,2048] cells");
    if (!Ready || Simulation.HasPendingStep() || DeferredPublication) return;
    const auto reserve = CommittedWorldView::CapacityFor(bounds);
    const auto previous = GameWorld.PublicationBytesFor(&view);
    // Resizing may temporarily retain both buffers. Reserve before allocating;
    // capacity pressure keeps the previous complete projection available.
    const auto peak = view.RequestedBounds == bounds ? reserve : reserve + previous;
    if (!GameWorld.ReservePublicationBytes(&view, peak)) {
        SynchronizeReadViews();
        return;
    }
    view.RequestedBounds = bounds;
    if (GetPlayer()) GameWorld.SetSimulationFocus(GetPlayer()->GetWorldPosition());
    GameWorld.RequestVisibleRegion(bounds);
    SynchronizeReadViews();
    if (!GameWorld.ReadBuffers()) GameWorld.PublishBuffers();
    view.Update(GameWorld, Characters, Formulas, Machines, GameplayValues, Calendar.Snapshot(), CurrentCommit());
    GameWorld.SetPublicationBytes(&view, std::max(reserve, view.ReservedBytes()));
}

std::function<void()> GameSession::FrameStorageRelease(const void *owner) {
    return [&world = GameWorld, lifetime = GameWorld.PublicationLifetime(), owner] {
        if (!lifetime.expired()) world.ReleasePublication(owner);
    };
}

bool GameSession::ReserveFrameStorage(const void *owner, uint64_t bytes, bool resizing) {
    const auto previous = resizing ? GameWorld.PublicationBytesFor(owner) : 0;
    if (bytes > UINT64_MAX - previous || !GameWorld.ReservePublicationBytes(owner, bytes + previous))
        return false;
    SynchronizeReadViews();
    return true;
}

void GameSession::CommitFrameStorage(const void *owner, uint64_t actualBytes) {
    GameWorld.SetPublicationBytes(owner, actualBytes);
}

void GameSession::PublishCommit() {
    if (DeferredPublication) return;
    if (Simulation.HasPendingStep()) throw std::logic_error("publication during pending step");
    GameWorld.PublishBuffers();
    PublishGameplayObservation();
    Observations.Publish(GameWorld, Characters, Formulas, GameplayValues, Knowledge, CurrentCommit(), Paused, Facts.HighWatermark());
    for (auto it = ReadViews.begin(); it != ReadViews.end();) {
        if (auto view = it->lock()) {
            if (!view->RequestedBounds.Empty()) view->Update(GameWorld, Characters, Formulas, Machines, GameplayValues, Calendar.Snapshot(), CurrentCommit());
            ++it;
        } else {
            it = ReadViews.erase(it);
        }
    }
    PublishedActorVersion = Characters.Revision();
    PublishedDeviceVersion = Machines.Revision();
    PublishedMapVersion = GameWorld.GetMap().GetVersion();
    PublishedWindVersion = GameWorld.GetEnvironment().GetWindSimulation().GetRevision();
    PublishedFieldSourceVersion = GameWorld.GetEnvironment().GetFieldSources().Revision();
    PublishedCommit = CurrentCommit();
    PublishedFactSequence = Facts.HighWatermark();
}

void GameSession::CommitChange() {
    Simulation.CommitChange();
    PublishCommit();
}

void GameSession::SynchronizeReadViews() {
    if (Worker && !Worker->IsCurrent())
        return Worker->Invoke([this] { SynchronizeReadViews(); });
    if (DeferredPublication) return;
    if (Simulation.HasPendingStep()) return;
    if (!GameWorld.TryPrepareBuffers()) return;
    // Residency may be serviced for rendering or saving while the game is
    // frozen, but that must not start/stop programs or change domain activity.
    const auto deviceChanges = Paused ? std::vector<api::DeviceChanged>{} : SynchronizeDeviceActivity();
    const auto authorityChanges = Paused ? std::vector<api::FactPayload>{} : ReconcileAuthority();
    const bool activityChanged = !Paused && Formulas.SynchronizeActivity(GameWorld);
    if (!authorityChanges.empty() || activityChanged || PublishedDeviceVersion != Machines.Revision()
        || PublishedFieldSourceVersion != GameWorld.GetEnvironment().GetFieldSources().Revision()
        || PublishedActorVersion != Characters.Revision()
        || PublishedMapVersion != GameWorld.GetMap().GetVersion()
        || PublishedWindVersion != GameWorld.GetEnvironment().GetWindSimulation().GetRevision()) {
        Simulation.CommitChange();
        RecordAuthorityFacts(authorityChanges);
        for (const auto &change : deviceChanges)
            RecordFact(CurrentCommit(), api::DeviceCause{change.Device.Ref.Id, change.Device.Instance}, change);
        PublishCommit();
    }
}

void GameSession::ServiceStreaming() {
    if (GetPlayer()) GameWorld.SetSimulationFocus(GetPlayer()->GetWorldPosition());
    GameWorld.UpdateStreaming();
    SynchronizeReadViews();
}
} // namespace pixel
