#pragma once
#ifndef CATA_SRC_AIM_SNAPSHOT_H
#define CATA_SRC_AIM_SNAPSHOT_H

#include <cstdint>
#include <string>
#include <vector>

#include "aim_action.h"
#include "coordinates.h"
#include "units.h"

class Character;

/**
 * One selectable source/destination area in the native AIM snapshot.
 *
 * `id` is the stable wire id:
 *   "inventory", "worn", "wielded", "map:<x>:<y>:<z>",
 *   "vehicle:<token>:<part_index>", "container:<item_uid>".
 * Vehicle tokens are session-stable; reset with `aim_reset_vehicle_tokens()`.
 */
struct aim_area_row {
    std::string id;
    std::string label;
    tripoint_bub_ms pos = tripoint_bub_ms::zero;
    bool in_vehicle = false;
    int vehicle_part = -1;
    // Set for "container:<uid>" areas, otherwise 0.
    int64_t container_uid = 0;
    // Area totals. Item weight/volume already include charges and contents, so
    // these are summed once per top-level item or per direct container child.
    units::volume volume = 0_ml;
    units::mass weight = 0_gram;
};

/**
 * One flat item row. Containers are emitted before their contents; the client
 * reconstructs depth from `parent_uid`.
 */
struct aim_item_row {
    int64_t uid = 0;
    // Immediate container item UID, or 0 for a top-level row.
    int64_t parent_uid = 0;
    // The area this row is listed in: a top-level area id for a top-level row,
    // "container:<parent_uid>" for a nested row. A container area therefore
    // lists its direct children only.
    std::string area;
    std::string name;
    std::string type_id;
    std::string category;
    int count = 0;
    units::mass weight = 0_gram;
    units::volume volume = 0_ml;
    units::length length = 0_mm;
    bool favorite = false;
    bool worn = false;
    bool wielded = false;
    bool container = false;
    bool sealed = false;
    std::vector<aim_action_entry> actions;
};

/**
 * One plan step for the snapshot. This is a wire struct independent of the
 * Task 5 queue; the resolver maps its steps into these rows.
 */
struct aim_plan_row {
    uint32_t step_id = 0;
    std::string action;
    int64_t item = 0;
    std::string source;
    std::string destination;
    int quantity = 0;
    std::string label;
    std::string status;
    std::string reason;
};

struct aim_snapshot {
    uint32_t rev = 0;
    tripoint_bub_ms pos = tripoint_bub_ms::zero;
    units::mass carried_weight = 0_gram;
    units::volume carried_volume = 0_ml;
    std::vector<aim_area_row> areas;
    std::vector<aim_item_row> items;
    std::vector<aim_plan_row> plan;
};

/**
 * Build the headless inventory snapshot for one seat.
 *
 * Reads `who` directly; it never activates the seat and never calls
 * `get_avatar()`/`get_player_character()`. Item actions use the resolved
 * `item_location` overload, so a waiting seat sees its own inventory.
 */
aim_snapshot aim_build_snapshot( const Character &who, uint32_t rev );

// The live vehicle behind a session token, or nullptr once it has left the
// map. The executor resolves a plan's opaque `vehicle:<token>:<part>` area
// live through this: liveness is proved against the map's own vehicle list
// before any pointer is used, and tokens for destroyed vehicles are pruned.
class vehicle;
vehicle *aim_vehicle_from_token( uint64_t token );

// Session/test hook: forget every vehicle token so a new session starts at 1.
void aim_reset_vehicle_tokens();

#endif // CATA_SRC_AIM_SNAPSHOT_H
