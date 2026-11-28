#pragma once
#ifndef CATA_SRC_AIM_ACTION_H
#define CATA_SRC_AIM_ACTION_H

#include <cstdint>
#include <string>
#include <vector>

#include "advanced_inv_area.h"
#include "coordinates.h"
#include "item_location.h"
#include "ret_val.h"

class Character;
class item_uid;

enum class aim_action_kind : uint8_t {
    transfer = 0,
    drop,
    wear,
    wield,
    take_off,
    unload,
    item_action,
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
struct aim_action_choices {
    // Start the wield actor even though the step is kind `wear`.
    bool wear_instead_of_wield = false;
    // The caller accepts emptying a spillable container before it is moved.
    bool spill_contents = false;
    // The caller accepts moving favorite items.
    bool confirm_favorites = false;
    // The caller accepts moving only what fits in the destination.
    bool move_as_much = false;
    // The caller asks to take a non-owned item.
    bool thief = false;
    // Source item UID for `unload` (the gun or a gunmod), never an ammo type.
    int64_t ammo = 0;
    // `item_action` id ("read", "reload", "activate").
    std::string action_id;
    // Opaque server-defined parameters for `item_action`; for `reload` this is
    // the ammo item UID in decimal.
    std::string action_params;
};

// One choice the caller must supply before an action entry can start.
// `name` names the `aim_action_choices` field; `item_options` lists the item
// UIDs accepted for item-selection choices (e.g. the unload source).
struct aim_action_choice_requirement {
    std::string name;
    std::vector<int64_t> item_options;
};

/**
 * One action offered for an item. Stable serializable schema: Task 3's
 * snapshot carries it and the client renders label/reason.
 *
 * `transfer` and `drop` are pane operations rather than text-menu entries, but
 * they appear here too so the native screen can copy their required boolean
 * choices (`confirm_favorites`, `spill_contents`, `thief`, `move_as_much`)
 * into a step instead of guessing. A boolean choice has no `item_options`.
 */
struct aim_action_entry {
    std::string action_id;
    std::string label;
    bool available = false;
    std::string reason;
    std::vector<aim_action_choice_requirement> required_choices;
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
//
// `interactive` is false for plans (the default) and true only for the text
// item UI, which keeps its own prompts. Plan mode refuses any path that could
// reach an engine question (theft, frozen/liquid handling, spill) before an
// actor is started; interactive mode preserves the old text behavior.
ret_val<void> aim_action_validate( Character &who, const aim_action_request &req,
                                   bool interactive = false );

// Revalidates against the live world and assigns the engine activity.
// `take_off` is immediate and assigns no activity.
bool aim_action_start( Character &who, const aim_action_request &req, std::string &error,
                       bool interactive = false );

// Actor construction for an already-resolved item set. The text AIM keeps its
// prompts and quantity handling and calls this so both UIs start the same
// activity.
bool aim_action_start_items( Character &who, aim_action_kind action,
                             const drop_locations &items,
                             const aim_area_ref &source, const aim_area_ref &destination,
                             std::string &error, bool allow_nested_charge_fill = false,
                             bool interactive = false );

// Actions the text item menu offers for an item. The `item_location` overload
// is the R15 path for a resolved non-active seat item; the UID overload uses
// aim_find_item.
std::vector<aim_action_entry> aim_available_actions( Character &who, const item_location &item );
std::vector<aim_action_entry> aim_available_actions( Character &who, const item_uid &uid );

// Unload sources in the text menu's order: the item itself for containers and
// magazines, otherwise the gun and its loadable gunmods. Empty when nothing
// can be unloaded.
std::vector<item_location> aim_unload_sources( const item_location &item );

#endif // CATA_SRC_AIM_ACTION_H
