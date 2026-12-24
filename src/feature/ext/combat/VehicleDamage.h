#pragma once

#include <functional>

class Actor;
class ActorHurtResult;

namespace gf::combat::ext {

// A vehicle may drop itself inside the engine's damage call, without a mob death
// event. The observer must call the continuation exactly once, synchronously.
using VehicleHurt = std::function<ActorHurtResult(Actor&, std::function<ActorHurtResult()> const&)>;
void setVehicleHurt(VehicleHurt handler);

} // namespace gf::combat::ext
