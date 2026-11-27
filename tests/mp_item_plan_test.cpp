#include "cata_catch.h"

#if defined( MULTIPLAYER )

#include <cstdint>
#include <string>
#include <vector>

#include "avatar.h"
#include "game.h"
#include "game_test_helper.h"
#include "item.h"
#include "map_helpers.h"
#include "map_helpers_tests.h"
#include "mp/mp_item_plan.h"
#include "mp/mp_plan.h"
#include "mp/mp_resolve.h"
#include "mp/mp_turn.h"
#include "mp_plan_test_helpers.h"
#include "player_helpers.h"
#include "type_id.h"

namespace
{

const itype_id itype_test_rock( "test_rock" );

mp_item_step transfer_step( const uint32_t id, const int64_t item, const int quantity = 1 )
{
    mp_item_step step;
    step.step_id = id;
    step.action = aim_action_kind::transfer;
    step.item = item;
    step.source.id = "inventory";
    step.destination.id = "map:0:0:0";
    step.quantity = quantity;
    step.label = "test rock";
    return step;
}

mp_item_step drop_step( const uint32_t id, const int64_t item )
{
    mp_item_step step;
    step.step_id = id;
    step.action = aim_action_kind::drop;
    step.item = item;
    step.source.id = "inventory";
    step.quantity = 1;
    step.label = "test rock";
    return step;
}

int64_t add_rock( avatar &who )
{
    item &rock = who.inv->add_item( item( itype_test_rock ) );
    return rock.uid().get_value();
}

} // namespace

TEST_CASE( "mp_item_plan_submit_replaces_only_idle", "[mp][aim]" )
{
    restore_active_state restore;
    mp_plan_test::setup_plan_test( 2 );

    avatar &u = g->player_at( 0 );
    const int64_t uid = add_rock( u );
    const size_t inventory_before = u.inv->size();
    std::string err;

    REQUIRE( mp_item_plan_submit( 0, { transfer_step( 10, uid ) }, err ) );
    CHECK( err.empty() );
    REQUIRE( mp_item_plan_steps( 0 ).size() == 1 );

    REQUIRE( mp_item_plan_submit( 0, { drop_step( 11, uid ) }, err ) );
    CHECK( err.empty() );
    const std::vector<mp_item_step> steps = mp_item_plan_steps( 0 );
    REQUIRE( steps.size() == 1 );
    // The second submit replaced the first: a queue is one list, not a log.
    CHECK( steps[0].step_id == 11 );
    CHECK( steps[0].status == mp_item_status::queued );
    CHECK( steps[0].item == uid );
    // Submitting only queues. Nothing was moved, dropped or started.
    CHECK( u.inv->size() == inventory_before );
    CHECK( u.inv->amount_of( itype_test_rock ) == 1 );
    CHECK( u.activity.is_null() );
    // The queue is per seat.
    CHECK( mp_item_plan_steps( 1 ).empty() );
}

TEST_CASE( "mp_item_plan_start_sets_items_intent", "[mp][aim]" )
{
    restore_active_state restore;
    mp_plan_test::setup_plan_test( 2 );

    avatar &u = g->player_at( 0 );
    u.set_moves( 100 );
    const int64_t uid = add_rock( u );
    std::string err;
    REQUIRE( mp_item_plan_submit( 0, { transfer_step( 1, uid ) }, err ) );

    // A movement plan is this round's intent until the queue replaces it.
    mp_plan move;
    move.kind = mp_plan_kind::move;
    move.target = u.pos_bub() + tripoint::east;
    REQUIRE( mp_plan_submit( 0, move, err ) );
    REQUIRE( mp_plan_of( 0 ).kind == mp_plan_kind::move );

    REQUIRE( mp_item_plan_start( 0, err ) );
    CHECK( err.empty() );
    CHECK( mp_plan_of( 0 ).kind == mp_plan_kind::items );
    CHECK( mp_plan_is_ready( 0 ) );
    CHECK( mp_item_plan_is_running( 0 ) );
    // The queue's display estimate is a real number the plan can publish.
    CHECK( mp_plan_cost( 0, mp_plan_of( 0 ) ) >= 0 );
    // Starting one seat leaves the other alone.
    CHECK( mp_plan_of( 1 ).kind == mp_plan_kind::none );
    CHECK_FALSE( mp_plan_is_ready( 1 ) );
    CHECK_FALSE( mp_item_plan_is_running( 1 ) );

    // The queue owns this round's intent: a map key cannot slip a move in
    // beside it, and the readiness still denotes the queue.
    mp_plan second;
    second.kind = mp_plan_kind::move;
    second.target = u.pos_bub() + tripoint::south;
    CHECK_FALSE( mp_plan_submit( 0, second, err ) );
    CHECK_FALSE( err.empty() );
    CHECK( mp_plan_of( 0 ).kind == mp_plan_kind::items );
    CHECK( mp_plan_is_ready( 0 ) );
}

