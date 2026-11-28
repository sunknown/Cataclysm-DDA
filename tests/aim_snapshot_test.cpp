#include <cstdint>
#include <string>
#include <vector>

#include "aim_action.h"
#include "aim_snapshot.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_catch.h"
#include "coordinates.h"
#include "enums.h"
#include "item.h"
#include "item_location.h"
#include "inventory.h"
#include "map.h"
#include "map_helpers.h"
#include "map_helpers_tests.h"
#include "npc.h"
#include "player_helpers.h"
#include "point.h"
#include "string_formatter.h"
#include "type_id.h"
#include "units.h"
#include "veh_type.h"
#include "vehicle.h"
#include "vpart_position.h"

static const itype_id itype_test_backpack( "test_backpack" );
static const itype_id itype_test_book( "test_book" );
static const itype_id itype_test_flashlight( "test_flashlight" );
static const itype_id itype_test_glockmag( "glockmag" );
static const itype_id itype_test_multimag_gun( "test_multimag_gun" );
static const itype_id itype_test_rock( "test_rock" );
static const itype_id itype_test_watertight_open_sealed_container_250ml(
    "test_watertight_open_sealed_container_250ml" );
static const itype_id itype_9mm( "9mm" );

static const vpart_id vpart_cargo_bag( "cargo_bag" );
static const vpart_id vpart_frame( "frame" );
static const vproto_id vehicle_prototype_none( "none" );
static const vproto_id vehicle_prototype_test_shopping_cart( "test_shopping_cart" );

static avatar &snapshot_setup()
{
    clear_avatar();
    clear_map_without_vision();
    avatar &u = get_avatar();
    u.set_body();
    set_time_to_day();
    return u;
}

static const aim_item_row *snapshot_row( const aim_snapshot &snap, int64_t uid )
{
    for( const aim_item_row &row : snap.items ) {
        if( row.uid == uid ) {
            return &row;
        }
    }
    return nullptr;
}

static const aim_area_row *snapshot_area( const aim_snapshot &snap, const std::string &id )
{
    for( const aim_area_row &area : snap.areas ) {
        if( area.id == id ) {
            return &area;
        }
    }
    return nullptr;
}

static int snapshot_uid_count( const aim_snapshot &snap, int64_t uid )
{
    int count = 0;
    for( const aim_item_row &row : snap.items ) {
        if( row.uid == uid ) {
            count++;
        }
    }
    return count;
}

static std::string snapshot_map_area( const tripoint_bub_ms &pos )
{
    return string_format( "map:%d:%d:%d", pos.x(), pos.y(), pos.z() );
}

static item aim_loaded_mag( const itype_id &mag_type, int charges )
{
    item mag( mag_type );
    mag.put_in( item( itype_9mm, calendar::turn, charges ), pocket_type::MAGAZINE );
    return mag;
}

static aim_action_kind snapshot_action_kind( const std::string &action_id )
{
    if( action_id == "wear" ) {
        return aim_action_kind::wear;
    }
    if( action_id == "wield" ) {
        return aim_action_kind::wield;
    }
    if( action_id == "take_off" ) {
        return aim_action_kind::take_off;
    }
    if( action_id == "unload" ) {
        return aim_action_kind::unload;
    }
    if( action_id == "read" || action_id == "reload" || action_id == "activate" ) {
        return aim_action_kind::item_action;
    }
    if( action_id == "transfer" ) {
        return aim_action_kind::transfer;
    }
    if( action_id == "drop" ) {
        return aim_action_kind::drop;
    }
    FAIL( "snapshot returned an unknown action id: " << action_id );
    return aim_action_kind::transfer;
}

