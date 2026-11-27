#if defined( MULTIPLAYER )

#include "mp/mp_resolve.h"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <utility>
#include <vector>

#include "avatar.h"
#include "avatar_action.h"
#include "aim_action.h"
#include "aim_snapshot.h"
#include "cata_utility.h"
#include "coordinates.h"
#include "creature.h"
#include "creature_tracker.h"
#include "explosion.h"
#include "game.h"
#include "item.h"
#include "item_location.h"
#include "line.h"
#include "map.h"
#include "messages.h"
#include "mp/mp_context.h"
#include "mp/mp_interactive.h"
#include "mp/mp_item_plan.h"
#include "mp/mp_plan.h"
#include "mp/mp_turn.h"
#include "sounds.h"
#include "string_formatter.h"
#include "try_parse_integer.h"
#include "vehicle.h"
#include "vpart_position.h"
#if defined( MP_SERVER )
#include "mp/mp_server_main.h"
#endif

namespace
{
constexpr size_t no_slot = static_cast<size_t>( -1 );

// The plan did not run because the engine needed a choice from a player and
// none can be asked while the world thread resolves.
constexpr const char *interactive_choice_error = "needs an interactive choice";

// The seat whose avatar this is, or no_slot for an avatar the game does not
// own as a player (mp_apply_plan is usable with one, the error storage is not).
size_t slot_of( const avatar &ava )
{
    for( size_t i = 0; i < g->player_slot_count(); ++i ) {
        if( &g->player_at( i ) == &ava ) {
            return i;
        }
    }
    return no_slot;
}

// True when another seat stands on `p`. creature_tracker reports only the
// active avatar, so the slots have to be checked by position as well -- the
// world phase deactivates every seat but slot 0.
bool seat_at( const tripoint_bub_ms &p, const size_t except )
{
    for( size_t i = 0; i < g->player_slot_count(); ++i ) {
        if( i != except && g->player_at( i ).pos_bub() == p ) {
            return true;
        }
    }
    return false;
}

// True when the seat may start its action now. The plan's estimate is not an
// entry ticket: any remaining AP starts the action, the engine charges the full
// cost when it runs, and a negative balance is the seat's debt. Only a seat the
// availability rule calls `available` may start, and a direct caller's avatar
// (not one of the game's seats) is judged by its own pool.
bool can_start( const size_t slot, const avatar &ava )
{
    if( ava.is_dead_state() ) {
        return false;
    }
    if( slot == no_slot ) {
        return ava.get_moves() > 0;
    }
    return mp_turn_player_availability( slot ) == mp_action_availability::available;
}

// What the round charges for the plan: the server's own figure, never negative
// and never the client's estimate. Zero for an avatar the game does not own as
// a player, which is the direct-caller case.
int plan_price( const size_t slot, const mp_plan &plan )
{
    return slot == no_slot ? 0 : std::max( 0, mp_plan_cost( slot, plan ) );
}

// What to tell a seat whose committed action cannot start: the pool is empty,
// or the seat stopped being able to act at all.
std::string no_action_reason( const size_t slot, const avatar &ava )
{
    if( slot == no_slot ) {
        return ava.get_moves() <= 0 ? "no AP left" : "cannot act right now";
    }
    return mp_action_availability_refusal( mp_turn_player_availability( slot ) );
}

// The map-pane area a bubble cell belongs to. A tile outside the nine-square
// window (a dragged vehicle's cargo) is AIM_DRAGGED, which is still a map area
// for validation and carries the position the actors use.
aim_location map_location_for( const tripoint_bub_ms &from, const tripoint_bub_ms &pos )
{
    if( pos.z() != from.z() ) {
        return AIM_DRAGGED;
    }
    switch( pos.x() - from.x() ) {
        case -1:
            switch( pos.y() - from.y() ) {
                case -1:
                    return AIM_NORTHWEST;
                case 0:
                    return AIM_WEST;
                case 1:
                    return AIM_SOUTHWEST;
                default:
                    break;
            }
            break;
        case 0:
            switch( pos.y() - from.y() ) {
                case -1:
                    return AIM_NORTH;
                case 0:
                    return AIM_CENTER;
                case 1:
                    return AIM_SOUTH;
                default:
                    break;
            }
            break;
        case 1:
            switch( pos.y() - from.y() ) {
                case -1:
                    return AIM_NORTHEAST;
                case 0:
                    return AIM_EAST;
                case 1:
                    return AIM_SOUTHEAST;
                default:
                    break;
            }
            break;
        default:
            break;
    }
    return AIM_DRAGGED;
}

bool parse_signed( const std::string &text, long long &out )
{
    const ret_val<long long> parsed = try_parse_integer<long long>( text, false );
    if( !parsed.success() ) {
        return false;
    }
    out = parsed.value();
    return true;
}

// Resolves one wire area id against the live world. Missing items, vehicles
// and parts fail here, which the executor turns into a skipped step: an id is
// a token from an older snapshot, not a guarantee the world still matches it.
bool resolve_area( Character &who, const std::string &id, aim_area_ref &out,
                   std::string &error )
{
    out = aim_area_ref();
    out.pos = who.pos_bub();
    if( id == "inventory" ) {
        out.area = AIM_INVENTORY;
        return true;
    }
    if( id == "worn" ) {
        out.area = AIM_WORN;
        return true;
    }
    if( id == "wielded" ) {
        out.area = AIM_WIELD;
        return true;
    }
    if( id.compare( 0, 10, "container:" ) == 0 ) {
        long long uid = 0;
        if( !parse_signed( id.substr( 10 ), uid ) || uid <= 0 ) {
            error = _( "That container is no longer there." );
            return false;
        }
        const item_location container = aim_find_item( who, item_uid( uid ) );
        if( !container || container.get_item() == nullptr ) {
            error = _( "That container is no longer there." );
            return false;
        }
        out.area = AIM_CONTAINER;
        out.container = container;
        return true;
    }
    if( id.compare( 0, 4, "map:" ) == 0 ) {
        const std::vector<std::string> parts = string_split( id.substr( 4 ), ':' );
        long long x = 0;
        long long y = 0;
        long long z = 0;
        if( parts.size() != 3 || !parse_signed( parts[0], x ) ||
            !parse_signed( parts[1], y ) || !parse_signed( parts[2], z ) ) {
            error = _( "That place is no longer there." );
            return false;
        }
        const tripoint_bub_ms pos( static_cast<int>( x ), static_cast<int>( y ),
                                   static_cast<int>( z ) );
        if( !get_map().inbounds( pos ) ) {
            error = _( "That place is no longer there." );
            return false;
        }
        out.pos = pos;
        out.area = map_location_for( who.pos_bub(), pos );
        return true;
    }
    if( id.compare( 0, 8, "vehicle:" ) == 0 ) {
        const std::vector<std::string> parts = string_split( id.substr( 8 ), ':' );
        long long token = 0;
        long long part = 0;
        if( parts.size() != 2 || !parse_signed( parts[0], token ) ||
            !parse_signed( parts[1], part ) || token <= 0 ) {
            error = _( "That vehicle is no longer there." );
            return false;
        }
        vehicle *const veh = aim_vehicle_from_token( static_cast<uint64_t>( token ) );
        if( veh == nullptr ) {
            error = _( "That vehicle is no longer there." );
            return false;
        }
        if( part < 0 || part >= veh->part_count() ) {
            error = _( "That vehicle part is no longer there." );
            return false;
        }
        out.pos = veh->bub_part_pos( get_map(), static_cast<int>( part ) );
        out.in_vehicle = true;
        out.vehicle_part = static_cast<int>( part );
        out.area = map_location_for( who.pos_bub(), out.pos );
        return true;
    }
    error = _( "That place is no longer there." );
    return false;
}

// A step's outcome is sent at once, so a client watching the queue learns about
// a skip or a completion even when its own turn has not come round again.
void note_step_result( const size_t slot, const uint32_t step_id )
{
#if defined( MP_SERVER )
    mp_server_send_inventory_result( slot, step_id );
#else
    (void)slot;
    (void)step_id;
#endif
}

void set_step_status( const size_t slot, const uint32_t step_id,
                      const mp_item_status status, std::string reason = {} )
{
    mp_item_plan_set_status( slot, step_id, status, std::move( reason ) );
    // A step changing state is the plan advancing; an old refusal must not
    // outlive it and be broadcast beside a healthy queue.
    mp_plan_set_error( slot, std::string() );
    note_step_result( slot, step_id );
}

// The plan-time display name is what the player saw when they queued the step;
// the live item may already be gone, so it is the only name still available.
void log_step_skip( const mp_item_step &step, const std::string &reason )
{
    const std::string name = step.label.empty() ? std::string( _( "item" ) ) : step.label;
    // Engine reasons are complete sentences ending in '.', while the template
    // supplies its own full stop: one terminal period, not two.
    std::string text = reason;
    if( !text.empty() && text.back() == '.' ) {
        text.pop_back();
    }
    add_msg( m_bad, string_format( _( "Cannot place your %s here because %s." ),
                                   name, text ) );
}

// A cancelled queue keeps its active step for the client's display. Once the
// activity that step started has ended the step is done, even though the queue
// no longer counts as running and the resolver will not pick the seat up.
void complete_finished_steps( const size_t slots )
{
    for( size_t slot = 0; slot < slots; ++slot ) {
        Character &who = g->player_at( slot );
        for( const mp_item_step &step : mp_item_plan_steps( slot ) ) {
            if( step.status == mp_item_status::active ) {
                if( who.activity.is_null() ) {
                    set_step_status( slot, step.step_id, mp_item_status::done );
                }
                break;
            }
        }
    }
}

// Keeps a seat's scene on its character after the character moves: the scene
// frame is built around the context's ter_view_p, and only look_around moves
// that on its own, so without this the view stays where the character stood
// before the step that just resolved.
void center_view_on_avatar( const size_t slot, const avatar &ava )
{
    if( slot != no_slot && slot < g->contexts.size() ) {
        g->contexts[slot].ter_view_p = ava.pos_bub();
    }
}

// Steps the avatar one tile. A step the map refuses (a creature in the way, an
// effect that stopped the move) still costs the round's move when nothing was
// spent on it -- an arbitrated move is a commitment, not a retry. A step whose
// engine call stopped at a menu (a ledge, a locked vehicle door) fizzles
// instead: it spends nothing and leaves the reason for the party snapshot.
// Returns true when the avatar changed cells.
bool step( avatar &ava, const tripoint_bub_ms &target, const int cost )
{
    const tripoint_bub_ms from = ava.pos_bub();
    const int moves_before = ava.get_moves();
    mp_interactive::clear_menu_cancelled();
    avatar_action::move( ava, get_map(), target - from );
    if( mp_interactive::menu_cancelled() ) {
        mp_interactive::clear_menu_cancelled();
        const size_t slot = slot_of( ava );
        if( slot != no_slot ) {
            mp_plan_set_error( slot, interactive_choice_error );
        }
        // The engine got no answer, so nothing was decided: undo whatever AP
        // it spent and leave the avatar where it was. A move it did make
        // (which no current path does after a cancelled menu) stands.
        if( ava.pos_bub() == from ) {
            ava.set_moves( moves_before );
        }
        return ava.pos_bub() != from;
    }
    if( ava.pos_bub() != from ) {
        return true;
    }
    if( ava.get_moves() == moves_before ) {
        ava.mod_moves( -cost );
    }
    return false;
}

// One melee plan. The target has to still be there, alive and within reach;
// anything else is a miss, which spends the attack's AP like the attack would
// have and is not reported as a refusal.
void attack( avatar &ava, const mp_plan &plan, const int cost )
{
    mp_interactive::clear_menu_cancelled();
    Creature *const target = get_creature_tracker().creature_at<Creature>( plan.target );
    if( target == nullptr || target->is_dead_state() || !ava.is_adjacent( target, false ) ) {
        ava.mod_moves( -cost );
        return;
    }
    ava.melee_attack( *target, true );
    if( mp_interactive::menu_cancelled() ) {
        mp_interactive::clear_menu_cancelled();
        const size_t slot = slot_of( ava );
        if( slot != no_slot ) {
            mp_plan_set_error( slot, interactive_choice_error );
        }
    }
}

// One plan in a round's cost group, with the order the round sorted it by.
// `cost` is the server's own figure, recomputed when the round is collected;
// the client's estimate never reaches this struct.
struct resolution_entry {
    size_t slot = 0;
    mp_plan plan;
    int cost = 0;
    int speed = 0;
};

// A player's step that is part of a group's move batch. `from` is captured
// before anything moves, because the batch evaluates every target against the
// cells the group started with.
struct move_claim {
    size_t slot = 0;
    tripoint_bub_ms from;
    tripoint_bub_ms target;
    int speed = 0;
    int cost = 0;
    bool okay = true;
    bool applied = false;
};

// Drops every claim that cannot win the pass. A cell goes to the fastest
// claimant, a speed tie lets nobody in, and a cell is enterable only when
// whoever holds it is itself leaving. Computed against a snapshot of the
// claims that stand at the start of the pass, so two claimants that tie both
// fail in the same pass -- evaluating them one after the other would let the
// second survive the first one's failure. Returns true when anything was
// dropped, which keeps the caller's fixpoint going.
bool fail_unwinnable_claims( std::vector<move_claim> &claims )
{
    std::vector<bool> fails( claims.size(), false );
    for( size_t i = 0; i < claims.size(); ++i ) {
        if( !claims[i].okay ) {
            continue;
        }
        const move_claim &claim = claims[i];
        bool vacated = false;
        for( const move_claim &other : claims ) {
            if( other.okay && other.from == claim.target ) {
                vacated = true;
                break;
            }
        }
        if( !vacated &&
            ( get_creature_tracker().creature_at<Creature>( claim.target ) != nullptr ||
              seat_at( claim.target, claim.slot ) ) ) {
            fails[i] = true;
        }
        int best_speed = std::numeric_limits<int>::min();
        int at_best = 0;
        for( const move_claim &other : claims ) {
            if( !other.okay || other.target != claim.target ) {
                continue;
            }
            if( other.speed > best_speed ) {
                best_speed = other.speed;
                at_best = 1;
            } else if( other.speed == best_speed ) {
                ++at_best;
            }
        }
        if( at_best != 1 || best_speed != claim.speed ) {
            fails[i] = true;
        }
    }
    bool changed = false;
    for( size_t i = 0; i < claims.size(); ++i ) {
        if( fails[i] && claims[i].okay ) {
            claims[i].okay = false;
            changed = true;
        }
    }
    return changed;
}

// Settles the group's player steps before any of them is applied: the fixpoint
// of "a cell is free once its occupant's step is itself going through", with
// contention between claimants. Losing a claim is not a refusal -- the move is
// still charged -- and a chain applies from its tail, so the head walks into a
// cell its owner has already left.
void resolve_moves( const std::vector<resolution_entry> &entries, const size_t begin,
                    const size_t end )
{
    std::vector<move_claim> claims;
    for( size_t i = begin; i < end; ++i ) {
        if( entries[i].plan.kind != mp_plan_kind::move ) {
            continue;
        }
        const size_t slot = entries[i].slot;
        avatar &ava = g->player_at( slot );
        if( ava.is_dead_state() ) {
            continue;
        }
        move_claim claim;
        claim.slot = slot;
        claim.from = ava.pos_bub();
        claim.target = entries[i].plan.target;
        claim.speed = entries[i].speed;
        if( !can_start( slot, ava ) ) {
            // The pool emptied or the seat stopped being able to act between
            // the commit and the resolution: the plan does not run and spends
            // nothing. The seat is told why.
            mp_plan_set_error( slot, no_action_reason( slot, ava ) );
            continue;
        }
        if( claim.from.z() != claim.target.z() ||
            rl_dist( claim.from, claim.target ) != 1 ) {
            // The tile is no longer one step away: the world moved under the
            // plan. It costs what it would have cost.
            ava.mod_moves( -plan_price( slot, entries[i].plan ) );
            continue;
        }
        claim.cost = plan_price( slot, entries[i].plan );
        claims.push_back( claim );
    }

    while( fail_unwinnable_claims( claims ) ) {
        // Each pass drops at least one claim, so this terminates.
    }
    size_t remaining = 0;
    for( const move_claim &claim : claims ) {
        remaining += claim.okay ? 1 : 0;
    }
    while( remaining > 0 ) {
        bool progress = false;
        for( move_claim &claim : claims ) {
            if( !claim.okay || claim.applied ) {
                continue;
            }
            bool blocked = false;
            for( const move_claim &other : claims ) {
                if( &other == &claim || !other.okay || other.applied ) {
                    continue;
                }
                if( other.from == claim.target ) {
                    blocked = true;
                    break;
                }
            }
            if( blocked ||
                get_creature_tracker().creature_at<Creature>( claim.target ) != nullptr ||
                seat_at( claim.target, claim.slot ) ) {
                continue;
            }
            mp_activate_player( claim.slot );
            avatar &mover = g->player_at( claim.slot );
            if( step( mover, claim.target, claim.cost ) ) {
                center_view_on_avatar( claim.slot, mover );
            }
            mp_activate_world();
            claim.applied = true;
            --remaining;
            progress = true;
        }
        if( !progress ) {
            // Whatever is left depends on a cell that never frees: that is the
            // cycle v1 refuses, a two-seat swap included.
            break;
        }
    }
    for( const move_claim &claim : claims ) {
        if( !claim.applied ) {
            // Lost arbitration, or left in a cycle: the round's step is spent
            // even though it was never taken.
            g->player_at( claim.slot ).mod_moves( -claim.cost );
        }
    }
}

// The passes single player runs between actions: the dead are removed, people
// fall, explosions land, and the seats that acted get to hear what happened.
void post_group_cleanup( const std::vector<resolution_entry> &entries, const size_t begin,
                         const size_t end )
{
    g->cleanup_dead();
    get_map().process_falling();
    explosion_handler::process_explosions();
    for( size_t i = begin; i < end; ++i ) {
        const size_t slot = entries[i].slot;
        if( g->player_at( slot ).is_dead_state() ) {
            continue;
        }
        mp_activate_player( slot );
        sounds::process_sound_markers( &g->player_at( slot ) );
        mp_activate_world();
    }
}
} // namespace

