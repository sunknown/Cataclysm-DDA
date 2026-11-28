#include <cstdint>
#include <string>
#include <utility>

#include "aim_action.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_catch.h"
#include "colony.h"
#include "coordinates.h"
#include "item.h"
#include "item_location.h"
#include "item_uid.h"
#include "map.h"
#include "map_helpers.h"
#include "map_helpers_tests.h"
#include "map_selector.h"
#include "npc.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "pocket_type.h"
#include "point.h"
#include "ret_val.h"
#include "type_id.h"
#include "vehicle.h"
#include "vpart_position.h"

static const itype_id itype_test_9mm_ammo( "test_9mm_ammo" );
static const itype_id itype_test_backpack( "test_backpack" );
static const itype_id itype_test_book( "test_book" );
static const itype_id itype_test_flashlight( "test_flashlight" );
static const itype_id itype_test_glockmag( "test_glockmag" );
static const itype_id itype_test_multimag_aux_gun( "test_multimag_aux_gun" );
static const itype_id itype_test_multimag_gun( "test_multimag_gun" );
static const itype_id itype_test_multimag_gun_integral_ammo( "test_multimag_gun_integral_ammo" );
static const itype_id itype_test_liquid_1ml( "test_liquid_1ml" );
static const itype_id itype_test_rock( "test_rock" );
static const itype_id itype_test_watertight_open_sealed_container_250ml(
    "test_watertight_open_sealed_container_250ml" );
static const itype_id itype_glockmag( "glockmag" );
static const itype_id itype_9mm( "9mm" );
static const itype_id itype_battery( "battery" );
static const itype_id itype_heavy_battery_cell( "heavy_battery_cell" );
static const itype_id itype_bottle_plastic( "bottle_plastic" );
static const itype_id itype_water( "water" );

static const vpart_id vpart_cargo_bag( "cargo_bag" );
static const vpart_id vpart_frame( "frame" );
static const vproto_id vehicle_prototype_none( "none" );

static const activity_id ACT_READ( "ACT_READ" );
static const activity_id ACT_RELOAD( "ACT_RELOAD" );
static const activity_id ACT_UNLOAD( "ACT_UNLOAD" );
static const activity_id ACT_WIELD( "ACT_WIELD" );

static avatar &aim_setup()
{
    clear_avatar();
    clear_map_without_vision();
    avatar &u = get_avatar();
    u.wear_item( item( itype_test_backpack ), false );
    return u;
}

static aim_area_ref aim_ref( aim_location area, const tripoint_bub_ms &pos )
{
    aim_area_ref ref;
    ref.id = pos.to_string();
    ref.area = area;
    ref.pos = pos;
    return ref;
}

static aim_area_ref aim_inventory_ref()
{
    aim_area_ref ref;
    ref.id = "inventory";
    ref.area = AIM_INVENTORY;
    ref.pos = get_avatar().pos_bub();
    return ref;
}

static aim_area_ref aim_worn_ref()
{
    aim_area_ref ref;
    ref.id = "worn";
    ref.area = AIM_WORN;
    ref.pos = get_avatar().pos_bub();
    return ref;
}

static aim_area_ref aim_wield_ref()
{
    aim_area_ref ref;
    ref.id = "wielded";
    ref.area = AIM_WIELD;
    ref.pos = get_avatar().pos_bub();
    return ref;
}

static int64_t aim_worn_uid( const avatar &who, const itype_id &type )
{
    std::vector<const item *> worn;
    who.worn.inv_dump( worn );
    for( const item *it : worn ) {
        if( it->typeId() == type ) {
            return it->uid().get_value();
        }
    }
    return 0;
}

static item_location aim_inventory_item( avatar &who, const itype_id &type )
{
    for( item *it : who.inv_dump() ) {
        if( it->typeId() == type ) {
            return item_location( who, it );
        }
    }
    return item_location::nowhere;
}

static const aim_action_entry *aim_find_entry( const std::vector<aim_action_entry> &entries,
        const std::string &action_id )
{
    for( const aim_action_entry &entry : entries ) {
        if( entry.action_id == action_id ) {
            return &entry;
        }
    }
    return nullptr;
}

static item aim_loaded_mag( const itype_id &mag_type, int charges )
{
    item mag( mag_type );
    mag.put_in( item( itype_9mm, calendar::turn, charges ), pocket_type::MAGAZINE );
    return mag;
}

static bool stack_has_type( const tripoint_bub_ms &pos, const itype_id &type )
{
    for( item &it : get_map().i_at( pos ) ) {
        if( it.typeId() == type ) {
            return true;
        }
    }
    return false;
}