TEST_CASE( "mp_item_plan_running_refuses_a_round_plan", "[mp][aim]" )
{
    restore_active_state restore;
    mp_plan_test::setup_plan_test( 2 );

    avatar &u = g->player_at( 0 );
    u.set_moves( 100 );
    const int64_t uid = add_rock( u );
    std::string err;
    REQUIRE( mp_item_plan_submit( 0, { transfer_step( 1, uid ) }, err ) );
    REQUIRE( mp_item_plan_start( 0, err ) );

    const tripoint_abs_ms before = u.pos_abs();
    mp_plan move;
    move.kind = mp_plan_kind::move;
    move.target = u.pos_bub() + tripoint::east;
    CHECK_FALSE( mp_plan_submit( 0, move, err ) );
    CHECK_FALSE( err.empty() );
    // The refusal stored nothing, so the resolver can only see the queue.
    CHECK( mp_plan_of( 0 ).kind == mp_plan_kind::items );
    CHECK( mp_plan_is_ready( 0 ) );

    // A round runs the committed queue intent and nothing the seat never
    // readied: the avatar stays put.
    mp_resolve_round( 2 );
    CHECK( u.pos_abs() == before );
    CHECK( mp_item_plan_is_running( 0 ) );
}

TEST_CASE( "mp_item_plan_survives_round_and_tick_resets", "[mp][aim]" )
{
    restore_active_state restore;
    mp_plan_test::setup_plan_test( 2 );

    avatar &u = g->player_at( 0 );
    u.set_moves( 100 );
    const int64_t uid = add_rock( u );
    std::string err;
    REQUIRE( mp_item_plan_submit( 0, { transfer_step( 1, uid ) }, err ) );
    REQUIRE( mp_item_plan_start( 0, err ) );

    std::vector<bool> eligible( 2, false );
    eligible[0] = true;

    // A round reset forgets the movement plan but not the multi-round queue.
    mp_plan_reset_round();
    CHECK( mp_plan_of( 0 ).kind == mp_plan_kind::none );
    CHECK( mp_item_plan_is_running( 0 ) );
    CHECK( mp_plan_is_ready( 0 ) );
    REQUIRE( mp_item_plan_steps( 0 ).size() == 1 );
    CHECK( mp_item_plan_steps( 0 )[0].status == mp_item_status::queued );
    // The resolver's and party's view of "committed" survives with it.
    CHECK( mp_plan_round_complete( eligible ) );

    // The next tick's reset keeps it too.
    mp_plan_reset_tick();
    CHECK( mp_item_plan_is_running( 0 ) );
    CHECK( mp_plan_is_ready( 0 ) );
    REQUIRE( mp_item_plan_steps( 0 ).size() == 1 );
    CHECK( mp_plan_round_complete( eligible ) );

    // Without a queue or plan the same seat holds the round open.
    eligible[0] = false;
    eligible[1] = true;
    CHECK_FALSE( mp_plan_round_complete( eligible ) );
}

TEST_CASE( "mp_item_plan_cancel_keeps_done", "[mp][aim]" )
{
    restore_active_state restore;
    mp_plan_test::setup_plan_test( 2 );

    avatar &u = g->player_at( 0 );
    u.set_moves( 100 );
    const int64_t uid = add_rock( u );
    std::string err;
    REQUIRE( mp_item_plan_submit( 0, { transfer_step( 1, uid ), transfer_step( 2, uid ),
                                      transfer_step( 3, uid ), transfer_step( 4, uid ) }, err ) );
    REQUIRE( mp_item_plan_start( 0, err ) );
    mp_item_plan_set_status( 0, 1, mp_item_status::done );
    mp_item_plan_set_status( 0, 2, mp_item_status::active );
    mp_item_plan_set_status( 0, 4, mp_item_status::skipped, "no room" );

    mp_item_plan_cancel( 0 );

    // Queued steps are gone; done, active and skipped stay for the client.
    const std::vector<mp_item_step> steps = mp_item_plan_steps( 0 );
    REQUIRE( steps.size() == 3 );
    CHECK( steps[0].step_id == 1 );
    CHECK( steps[0].status == mp_item_status::done );
    CHECK( steps[1].step_id == 2 );
    CHECK( steps[1].status == mp_item_status::active );
    CHECK( steps[2].step_id == 4 );
    CHECK( steps[2].status == mp_item_status::skipped );
    CHECK( steps[2].reason == "no room" );
    // Cancel clears the intent at once and commits nothing further.
    CHECK( mp_plan_of( 0 ).kind == mp_plan_kind::none );
    CHECK_FALSE( mp_plan_is_ready( 0 ) );
    CHECK_FALSE( mp_item_plan_is_running( 0 ) );
}