bool mp_item_plan_step( const size_t slot, std::string &error )
{
    error.clear();
    // Defence in depth: the resolver already runs under one, but a test or a
    // future caller reaches this directly and a plan may never ask a question.
    const mp_interactive::scope no_prompts;
    if( slot >= g->player_slot_count() ) {
        error = "no such seat";
        return false;
    }
    Character &who = g->player_at( slot );
    // The queue length at entry bounds the walk: starting a step does not grow
    // it, and a queue that is being cancelled underneath us cannot keep it
    // going.
    const std::vector<mp_item_step> steps = mp_item_plan_steps( slot );
    bool progressed = false;
    for( const mp_item_step &step : steps ) {
        if( step.status == mp_item_status::done ||
            step.status == mp_item_status::skipped ) {
            continue;
        }
        if( step.status == mp_item_status::active ) {
            if( !who.activity.is_null() ) {
                // The previous step's activity is still running. One engine
                // action at a time; the next round looks again.
                return progressed;
            }
            set_step_status( slot, step.step_id, mp_item_status::done );
            progressed = true;
            continue;
        }

        aim_action_request req;
        req.step_id = step.step_id;
        req.action = step.action;
        req.item = step.item;
        req.quantity = step.quantity;
        req.choices = step.choices;
        std::string reason;
        if( !resolve_area( who, step.source.id, req.source, reason ) ) {
            set_step_status( slot, step.step_id, mp_item_status::skipped, reason );
            log_step_skip( step, reason );
            error = reason;
            progressed = true;
            continue;
        }
        if( !step.destination.id.empty() &&
            !resolve_area( who, step.destination.id, req.destination, reason ) ) {
            set_step_status( slot, step.step_id, mp_item_status::skipped, reason );
            log_step_skip( step, reason );
            error = reason;
            progressed = true;
            continue;
        }
        if( step.destination.id.empty() ) {
            // A wear, take-off or unload carries no destination on the wire;
            // the unloaded contents go to the seat's inventory.
            req.destination.area = AIM_INVENTORY;
            req.destination.pos = who.pos_bub();
        }

        const ret_val<void> valid = aim_action_validate( who, req, false );
        if( !valid.success() ) {
            reason = valid.str();
            set_step_status( slot, step.step_id, mp_item_status::skipped, reason );
            log_step_skip( step, reason );
            error = reason;
            progressed = true;
            continue;
        }
        std::string start_error;
        if( !aim_action_start( who, req, start_error, false ) ) {
            set_step_status( slot, step.step_id, mp_item_status::skipped, start_error );
            log_step_skip( step, start_error );
            error = start_error;
            progressed = true;
            continue;
        }
        // An immediate action (a take-off) assigns no activity, so there is
        // nothing left to wait for; everything else runs in later rounds.
        if( who.activity.is_null() ) {
            set_step_status( slot, step.step_id, mp_item_status::done );
        } else {
            set_step_status( slot, step.step_id, mp_item_status::active );
        }
        return true;
    }
    return progressed;
}

