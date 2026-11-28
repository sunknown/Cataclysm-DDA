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
#include "vpart_position.h"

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
// container. A plan must carry that answer instead; the interactive text mode
// keeps the engine prompts.
static ret_val<void> aim_validate_spill( const item &it, bool spill_contents, bool interactive )
{
    if( interactive ) {
        return ret_val<void>::make_success();
    }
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
        bool move_as_much, bool interactive )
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
        if( destination.vehicle_part < 0 ) {
            // The text AIM names the tile, not the part: it leaves the part at
            // -1 and the insert actor picks veh_at(pos).cargo() itself. A plan
            // always names a part.
            return interactive ? ret_val<void>::make_success() :
                   aim_fail( _( "The vehicle part is no longer there." ) );
        }
        if( destination.vehicle_part >= vp->vehicle().part_count() ) {
            return aim_fail( _( "The vehicle part is no longer there." ) );
        }
        // The move-items actor has no part argument: put_into_vehicle_or_drop()
        // inserts into veh_at(dest).cargo(), the first unbroken cargo part on the
        // tile. Only that part is executable until a part-aware insert actor
        // exists, so refuse a plan that names any other part rather than letting
        // it land in a different trunk. The snapshot still lists every part.
        const std::optional<vpart_reference> cargo = vp.cargo();
        if( !cargo ) {
            return aim_fail( _( "The vehicle has no cargo space there." ) );
        }
        if( destination.vehicle_part != static_cast<int>( cargo->part_index() ) ) {
            return aim_fail( string_format(
                                 _( "Only the %s can be reached from that spot." ),
                                 cargo->part().name( false ) ) );
        }
        item copy = it;
        if( copy.count_by_charges() ) {
            copy.charges = quantity;
        }
        const int fits = cargo->vehicle().get_items( cargo->part() ).amount_can_fit( copy );
        if( fits < ( copy.count_by_charges() ? quantity : 1 ) ) {
            return aim_fail( string_format( _( "The %s is full." ), cargo->part().name( false ) ) );
        }
    }
    return ret_val<void>::make_success();
}