static bool stack_has_uid( const tripoint_bub_ms &pos, int64_t uid )
{
    for( item &it : get_map().i_at( pos ) ) {
        if( it.uid().get_value() == uid ) {
            return true;
        }
    }
    return false;
}

// map::add_item copies the item, and item copies mint a fresh UID. Expose the
// destination colony through the protected item_stack pointer so the item
// object itself can be moved between map stacks, preserving its UID.
class writable_map_stack : public map_stack
{
    public:
        explicit writable_map_stack( const map_stack &stack ) : map_stack( stack ) {}
        cata::colony<item> &colony() {
            return *items;
        }
};

static void move_map_item( const tripoint_bub_ms &from, const tripoint_bub_ms &to, item *target )
{
    map_stack source = get_map().i_at( from );
    map_stack::iterator iter = source.get_iterator_from_pointer( target );
    item moved = std::move( *iter );
    source.erase( iter );
    writable_map_stack( get_map().i_at( to ) ).colony().insert( std::move( moved ) );
}

TEST_CASE( "aim_action_resolves_uid_after_move", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms origin = u.pos_bub();
    const tripoint_bub_ms dest = origin + tripoint_rel_ms( 4, 0, 0 );

    item &spawned = here.add_item_or_charges( origin, item( itype_test_rock ) );
    const int64_t uid = spawned.uid().get_value();

    move_map_item( origin, dest, &spawned );
    REQUIRE( here.i_at( origin ).empty() );
    REQUIRE( stack_has_uid( dest, uid ) );

    item_location found = aim_find_item( u, item_uid( uid ) );
    REQUIRE( found );
    CHECK( found.pos_bub( here ) == dest );
    CHECK( found->uid().get_value() == uid );
}

TEST_CASE( "aim_action_transfers_ground_to_inventory", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms pos = u.pos_bub();

    item &spawned = here.add_item_or_charges( pos, item( itype_test_rock ) );
    const int64_t uid = spawned.uid().get_value();

    aim_action_request req;
    req.action = aim_action_kind::transfer;
    req.item = uid;
    req.source = aim_ref( AIM_CENTER, pos );
    req.destination = aim_inventory_ref();
    req.quantity = 1;

    ret_val<void> valid = aim_action_validate( u, req );
    INFO( valid.str() );
    REQUIRE( valid.success() );

    std::string error;
    REQUIRE( aim_action_start( u, req, error ) );
    process_activity( u );

    CHECK( here.i_at( pos ).empty() );
    CHECK_FALSE( aim_find_item( u, item_uid( uid ) ) );
    CHECK( u.items_with( []( const item & it ) {
        return it.typeId() == itype_test_rock;
    } ).size() == 1 );
}

TEST_CASE( "aim_action_transfers_container_to_inventory", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms pos = u.pos_bub();

    item &container = here.add_item_or_charges( pos, item( itype_test_backpack ) );
    REQUIRE( container.put_in( item( itype_test_rock ), pocket_type::CONTAINER ).success() );
    REQUIRE_FALSE( container.empty_container() );
    item *inside = container.get_contents().all_items_top().front();
    REQUIRE( inside != nullptr );

    item_location container_loc( map_cursor( u.pos_abs() ), &container );
    item_location item_loc( container_loc, inside );

    aim_action_request req;
    req.action = aim_action_kind::transfer;
    req.item = inside->uid().get_value();
    req.source = aim_ref( AIM_CONTAINER, pos );
    req.source.container = container_loc;
    req.destination = aim_inventory_ref();
    req.quantity = 1;

    ret_val<void> valid = aim_action_validate( u, req );
    INFO( valid.str() );
    REQUIRE( valid.success() );

    std::string error;
    REQUIRE( aim_action_start( u, req, error ) );
    process_activity( u );

    CHECK( container.empty_container() );
    CHECK( u.items_with( []( const item & it ) {
        return it.typeId() == itype_test_rock;
    } ).size() == 1 );
}

TEST_CASE( "aim_action_skips_missing_item", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms pos = u.pos_bub();

    item &spawned = here.add_item_or_charges( pos, item( itype_test_rock ) );
    const int64_t uid = spawned.uid().get_value();
    item_location( map_cursor( u.pos_abs() ), &spawned ).remove_item();

    aim_action_request req;
    req.action = aim_action_kind::transfer;
    req.item = uid;
    req.source = aim_ref( AIM_CENTER, pos );
    req.destination = aim_inventory_ref();
    req.quantity = 1;

    ret_val<void> valid = aim_action_validate( u, req );
    CHECK_FALSE( valid.success() );
    CHECK( valid.str().find( "no longer there" ) != std::string::npos );

    std::string error;
    CHECK_FALSE( aim_action_start( u, req, error ) );
    CHECK( error.find( "no longer there" ) != std::string::npos );
}

