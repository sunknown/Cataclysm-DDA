#pragma once
#ifndef CATA_SRC_AIM_ACTION_H
#define CATA_SRC_AIM_ACTION_H

#include <cstdint>
#include <string>

#include "advanced_inv_area.h"
#include "coordinates.h"
#include "item_location.h"
#include "ret_val.h"

class Character;
class item_uid;

enum class aim_action_kind : uint8_t {
    transfer = 0,
    drop,
};

/**
 * An AIM source or destination.
 *
 * `id` is the stable wire id the snapshot/client carries:
 *   "inventory", "worn", "wielded", "map:<x>:<y>:<z>",
 *   "vehicle:<vehicle_uid>:<part_index>", "container:<item_uid>".
 * The remaining fields are the server-side resolved form.
 */
struct aim_area_ref {
    std::string id;
    aim_location area = AIM_INVENTORY;
    tripoint_bub_ms pos = tripoint_bub_ms::zero;
    bool in_vehicle = false;
    int vehicle_part = -1;
    item_location container = item_location::nowhere;
};

// Explicit choices for actions that could otherwise prompt.
// Task 2 extends this with wear/wield, spill, favorite, ammo and item-action
// parameters.
struct aim_action_choices {
};

struct aim_action_request {
    uint32_t step_id = 0;
    aim_action_kind action = aim_action_kind::transfer;
    int64_t item = 0;
    aim_area_ref source;
    aim_area_ref destination;
    int quantity = 0;
    aim_action_choices choices;
};

// Resolve an item by its persistent UID through the bounded character/map/
// vehicle fallback in find_item_by_uid.
item_location aim_find_item( Character &who, const item_uid &uid );

// Headless validation: no prompts, no UI. Failure str() is a player-readable
// reason suitable for the plan log.
ret_val<void> aim_action_validate( Character &who, const aim_action_request &req );

// Revalidates against the live world and assigns the engine activity.
bool aim_action_start( Character &who, const aim_action_request &req, std::string &error );

// Actor construction for an already-resolved item set. The text AIM keeps its
// prompts and quantity handling and calls this so both UIs start the same
// activity.
bool aim_action_start_items( Character &who, aim_action_kind action,
                             const drop_locations &items,
                             const aim_area_ref &source, const aim_area_ref &destination,
                             std::string &error, bool allow_nested_charge_fill = false );

#endif // CATA_SRC_AIM_ACTION_H