TEST_CASE( "mp_item_plan_away_and_disconnect_drop", "[mp][aim]" )
{
    restore_active_state restore;
    mp_plan_test::setup_plan_test( 2 );

    avatar &u = g->player_at( 0 );
    u.set_moves( 100 );
    const int64_t uid = add_rock( u );
    std::string err;

    REQUIRE( mp_item_plan_submit( 0, { transfer_step( 1, uid ) }, err ) );
    REQUIRE( mp_item_plan_start( 0, err ) );
    REQUIRE( mp_item_plan_is_running( 0 ) );
    mp_set_away( 0, true );
    CHECK( mp_item_plan_steps( 0 ).empty() );
    CHECK_FALSE( mp_item_plan_is_running( 0 ) );
    CHECK_FALSE( mp_plan_is_ready( 0 ) );
    mp_set_away( 0, false );

    REQUIRE( mp_item_plan_submit( 0, { transfer_step( 1, uid ) }, err ) );
    REQUIRE( mp_item_plan_start( 0, err ) );
    REQUIRE( mp_item_plan_is_running( 0 ) );
    mp_set_disconnected( 0, true );
    CHECK( mp_item_plan_steps( 0 ).empty() );
    CHECK_FALSE( mp_item_plan_is_running( 0 ) );
    CHECK_FALSE( mp_plan_is_ready( 0 ) );
    mp_set_disconnected( 0, false );

    // A reused seat is a new identity: its old queue does not run for it, and
    // the other seat's queue is untouched.
    avatar &other = g->player_at( 1 );
    other.set_moves( 100 );
    const int64_t other_uid = add_rock( other );
    REQUIRE( mp_item_plan_submit( 1, { transfer_step( 2, other_uid ) }, err ) );
    REQUIRE( mp_item_plan_start( 1, err ) );
    REQUIRE( mp_item_plan_is_running( 1 ) );

    REQUIRE( mp_item_plan_submit( 0, { transfer_step( 3, uid ) }, err ) );
    REQUIRE( mp_item_plan_start( 0, err ) );
    mp_plan_reset_seat( 0 );
    CHECK( mp_item_plan_steps( 0 ).empty() );
    CHECK_FALSE( mp_item_plan_is_running( 0 ) );
    CHECK_FALSE( mp_plan_is_ready( 0 ) );
    CHECK( mp_plan_of( 0 ).kind == mp_plan_kind::none );
    CHECK( mp_item_plan_is_running( 1 ) );
    CHECK( mp_item_plan_steps( 1 ).size() == 1 );
}

TEST_CASE( "mp_item_plan_running_refuses_edit", "[mp][aim]" )
{
    restore_active_state restore;
    mp_plan_test::setup_plan_test( 2 );

    avatar &u = g->player_at( 0 );
    u.set_moves( 100 );
    const int64_t uid = add_rock( u );
    std::string err;
    REQUIRE( mp_item_plan_submit( 0, { transfer_step( 1, uid ) }, err ) );
    REQUIRE( mp_item_plan_start( 0, err ) );

    CHECK_FALSE( mp_item_plan_submit( 0, { transfer_step( 2, uid ) }, err ) );
    CHECK_FALSE( err.empty() );
    // The running queue is unchanged, not half-replaced.
    const std::vector<mp_item_step> steps = mp_item_plan_steps( 0 );
    REQUIRE( steps.size() == 1 );
    CHECK( steps[0].step_id == 1 );
    CHECK( steps[0].status == mp_item_status::queued );

    // A second start is refused with words, not a reset.
    CHECK_FALSE( mp_item_plan_start( 0, err ) );
    CHECK_FALSE( err.empty() );
    CHECK( mp_item_plan_is_running( 0 ) );
}

TEST_CASE( "mp_item_plan_submit_validates_shape_not_live_items", "[mp][aim]" )
{
    restore_active_state restore;
    mp_plan_test::setup_plan_test( 2 );

    std::string err;
    // A missing live item is accepted: the executor skips it later.
    CHECK( mp_item_plan_submit( 0, { transfer_step( 1, 999999 ) }, err ) );
    CHECK( err.empty() );

    mp_item_step no_destination = transfer_step( 2, 1 );
    no_destination.destination.id.clear();
    CHECK_FALSE( mp_item_plan_submit( 0, { no_destination }, err ) );
    CHECK_FALSE( err.empty() );

    mp_item_step no_item = transfer_step( 3, 0 );
    CHECK_FALSE( mp_item_plan_submit( 0, { no_item }, err ) );
    CHECK_FALSE( err.empty() );

    CHECK_FALSE( mp_item_plan_submit( 0, { transfer_step( 4, 1 ),
                                           transfer_step( 4, 1 ) }, err ) );
    CHECK_FALSE( err.empty() );

    // Every refusal left the accepted queue alone.
    const std::vector<mp_item_step> steps = mp_item_plan_steps( 0 );
    REQUIRE( steps.size() == 1 );
    CHECK( steps[0].step_id == 1 );
}

#endif // MULTIPLAYER