TEST_CASE( "aim_action_drops_to_ground", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms pos = u.pos_bub();
    const tripoint_bub_ms dest = pos + tripoint_rel_ms( 1, 0, 0 );

    item_location added = u.i_add( item( itype_test_rock ) );
    REQUIRE( added );
    const int64_t uid = added->uid().get_value();

    aim_action_request req;
    req.action = aim_action_kind::drop;
    req.item = uid;
    req.source = aim_inventory_ref();
    req.destination = aim_ref( AIM_EAST, dest );
    req.quantity = 1;

    ret_val<void> valid = aim_action_validate( u, req );
    INFO( valid.str() );
    REQUIRE( valid.success() );

    std::string error;
    REQUIRE( aim_action_start( u, req, error ) );
    process_activity( u );

    CHECK( stack_has_type( dest, itype_test_rock ) );
    CHECK( u.items_with( []( const item & it ) {
        return it.typeId() == itype_test_rock;
    } ).empty() );
}

TEST_CASE( "aim_action_preserves_quantity", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms pos = u.pos_bub();

    item ammo( itype_test_9mm_ammo );
    ammo.charges = 5;
    item &spawned = here.add_item_or_charges( pos, ammo );
    const int64_t uid = spawned.uid().get_value();
    REQUIRE( spawned.charges == 5 );

    aim_action_request req;
    req.action = aim_action_kind::transfer;
    req.item = uid;
    req.source = aim_ref( AIM_CENTER, pos );
    req.destination = aim_inventory_ref();

    req.quantity = 7;
    CHECK_FALSE( aim_action_validate( u, req ).success() );

    req.quantity = 3;

    ret_val<void> valid = aim_action_validate( u, req );
    INFO( valid.str() );
    REQUIRE( valid.success() );

    std::string error;
    REQUIRE( aim_action_start( u, req, error ) );
    process_activity( u );

    item_location left = aim_find_item( u, item_uid( uid ) );
    REQUIRE( left );
    CHECK( left->charges == 2 );
    CHECK( left.where_recursive() == item_location::type::map );
    CHECK( u.charges_of( itype_test_9mm_ammo ) == 3 );
}

TEST_CASE( "aim_action_wear_never_silently_wields", "[aim][action]" )
{
    avatar &u = aim_setup();
    item_location rock = u.i_add( item( itype_test_rock ) );
    REQUIRE( rock );
    const std::string can_wear_reason = u.can_wear( *rock ).str();
    REQUIRE_FALSE( can_wear_reason.empty() );

    aim_action_request req;
    req.action = aim_action_kind::wear;
    req.item = rock->uid().get_value();
    req.source = aim_inventory_ref();
    req.destination = aim_worn_ref();
    req.quantity = 1;

    ret_val<void> valid = aim_action_validate( u, req );
    CHECK_FALSE( valid.success() );
    CHECK( valid.str() == can_wear_reason );

    std::string error;
    CHECK_FALSE( aim_action_start( u, req, error ) );
    CHECK( error == can_wear_reason );

    req.choices.wear_instead_of_wield = true;
    valid = aim_action_validate( u, req );
    INFO( valid.str() );
    REQUIRE( valid.success() );
    REQUIRE( aim_action_start( u, req, error ) );
    CHECK( u.activity.id() == ACT_WIELD );
    u.cancel_activity();
}

TEST_CASE( "aim_action_take_off_is_immediate", "[aim][action]" )
{
    avatar &u = aim_setup();
    const int64_t uid = aim_worn_uid( u, itype_test_backpack );
    REQUIRE( uid > 0 );

    aim_action_request req;
    req.action = aim_action_kind::take_off;
    req.item = uid;
    req.source = aim_worn_ref();
    req.destination = aim_inventory_ref();
    req.quantity = 1;

    ret_val<void> valid = aim_action_validate( u, req );
    INFO( valid.str() );
    REQUIRE( valid.success() );

    std::string error;
    REQUIRE( aim_action_start( u, req, error ) );
    CHECK( u.activity.is_null() );
    CHECK( aim_worn_uid( u, itype_test_backpack ) == 0 );
    item_location taken_off = aim_inventory_item( u, itype_test_backpack );
    REQUIRE( taken_off );

    req.item = taken_off->uid().get_value();
    ret_val<void> again = aim_action_validate( u, req );
    CHECK_FALSE( again.success() );
    CHECK( again.str().find( "not wearing" ) != std::string::npos );
    CHECK_FALSE( aim_action_start( u, req, error ) );
}