void mp_apply_plan( avatar &ava, const mp_plan &plan )
{
    // Direct callers (a test, or a future single-plan path) get the same rule
    // as the round resolver: no engine call here may wait for a human.
    const mp_interactive::scope no_prompts;
    if( ava.is_dead_state() ) {
        return;
    }
    const size_t slot = slot_of( ava );
    // A committed plan still has to be startable when the round reaches it:
    // the pool may have emptied in between. Nothing is spent when it is not.
    // An item queue whose own step is in flight reads as busy; that is not a
    // refusal, it is the plan already running, so it must not be broadcast.
    if( !can_start( slot, ava ) ) {
        if( plan.kind == mp_plan_kind::items && slot != no_slot &&
            mp_item_plan_is_running( slot ) && !ava.activity.is_null() ) {
            return;
        }
        if( slot != no_slot ) {
            mp_plan_set_error( slot, no_action_reason( slot, ava ) );
        }
        return;
    }
    switch( plan.kind ) {
        case mp_plan_kind::none:
        case mp_plan_kind::pass:
            // A pass already spent everything when it was made.
            return;
        case mp_plan_kind::move:
            if( step( ava, plan.target, plan_price( slot, plan ) ) ) {
                center_view_on_avatar( slot, ava );
            }
            return;
        case mp_plan_kind::melee:
            attack( ava, plan, plan_price( slot, plan ) );
            return;
        case mp_plan_kind::ranged:
        case mp_plan_kind::use_item:
        case mp_plan_kind::interact:
            // Phase 1 cannot run these. They spend nothing.
            if( slot != no_slot ) {
                mp_plan_set_error( slot, "not in this phase" );
            }
            return;
        case mp_plan_kind::items:
            // The queue owns the steps; this plan is their intent. One step
            // per round: the engine activity it starts is left to run.
            if( slot != no_slot ) {
                std::string item_error;
                mp_item_plan_step( slot, item_error );
            }
            return;
    }
}