TEST_CASE( "aim_snapshot_lists_inventory_worn_and_ground", "[aim][snapshot]" )
{
    avatar &u = snapshot_setup();
    map &here = get_map();
    const tripoint_bub_ms pos = u.pos_bub();

    item &inventory_rock = u.inv->add_item( item( itype_test_rock ) );
    REQUIRE( inventory_rock.uid().is_valid() );
    REQUIRE( u.wear_item( item( itype_test_backpack ), false ) );
    std::vector<item *> worn_items;
    u.worn.inv_dump( worn_items );
    REQUIRE( worn_items.size() == 1 );
    const int64_t backpack_uid = worn_items.front()->uid().get_value();

    item &ground_rock = here.add_item_or_charges( pos, item( itype_test_rock ) );
    const int64_t ground_uid = ground_rock.uid().get_value();

    const aim_snapshot snap = aim_build_snapshot( u, 7u );
    CHECK( snap.rev == 7u );
    CHECK( snap.pos == pos );

    const aim_item_row *backpack = snapshot_row( snap, backpack_uid );
    REQUIRE( backpack != nullptr );
    CHECK( backpack->area == "worn" );
    CHECK( backpack->parent_uid == 0 );
    CHECK( backpack->worn );
    CHECK( backpack->wielded == false );

    const aim_item_row *rock = snapshot_row( snap, inventory_rock.uid().get_value() );
    REQUIRE( rock != nullptr );
    CHECK( rock->area == "inventory" );
    CHECK( rock->parent_uid == 0 );
    CHECK_FALSE( rock->actions.empty() );

    const aim_item_row *ground = snapshot_row( snap, ground_uid );
    REQUIRE( ground != nullptr );
    CHECK( ground->area == snapshot_map_area( pos ) );
    CHECK( ground->parent_uid == 0 );
    CHECK( snapshot_uid_count( snap, ground_uid ) == 1 );

    CHECK( snapshot_area( snap, "inventory" ) != nullptr );
    CHECK( snapshot_area( snap, "worn" ) != nullptr );
    CHECK( snapshot_area( snap, "wielded" ) != nullptr );
    CHECK( snapshot_area( snap, snapshot_map_area( pos ) ) != nullptr );
}

TEST_CASE( "aim_snapshot_nests_containers", "[aim][snapshot]" )
{
    avatar &u = snapshot_setup();

    item backpack( itype_test_backpack );
    REQUIRE( backpack.put_in( item( itype_test_watertight_open_sealed_container_250ml ),
                              pocket_type::CONTAINER ).success() );
    item *bottle = backpack.get_contents().all_items_top().front();
    REQUIRE( bottle != nullptr );
    REQUIRE( bottle->put_in( item( itype_test_rock ), pocket_type::CONTAINER ).success() );

    REQUIRE( u.wear_item( backpack, false ) );
    std::vector<item *> worn_items;
    u.worn.inv_dump( worn_items );
    REQUIRE( worn_items.size() == 1 );
    item *worn_backpack = worn_items.front();
    item *worn_bottle = worn_backpack->get_contents().all_items_top().front();
    REQUIRE( worn_bottle != nullptr );
    item *worn_rock = worn_bottle->get_contents().all_items_top().front();
    REQUIRE( worn_rock != nullptr );

    const int64_t backpack_uid = worn_backpack->uid().get_value();
    const int64_t bottle_uid = worn_bottle->uid().get_value();
    const int64_t rock_uid = worn_rock->uid().get_value();

    const aim_snapshot snap = aim_build_snapshot( u, 1u );

    const aim_item_row *backpack_row = snapshot_row( snap, backpack_uid );
    REQUIRE( backpack_row != nullptr );
    CHECK( backpack_row->parent_uid == 0 );
    CHECK( backpack_row->area == "worn" );
    CHECK( backpack_row->container );
    CHECK( snapshot_area( snap, "container:" + std::to_string( backpack_uid ) ) != nullptr );

    const aim_item_row *bottle_row = snapshot_row( snap, bottle_uid );
    REQUIRE( bottle_row != nullptr );
    CHECK( bottle_row->parent_uid == backpack_uid );
    CHECK( bottle_row->area == "container:" + std::to_string( backpack_uid ) );
    CHECK( snapshot_area( snap, "container:" + std::to_string( bottle_uid ) ) != nullptr );

    const aim_item_row *rock_row = snapshot_row( snap, rock_uid );
    REQUIRE( rock_row != nullptr );
    CHECK( rock_row->parent_uid == bottle_uid );
    CHECK( rock_row->area == "container:" + std::to_string( bottle_uid ) );
    CHECK( snapshot_uid_count( snap, rock_uid ) == 1 );
}