TEST_CASE( "aim_action_unload_uses_explicit_ammo", "[aim][action]" )
{
    avatar &u = aim_setup();

    item gun( itype_test_multimag_gun_integral_ammo );
    item battery( itype_heavy_battery_cell );
    battery.ammo_set( itype_battery, 100 );
    REQUIRE( gun.put_in( battery, pocket_type::MAGAZINE_WELL ).success() );
    REQUIRE( gun.put_in( item( itype_9mm, calendar::turn, 1 ), pocket_type::MAGAZINE ).success() );
    item aux( itype_test_multimag_aux_gun );
    REQUIRE( aux.put_in( aim_loaded_mag( itype_glockmag, 15 ),
                         pocket_type::MAGAZINE_WELL ).success() );
    REQUIRE( gun.put_in( std::move( aux ), pocket_type::MOD ).success() );
    REQUIRE( gun.gunmods().size() == 1 );

    item_location gun_loc = u.i_add( gun );
    REQUIRE( gun_loc );
    CHECK_FALSE( gun_loc->magazines_current().empty() );
    const int base_ammo = gun_loc->ammo_remaining();
    CHECK( base_ammo > 0 );
    REQUIRE( gun_loc->gunmods().size() == 1 );
    const int64_t aux_uid = gun_loc->gunmods().front()->uid().get_value();
    const std::vector<item_location> sources = aim_unload_sources( gun_loc );
    REQUIRE( sources.size() == 2 );

    aim_action_request req;
    req.action = aim_action_kind::unload;
    req.item = gun_loc->uid().get_value();
    req.source = aim_inventory_ref();
    req.destination = aim_inventory_ref();
    req.quantity = 1;

    ret_val<void> valid = aim_action_validate( u, req );
    CHECK_FALSE( valid.success() );
    CHECK( valid.str().find( "source" ) != std::string::npos );

    req.choices.ammo = aux_uid;
    valid = aim_action_validate( u, req );
    INFO( valid.str() );
    REQUIRE( valid.success() );

    std::string error;
    REQUIRE( aim_action_start( u, req, error ) );
    CHECK( u.activity.id() == ACT_UNLOAD );
    process_activity( u );

    item_location gun_after = aim_find_item( u, item_uid( req.item ) );
    REQUIRE( gun_after );
    CHECK( gun_after->ammo_remaining() == base_ammo );
    const item *aux_after = nullptr;
    for( const item *mod : gun_after->gunmods() ) {
        if( mod->uid().get_value() == aux_uid ) {
            aux_after = mod;
        }
    }
    REQUIRE( aux_after );
    CHECK( aux_after->magazines_current().empty() );
}

TEST_CASE( "aim_action_spill_and_favorites_require_choices", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms pos = u.pos_bub();

    item bucket( itype_test_watertight_open_sealed_container_250ml );
    REQUIRE( bucket.put_in( item( itype_test_rock ), pocket_type::CONTAINER ).success() );
    REQUIRE( bucket.is_bucket_nonempty() );
    item &spawned = here.add_item_or_charges( pos, bucket );
    const int64_t bucket_uid = spawned.uid().get_value();

    aim_action_request transfer;
    transfer.action = aim_action_kind::transfer;
    transfer.item = bucket_uid;
    transfer.source = aim_ref( AIM_CENTER, pos );
    transfer.destination = aim_inventory_ref();
    transfer.quantity = 1;

    ret_val<void> valid = aim_action_validate( u, transfer );
    CHECK_FALSE( valid.success() );
    CHECK( valid.str().find( "spill" ) != std::string::npos );

    transfer.choices.spill_contents = true;
    valid = aim_action_validate( u, transfer );
    INFO( valid.str() );
    REQUIRE( valid.success() );

    std::string error;
    REQUIRE( aim_action_start( u, transfer, error ) );
    process_activity( u );
    CHECK_FALSE( u.items_with( []( const item & it ) {
        return it.typeId() == itype_test_watertight_open_sealed_container_250ml;
    } ).empty() );
    // Spilling solids puts them in the inventory or on the ground, never a prompt.
    const bool rock_carried = !u.items_with( []( const item & it ) {
        return it.typeId() == itype_test_rock;
    } ).empty();
    CHECK( ( rock_carried || stack_has_type( pos, itype_test_rock ) ) );

    item_location favorite = u.i_add( item( itype_test_rock ) );
    REQUIRE( favorite );
    favorite->set_favorite( true );
    const tripoint_bub_ms dest = pos + tripoint_rel_ms( 1, 0, 0 );

    aim_action_request drop;
    drop.action = aim_action_kind::drop;
    drop.item = favorite->uid().get_value();
    drop.source = aim_inventory_ref();
    drop.destination = aim_ref( AIM_EAST, dest );
    drop.quantity = 1;

    valid = aim_action_validate( u, drop );
    CHECK_FALSE( valid.success() );
    CHECK( valid.str().find( "favorite" ) != std::string::npos );

    drop.choices.confirm_favorites = true;
    valid = aim_action_validate( u, drop );
    INFO( valid.str() );
    REQUIRE( valid.success() );
    REQUIRE( aim_action_start( u, drop, error ) );
    process_activity( u );
    CHECK( stack_has_type( dest, itype_test_rock ) );
}

