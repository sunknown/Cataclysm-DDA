#pragma once
#ifndef CATA_SRC_MP_MP_ITEM_PLAN_H
#define CATA_SRC_MP_MP_ITEM_PLAN_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "aim_action.h"

// A seat's multi-round native-AIM queue. The wire DTO is converted once in
// do_turn.cpp; only this typed step is stored, so no id is ever copied through
// item_uid's minting copy constructor and no action is read back out of a
// string past the handler.
//
// The queue lives beside the round plan rather than inside it: an item intent
// spans rounds, while an mp_plan is this round's one action. mp_plan.cpp
// includes this header (never the reverse), so resets and readiness consult the
// queue without a second plan store.

enum class mp_item_status : uint8_t {
    queued,
    active,
    done,
    skipped,
};

struct mp_item_step {
    uint32_t step_id = 0;
    aim_action_kind action = aim_action_kind::transfer;
    int64_t item = 0;
    aim_area_ref source;
    aim_area_ref destination;
    int quantity = 0;
    aim_action_choices choices;
    std::string label;
    mp_item_status status = mp_item_status::queued;
    // The skip text, empty unless the step was skipped.
    std::string reason;
};

// Wire names for the action kind and step status. The resolver's snapshot rows
// and the client both use these spellings.
const char *mp_item_action_name( aim_action_kind action );
bool mp_item_action_from_name( const std::string &name, aim_action_kind &out );
const char *mp_item_status_name( mp_item_status status );

// Replaces the seat's queue while it is idle -- neither committed nor running a
// step. Validates only the shape and the explicit choices: a step may name an
// item that has already moved or a destination that is full, and the executor
// skips it when its turn comes. On refusal `error` says why and the old queue
// is left alone.
bool mp_item_plan_submit( size_t slot, const std::vector<mp_item_step> &steps,
                          std::string &error );

// Commits a non-empty queue: the movement plan is replaced, the plan reads as
// an `items` intent, and the seat is ready. A queue is committed as a whole, so
// this is the only place that sets the intent.
bool mp_item_plan_start( size_t slot, std::string &error );

// Stops the queue: readiness and the items intent go at once, and no queued
// step will start. An activity already in flight is left to finish (the
// executor marks that step done); done and active steps stay for the client's
// display, queued steps are dropped.
void mp_item_plan_cancel( size_t slot );

// True while the queue is committed and still has a step to run. Readiness and
// round completeness consult this, so a running queue survives a round reset
// without relying on the plan slot, which the reset empties.
bool mp_item_plan_is_running( size_t slot );

// A copy of the seat's steps, in queue order. An empty vector when it has none.
std::vector<mp_item_step> mp_item_plan_steps( size_t slot );

// Display-only estimate for the party footer: one turn's AP per pending step.
// Never negative, so a committed queue always has a cost the plan can publish.
int mp_item_plan_cost( size_t slot );

// Changes one step's lifecycle state by its id, for the executor and for tests.
// A step that is no longer in the queue (a cancel dropped it) is ignored. A
// reason is kept only on a skipped step.
void mp_item_plan_set_status( size_t slot, uint32_t step_id, mp_item_status status,
                              std::string reason = {} );

// Session and seat lifecycle. mp_plan_reset_all()/mp_plan_reset_seat() call
// these; the round and tick resets deliberately leave the queue alone.
void mp_item_plan_reset_all();
void mp_item_plan_reset_seat( size_t slot );

#endif // CATA_SRC_MP_MP_ITEM_PLAN_H