TEST_CASE( "aim_snapshot_container_areas_list_direct_children", "[aim][snapshot]" )
{
    avatar &u = snapshot_setup();

    item backpack( itype_test_backpack );
    REQUIRE( backpack.put_in( item( itype_test_watertight_open_sealed_container_250ml ),
                              pocket_type::CONTAINER ).success() );
    item *bottle = backpack.get_contents().all_items_top().front();
    REQUIRE( bottle != nullptr );
    REQUIRE( bottle->put_in( item( itype_test_rock ), pocket_type::CONTAINER ).success() );

    REQUIRE( u.wear_item( backpack, false ) );
    std::vector<item *> worn_items;
    u.worn.inv_dump( worn_items );
    REQUIRE( worn_items.size() == 1 );
    item *worn_backpack = worn_items.front();
    item *worn_bottle = worn_backpack->get_contents().all_items_top().front();
    item *worn_rock = worn_bottle->get_contents().all_items_top().front();
    REQUIRE( worn_rock != nullptr );
    const int64_t backpack_uid = worn_backpack->uid().get_value();
    const int64_t bottle_uid = worn_bottle->uid().get_value();
    const int64_t rock_uid = worn_rock->uid().get_value();

    const aim_snapshot snap = aim_build_snapshot( u, 1u );

    int backpack_children = 0;
    int bottle_children = 0;
    int worn_top_level = 0;
    for( const aim_item_row &row : snap.items ) {
        if( row.area == "container:" + std::to_string( backpack_uid ) ) {
            backpack_children++;
            CHECK( row.uid == bottle_uid );
        }
        if( row.area == "container:" + std::to_string( bottle_uid ) ) {
            bottle_children++;
            CHECK( row.uid == rock_uid );
        }
        if( row.area == "worn" ) {
            worn_top_level++;
            CHECK( row.uid == backpack_uid );
        }
    }
    CHECK( backpack_children == 1 );
    CHECK( bottle_children == 1 );
    // The nested rock is no longer listed in the top-level worn area.
    CHECK( worn_top_level == 1 );
    CHECK( snapshot_area( snap, "container:" + std::to_string( backpack_uid ) ) != nullptr );
    CHECK( snapshot_area( snap, "container:" + std::to_string( bottle_uid ) ) != nullptr );
}

TEST_CASE( "aim_snapshot_area_totals_count_charges_once", "[aim][snapshot]" )
{
    avatar &u = snapshot_setup();
    item &stack = u.inv->add_item( item( itype_9mm, calendar::turn, 200 ) );
    REQUIRE( stack.count_by_charges() );
    REQUIRE( stack.charges == 200 );
    const units::mass expected_weight = stack.weight();
    const units::volume expected_volume = stack.volume();

    const aim_snapshot snap = aim_build_snapshot( u, 5u );

    const aim_area_row *inventory = snapshot_area( snap, "inventory" );
    REQUIRE( inventory != nullptr );
    // item::weight()/volume() already include the 200 charges.
    CHECK( inventory->weight == expected_weight );
    CHECK( inventory->volume == expected_volume );
}

TEST_CASE( "aim_snapshot_container_area_totals", "[aim][snapshot]" )
{
    avatar &u = snapshot_setup();
    item backpack( itype_test_backpack );
    REQUIRE( backpack.put_in( item( itype_test_rock ), pocket_type::CONTAINER ).success() );
    REQUIRE( u.wear_item( backpack, false ) );

    std::vector<item *> worn_items;
    u.worn.inv_dump( worn_items );
    REQUIRE( worn_items.size() == 1 );
    item *worn_backpack = worn_items.front();
    item *rock = worn_backpack->get_contents().all_items_top().front();
    REQUIRE( rock != nullptr );
    const int64_t backpack_uid = worn_backpack->uid().get_value();
    const units::mass backpack_weight = worn_backpack->weight();
    const units::volume backpack_volume = worn_backpack->volume();
    const units::mass rock_weight = rock->weight();
    const units::volume rock_volume = rock->volume();

    const aim_snapshot snap = aim_build_snapshot( u, 6u );

    const aim_area_row *container =
        snapshot_area( snap, "container:" + std::to_string( backpack_uid ) );
    REQUIRE( container != nullptr );
    CHECK( container->weight == rock_weight );
    CHECK( container->volume == rock_volume );

    // The top-level container row already includes its contents; the worn area
    // counts it exactly once.
    const aim_area_row *worn = snapshot_area( snap, "worn" );
    REQUIRE( worn != nullptr );
    CHECK( worn->weight == backpack_weight );
    CHECK( worn->volume == backpack_volume );
}

