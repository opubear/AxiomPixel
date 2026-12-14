#include "DroppedItem.h"
#include "Runtime/Gameplay/Actors/Body.h"
#include <cmath>

namespace pixel::items {
namespace {
constexpr float PullAcceleration = 18000.f; // cm/s²
constexpr float PullDamping = 9.f;          // per second
constexpr float MaximumPullSpeed = 1200.f;  // cm/s
constexpr float GroundFriction = 1000.f;   // cm/s²

void ApplyPull(std::array<float, 2> &velocity, std::array<float, 2> offset, float seconds) {
    const auto distance = std::hypot(offset[0], offset[1]);
    if (distance == 0)
        return;
    const auto impulse = PullAcceleration * seconds / distance;
    const auto remaining = std::max(0.f, 1.f - PullDamping * seconds);
    for (size_t axis = 0; axis < velocity.size(); ++axis)
        velocity[axis] = velocity[axis] * remaining + offset[axis] * impulse;
    const auto speed = std::hypot(velocity[0], velocity[1]);
    if (speed > MaximumPullSpeed)
        for (auto &component : velocity)
            component = std::clamp(component * (MaximumPullSpeed / speed), -MaximumPullSpeed, MaximumPullSpeed);
}
} // namespace

bool DroppedItem::HasValidMotion() const {
    return PickupDelay <= PickupDelaySteps && std::abs(Velocity[0]) <= MaximumPullSpeed
        && std::abs(Velocity[1]) <= Body::MaximumFallSpeed;
}

void DroppedItem::Step(WorldMapView terrain, float seconds, std::optional<std::array<float, 2>> towardCollector) {
    auto corner = Position;
    corner.Local[0] -= HalfExtent;
    corner.Local[1] -= HalfExtent;
    Body body;
    body.Size = {2 * HalfExtent, 2 * HalfExtent};
    body.RestoreState({corner, Velocity[1], false});
    if (!body.CanOccupy(terrain))
        return;

    if (PickupDelay) {
        --PickupDelay;
        towardCollector.reset();
    }
    if (towardCollector) {
        ApplyPull(Velocity, *towardCollector, seconds);
        body.RestoreState({corner, Velocity[1], false});
    } else if (Velocity == std::array<float, 2>{}) {
        auto support = body;
        support.Y += .5f;
        if (!support.CanOccupy(terrain))
            return;
    }

    const auto horizontal = Velocity[0];
    body.Tick(seconds, terrain, (horizontal > 0) - (horizontal < 0), false, std::abs(horizontal));
    const auto moved = body.CaptureState();
    Position = moved.Position;
    Position.Local[0] += HalfExtent;
    Position.Local[1] += HalfExtent;
    Position.Normalize();
    Velocity[1] = moved.VerticalSpeed;
    if (moved.Grounded && !towardCollector)
        Velocity[0] = std::copysign(std::max(0.f, std::abs(horizontal) - GroundFriction * seconds), horizontal);
}
} // namespace pixel::items
