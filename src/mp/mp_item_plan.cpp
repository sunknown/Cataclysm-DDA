#if defined( MULTIPLAYER )

#include "mp/mp_item_plan.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "game.h"
#include "mp/mp_plan.h"
#include "mp/mp_protocol.h"

namespace
{

struct mp_item_plan_slot {
    std::vector<mp_item_step> steps;
    // Set by start, cleared by cancel. A queue whose steps have all finished
    // stops being running even before the flag is cleared, so a drained queue
    // never holds a round open.
    bool committed = false;
};

// One entry per player slot, grown lazily like mp_plan's table because a seat
// can join mid-session and submit before the next reset.
std::vector<mp_item_plan_slot> g_slots;

void ensure_sized()
{
    g_slots.resize( g->player_slot_count() );
}

bool seat_exists( const size_t slot )
{
    return slot < g->player_slot_count();
}

bool has_status( const mp_item_plan_slot &entry, const mp_item_status status )
{
    return std::any_of( entry.steps.begin(), entry.steps.end(),
    [status]( const mp_item_step & step ) {
        return step.status == status;
    } );
}

int pending_steps( const mp_item_plan_slot &entry )
{
    return static_cast<int>( std::count_if( entry.steps.begin(), entry.steps.end(),
    []( const mp_item_step & step ) {
        return step.status == mp_item_status::queued ||
               step.status == mp_item_status::active;
    } ) );
}

// Only the shape the executor can rely on. Whether the item still exists, the
// destination has room, or a choice is the right one is decided against the
// live world by the executor, which skips the step rather than refusing the
// whole queue.
bool validate_step( const mp_item_step &step, const size_t index,
                    const std::vector<mp_item_step> &steps, std::string &error )
{
    const std::string prefix = "step " + std::to_string( index + 1 ) + " ";
    if( step.step_id == 0 ) {
        error = prefix + "has no id";
        return false;
    }
    for( size_t i = 0; i < index; ++i ) {
        if( steps[i].step_id == step.step_id ) {
            error = prefix + "repeats step id " + std::to_string( step.step_id );
            return false;
        }
    }
    if( step.item == 0 ) {
        error = prefix + "names no item";
        return false;
    }
    if( step.source.id.empty() ) {
        error = prefix + "has no source";
        return false;
    }
    switch( step.action ) {
        case aim_action_kind::transfer:
            if( step.destination.id.empty() ) {
                error = prefix + "has no destination";
                return false;
            }
            if( step.quantity <= 0 ) {
                error = prefix + "has no quantity";
                return false;
            }
            break;
        case aim_action_kind::drop:
            if( step.quantity <= 0 ) {
                error = prefix + "has no quantity";
                return false;
            }
            break;
        case aim_action_kind::item_action:
            if( step.choices.action_id.empty() ) {
                error = prefix + "has no action id";
                return false;
            }
            break;
        case aim_action_kind::wear:
        case aim_action_kind::wield:
        case aim_action_kind::take_off:
        case aim_action_kind::unload:
            break;
    }
    return true;
}

} // namespace

const char *mp_item_action_name( const aim_action_kind action )
{
    switch( action ) {
        case aim_action_kind::transfer:
            return "transfer";
        case aim_action_kind::drop:
            return "drop";
        case aim_action_kind::wear:
            return "wear";
        case aim_action_kind::wield:
            return "wield";
        case aim_action_kind::take_off:
            return "take_off";
        case aim_action_kind::unload:
            return "unload";
        case aim_action_kind::item_action:
            return "item_action";
    }
    return "transfer";
}

bool mp_item_action_from_name( const std::string &name, aim_action_kind &out )
{
    if( name == "transfer" ) {
        out = aim_action_kind::transfer;
    } else if( name == "drop" ) {
        out = aim_action_kind::drop;
    } else if( name == "wear" ) {
        out = aim_action_kind::wear;
    } else if( name == "wield" ) {
        out = aim_action_kind::wield;
    } else if( name == "take_off" ) {
        out = aim_action_kind::take_off;
    } else if( name == "unload" ) {
        out = aim_action_kind::unload;
    } else if( name == "item_action" ) {
        out = aim_action_kind::item_action;
    } else {
        return false;
    }
    return true;
}

const char *mp_item_status_name( const mp_item_status status )
{
    switch( status ) {
        case mp_item_status::queued:
            return "queued";
        case mp_item_status::active:
            return "active";
        case mp_item_status::done:
            return "done";
        case mp_item_status::skipped:
            return "skipped";
    }
    return "queued";
}

