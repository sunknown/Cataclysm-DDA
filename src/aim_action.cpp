#include "aim_action.h"

#include <optional>
#include <string>
#include <vector>

#include "activity_actor_definitions.h"
#include "character.h"
#include "character_id.h"
#include "flag.h"
#include "item.h"
#include "item_location.h"
#include "item_uid.h"
#include "map.h"
#include "string_formatter.h"
#include "translations.h"
#include "vehicle.h"

static const flag_id json_flag_NO_RELOAD( "NO_RELOAD" );
static const flag_id json_flag_NO_UNLOAD( "NO_UNLOAD" );

static ret_val<void> aim_fail( const std::string &reason )
{
    return ret_val<void>::make_failure( reason );
}

static int aim_quantity( const item &it, int requested )
{
    if( !it.count_by_charges() ) {
        return 1;
    }
    if( requested == 0 ) {
        return it.charges;
    }
    if( requested < 0 || requested > it.charges ) {
        return -1;
    }
    return requested;
}

static bool aim_same_place( const aim_area_ref &lhs, const aim_area_ref &rhs )
{
    if( lhs.area == AIM_CONTAINER || rhs.area == AIM_CONTAINER ) {
        return lhs.area == rhs.area && lhs.container == rhs.container;
    }
    if( lhs.area == AIM_INVENTORY || rhs.area == AIM_INVENTORY ) {
        return lhs.area == rhs.area;
    }
    if( lhs.area == AIM_WORN || rhs.area == AIM_WORN ) {
        return lhs.area == rhs.area;
    }
    if( lhs.area == AIM_WIELD || rhs.area == AIM_WIELD ) {
        return lhs.area == rhs.area;
    }
    return lhs.pos == rhs.pos && lhs.in_vehicle == rhs.in_vehicle;
}

static bool aim_is_map_area( aim_location area )
{
    return area >= AIM_SOUTHWEST && area <= AIM_DRAGGED;
}

static ret_val<void> aim_validate_destination( Character &who, item_location &target,
        const aim_area_ref &source, const aim_area_ref &destination, int quantity )
{
    const item &it = *target;

    if( aim_same_place( source, destination ) ) {
        return aim_fail( string_format( _( "The %1$s is already there." ), it.tname() ) );
    }

    if( destination.area == AIM_INVENTORY ) {
        if( target.held_by( who ) ) {
            return aim_fail( string_format( _( "The %1$s is already there." ), it.tname() ) );
        }
        item copy = it;
        if( copy.count_by_charges() ) {
            copy.charges = quantity;
        }
        if( !who.can_stash( copy ) ) {
            return aim_fail( string_format( _( "You have no space for the %s." ), it.tname() ) );
        }
        return ret_val<void>::make_success();
    }

    if( destination.area == AIM_CONTAINER ) {
        if( !destination.container || destination.container.get_item() == nullptr ) {
            return aim_fail( _( "The destination container is no longer there." ) );
        }
        const item &container = *destination.container;
        if( container.has_flag( json_flag_NO_RELOAD ) ) {
            return aim_fail( _( "Destination container can't be reloaded." ) );
        }
        if( target.get_item() == &container || target.eventually_contains( destination.container ) ) {
            return aim_fail( string_format( _( "You can't put the %s inside itself." ),
                                            it.tname() ) );
        }
        if( container.will_spill_if_unsealed() &&
            destination.container.where() != item_location::type::map &&
            !who.is_wielding( container ) ) {
            return aim_fail( string_format(
                                 _( "The %s would spill; it must be on the ground or wielded." ),
                                 container.tname() ) );
        }
        item copy = it;
        if( copy.count_by_charges() ) {
            copy.charges = quantity;
        }
        ret_val<void> can_contain = container.can_contain( copy );
        if( can_contain.success() ) {
            can_contain = destination.container.parents_can_contain_recursive( &copy );
        }
        if( !can_contain.success() ) {
            if( can_contain.str().empty() ) {
                return aim_fail( string_format( _( "Could not put %1$s into %2$s." ),
                                                it.tname(), container.tname() ) );
            }
            return aim_fail( string_format( _( "Could not put %1$s into %2$s, %3$s." ),
                                            it.tname(), container.tname(), can_contain.str() ) );
        }
        return ret_val<void>::make_success();
    }

    map &here = get_map();
    if( !aim_is_map_area( destination.area ) ) {
        return aim_fail( _( "That item action is not supported." ) );
    }
    if( !here.inbounds( destination.pos ) || !here.can_put_items( destination.pos ) ) {
        return aim_fail( _( "You can't put items there." ) );
    }
    if( destination.in_vehicle ) {
        const optional_vpart_position vp = here.veh_at( destination.pos );
        if( !vp ) {
            return aim_fail( _( "The vehicle is no longer there." ) );
        }
        if( destination.vehicle_part >= vp->vehicle().part_count() ) {
            return aim_fail( _( "The vehicle part is no longer there." ) );
        }
    }
    return ret_val<void>::make_success();
}

item_location aim_find_item( Character &who, const item_uid &uid )
{
    if( !uid.is_valid() ) {
        return item_location::nowhere;
    }
    item_locator_hint hint;
    hint.where = item_locator_hint::place::character;
    hint.location = who.getID();
    return find_item_by_uid( uid.get_value(), hint );
}