bool mp_resolve_round( const size_t player_count )
{
    // No engine call in the resolver may wait for a human: the world thread
    // holds the baton, and every player is parked on it. Prompt answers and a
    // cancelled menu (recorded per action) take the place of the questions.
    const mp_interactive::scope no_prompts;

    mp_plan_set_phase( mp_round_phase::resolving );

    std::vector<resolution_entry> entries;
    const size_t slots = std::min( player_count, g->player_slot_count() );
    // A queue cancelled while its activity was in flight keeps that step for
    // the client; the round that follows its activity's end marks it done.
    complete_finished_steps( slots );
    for( size_t slot = 0; slot < slots; ++slot ) {
        if( !mp_plan_is_ready( slot ) ) {
            continue;
        }
        avatar &ava = g->player_at( slot );
        if( ava.is_dead_state() ) {
            // A dead seat's plan is dropped and costs nothing.
            continue;
        }
        if( mp_player_is_disconnected( slot ) ) {
            // Defense in depth: mp_server_mark_disconnected() cancels the plan
            // when the wire dies, and a seat with nobody behind it must not act
            // even if one slipped through.
            continue;
        }
        if( !can_start( slot, ava ) ) {
            // Ready is not a promise that the seat can still start: AP can be
            // spent, or the seat can stop being able to act, before the round
            // resolves. The queue's own in-flight step is the exception: it is
            // busy because the plan is already running, not refused.
            if( mp_item_plan_is_running( slot ) && !ava.activity.is_null() ) {
                continue;
            }
            mp_plan_set_error( slot, no_action_reason( slot, ava ) );
            continue;
        }
        // Copy: the plan table can grow between reads, and this round works
        // from one snapshot anyway.
        mp_plan plan = mp_plan_of( slot );
        if( plan.kind == mp_plan_kind::none && mp_item_plan_is_running( slot ) ) {
            // The round reset empties the plan slot while a multi-round queue
            // keeps its steps. The queue is the intent, so rebuild it here;
            // mp_item_plan_is_running() already decided this seat is committed.
            plan.kind = mp_plan_kind::items;
            for( const mp_item_step &step : mp_item_plan_steps( slot ) ) {
                if( step.status == mp_item_status::queued ||
                    step.status == mp_item_status::active ) {
                    plan.label = step.label;
                    break;
                }
            }
        }
        if( plan.kind == mp_plan_kind::none || plan.kind == mp_plan_kind::pass ) {
            continue;
        }
        resolution_entry entry;
        entry.slot = slot;
        entry.plan = std::move( plan );
        // The same server figure the party publishes as `pcost`, and the same
        // one the affordability gate re-checks at apply time. The client's
        // plan.cost is display-only and never orders or groups a round.
        entry.cost = std::max( 0, mp_plan_cost( slot, entry.plan ) );
        entry.speed = ava.get_speed();
        entries.push_back( std::move( entry ) );
    }

    std::sort( entries.begin(), entries.end(),
    []( const resolution_entry & l, const resolution_entry & r ) {
        if( l.cost != r.cost ) {
            return l.cost < r.cost;
        }
        if( l.speed != r.speed ) {
            return l.speed > r.speed;
        }
        return l.slot < r.slot;
    } );

    for( size_t begin = 0; begin < entries.size(); ) {
        size_t end = begin + 1;
        while( end < entries.size() && entries[end].cost == entries[begin].cost ) {
            ++end;
        }
        // Movement first, as one batch: the players' steps contend for cells
        // and have to be settled together.
        resolve_moves( entries, begin, end );
        for( size_t i = begin; i < end; ++i ) {
            if( entries[i].plan.kind == mp_plan_kind::move ) {
                continue;
            }
            const size_t slot = entries[i].slot;
            if( g->player_at( slot ).is_dead_state() ) {
                continue;
            }
            mp_activate_player( slot );
            mp_apply_plan( g->player_at( slot ), entries[i].plan );
            mp_activate_world();
        }
        post_group_cleanup( entries, begin, end );
        begin = end;
    }
    mp_activate_world();

    // Every seat has had its round's worth of actions; now the monsters and
    // NPCs take theirs before the next round opens. Whether that step made
    // progress is the caller's continuation input: a creature-only round
    // follows only while the creatures are still getting somewhere.
    const bool creature_progress = mon_round_step();
    mp_plan_set_phase( mp_round_phase::done );
    return creature_progress;
}

#endif // MULTIPLAYER