TEST_CASE( "aim_snapshot_vehicle_parts_are_distinct", "[aim][snapshot]" )
{
    avatar &u = snapshot_setup();
    map &here = get_map();
    aim_reset_vehicle_tokens();

    // The engine forbids two cargo parts on the same mount, so put the two
    // parts on two mounts inside the nine-tile window.
    const tripoint_bub_ms vehicle_pos = u.pos_bub();
    vehicle *veh = here.add_vehicle( vehicle_prototype_none, vehicle_pos, 0_degrees, 0,
                                     veh_spawn_status::UNDAMAGED );
    REQUIRE( veh != nullptr );
    REQUIRE( veh->install_part( here, point_rel_ms::zero, vpart_frame ) >= 0 );
    REQUIRE( veh->install_part( here, point_rel_ms( 1, 0 ), vpart_frame ) >= 0 );
    const int first_part = veh->install_part( here, point_rel_ms::zero, vpart_cargo_bag );
    const int second_part = veh->install_part( here, point_rel_ms( 1, 0 ), vpart_cargo_bag );
    REQUIRE( first_part >= 0 );
    REQUIRE( second_part >= 0 );
    REQUIRE( first_part != second_part );
    here.rebuild_vehicle_level_caches();

    REQUIRE( veh->add_item( here, veh->part( first_part ), item( itype_test_rock ) ) );
    REQUIRE( veh->add_item( here, veh->part( second_part ), item( itype_test_book ) ) );

    const aim_snapshot snap = aim_build_snapshot( u, 2u );

    std::vector<const aim_area_row *> vehicle_areas;
    for( const aim_area_row &area : snap.areas ) {
        if( area.id.rfind( "vehicle:", 0 ) == 0 ) {
            vehicle_areas.push_back( &area );
        }
    }
    REQUIRE( vehicle_areas.size() == 2 );
    CHECK( vehicle_areas[0]->id != vehicle_areas[1]->id );
    CHECK( vehicle_areas[0]->vehicle_part >= 0 );
    CHECK( vehicle_areas[1]->vehicle_part >= 0 );
    CHECK( vehicle_areas[0]->vehicle_part != vehicle_areas[1]->vehicle_part );

    const aim_item_row *rock = nullptr;
    const aim_item_row *book = nullptr;
    for( const aim_item_row &row : snap.items ) {
        if( row.type_id == "test_rock" ) {
            rock = &row;
        } else if( row.type_id == "test_book" ) {
            book = &row;
        }
    }
    REQUIRE( rock != nullptr );
    REQUIRE( book != nullptr );
    CHECK( rock->area != book->area );
    CHECK( snapshot_area( snap, rock->area ) != nullptr );
    CHECK( snapshot_area( snap, book->area ) != nullptr );
    CHECK( rock->area.rfind( "vehicle:", 0 ) == 0 );
    CHECK( book->area.rfind( "vehicle:", 0 ) == 0 );
}

TEST_CASE( "aim_snapshot_map_neighbours_and_dragged_vehicle", "[aim][snapshot]" )
{
    avatar &u = snapshot_setup();
    map &here = get_map();
    aim_reset_vehicle_tokens();

    const tripoint_bub_ms vehicle_pos = u.pos_bub() + tripoint( 2, 0, 0 );
    vehicle *veh = here.add_vehicle( vehicle_prototype_test_shopping_cart, vehicle_pos,
                                     0_degrees, 0, veh_spawn_status::UNDAMAGED );
    REQUIRE( veh != nullptr );
    const std::optional<vpart_reference> cargo = here.veh_at( vehicle_pos ).cargo();
    REQUIRE( cargo );
    REQUIRE( veh->add_item( here, cargo->part(), item( itype_test_rock ) ) );

    u.grab( object_type::VEHICLE, tripoint_rel_ms( 2, 0, 0 ) );

    const aim_snapshot snap = aim_build_snapshot( u, 3u );

    CHECK( snapshot_area( snap, snapshot_map_area( u.pos_bub() ) ) != nullptr );
    CHECK( snapshot_area( snap, snapshot_map_area( u.pos_bub() + tripoint::north ) ) != nullptr );
    CHECK( snapshot_area( snap, snapshot_map_area( u.pos_bub() + tripoint::south_east ) ) != nullptr );

    const aim_item_row *rock = nullptr;
    for( const aim_item_row &row : snap.items ) {
        if( row.type_id == "test_rock" ) {
            rock = &row;
        }
    }
    REQUIRE( rock != nullptr );
    CHECK( rock->area.rfind( "vehicle:", 0 ) == 0 );
    const aim_area_row *area = snapshot_area( snap, rock->area );
    REQUIRE( area != nullptr );
    CHECK( area->in_vehicle );
    CHECK( area->vehicle_part == static_cast<int>( cargo->part_index() ) );
}

