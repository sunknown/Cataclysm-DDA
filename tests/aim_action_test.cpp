#include <cstdint>
#include <string>

#include "aim_action.h"
#include "avatar.h"
#include "cata_catch.h"
#include "coordinates.h"
#include "item.h"
#include "item_location.h"
#include "item_uid.h"
#include "map.h"
#include "map_helpers.h"
#include "map_selector.h"
#include "player_helpers.h"
#include "point.h"
#include "ret_val.h"
#include "type_id.h"

static const itype_id itype_test_9mm_ammo( "test_9mm_ammo" );
static const itype_id itype_test_backpack( "test_backpack" );
static const itype_id itype_test_rock( "test_rock" );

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

static bool stack_has_type( const tripoint_bub_ms &pos, const itype_id &type )
{
    for( item &it : get_map().i_at( pos ) ) {
        if( it.typeId() == type ) {
            return true;
        }
    }
    return false;
}

TEST_CASE( "aim_action_resolves_uid_after_move", "[aim][action]" )
{
    avatar &u = aim_setup();
    map &here = get_map();
    const tripoint_bub_ms origin = u.pos_bub();

    item &spawned = here.add_item_or_charges( origin, item( itype_test_rock ) );
    const int64_t uid = spawned.uid().get_value();
    const tripoint_abs_sm sub_before = here.get_abs_sub();

    // Shifting the map moves its contents between map tiles without copying the
    // item, so the UID keeps pointing at the moved item.
    here.shift( point_rel_sm::east );
    CHECK( here.get_abs_sub() != sub_before );

    item_location found = aim_find_item( u, item_uid( uid ) );
    REQUIRE( found );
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
