#include "Runtime/Gameplay/Actors/Actors.h"
#include "Runtime/Gameplay/Actors/BodyComponent.h"
#include "Runtime/Gameplay/Actors/HealthComponent.h"
#include <chrono>
#include <iostream>

using namespace pixel;
namespace {
using Clock = std::chrono::steady_clock;

void Measure(size_t count) {
    auto catalog = std::make_shared<MonsterCatalog>();
    catalog->Definitions.push_back(MonsterDefinition{"sample"});
    Actors actors(catalog);
    std::vector<const Actor *> objects;
    for (size_t i = 0; i < count; ++i) {
        auto handle = i % 2 ? actors.SpawnMonster("sample", {}) : actors.Spawn(ActorKind::Resident, {});
        objects.push_back(actors.FindActor(handle.value()));
    }

    constexpr size_t rounds = 4096;
    size_t hits = 0;
    const auto begin = Clock::now();
    for (size_t n = 0; n < rounds; ++n)
        for (const auto *actor : objects) {
            hits += actor->GetComponent<BodyComponent>() != nullptr;
            hits += actor->GetComponent<HealthComponent>() != nullptr;
        }
    const auto lookupEnd = Clock::now();
    uint64_t generations = 0;
    for (size_t n = 0; n < rounds; ++n) {
        auto handle = actors.Spawn(ActorKind::TrainingDummy, {}).value();
        generations += handle.Generation;
        if (!actors.Remove(handle)) throw std::logic_error("could not retire benchmark actor");
    }
    const auto end = Clock::now();
    if (hits != rounds * (count + count / 2) || actors.Count() != count) throw std::logic_error("unexpected actor state");
    std::cout << count << ',' << std::chrono::duration<double, std::nano>(lookupEnd - begin).count() / (rounds * count * 2)
              << ',' << std::chrono::duration<double, std::nano>(end - lookupEnd).count() / rounds
              << ',' << hits << ',' << generations << '\n';
}
}

int main() {
    std::cout << "actor_count,component_lookup_ns,spawn_remove_ns,hits,generations\n";
    for (size_t count : {8, 64, 255}) Measure(count);
}
