#pragma once

// Simulation components. Plain data only; all logic lives in systems inside World.

#include <cstdint>
#include <memory>

#include "rts/core/fixed.hpp"
#include "rts/sim/flowfield.hpp"
#include "rts/sim/map.hpp"

namespace rts::sim {

using TeamId = std::uint8_t;

struct Transform {
    FVec2 pos;
    FVec2 prevPos;          // position at the start of the last tick, for render interpolation
    FVec2 facing{1_fx, 0_fx};  // unit vector
};

struct Velocity {
    FVec2 v;
};

struct Mobility {
    Fixed maxSpeed = 8_fx;  // m/s
    Fixed accel = 16_fx;    // m/s^2
    Fixed radius = 1_fx;    // m, used for separation
    MoveLayer layer = MoveLayer::Land;
};

struct Owner {
    TeamId team = 0;
};

struct Vision {
    Fixed range = 60_fx;  // m
};

// Which unit definition this entity uses. Rendering looks up models by this id.
struct UnitKind {
    std::uint16_t id = 0;
};

struct MoveOrder {
    FVec2 slot;                                // this unit's own destination inside the formation
    FVec2 goal;                                // centre of the formation
    Fixed directRadius = 12_fx;                // steer straight to the slot once this close to the goal
    std::shared_ptr<const FlowField> field;    // shared by every unit in the same order
    Fixed bestDist = Fixed::max();
    std::uint16_t ticksWithoutProgress = 0;
};

}  // namespace rts::sim