item_location aim_find_item( Character &who, const item_uid &uid )
{
    if( !uid.is_valid() ) {
        return item_location::nowhere;
    }
    // Seat-local first: in a co-op round the plan's owner is usually not the
    // active avatar, so a lookup that only scans get_player_character() would
    // miss every waiting seat's item.
    return find_item_by_uid( who, uid.get_value() );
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
    if( !it.is_gun() && !it.uses_magazine() ) {
        return false;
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

// Plans must not reach an engine prompt. Equipment ownership is the same
// `check_stealing` question the wear/wield actors ask interactively.
static ret_val<void> aim_validate_owned_for_plan( Character &who, const item &it, bool thief )
{
    if( it.is_owned_by( who, true ) ) {
        return ret_val<void>::make_success();
    }
    if( thief ) {
        return aim_fail( string_format(
                             _( "Stealing the %s needs the interactive item menu." ), it.tname() ) );
    }
    return aim_fail( string_format( _( "The %s belongs to someone else." ), it.tname() ) );
}

static ret_val<void> aim_validate_unload_contents( const item_location &source )
{
    if( aim_has_liquid_or_gas( *source ) ) {
        return aim_fail( string_format(
                             _( "The %s holds liquid or gas; unloading it needs the interactive menu." ),
                             source->tname() ) );
    }
    return ret_val<void>::make_success();
}

static ret_val<void> aim_validate_unload_destination( const item_location &target,
        const item_location &destination )
{
    if( !destination || destination.get_item() == nullptr ) {
        return aim_fail( _( "The destination container is no longer there." ) );
    }
    const item &dest_item = *destination;
    if( dest_item.has_flag( flag_NO_RELOAD ) ) {
        return aim_fail( _( "Destination container can't be reloaded." ) );
    }
    if( target.get_item() == &dest_item || target.eventually_contains( destination ) ) {
        return aim_fail( string_format( _( "You can't put the %s inside itself." ),
                                        target->tname() ) );
    }
    item_location dest_loc = destination;
    item_location source = target;
    for( pocket_type ptype : { pocket_type::CONTAINER, pocket_type::MAGAZINE_WELL,
                               pocket_type::MAGAZINE } ) {
        for( item *contained : source->all_items_top( ptype, true ) ) {
            item copy = *contained;
            ret_val<void> can_contain = dest_item.can_contain( copy );
            if( can_contain.success() ) {
                can_contain = dest_loc.parents_can_contain_recursive( &copy );
            }
            if( !can_contain.success() ) {
                if( can_contain.str().empty() ) {
                    return aim_fail( string_format( _( "Could not put %1$s into %2$s." ),
                                                    contained->tname(), dest_item.tname() ) );
                }
                return aim_fail( string_format( _( "Could not put %1$s into %2$s, %3$s." ),
                                                contained->tname(), dest_item.tname(),
                                                can_contain.str() ) );
            }
        }
    }
    return ret_val<void>::make_success();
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
                              const aim_action_request &req, std::string &error, bool interactive )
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
    if( !interactive ) {
        ret_val<void> valid_contents = aim_validate_unload_contents( source );
        if( !valid_contents.success() ) {
            error = valid_contents.str();
            return false;
        }
    }

    if( target->is_container() && req.destination.area == AIM_CONTAINER ) {
        if( !req.destination.container || req.destination.container.get_item() == nullptr ) {
            error = _( "The destination container is no longer there." );
            return false;
        }
        if( !interactive ) {
            ret_val<void> valid_dest = aim_validate_unload_destination( target,
                                        req.destination.container );
            if( !valid_dest.success() ) {
                error = valid_dest.str();
                return false;
            }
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

ret_val<void> aim_action_validate( Character &who, const aim_action_request &req,
                                   bool interactive )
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
        case aim_action_kind::wear: {
            if( !interactive ) {
                ret_val<void> owned = aim_validate_owned_for_plan( who, it, req.choices.thief );
                if( !owned.success() ) {
                    return owned;
                }
            }
            return req.choices.wear_instead_of_wield ? who.can_wield( it ) : who.can_wear( it );
        }
        case aim_action_kind::wield: {
            if( !interactive ) {
                ret_val<void> owned = aim_validate_owned_for_plan( who, it, req.choices.thief );
                if( !owned.success() ) {
                    return owned;
                }
            }
            return who.can_wield( it );
        }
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
            if( target->is_container() && req.destination.area == AIM_CONTAINER ) {
                if( !req.destination.container ||
                    req.destination.container.get_item() == nullptr ) {
                    return aim_fail( _( "The destination container is no longer there." ) );
                }
                if( !interactive ) {
                    ret_val<void> valid_dest = aim_validate_unload_destination( target,
                                                req.destination.container );
                    if( !valid_dest.success() ) {
                        return valid_dest;
                    }
                }
            }
            if( !interactive ) {
                return aim_validate_unload_contents( source );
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

    if( req.action == aim_action_kind::drop &&
        !aim_is_map_area( req.destination.area ) ) {
        return aim_fail( _( "You can't drop items there." ) );
    }

    // A transfer to open ground is the native screen's drop: it is the same
    // irreversible move, so it needs the same favorite answer. This stays in
    // the plan branch; the interactive text AIM already asked its question.
    const bool ground_transfer = req.action == aim_action_kind::transfer &&
                                 aim_is_map_area( req.destination.area ) &&
                                 !req.destination.in_vehicle;
    if( ( req.action == aim_action_kind::drop || ground_transfer ) &&
        target.held_by( who ) && it.is_favorite && !req.choices.confirm_favorites ) {
        return aim_fail( string_format( _( "The %s is a favorite; it was not moved." ),
                                        it.tname() ) );
    }

    // A bucket carried into a vehicle's cargo is spilled by the insert path
    // without asking. A plan answers spill up front or skips; the text UI keeps
    // its own prompt.
    if( req.destination.in_vehicle ) {
        ret_val<void> spill = aim_validate_spill( it, req.choices.spill_contents, interactive );
        if( !spill.success() ) {
            return spill;
        }
    }

    if( req.destination.area == AIM_INVENTORY ) {
        // Pickup::pick_one_up asks about theft/frozen liquid before taking the
        // item. The interactive text UI keeps those prompts; a plan must answer
        // in advance or skip.
        if( !interactive ) {
            if( !target->is_owned_by( who, true ) && !req.choices.thief ) {
                return aim_fail( string_format( _( "The %s belongs to someone else." ), it.tname() ) );
            }
            if( target->is_frozen_liquid() ) {
                return aim_fail( string_format(
                                     _( "The %s is frozen; crushing it needs the interactive pickup menu." ),
                                     target->tname() ) );
            }
        }
        ret_val<void> spill = aim_validate_spill( it, req.choices.spill_contents, interactive );
        if( !spill.success() ) {
            return spill;
        }
    }

    return aim_validate_destination( who, target, req.source, req.destination, quantity,
                                     req.choices.move_as_much, interactive );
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

bool aim_action_start( Character &who, const aim_action_request &req, std::string &error,
                       bool interactive )
{
    ret_val<void> valid = aim_action_validate( who, req, interactive );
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
        case aim_action_kind::wear: {
            if( !interactive ) {
                ret_val<void> owned = aim_validate_owned_for_plan( who, *target, req.choices.thief );
                if( !owned.success() ) {
                    error = owned.str();
                    return false;
                }
            }
            if( req.choices.wear_instead_of_wield ) {
                who.assign_activity( wield_activity_actor( target, 1 ) );
            } else {
                who.assign_activity( wear_activity_actor( std::vector<item_location>{ target },
                                    std::vector<int>{ 1 } ) );
            }
            return true;
        }
        case aim_action_kind::wield: {
            if( !interactive ) {
                ret_val<void> owned = aim_validate_owned_for_plan( who, *target, req.choices.thief );
                if( !owned.success() ) {
                    error = owned.str();
                    return false;
                }
            }
            who.assign_activity( wield_activity_actor( target, 1 ) );
            return true;
        }
        case aim_action_kind::take_off:
            if( !who.takeoff( target ) ) {
                error = _( "You can't take that item off." );
                return false;
            }
            return true;
        case aim_action_kind::unload:
            return aim_start_unload( who, target, req, error, interactive );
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
    if( !interactive && pickup && !target->is_owned_by( who, true ) ) {
        error = string_format( _( "Stealing the %s needs the interactive pickup menu." ),
                               target->tname() );
        return false;
    }
    if( !interactive && ( pickup || drop_to_vehicle ) && req.choices.spill_contents &&
        !aim_spill_for_action( who, target, error ) ) {
        return false;
    }

    drop_locations items;
    items.emplace_back( target, quantity );
    return aim_action_start_items( who, req.action, items, req.source, req.destination, error,
                                   false, interactive );
}

bool aim_action_start_items( Character &who, aim_action_kind action,
                             const drop_locations &items,
                             const aim_area_ref &source, const aim_area_ref &destination,
                             std::string &error, bool allow_nested_charge_fill, bool interactive )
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

    if( action == aim_action_kind::wear || action == aim_action_kind::wield ) {
        if( !interactive ) {
            for( const drop_location &item : items ) {
                if( !item.first ) {
                    continue;
                }
                ret_val<void> owned = aim_validate_owned_for_plan( who, *item.first, false );
                if( !owned.success() ) {
                    error = owned.str();
                    return false;
                }
            }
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
        } else {
            who.assign_activity( wield_activity_actor( items.front().first, items.front().second ) );
        }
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
        if( !interactive ) {
            for( const drop_location &item : items ) {
                if( item.first && !item.first->is_owned_by( who, true ) ) {
                    error = string_format(
                                _( "Stealing the %s needs the interactive pickup menu." ),
                                item.first->tname() );
                    return false;
                }
            }
        }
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
    const bool owned_for_plan = it.is_owned_by( who, true );
    const std::string ownership_reason = string_format(
            _( "The %s belongs to someone else and needs the interactive item menu." ), it.tname() );

    aim_action_entry wear;
    wear.action_id = "wear";
    wear.label = _( "wear" );
    const ret_val<void> can_wear = who.can_wear( it );
    wear.available = can_wear.success() && owned_for_plan;
    if( !wear.available ) {
        wear.reason = owned_for_plan ? can_wear.str() : ownership_reason;
    }
    entries.push_back( std::move( wear ) );

    aim_action_entry wield;
    wield.action_id = "wield";
    wield.label = _( "wield" );
    const ret_val<void> can_wield = who.can_wield( it );
    wield.available = can_wield.success() && owned_for_plan;
    if( !wield.available ) {
        wield.reason = owned_for_plan ? can_wield.str() : ownership_reason;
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

    // Transfer and drop are pane operations, not text-menu entries, but the
    // native screen builds them from this same schema. List every boolean the
    // server would otherwise have to ask for; the editor copies these into the
    // step and the resolver refuses a required answer that is missing.
    aim_action_entry transfer;
    transfer.action_id = "transfer";
    transfer.label = _( "transfer" );
    transfer.available = true;
    if( it.is_favorite ) {
        transfer.required_choices.push_back( { "confirm_favorites", {} } );
    }
    if( it.is_bucket_nonempty() ) {
        transfer.required_choices.push_back( { "spill_contents", {} } );
    }
    if( !owned_for_plan ) {
        transfer.required_choices.push_back( { "thief", {} } );
    }
    // Optional opt-in: a step that sets this may fill what fits and leave the
    // rest, while an unset step skips a destination that cannot take it all.
    transfer.required_choices.push_back( { "move_as_much", {} } );
    entries.push_back( std::move( transfer ) );

    aim_action_entry drop;
    drop.action_id = "drop";
    drop.label = _( "drop" );
    drop.available = loc.held_by( who );
    if( !drop.available ) {
        drop.reason = _( "You are not carrying that." );
    }
    if( it.is_favorite ) {
        drop.required_choices.push_back( { "confirm_favorites", {} } );
    }
    if( it.is_bucket_nonempty() ) {
        drop.required_choices.push_back( { "spill_contents", {} } );
    }
    entries.push_back( std::move( drop ) );

    const std::vector<item_location> sources = aim_unload_sources( loc );
    for( const item_location &source : sources ) {
        aim_action_entry unload;
        unload.action_id = "unload";
        unload.label = sources.size() == 1 ? _( "unload" ) :
                       string_format( _( "unload %s" ), source->tname() );
        const ret_val<void> source_valid = aim_validate_unload_source( source );
        const ret_val<void> contents = aim_validate_unload_contents( source );
        unload.available = source_valid.success() && contents.success();
        if( !unload.available ) {
            unload.reason = source_valid.success() ? contents.str() : source_valid.str();
        }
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
