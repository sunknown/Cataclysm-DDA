#include "aim_action.h"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include "activity_actor_definitions.h"
#include "character.h"
#include "character_id.h"
#include "enums.h"
#include "flag.h"
#include "item.h"
#include "item_location.h"
#include "item_uid.h"
#include "map.h"
#include "string_formatter.h"
#include "translations.h"
#include "try_parse_integer.h"
#include "vehicle.h"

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

static bool aim_has_liquid_or_gas( const item &it )
{
    for( const item *content : it.all_items_top() ) {
        if( content->made_of_from_type( phase_id::LIQUID ) ||
            content->made_of_from_type( phase_id::GAS ) ) {
            return true;
        }
    }
    return false;
}

// The text pickup/drop paths ask before moving a non-empty spillable
// container. A plan must carry that answer instead.
static ret_val<void> aim_validate_spill( const item &it, bool spill_contents )
{
    if( !it.is_bucket_nonempty() ) {
        return ret_val<void>::make_success();
    }
    if( !spill_contents ) {
        return aim_fail( string_format(
                             _( "The %s would spill; store or spill its contents first." ), it.tname() ) );
    }
    if( aim_has_liquid_or_gas( it ) ) {
        return aim_fail( string_format(
                             _( "The %s holds liquid or gas; spilling it needs the interactive menu." ),
                             it.tname() ) );
    }
    return ret_val<void>::make_success();
}