ret_val<void> aim_action_validate( Character &who, const aim_action_request &req )
{
    if( req.action != aim_action_kind::transfer && req.action != aim_action_kind::drop ) {
        return aim_fail( _( "That item action is not supported." ) );
    }
    if( req.quantity < 0 ) {
        return aim_fail( _( "Invalid quantity." ) );
    }

    item_location target = aim_find_item( who, item_uid( req.item ) );
    if( !target ) {
        return aim_fail( _( "The item is no longer there." ) );
    }

    const item &it = *target;
    const int quantity = aim_quantity( it, req.quantity );
    if( quantity < 0 ) {
        return aim_fail( string_format( _( "You don't have that many %s." ), it.tname() ) );
    }

    if( req.source.area == AIM_CONTAINER ) {
        if( !req.source.container || req.source.container.get_item() == nullptr ) {
            return aim_fail( _( "Source container isn't valid." ) );
        }
        if( req.source.container->has_flag( json_flag_NO_UNLOAD ) ) {
            return aim_fail( _( "Source container can't be unloaded." ) );
        }
        if( req.destination.area == AIM_INVENTORY && req.source.container.held_by( who ) ) {
            return aim_fail( _( "You already have everything in that container." ) );
        }
    }

    if( target.held_by( who ) ) {
        ret_val<void> can_drop = who.can_drop( it );
        if( !can_drop.success() ) {
            return can_drop;
        }
    }

    if( req.action == aim_action_kind::drop && !aim_is_map_area( req.destination.area ) ) {
        return aim_fail( _( "You can't drop items there." ) );
    }

    return aim_validate_destination( who, target, req.source, req.destination, quantity );
}

bool aim_action_start( Character &who, const aim_action_request &req, std::string &error )
{
    ret_val<void> valid = aim_action_validate( who, req );
    if( !valid.success() ) {
        error = valid.str();
        return false;
    }

    item_location target = aim_find_item( who, item_uid( req.item ) );
    if( !target ) {
        error = _( "The item is no longer there." );
        return false;
    }

    const int quantity = aim_quantity( *target, req.quantity );
    if( quantity <= 0 ) {
        error = string_format( _( "You don't have that many %s." ), target->tname() );
        return false;
    }

    drop_locations items;
    items.emplace_back( target, quantity );
    return aim_action_start_items( who, req.action, items, req.source, req.destination, error );
}

bool aim_action_start_items( Character &who, aim_action_kind action,
                             const drop_locations &items,
                             const aim_area_ref &source, const aim_area_ref &destination,
                             std::string &error, bool allow_nested_charge_fill )
{
    if( items.empty() ) {
        error = _( "No items to move." );
        return false;
    }

    if( action == aim_action_kind::drop ) {
        std::vector<drop_or_stash_item_info> to_drop;
        to_drop.reserve( items.size() );
        for( const drop_location &item : items ) {
            to_drop.emplace_back( item.first, item.second );
        }
        const tripoint_rel_ms placement = destination.pos - who.pos_bub();
        who.assign_activity( drop_activity_actor( to_drop, placement, !destination.in_vehicle ) );
        return true;
    }

    if( action != aim_action_kind::transfer ) {
        error = _( "That item action is not supported." );
        return false;
    }
    if( destination.area != AIM_INVENTORY && destination.area != AIM_CONTAINER &&
        !aim_is_map_area( destination.area ) ) {
        error = _( "That item action is not supported." );
        return false;
    }

    if( destination.area == AIM_INVENTORY ) {
        std::vector<item_location> target_items;
        std::vector<int> quantities;
        target_items.reserve( items.size() );
        quantities.reserve( items.size() );
        for( const drop_location &item : items ) {
            target_items.emplace_back( item.first );
            quantities.emplace_back( item.second );
        }
        const std::optional<tripoint_bub_ms> starting_pos = source.in_vehicle
                ? std::nullopt
                : std::optional<tripoint_bub_ms>( who.pos_bub() );
        who.assign_activity( pickup_activity_actor( target_items, quantities, starting_pos, false ) );
        return true;
    }

    if( destination.area == AIM_CONTAINER ) {
        if( !destination.container || destination.container.get_item() == nullptr ) {
            error = _( "The destination container is no longer there." );
            return false;
        }
        drop_locations to_insert;
        for( const drop_location &item : items ) {
            to_insert.emplace_back( item.first, item.second );
        }
        who.assign_activity( insert_item_activity_actor( destination.container, to_insert, false,
                            allow_nested_charge_fill ) );
        return true;
    }

    std::vector<item_location> target_items;
    std::vector<int> quantities;
    target_items.reserve( items.size() );
    quantities.reserve( items.size() );
    for( const drop_location &item : items ) {
        target_items.emplace_back( item.first );
        quantities.emplace_back( item.second );
    }
    const tripoint_rel_ms placement = destination.pos - who.pos_bub();
    who.assign_activity( move_items_activity_actor( target_items, quantities,
                        destination.in_vehicle, placement ) );
    return true;
}
