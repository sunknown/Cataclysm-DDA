#pragma once
#ifndef CATA_TESTS_MP_PLAN_TEST_HELPERS_H
#define CATA_TESTS_MP_PLAN_TEST_HELPERS_H

#include <cstddef>

#include "avatar.h"
#include "game.h"
#include "game_test_helper.h"
#include "item.h"
#include "map_helpers.h"
#include "map_helpers_tests.h"
#include "mp/mp_context.h"
#include "mp/mp_plan.h"
#include "mp/mp_turn.h"
#include "player_helpers.h"
#include "type_id.h"

namespace mp_plan_test
{

// The plan module's state is process-wide and sized from the player slots, so
// every test starts from the same world on plain pavement with `seats` of
// them, mirroring coop_turn_test.cpp. The caller owns the restore_active_state
// that puts the globals back afterwards.
inline void setup_plan_test( const std::size_t seats = 1 )
{
    // Without shoes run_cost adds 16 to a plain step (see move_cost_test.cpp),
    // so the round's "100 AP for a step on pavement" arithmetic only holds for
    // a normally shod avatar.
    static const itype_id itype_sneakers( "sneakers" );
    mp_ensure_player_context();
    clear_avatar();
    // A creature left by an earlier case would make a melee plan valid and a
    // tile entrant, so the fixture starts empty and stays that way.
    clear_creatures();
    build_test_map( ter_id( "t_pavement" ) );
    get_avatar().wear_item( item( itype_sneakers ) );
    game_test_helper::reset_player_slots();
    while( g->player_slot_count() < seats ) {
        g->add_player_slot();
    }
    mp_sync_context_count();
    mp_turn_reset_all();
    mp_plan_reset_all();
}

} // namespace mp_plan_test

#endif // CATA_TESTS_MP_PLAN_TEST_HELPERS_H