static ret_val<void> aim_validate_destination( Character &who, item_location &target,
        const aim_area_ref &source, const aim_area_ref &destination, int quantity,
        bool move_as_much )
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
        if( !who.can_stash( copy ) && !move_as_much ) {
            return aim_fail( string_format( _( "You have no space for the %s." ), it.tname() ) );
        }
        return ret_val<void>::make_success();
    }

    if( destination.area == AIM_CONTAINER ) {
        if( !destination.container || destination.container.get_item() == nullptr ) {
            return aim_fail( _( "The destination container is no longer there." ) );
        }
        const item &container = *destination.container;
        if( container.has_flag( flag_NO_RELOAD ) ) {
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
        if( !can_contain.success() && !move_as_much ) {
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

static bool aim_item_can_unload( const item &it )
{
    if( it.has_flag( flag_NO_UNLOAD ) ) {
        return false;
    }
    if( it.is_container() ) {
        return !it.is_container_empty() && it.can_unload();
    }
    if( it.is_magazine() ) {
        return !it.is_container_empty();
    }
    if( it.has_flag( flag_BRASS_CATCHER ) && !it.is_container_empty() ) {
        return true;
    }
    return !it.magazines_current().empty() || it.ammo_remaining() > 0 || it.casings_count() > 0;
}

std::vector<item_location> aim_unload_sources( const item_location &loc )
{
    std::vector<item_location> sources;
    if( !loc || loc.get_item() == nullptr ) {
        return sources;
    }
    item_location base_loc = loc;
    item &base = *base_loc.get_item();
    if( base.is_container() ) {
        if( aim_item_can_unload( base ) ) {
            sources.emplace_back( loc );
        }
        return sources;
    }
    if( aim_item_can_unload( base ) ) {
        sources.emplace_back( loc );
    }
    if( !base.is_gun() || base.is_gunmod() ) {
        return sources;
    }
    for( item *mod : base.gunmods() ) {
        if( ( mod->is_gun() && !mod->has_flag( flag_NO_UNLOAD ) &&
              ( !mod->magazines_current().empty() || mod->ammo_remaining() > 0 ||
                mod->casings_count() > 0 ) ) ||
            ( mod->has_flag( flag_BRASS_CATCHER ) && !mod->is_container_empty() ) ) {
            sources.emplace_back( loc, mod );
        }
    }
    return sources;
}

static ret_val<void> aim_validate_unload_source( const item_location &source )
{
    const item &it = *source;
    if( it.has_flag( flag_NO_UNLOAD ) ) {
        if( it.has_flag( flag_RECHARGE ) || it.has_flag( flag_USE_UPS ) ) {
            return aim_fail( string_format( _( "You can't unload a rechargeable %s!" ),
                                            it.tname() ) );
        }
        return aim_fail( string_format( _( "You can't unload a %s!" ), it.tname() ) );
    }
    if( it.is_container() ) {
        if( it.is_container_empty() ) {
            return aim_fail( string_format( _( "The %s is already empty!" ), it.tname() ) );
        }
        if( !it.can_unload() ) {
            return aim_fail( string_format( _( "The %s can't be unloaded in its current state!" ),
                                            it.tname() ) );
        }
        return ret_val<void>::make_success();
    }
    if( it.is_magazine() ) {
        if( it.is_container_empty() ) {
            return aim_fail( string_format( _( "The %s is already empty!" ), it.tname() ) );
        }
        return ret_val<void>::make_success();
    }
    if( !it.uses_magazine() && !it.has_flag( flag_BRASS_CATCHER ) ) {
        return aim_fail( string_format( _( "You can't unload a %s!" ), it.tname() ) );
    }
    if( it.magazines_current().empty() && it.ammo_remaining() <= 0 && it.casings_count() <= 0 &&
        !( it.has_flag( flag_BRASS_CATCHER ) && !it.is_container_empty() ) ) {
        if( it.is_tool() ) {
            return aim_fail( string_format( _( "Your %s isn't charged." ), it.tname() ) );
        }
        return aim_fail( string_format( _( "Your %s isn't loaded." ), it.tname() ) );
    }
    return ret_val<void>::make_success();
}

static item_location aim_pick_unload_source( const std::vector<item_location> &sources,
        int64_t requested )
{
    if( requested <= 0 ) {
        return sources.size() == 1 ? sources.front() : item_location::nowhere;
    }
    for( const item_location &source : sources ) {
        if( source->uid().get_value() == requested ) {
            return source;
        }
    }
    return item_location::nowhere;
}

static int aim_unload_moves( Character &who, const item &source )
{
    int moves = 0;
    if( source.is_container() ) {
        for( const item *content : source.all_items_top() ) {
            moves += std::max( who.item_handling_cost( *content ), 1 );
        }
    } else if( source.is_magazine() ) {
        for( const item *content : source.all_items_top() ) {
            moves += who.item_reload_cost( source, *content, content->charges );
        }
    }
    return std::max( moves, std::max( who.item_handling_cost( source ), 1 ) );
}

static bool aim_start_unload( Character &who, const item_location &target,
                              const aim_action_request &req, std::string &error )
{
    const std::vector<item_location> sources = aim_unload_sources( target );
    if( sources.empty() ) {
        error = _( "Nothing to unload." );
        return false;
    }
    const item_location source = aim_pick_unload_source( sources, req.choices.ammo );
    if( !source ) {
        error = sources.size() > 1 ? _( "Unload which source?" ) :
                _( "That unload source is no longer there." );
        return false;
    }
    ret_val<void> valid_source = aim_validate_unload_source( source );
    if( !valid_source.success() ) {
        error = valid_source.str();
        return false;
    }

    if( target->is_container() && req.destination.area == AIM_CONTAINER ) {
        if( !req.destination.container || req.destination.container.get_item() == nullptr ) {
            error = _( "The destination container is no longer there." );
            return false;
        }
        item_location unload_target = target;
        drop_locations contents;
        for( pocket_type ptype : { pocket_type::CONTAINER, pocket_type::MAGAZINE_WELL,
                                   pocket_type::MAGAZINE } ) {
            for( item *contained : unload_target->all_items_top( ptype, true ) ) {
                const int count = contained->count_by_charges() ? contained->charges : 1;
                contents.emplace_back( item_location( unload_target, contained ), count );
            }
        }
        if( contents.empty() ) {
            error = _( "Nothing to unload." );
            return false;
        }
        who.assign_activity( insert_item_activity_actor( req.destination.container, contents, false ) );
        return true;
    }

    who.assign_activity( unload_activity_actor( aim_unload_moves( who, *source ), source ) );
    return true;
}

static ret_val<void> aim_validate_read( Character &who, const item_location &target )
{
    if( who.as_avatar() == nullptr ) {
        return aim_fail( _( "Only the active avatar can read from an item plan." ) );
    }
    std::vector<std::string> reasons;
    if( who.get_book_reader( *target, reasons ) == nullptr ) {
        return aim_fail( reasons.empty() ? _( "You can't read that." ) : reasons.front() );
    }
    return ret_val<void>::make_success();
}

static bool aim_parse_ammo_param( const std::string &params, int64_t &ammo_uid )
{
    if( params.empty() ) {
        return false;
    }
    const ret_val<long long> parsed = try_parse_integer<long long>( params, false );
    if( !parsed.success() || parsed.value() <= 0 ) {
        return false;
    }
    ammo_uid = static_cast<int64_t>( parsed.value() );
    return true;
}

static ret_val<void> aim_validate_reload( Character &who, const item_location &target,
        const std::string &params )
{
    if( who.rate_action_reload( *target ) == hint_rating::cant ) {
        return aim_fail( string_format( _( "You can't reload a %s!" ), target->tname() ) );
    }
    int64_t ammo_uid = 0;
    if( !aim_parse_ammo_param( params, ammo_uid ) ) {
        return aim_fail( _( "The reload action needs an ammo item." ) );
    }
    std::vector<item::reload_option> options;
    who.list_ammo( target, options, true, true );
    for( const item::reload_option &option : options ) {
        if( option.ammo && option.ammo->uid().get_value() == ammo_uid ) {
            return ret_val<void>::make_success();
        }
    }
    return aim_fail( _( "That ammo is no longer available." ) );
}

static ret_val<void> aim_validate_item_action( Character &who, const item_location &target,
        const aim_action_request &req )
{
    if( req.choices.action_id == "read" ) {
        return aim_validate_read( who, target );
    }
    if( req.choices.action_id == "reload" ) {
        return aim_validate_reload( who, target, req.choices.action_params );
    }
    if( req.choices.action_id == "activate" ) {
        return aim_fail( _( "Activation needs the interactive item menu." ) );
    }
    return aim_fail( _( "Unknown item action." ) );
}

static bool aim_start_read( Character &who, item_location target, std::string &error )
{
    if( who.as_avatar() == nullptr ) {
        error = _( "Only the active avatar can read from an item plan." );
        return false;
    }
    std::vector<std::string> reasons;
    const Character *reader = who.get_book_reader( *target, reasons );
    if( reader == nullptr ) {
        error = reasons.empty() ? _( "You can't read that." ) : reasons.front();
        return false;
    }
    item_location ereader = item_location::nowhere;
    who.assign_activity( read_activity_actor( who.time_to_read( *target, *reader ), target, ereader,
                         false ) );
    return true;
}

static bool aim_start_reload( Character &who, const item_location &target,
                              const aim_action_request &req, std::string &error )
{
    int64_t ammo_uid = 0;
    if( !aim_parse_ammo_param( req.choices.action_params, ammo_uid ) ) {
        error = _( "The reload action needs an ammo item." );
        return false;
    }
    std::vector<item::reload_option> options;
    who.list_ammo( target, options, true, true );
    for( item::reload_option &option : options ) {
        if( option.ammo && option.ammo->uid().get_value() == ammo_uid ) {
            who.assign_activity( reload_activity_actor( std::move( option ) ) );
            return true;
        }
    }
    error = _( "That ammo is no longer available." );
    return false;
}

ret_val<void> aim_action_validate( Character &who, const aim_action_request &req )
{
    if( req.quantity < 0 ) {
        return aim_fail( _( "Invalid quantity." ) );
    }

    item_location target = aim_find_item( who, item_uid( req.item ) );
    if( !target ) {
        return aim_fail( _( "The item is no longer there." ) );
    }

    const item &it = *target;

    switch( req.action ) {
        case aim_action_kind::wear:
            return req.choices.wear_instead_of_wield ? who.can_wield( it ) : who.can_wear( it );
        case aim_action_kind::wield:
            return who.can_wield( it );
        case aim_action_kind::take_off:
            return who.can_takeoff( it );
        case aim_action_kind::unload: {
            const std::vector<item_location> sources = aim_unload_sources( target );
            if( sources.empty() ) {
                return aim_fail( _( "Nothing to unload." ) );
            }
            const item_location source = aim_pick_unload_source( sources, req.choices.ammo );
            if( !source ) {
                return aim_fail( sources.size() > 1 ? _( "Unload which source?" ) :
                                 _( "That unload source is no longer there." ) );
            }
            ret_val<void> valid_source = aim_validate_unload_source( source );
            if( !valid_source.success() ) {
                return valid_source;
            }
            if( target->is_container() && req.destination.area == AIM_CONTAINER &&
                ( !req.destination.container ||
                  req.destination.container.get_item() == nullptr ) ) {
                return aim_fail( _( "The destination container is no longer there." ) );
            }
            return ret_val<void>::make_success();
        }
        case aim_action_kind::item_action:
            return aim_validate_item_action( who, target, req );
        case aim_action_kind::transfer:
        case aim_action_kind::drop:
            break;
    }

    const int quantity = aim_quantity( it, req.quantity );
    if( quantity < 0 ) {
        return aim_fail( string_format( _( "You don't have that many %s." ), it.tname() ) );
    }

    if( req.source.area == AIM_CONTAINER ) {
        if( !req.source.container || req.source.container.get_item() == nullptr ) {
            return aim_fail( _( "Source container isn't valid." ) );
        }
        if( req.source.container->has_flag( flag_NO_UNLOAD ) ) {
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

    if( req.action == aim_action_kind::drop ) {
        if( !aim_is_map_area( req.destination.area ) ) {
            return aim_fail( _( "You can't drop items there." ) );
        }
        if( target.held_by( who ) && it.is_favorite && !req.choices.confirm_favorites ) {
            return aim_fail( string_format( _( "The %s is a favorite; it was not dropped." ),
                                            it.tname() ) );
        }
        if( req.destination.in_vehicle ) {
            ret_val<void> spill = aim_validate_spill( it, req.choices.spill_contents );
            if( !spill.success() ) {
                return spill;
            }
        }
    }

    if( req.destination.area == AIM_INVENTORY ) {
        // Pickup::pick_one_up asks about theft before taking a non-owned item.
        // The text UI keeps that prompt; a plan cannot answer it, so start
        // refuses below even when the caller already chose to steal.
        if( !target->is_owned_by( who, true ) && !req.choices.thief ) {
            return aim_fail( string_format( _( "The %s belongs to someone else." ), it.tname() ) );
        }
        if( target->is_frozen_liquid() ) {
            return aim_fail( string_format(
                                 _( "The %s is frozen; crushing it needs the interactive pickup menu." ),
                                 target->tname() ) );
        }
        ret_val<void> spill = aim_validate_spill( it, req.choices.spill_contents );
        if( !spill.success() ) {
            return spill;
        }
    }

    return aim_validate_destination( who, target, req.source, req.destination, quantity,
                                     req.choices.move_as_much );
}

static bool aim_spill_for_action( Character &who, item_location &target, std::string &error )
{
    if( !target->is_bucket_nonempty() ) {
        return true;
    }
    if( !target->spill_contents( who ) || target->is_bucket_nonempty() ) {
        error = string_format( _( "Could not spill the contents of the %s." ), target->tname() );
        return false;
    }
    return true;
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

    switch( req.action ) {
        case aim_action_kind::wear:
            if( req.choices.wear_instead_of_wield ) {
                who.assign_activity( wield_activity_actor( target, 1 ) );
            } else {
                who.assign_activity( wear_activity_actor( std::vector<item_location>{ target },
                                    std::vector<int>{ 1 } ) );
            }
            return true;
        case aim_action_kind::wield:
            who.assign_activity( wield_activity_actor( target, 1 ) );
            return true;
        case aim_action_kind::take_off:
            if( !who.takeoff( target ) ) {
                error = _( "You can't take that item off." );
                return false;
            }
            return true;
        case aim_action_kind::unload:
            return aim_start_unload( who, target, req, error );
        case aim_action_kind::item_action:
            if( req.choices.action_id == "read" ) {
                return aim_start_read( who, target, error );
            }
            if( req.choices.action_id == "reload" ) {
                return aim_start_reload( who, target, req, error );
            }
            error = _( "Activation needs the interactive item menu." );
            return false;
        case aim_action_kind::transfer:
        case aim_action_kind::drop:
            break;
    }

    const int quantity = aim_quantity( *target, req.quantity );
    if( quantity <= 0 ) {
        error = string_format( _( "You don't have that many %s." ), target->tname() );
        return false;
    }

    const bool pickup = req.action == aim_action_kind::transfer &&
                        req.destination.area == AIM_INVENTORY;
    const bool drop_to_vehicle = req.action == aim_action_kind::drop &&
                                 req.destination.in_vehicle;
    if( pickup && !target->is_owned_by( who, true ) ) {
        error = string_format( _( "Stealing the %s needs the interactive pickup menu." ),
                               target->tname() );
        return false;
    }
    if( ( pickup || drop_to_vehicle ) && req.choices.spill_contents &&
        !aim_spill_for_action( who, target, error ) ) {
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

    if( action == aim_action_kind::wear ) {
        std::vector<item_location> target_items;
        std::vector<int> quantities;
        target_items.reserve( items.size() );
        quantities.reserve( items.size() );
        for( const drop_location &item : items ) {
            target_items.emplace_back( item.first );
            quantities.emplace_back( item.second );
        }
        who.assign_activity( wear_activity_actor( std::move( target_items ),
                            std::move( quantities ) ) );
        return true;
    }

    if( action == aim_action_kind::wield ) {
        who.assign_activity( wield_activity_actor( items.front().first, items.front().second ) );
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

std::vector<aim_action_entry> aim_available_actions( Character &who, const item_location &loc )
{
    std::vector<aim_action_entry> entries;
    if( !loc || loc.get_item() == nullptr ) {
        return entries;
    }
    const item &it = *loc;

    aim_action_entry wear;
    wear.action_id = "wear";
    wear.label = _( "wear" );
    const ret_val<void> can_wear = who.can_wear( it );
    wear.available = can_wear.success();
    if( !wear.available ) {
        wear.reason = can_wear.str();
    }
    entries.push_back( std::move( wear ) );

    aim_action_entry wield;
    wield.action_id = "wield";
    wield.label = _( "wield" );
    const ret_val<void> can_wield = who.can_wield( it );
    wield.available = can_wield.success();
    if( !wield.available ) {
        wield.reason = can_wield.str();
    }
    entries.push_back( std::move( wield ) );

    if( it.is_armor() ) {
        aim_action_entry take_off;
        take_off.action_id = "take_off";
        take_off.label = _( "take off" );
        const ret_val<void> can_take_off = who.can_takeoff( it );
        take_off.available = can_take_off.success();
        if( !take_off.available ) {
            take_off.reason = can_take_off.str();
        }
        entries.push_back( std::move( take_off ) );
    }

    if( it.is_book() ) {
        aim_action_entry read;
        read.action_id = "read";
        read.label = _( "read" );
        if( who.as_avatar() == nullptr ) {
            read.reason = _( "Only the active avatar can read from an item plan." );
        } else {
            std::vector<std::string> reasons;
            read.available = who.get_book_reader( it, reasons ) != nullptr;
            if( !read.available ) {
                read.reason = reasons.empty() ? _( "You can't read that." ) : reasons.front();
            }
        }
        entries.push_back( std::move( read ) );
    }

    if( who.rate_action_reload( it ) != hint_rating::cant ) {
        aim_action_entry reload;
        reload.action_id = "reload";
        reload.label = _( "reload" );
        std::vector<item::reload_option> options;
        who.list_ammo( loc, options, true, true );
        std::vector<int64_t> ammo;
        for( const item::reload_option &option : options ) {
            if( option.ammo ) {
                ammo.push_back( option.ammo->uid().get_value() );
            }
        }
        std::sort( ammo.begin(), ammo.end() );
        ammo.erase( std::unique( ammo.begin(), ammo.end() ), ammo.end() );
        reload.available = !ammo.empty();
        if( !reload.available ) {
            reload.reason = string_format( _( "You have nothing to reload the %s with." ),
                                           it.tname() );
        }
        reload.required_choices.push_back( { "action_params", std::move( ammo ) } );
        entries.push_back( std::move( reload ) );
    }

    if( it.type->has_use() || it.item_has_uses_recursive() ) {
        aim_action_entry activate;
        activate.action_id = "activate";
        activate.label = _( "activate" );
        activate.reason = _( "Activation needs the interactive item menu." );
        entries.push_back( std::move( activate ) );
    }

    const std::vector<item_location> sources = aim_unload_sources( loc );
    for( const item_location &source : sources ) {
        aim_action_entry unload;
        unload.action_id = "unload";
        unload.label = sources.size() == 1 ? _( "unload" ) :
                       string_format( _( "unload %s" ), source->tname() );
        unload.available = true;
        if( sources.size() > 1 ) {
            unload.required_choices.push_back( { "ammo", { source->uid().get_value() } } );
        }
        entries.push_back( std::move( unload ) );
    }

    return entries;
}

std::vector<aim_action_entry> aim_available_actions( Character &who, const item_uid &uid )
{
    return aim_available_actions( who, aim_find_item( who, uid ) );
}