TEST_CASE( "aim_snapshot_reads_a_waiting_seat", "[aim][snapshot]" )
{
    clear_avatar();
    clear_map_without_vision();
    npc &guy = spawn_npc( point_bub_ms( 50, 50 ), "test_talker" );
    item_location seat_item = guy.i_add( item( itype_test_rock ) );
    REQUIRE( seat_item );
    item_location avatar_item = get_avatar().i_add( item( itype_test_book ) );
    REQUIRE( avatar_item );

    const aim_snapshot snap = aim_build_snapshot( guy, 9u );

    CHECK( snap.rev == 9u );
    CHECK( snap.pos == guy.pos_bub() );
    const aim_item_row *seat_row = snapshot_row( snap, seat_item->uid().get_value() );
    REQUIRE( seat_row != nullptr );
    CHECK_FALSE( seat_row->area.empty() );
    CHECK_FALSE( seat_row->actions.empty() );
    CHECK( snapshot_row( snap, avatar_item->uid().get_value() ) == nullptr );
}

TEST_CASE( "aim_snapshot_actions_match_validation", "[aim][snapshot]" )
{
    avatar &u = snapshot_setup();

    item_location book = u.i_add( item( itype_test_book ) );
    REQUIRE( book );
    item_location gun = u.i_add( item( itype_test_multimag_gun ) );
    REQUIRE( gun );
    item_location mag = u.i_add( aim_loaded_mag( itype_test_glockmag, 15 ) );
    REQUIRE( mag );
    item_location light = u.i_add( item( itype_test_flashlight ) );
    REQUIRE( light );
    item_location rock = u.i_add( item( itype_test_rock ) );
    REQUIRE( rock );

    const aim_snapshot snap = aim_build_snapshot( u, 4u );

    bool saw_available = false;
    bool saw_required_choice = false;
    bool saw_unavailable_reason = false;
    for( const aim_item_row &row : snap.items ) {
        REQUIRE( snapshot_uid_count( snap, row.uid ) == 1 );
        for( const aim_action_entry &entry : row.actions ) {
            if( !entry.available ) {
                CHECK_FALSE( entry.reason.empty() );
                saw_unavailable_reason = true;
                continue;
            }
            saw_available = true;

            // Transfer/drop are pane operations and have no single source and
            // destination in a snapshot row; their explicit choices are covered
            // by aim_action_test.
            if( entry.action_id == "transfer" || entry.action_id == "drop" ) {
                continue;
            }

            aim_action_request req;
            req.action = snapshot_action_kind( entry.action_id );
            req.item = row.uid;
            if( req.action == aim_action_kind::item_action ) {
                req.choices.action_id = entry.action_id;
            }
            for( const aim_action_choice_requirement &choice : entry.required_choices ) {
                if( choice.item_options.empty() ) {
                    if( choice.name == "confirm_favorites" ) {
                        req.choices.confirm_favorites = true;
                    } else if( choice.name == "spill_contents" ) {
                        req.choices.spill_contents = true;
                    } else if( choice.name == "thief" ) {
                        req.choices.thief = true;
                    } else if( choice.name == "move_as_much" ) {
                        req.choices.move_as_much = true;
                    } else {
                        FAIL( "snapshot returned an unknown boolean choice: " << choice.name );
                    }
                    continue;
                }
                if( choice.name == "action_params" ) {
                    req.choices.action_params = std::to_string( choice.item_options.front() );
                } else if( choice.name == "ammo" ) {
                    req.choices.ammo = choice.item_options.front();
                } else {
                    FAIL( "snapshot returned an unknown required choice: " << choice.name );
                }
            }

            if( !entry.required_choices.empty() ) {
                // An available action with a choice is not startable before the
                // choice is supplied.
                saw_required_choice = true;
                aim_action_request bare = req;
                bare.choices = aim_action_choices{};
                CHECK_FALSE( aim_action_validate( u, bare ).success() );
            }

            const ret_val<void> valid = aim_action_validate( u, req );
            INFO( entry.action_id << " on " << row.name << ": " << valid.str() );
            CHECK( valid.success() );
        }
    }
    CHECK( saw_available );
    CHECK( saw_required_choice );
    CHECK( saw_unavailable_reason );
}