bool mp_item_plan_submit( const size_t slot, const std::vector<mp_item_step> &steps,
                          std::string &error )
{
    error.clear();
    ensure_sized();
    if( !seat_exists( slot ) ) {
        error = "no such seat";
        return false;
    }
    if( steps.size() > MP_INVENTORY_MAX_STEPS ) {
        // The wire parser already refuses more; this keeps the in-process
        // caller on the same bound as the peer.
        error = "too many steps";
        return false;
    }
    mp_item_plan_slot &entry = g_slots[slot];
    if( mp_item_plan_is_running( slot ) ) {
        error = "a plan is already running";
        return false;
    }
    if( has_status( entry, mp_item_status::active ) ) {
        // The activity belongs to the old queue: replacing it would leave the
        // executor with a step nobody can finish.
        error = "a step is still running";
        return false;
    }
    for( size_t i = 0; i < steps.size(); ++i ) {
        if( !validate_step( steps[i], i, steps, error ) ) {
            return false;
        }
    }
    entry.steps = steps;
    entry.committed = false;
    for( mp_item_step &step : entry.steps ) {
        step.status = mp_item_status::queued;
        step.reason.clear();
    }
    return true;
}

bool mp_item_plan_start( const size_t slot, std::string &error )
{
    error.clear();
    ensure_sized();
    if( !seat_exists( slot ) ) {
        error = "no such seat";
        return false;
    }
    mp_item_plan_slot &entry = g_slots[slot];
    if( mp_item_plan_is_running( slot ) ) {
        error = "the plan is already running";
        return false;
    }
    if( has_status( entry, mp_item_status::active ) ) {
        error = "a step is still running";
        return false;
    }
    if( !has_status( entry, mp_item_status::queued ) ) {
        error = "the plan has no steps";
        return false;
    }
    entry.committed = true;
    // Starting an item queue replaces this round's movement intent. The queue
    // itself is committed as a whole, so the plan reads as `items` and is ready
    // without a separate ready control.
    mp_plan_cancel( slot );
    mp_plan_commit_items( slot );
    return true;
}

void mp_item_plan_cancel( const size_t slot )
{
    ensure_sized();
    if( !seat_exists( slot ) ) {
        return;
    }
    mp_item_plan_slot &entry = g_slots[slot];
    entry.committed = false;
    entry.steps.erase( std::remove_if( entry.steps.begin(), entry.steps.end(),
    []( const mp_item_step & step ) {
        return step.status == mp_item_status::queued;
    } ), entry.steps.end() );
    mp_plan_cancel( slot );
}

bool mp_item_plan_is_running( const size_t slot )
{
    ensure_sized();
    if( !seat_exists( slot ) ) {
        return false;
    }
    const mp_item_plan_slot &entry = g_slots[slot];
    if( !entry.committed ) {
        return false;
    }
    for( const mp_item_step &step : entry.steps ) {
        if( step.status == mp_item_status::queued ||
            step.status == mp_item_status::active ) {
            return true;
        }
    }
    return false;
}

std::vector<mp_item_step> mp_item_plan_steps( const size_t slot )
{
    ensure_sized();
    if( !seat_exists( slot ) ) {
        return {};
    }
    return g_slots[slot].steps;
}

int mp_item_plan_cost( const size_t slot )
{
    ensure_sized();
    if( !seat_exists( slot ) ) {
        return 0;
    }
    // One turn's AP per pending step: there is no engine price to ask without
    // resolving the live item, and this figure is display-only. The resolver
    // orders and gates rounds on mp_plan_cost, which never trusts a client cost.
    return pending_steps( g_slots[slot] ) * 100;
}

void mp_item_plan_set_status( const size_t slot, const uint32_t step_id,
                              const mp_item_status status, std::string reason )
{
    ensure_sized();
    if( !seat_exists( slot ) ) {
        return;
    }
    for( mp_item_step &step : g_slots[slot].steps ) {
        if( step.step_id == step_id ) {
            step.status = status;
            step.reason = status == mp_item_status::skipped ? std::move( reason ) :
                          std::string();
            return;
        }
    }
}

void mp_item_plan_reset_all()
{
    g_slots.assign( g->player_slot_count(), mp_item_plan_slot() );
}

void mp_item_plan_reset_seat( const size_t slot )
{
    ensure_sized();
    if( !seat_exists( slot ) ) {
        return;
    }
    g_slots[slot] = mp_item_plan_slot();
}

#endif // MULTIPLAYER