TEST_CASE( "aim_action_non_owned_pickup_requires_thief_choice", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms pos = u.pos_bub();

    item owned( itype_test_rock );
    owned.set_owner( faction_id( "free_merchants" ) );
    item &spawned = here.add_item_or_charges( pos, owned );
    const int64_t uid = spawned.uid().get_value();
    REQUIRE_FALSE( spawned.is_owned_by( u, true ) );

    aim_action_request req;
    req.action = aim_action_kind::transfer;
    req.item = uid;
    req.source = aim_ref( AIM_CENTER, pos );
    req.destination = aim_inventory_ref();
    req.quantity = 1;

    ret_val<void> valid = aim_action_validate( u, req );
    CHECK_FALSE( valid.success() );
    CHECK( valid.str().find( "belongs to someone else" ) != std::string::npos );

    req.choices.thief = true;
    valid = aim_action_validate( u, req );
    INFO( valid.str() );
    REQUIRE( valid.success() );
    std::string error;
    CHECK_FALSE( aim_action_start( u, req, error ) );
    CHECK( error.find( "interactive pickup menu" ) != std::string::npos );
}

TEST_CASE( "aim_action_item_action_lists_and_starts", "[aim][action]" )
{
    avatar &u = aim_setup();
    u.set_body();
    set_time_to_day();

    item_location book = u.i_add( item( itype_test_book ) );
    REQUIRE( book );
    std::vector<aim_action_entry> entries = aim_available_actions( u, book->uid() );
    const aim_action_entry *read_entry = aim_find_entry( entries, "read" );
    REQUIRE( read_entry );
    CHECK( read_entry->available );

    aim_action_request req;
    req.action = aim_action_kind::item_action;
    req.item = book->uid().get_value();
    req.choices.action_id = "read";
    req.source = aim_inventory_ref();
    req.destination = aim_inventory_ref();
    req.quantity = 1;

    ret_val<void> valid = aim_action_validate( u, req );
    INFO( valid.str() );
    REQUIRE( valid.success() );
    std::string error;
    REQUIRE( aim_action_start( u, req, error ) );
    CHECK( u.activity.id() == ACT_READ );
    u.cancel_activity();

    item_location gun = u.i_add( item( itype_test_multimag_gun ) );
    REQUIRE( gun );
    item_location mag = u.i_add( aim_loaded_mag( itype_glockmag, 15 ) );
    REQUIRE( mag );
    entries = aim_available_actions( u, gun->uid() );
    const aim_action_entry *reload_entry = aim_find_entry( entries, "reload" );
    REQUIRE( reload_entry );
    CHECK( reload_entry->available );
    REQUIRE_FALSE( reload_entry->required_choices.empty() );
    CHECK_FALSE( reload_entry->required_choices.front().item_options.empty() );

    req.item = gun->uid().get_value();
    req.choices.action_id = "reload";
    req.choices.action_params.clear();
    CHECK_FALSE( aim_action_validate( u, req ).success() );

    req.choices.action_params = std::to_string( mag->uid().get_value() );
    valid = aim_action_validate( u, req );
    INFO( valid.str() );
    REQUIRE( valid.success() );
    REQUIRE( aim_action_start( u, req, error ) );
    CHECK( u.activity.id() == ACT_RELOAD );
    u.cancel_activity();

    item_location light = u.i_add( item( itype_test_flashlight ) );
    REQUIRE( light );
    entries = aim_available_actions( u, light->uid() );
    const aim_action_entry *activate = aim_find_entry( entries, "activate" );
    REQUIRE( activate );
    CHECK_FALSE( activate->available );
    CHECK_FALSE( activate->reason.empty() );
}

TEST_CASE( "aim_available_actions_resolves_non_active_seat_location", "[aim][action]" )
{
    clear_avatar();
    clear_map_without_vision();
    npc &guy = spawn_npc( point_bub_ms( 50, 50 ), "test_talker" );
    item_location rock = guy.i_add( item( itype_test_rock ) );
    REQUIRE( rock );

    // R15: the item_location overload works for a resolved non-active seat item
    // without going through the avatar/map UID fallback.
    const std::vector<aim_action_entry> entries = aim_available_actions( guy, rock );
    const aim_action_entry *wield_entry = aim_find_entry( entries, "wield" );
    REQUIRE( wield_entry );
    CHECK( wield_entry->available );
}

TEST_CASE( "aim_action_plan_refuses_non_owned_equipment", "[aim][action]" )
{
    avatar &u = aim_setup();
    item_location rock = u.i_add( item( itype_test_rock ) );
    REQUIRE( rock );
    rock->set_owner( faction_id( "free_merchants" ) );

    aim_action_request req;
    req.action = aim_action_kind::wield;
    req.item = rock->uid().get_value();
    req.source = aim_inventory_ref();
    req.destination = aim_wield_ref();
    req.quantity = 1;

    ret_val<void> plan = aim_action_validate( u, req );
    CHECK_FALSE( plan.success() );
    CHECK( plan.str().find( "belongs to someone else" ) != std::string::npos );

    std::string error;
    CHECK_FALSE( aim_action_start( u, req, error ) );
    CHECK( error.find( "belongs to someone else" ) != std::string::npos );

    ret_val<void> interactive = aim_action_validate( u, req, true );
    INFO( interactive.str() );
    REQUIRE( interactive.success() );
    REQUIRE( aim_action_start( u, req, error, true ) );
    CHECK( u.activity.id() == ACT_WIELD );
    u.cancel_activity();

    const std::vector<aim_action_entry> entries = aim_available_actions( u, rock->uid() );
    const aim_action_entry *wield = aim_find_entry( entries, "wield" );
    REQUIRE( wield );
    CHECK_FALSE( wield->available );
}

TEST_CASE( "aim_action_plan_refuses_liquid_unload", "[aim][action]" )
{
    avatar &u = aim_setup();
    item source( itype_bottle_plastic );
    item liquid( itype_test_liquid_1ml );
    liquid.charges = 5;
    REQUIRE( source.put_in( liquid, pocket_type::CONTAINER ).success() );
    item_location src = u.i_add( source );
    REQUIRE( src );

    aim_action_request req;
    req.action = aim_action_kind::unload;
    req.item = src->uid().get_value();
    req.source = aim_inventory_ref();
    req.destination = aim_inventory_ref();
    req.quantity = 1;

    ret_val<void> plan = aim_action_validate( u, req );
    CHECK_FALSE( plan.success() );
    CHECK( plan.str().find( "liquid or gas" ) != std::string::npos );

    ret_val<void> interactive = aim_action_validate( u, req, true );
    INFO( interactive.str() );
    REQUIRE( interactive.success() );

    const std::vector<aim_action_entry> entries = aim_available_actions( u, src->uid() );
    const aim_action_entry *unload = aim_find_entry( entries, "unload" );
    REQUIRE( unload );
    CHECK_FALSE( unload->available );
}

TEST_CASE( "aim_action_plan_refuses_full_unload_destination", "[aim][action]" )
{
    avatar &u = aim_setup();
    item source( itype_test_backpack );
    REQUIRE( source.put_in( item( itype_test_rock ),
                            pocket_type::CONTAINER ).success() );
    item_location src = u.i_add( source );
    REQUIRE( src );

    item full_can( itype_bottle_plastic );
    item liquid( itype_test_liquid_1ml );
    liquid.charges = 400;
    REQUIRE( full_can.put_in( liquid, pocket_type::CONTAINER ).success() );
    item_location dest = u.i_add( full_can );
    REQUIRE( dest );

    aim_action_request req;
    req.action = aim_action_kind::unload;
    req.item = src->uid().get_value();
    req.source = aim_inventory_ref();
    req.destination.area = AIM_CONTAINER;
    req.destination.container = dest;
    req.destination.pos = dest.pos_bub( get_map() );
    req.quantity = 1;

    ret_val<void> plan = aim_action_validate( u, req );
    CHECK_FALSE( plan.success() );
    CHECK_FALSE( plan.str().empty() );

    ret_val<void> interactive = aim_action_validate( u, req, true );
    INFO( interactive.str() );
    REQUIRE( interactive.success() );
}

TEST_CASE( "aim_action_plan_refuses_frozen_pickup", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms pos = u.pos_bub();

    item water( itype_water );
    water.set_item_temperature( water.get_freeze_point() );
    REQUIRE( water.is_frozen_liquid() );
    item &spawned = here.add_item_or_charges( pos, water );

    aim_action_request req;
    req.action = aim_action_kind::transfer;
    req.item = spawned.uid().get_value();
    req.source = aim_ref( AIM_CENTER, pos );
    req.destination = aim_inventory_ref();
    req.quantity = 1;
    req.choices.move_as_much = true;

    ret_val<void> plan = aim_action_validate( u, req );
    CHECK_FALSE( plan.success() );
    CHECK( plan.str().find( "frozen" ) != std::string::npos );

    ret_val<void> interactive = aim_action_validate( u, req, true );
    INFO( interactive.str() );
    REQUIRE( interactive.success() );
}

TEST_CASE( "aim_action_plan_refuses_liquid_spill_pickup", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms pos = u.pos_bub();

    item can( itype_test_watertight_open_sealed_container_250ml );
    item liquid( itype_test_liquid_1ml );
    liquid.charges = 5;
    REQUIRE( can.put_in( liquid, pocket_type::CONTAINER ).success() );
    REQUIRE( can.is_bucket_nonempty() );
    item &spawned = here.add_item_or_charges( pos, can );

    aim_action_request req;
    req.action = aim_action_kind::transfer;
    req.item = spawned.uid().get_value();
    req.source = aim_ref( AIM_CENTER, pos );
    req.destination = aim_inventory_ref();
    req.quantity = 1;
    req.choices.spill_contents = true;
    req.choices.move_as_much = true;

    ret_val<void> plan = aim_action_validate( u, req );
    CHECK_FALSE( plan.success() );
    CHECK( plan.str().find( "liquid or gas" ) != std::string::npos );

    ret_val<void> interactive = aim_action_validate( u, req, true );
    INFO( interactive.str() );
    REQUIRE( interactive.success() );
}

TEST_CASE( "aim_action_vehicle_destination_is_the_targetable_part", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms pos = u.pos_bub();
    vehicle *veh = here.add_vehicle( vehicle_prototype_none, pos, 0_degrees, 0,
                                     veh_spawn_status::UNDAMAGED );
    REQUIRE( veh != nullptr );
    REQUIRE( veh->install_part( here, point_rel_ms::zero, vpart_frame ) >= 0 );
    REQUIRE( veh->install_part( here, point_rel_ms( 1, 0 ), vpart_frame ) >= 0 );
    const int first_part = veh->install_part( here, point_rel_ms::zero, vpart_cargo_bag );
    const int second_part = veh->install_part( here, point_rel_ms( 1, 0 ), vpart_cargo_bag );
    REQUIRE( first_part >= 0 );
    REQUIRE( second_part >= 0 );
    here.rebuild_vehicle_level_caches();
    const tripoint_bub_ms first_pos = veh->bub_part_pos( here, first_part );

    item_location rock = u.i_add( item( itype_test_rock ) );
    REQUIRE( rock );
    aim_action_request req;
    req.action = aim_action_kind::transfer;
    req.item = rock->uid().get_value();
    req.source = aim_inventory_ref();
    req.destination = aim_ref( AIM_CENTER, first_pos );
    req.destination.in_vehicle = true;
    req.destination.vehicle_part = second_part;
    req.quantity = 1;

    // The part exists and is cargo, but it is not the part veh_at(pos).cargo()
    // selects, so the move-items actor could not honour it.
    ret_val<void> other_part = aim_action_validate( u, req );
    CHECK_FALSE( other_part.success() );

    req.destination.vehicle_part = first_part;
    ret_val<void> targetable = aim_action_validate( u, req );
    INFO( targetable.str() );
    REQUIRE( targetable.success() );
}

TEST_CASE( "aim_action_vehicle_destination_requires_space", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms pos = u.pos_bub();
    vehicle *veh = here.add_vehicle( vehicle_prototype_none, pos, 0_degrees, 0,
                                     veh_spawn_status::UNDAMAGED );
    REQUIRE( veh != nullptr );
    REQUIRE( veh->install_part( here, point_rel_ms::zero, vpart_frame ) >= 0 );
    const int cargo_part = veh->install_part( here, point_rel_ms::zero, vpart_cargo_bag );
    REQUIRE( cargo_part >= 0 );
    here.rebuild_vehicle_level_caches();
    const std::optional<vpart_reference> cargo = here.veh_at( pos ).cargo();
    REQUIRE( cargo );

    int guard = 0;
    while( guard++ < 5000 &&
           cargo->vehicle().get_items( cargo->part() ).amount_can_fit(
               item( itype_test_rock ) ) > 0 ) {
        REQUIRE( cargo->vehicle().add_item( here, cargo->part(),
                                            item( itype_test_rock ) ) );
    }
    REQUIRE( cargo->vehicle().get_items( cargo->part() ).amount_can_fit(
                 item( itype_test_rock ) ) == 0 );

    item_location rock = u.i_add( item( itype_test_rock ) );
    REQUIRE( rock );
    aim_action_request req;
    req.action = aim_action_kind::transfer;
    req.item = rock->uid().get_value();
    req.source = aim_inventory_ref();
    req.destination = aim_ref( AIM_CENTER, pos );
    req.destination.in_vehicle = true;
    req.destination.vehicle_part = cargo_part;
    req.quantity = 1;

    ret_val<void> full = aim_action_validate( u, req );
    CHECK_FALSE( full.success() );
    CHECK( full.str().find( "full" ) != std::string::npos );
    // The refusal is validation-only; the carried rock did not move.
    CHECK( rock );
    CHECK( u.amount_of( itype_test_rock ) == 1 );
}

TEST_CASE( "aim_action_text_vehicle_destination_keeps_working", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms pos = u.pos_bub();
    vehicle *veh = here.add_vehicle( vehicle_prototype_none, pos, 0_degrees, 0,
                                     veh_spawn_status::UNDAMAGED );
    REQUIRE( veh != nullptr );
    REQUIRE( veh->install_part( here, point_rel_ms::zero, vpart_frame ) >= 0 );
    REQUIRE( veh->install_part( here, point_rel_ms::zero, vpart_cargo_bag ) >= 0 );
    here.rebuild_vehicle_level_caches();
    REQUIRE( here.veh_at( pos ).cargo() );

    item_location rock = u.i_add( item( itype_test_rock ) );
    REQUIRE( rock );
    aim_action_request req;
    req.action = aim_action_kind::transfer;
    req.item = rock->uid().get_value();
    req.source = aim_inventory_ref();
    req.destination = aim_ref( AIM_CENTER, pos );
    req.destination.in_vehicle = true;
    req.destination.vehicle_part = -1;
    req.quantity = 1;

    // The text AIM leaves the part unnamed and the insert actor picks the cargo
    // there; a plan must name a part.
    ret_val<void> interactive = aim_action_validate( u, req, true );
    INFO( interactive.str() );
    CHECK( interactive.success() );

    ret_val<void> plan = aim_action_validate( u, req );
    CHECK_FALSE( plan.success() );

    CHECK( rock );
    CHECK( u.amount_of( itype_test_rock ) == 1 );
}

TEST_CASE( "aim_action_favorite_ground_transfer_requires_choice", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms pos = u.pos_bub();
    const tripoint_bub_ms dest = pos + tripoint_rel_ms( 1, 0, 0 );
    ( void )here;

    item_location favorite = u.i_add( item( itype_test_rock ) );
    REQUIRE( favorite );
    favorite->set_favorite( true );

    aim_action_request req;
    req.action = aim_action_kind::transfer;
    req.item = favorite->uid().get_value();
    req.source = aim_inventory_ref();
    req.destination = aim_ref( AIM_EAST, dest );
    req.quantity = 1;

    ret_val<void> plan = aim_action_validate( u, req );
    CHECK_FALSE( plan.success() );
    CHECK( plan.str().find( "favorite" ) != std::string::npos );

    req.choices.confirm_favorites = true;
    ret_val<void> confirmed = aim_action_validate( u, req );
    INFO( confirmed.str() );
    REQUIRE( confirmed.success() );

    // The text AIM asks its own question and sets the same answer, so the
    // interactive check accepts the answered transfer.
    ret_val<void> interactive = aim_action_validate( u, req, true );
    INFO( interactive.str() );
    REQUIRE( interactive.success() );
}
