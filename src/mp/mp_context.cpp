#include "mp/mp_context.h"

#include <algorithm>
#include <cassert>
#include <utility>

#include "advanced_inv.h"
#include "auto_note.h"
#include "auto_pickup.h"
#include "cata_imgui.h"
#include "character_creator_ui.h" // character_creator_uistate, for creator_state()
#include "clzones.h"
#include "event_bus.h"
#include "game.h"
#include "game_constants.h"
#include "game_ui.h"
#include "inventory_ui.h" // inventory_ui_defaults, for inventory_defaults()
#include "live_view.h"
#include "map.h"
#include "memorial_logger.h"
#include "mp/mp_sched.h"
#include "output.h"
#include "panels.h"
#include "popup.h" // static_popup's complete definition, for wait_popup
#include "safemode_ui.h"
#include "uistate.h" // advanced_inv_save_state's complete definition
#include "ui_manager.h" // imclient

#include <imgui/imgui.h>

// Out-of-line so the compiler-generated bodies (including the exception-
// unwind logic the constructor may need) are emitted only here, where
// static_popup and live_view are complete -- see the comment on the
// declarations.
player_context::player_context() = default;

player_context::~player_context()
{
    player_context *const previous_ctx = mp_active_context_ptr();
    mp_set_active_context( this );
    // The retained AIM, the popups and the overmap each raised a ui_adaptor,
    // and ~ui_adaptor asserts it dies under the stack it registered in.
    // Destruction can run under any stack -- g.reset() at shutdown, a local
    // context in a test, or mp_sync_context_count() (which already points the
    // stack here) -- so point it at this context's own stack for the drops and
    // put the caller's back afterwards. If the caller's
    // stack IS this context's own, it is about to disappear with the context:
    // fall back to the world stack.
    ui_stack_t *const previous = ui_manager::get_active_stack();
    ui_manager::set_active_stack( &ui_stack );
    // AIM first: its destructor writes the pane settings back through
    // transfer_save, which is still alive (declared before it), and it may
    // drop a ui_adaptor that must leave the stack before the stack empties.
    aim.reset();
    liveview.reset();
    wait_popup.reset();
    overmap_ui.reset();
    imgui.reset();
    if( previous == &ui_stack ) {
        ui_manager::activate_world_stack();
    } else {
        ui_manager::set_active_stack( previous );
    }
    if( previous_ctx == this ) {
        mp_set_active_context( nullptr );
    } else {
        mp_set_active_context( previous_ctx );
    }
}

void player_context::drop_live_view()
{
    if( !liveview ) {
        return;
    }
    // ~ui_adaptor asserts it dies under the stack it registered in, which for
    // this hint is this context's own -- not whatever stack the handover code
    // happens to run under. Unlike the destructor, the context outlives this
    // call, so the caller's stack comes back even when it is this context's
    // own: the seat keeps living and its UI stack is still valid.
    ui_stack_t *const previous = ui_manager::get_active_stack();
    ui_manager::set_active_stack( &ui_stack );
    liveview.reset();
    ui_manager::set_active_stack( previous );
}

character_creator_uistate &player_context::creator_state()
{
    if( !creator_state_ptr ) {
        creator_state_ptr = std::make_unique<character_creator_uistate>();
    }
    return *creator_state_ptr;
}

uistatedata &player_context::ui_state()
{
    if( !ui_state_ptr ) {
        ui_state_ptr = std::make_unique<uistatedata>();
    }
    return *ui_state_ptr;
}

inventory_ui_defaults &player_context::inventory_defaults()
{
    if( !inventory_defaults_ptr ) {
        inventory_defaults_ptr = std::make_unique<inventory_ui_defaults>();
    }
    return *inventory_defaults_ptr;
}

void player_context::reset_ui_state()
{
    ui_state_ptr.reset();
    inventory_defaults_ptr.reset();
}

uistatedata &mp_active_uistate()
{
    return mp_active_context().ui_state();
}

uistatedata &mp_context_uistate( const size_t slot )
{
    cata_assert( slot < g->contexts.size() );
    return g->contexts[ slot ].ui_state();
}

inventory_ui_defaults &mp_active_inventory_defaults()
{
    return mp_active_context().inventory_defaults();
}

inventory_ui_defaults &mp_context_inventory_defaults( const size_t slot )
{
    cata_assert( slot < g->contexts.size() );
    return g->contexts[ slot ].inventory_defaults();
}

// The five below are the per-seat counterparts of what used to be process-wide
// singletons (see the comment on the members in mp_context.h). They are
// out-of-line because the complete definitions of those types are not in the
// header, and created on first use rather than when the context is made: a
// zone_manager copies the loaded zone types in its constructor, and the marker
// of a seat that has not been used yet must not be "a manager built before the
// JSON was read".
memorial_logger &player_context::memorial_state()
{
    if( !memorial ) {
        memorial = std::make_unique<memorial_logger>();
        // Events are the only source of memorial lines (src/memorial_logger.cpp
        // notify()), so an unsubscribed log stays empty for ever. Subscribing
        // here rather than once for the process is what keeps one player's
        // deeds out of another player's file; the subscriber unsubscribes itself
        // on destruction, so a seat that is dropped leaves nothing behind.
        get_event_bus().subscribe( memorial.get() );
    }
    return *memorial;
}

memorial_logger *player_context::memorial_ptr() const
{
    return memorial.get();
}

auto_pickup::player_settings &player_context::pickup_rules_state()
{
    if( !pickup_rules ) {
        pickup_rules = std::make_unique<auto_pickup::player_settings>();
        // The global rules live in one file per process, not one per character,
        // and game::load_static_data() loads them into the seat it runs under,
        // which is always seat 0 (main.cpp and the test harness both create the
        // context before loading static data). A seat added later would
        // otherwise play with an empty list: its other loader, load_character(),
        // fills character_rules only. Seat 0 is skipped here because
        // load_static_data() has already done it -- loading again would read the
        // same file into the same list a second time.
        if( slot_index != 0 ) {
            pickup_rules->load_global();
        }
    }
    return *pickup_rules;
}

auto_notes::auto_note_settings &player_context::auto_notes_state()
{
    if( !auto_notes ) {
        auto_notes = std::make_unique<auto_notes::auto_note_settings>();
        // As above: load_static_data() loaded the global notes settings into
        // seat 0 only. load( false ) clears the object first, which is safe here
        // because this is the seat's first use, before its character file is
        // read; it must never be called on a seat that has loaded a character.
        if( slot_index != 0 ) {
            auto_notes->load( false );
        }
    }
    return *auto_notes;
}

safemode &player_context::safemode_state()
{
    if( !safemode_rules ) {
        safemode_rules = std::make_unique<safemode>();
        // As above: load_static_data() loaded the global safe-mode rules into
        // seat 0 only. create_rules() composes the effective rules from
        // global_rules plus character_rules, so without this a third and fourth
        // player would run with no safe mode at all.
        if( slot_index != 0 ) {
            safemode_rules->load_global();
        }
    }
    return *safemode_rules;
}

zone_manager &player_context::zones_state()
{
    if( !zones ) {
        zones = std::make_unique<zone_manager>();
    }
    return *zones;
}

static player_context *active_context = nullptr;

// True while the world phase is active. The active context pointer is preserved
// during this phase for code that reads it (serialization, debug UI), so this
// flag is the way to distinguish "a player acts" from "the world runs".
static bool g_world_phase = true; // start in world phase before any player activates

bool mp_in_world_phase()
{
    return g_world_phase;
}

player_context &mp_active_context()
{
    cata_assert( active_context != nullptr );
    return *active_context;
}

player_context *mp_active_context_ptr()
{
    return active_context;
}

void mp_shift_context_views( const point_rel_sm &shift )
{
    if( shift == point_rel_sm::zero ) {
        // Every caller forwards the shift it computed; the no-op belongs here
        // so a zero shift can never move a centre by zero and still cost a pass
        // over every context.
        return;
    }
    for( player_context &ctx : g->contexts ) {
        // The engine rewrites a bubble coordinate as `coord -= shift * SEE`;
        // a positive shift grows the map's absolute origin, so a cell's bubble
        // coordinate shrinks by the same amount. z is not part of the bubble
        // origin and stays untouched.
        ctx.ter_view_p.x() += -shift.x() * SEEX;
        ctx.ter_view_p.y() += -shift.y() * SEEY;
    }
}

void mp_recenter_context_views()
{
    // Bounded by both: a seat may have a character but no context yet (the
    // roster grows before mp_sync_context_count runs), and a context may
    // outlive its slot during teardown.
    const size_t seats = std::min( g->player_slot_count(), g->contexts.size() );
    for( size_t slot = 0; slot < seats; ++slot ) {
        if( g->contexts[slot].in_look_mode ) {
            // The look loop is parked on its wire while the world owns this
            // tick; overwriting its centre would move the cursor's frame. Its
            // own final draw puts the centre back on the character.
            continue;
        }
        g->contexts[slot].ter_view_p = g->player_at( slot ).pos_bub();
    }
}

live_view &mp_active_live_view()
{
    player_context &ctx = mp_active_context();
    if( !ctx.liveview ) {
        ctx.liveview = std::make_unique<live_view>();
    }
    return *ctx.liveview;
}

cataimgui::client &mp_active_imgui_client()
{
    player_context *const ptr = mp_active_context_ptr();
    player_context &ctx = ptr != nullptr ? *ptr : mp_active_context();

    // Slot 0 and the backendless test path use the client the curses backend
    // created at startup; only additional seats own a context.
    if( ctx.slot_index == 0 && imclient ) {
        imclient->make_current();
        return *imclient;
    }

    if( !ctx.imgui ) {
        // A new ImGui context starts with the default style; copy slot 0's so
        // the seat's menus look like the rest of the game.
        ImGuiStyle style;
        if( imclient ) {
            imclient->make_current();
            style = ImGui::GetStyle();
        }
        ctx.imgui = std::make_unique<cataimgui::client>();
        ImGui::GetStyle() = style;
    }

    ctx.imgui->make_current();
    return *ctx.imgui;
}

std::shared_ptr<ui_adaptor> &mp_active_overmap_ui()
{
    if( player_context *ctx = mp_active_context_ptr() ) {
        return ctx->overmap_ui;
    }
    // No context installed: defensive branch only. Every in-tree caller
    // installs a context (single-player too, as contexts[0]), so this is
    // currently unreached.
    return g->overmap_data.ui;
}

overmap_view_state &mp_active_overmap_view()
{
    if( player_context *ctx = mp_active_context_ptr() ) {
        return ctx->overmap_view;
    }
    // No context installed: the same defensive branch as the ui accessor.
    return g->overmap_data.overmap_view;
}

static advanced_inv_save_state &transfer_save_of( player_context &ctx )
{
    if( !ctx.transfer_save ) {
        ctx.transfer_save = std::make_unique<advanced_inv_save_state>();
    }
    return *ctx.transfer_save;
}

advanced_inv_save_state &mp_active_transfer_save()
{
    return transfer_save_of( mp_active_context() );
}

advanced_inv_save_state &mp_context_transfer_save( size_t slot )
{
    cata_assert( slot < g->contexts.size() );
    return transfer_save_of( g->contexts[slot] );
}

std::optional<std::function<void()>> &mp_active_open_menu()
{
    return mp_active_context().open_menu;
}

bool mp_run_open_menu()
{
    // Swap into a local so the slot is empty before the callback runs: the
    // callback may install its next re-entry, which must survive this dispatch.
    // The active context is read only here; the callback may move the baton, so
    // no reference to the context outlives this statement.
    std::optional<std::function<void()>> pending;
    std::swap( pending, mp_active_context().open_menu );
    if( !pending ) {
        return false;
    }
    ( *pending )();
    return true;
}

void mp_set_active_context( player_context *ctx )
{
    // nullptr is a legal reset (needed by tests and, in Phase 3, by leaving a player);
    // reading through mp_active_context() asserts a non-null pointer.
    active_context = ctx;
}

void mp_apply_viewport_params( const player_context &ctx )
{
    // The base TERMX/TERMY are already set by game_ui::init_ui() before any
    // callback; the context is filled from them (task 3), so these writes
    // are identical in Phase 2 and will become real in Phase 3, when the terminal
    // size will follow the active player.
    TERMX = ctx.viewport.term_cols;
    TERMY = ctx.viewport.term_rows;

    const int sidebar_left = panel_manager::get_manager().get_width_left();
    const int sidebar_right = panel_manager::get_manager().get_width_right();

    TERRAIN_WINDOW_HEIGHT = TERMY;
    TERRAIN_WINDOW_WIDTH = TERMX - ( sidebar_left + sidebar_right );
    TERRAIN_WINDOW_TERM_WIDTH = TERRAIN_WINDOW_WIDTH;
    TERRAIN_WINDOW_TERM_HEIGHT = TERRAIN_WINDOW_HEIGHT;

    // The terrain window is measured in map tiles; the terminal and map fonts may
    // differ. In the server build there is no recalculation: the units are already
    // accounted for by whoever filled viewport_params (the client), and
    // to_map_font_dimension would read font globals, which the server does not have.
#if !defined(MP_SERVER)
    to_map_font_dimension( TERRAIN_WINDOW_WIDTH, TERRAIN_WINDOW_HEIGHT );
#endif

    POSX = TERRAIN_WINDOW_WIDTH / 2;
    POSY = TERRAIN_WINDOW_HEIGHT / 2;
}

void mp_ensure_player_context()
{
    if( g->contexts.empty() ) {
        g->contexts.emplace_back();
    }
    player_context &ctx = g->contexts[0];
    // TERMX/TERMY are set by game_ui::init_ui() before any callbacks; the context
    // mirrors them (the source is init_ui, not get_terminal_width, which in the TUI
    // reads the TERMINAL_X option rather than the real terminal size).
    ctx.viewport.term_cols = TERMX;
    ctx.viewport.term_rows = TERMY;
    mp_apply_viewport_params( ctx );
    ctx.stdscr = catacurses::stdscr;
    mp_set_active_context( &ctx );
    // Activating player 0 here makes the context mechanism run through the
    // ordinary single-player build: the main ui_adaptor registers into the
    // context's stack instead of world_stack, and every alias points at the
    // context. The first redraw then runs mp_resize_active_context, which
    // creates the windows and re-points the aliases again (resize-before-
    // activation ordering, task 3).
    mp_activate_player( 0 );
}

void mp_activate_player( size_t idx )
{
    // No ensure here: mp_ensure_player_context() itself ends with
    // mp_activate_player( 0 ), otherwise this would recurse forever. Callers
    // must have already called ensure (setup() / create_or_get_main_ui_adaptor
    // / tests).
    cata_assert( !g->contexts.empty() );
    cata_assert( idx < g->contexts.size() );
    g_world_phase = false;
    player_context &ctx = g->contexts[idx];
    ctx.slot_index = idx;

    // 1. Avatar: take the current slot out of u, put the new one in.
    // swap_slot_into_u is self-inverse and only valid as a swap-in/swap-out
    // pair, so it is private and is called only from here.
    const size_t current = g->active_slot();
    if( current != 0 ) {
        g->swap_slot_into_u( current );
    }
    if( idx != 0 ) {
        g->swap_slot_into_u( idx );
    }
    g->set_active_slot( idx );
    cata_assert( g->player_slots[g->active_slot()] == &g->u );

    // 2. Screen.
    catacurses::stdscr = ctx.stdscr;
    // 3. Windows.
    g->w_terrain = ctx.w_terrain;
    g->w_overmap = ctx.w_overmap;
    g->w_omlegend = ctx.w_omlegend;
    g->w_minimap = ctx.w_minimap;
    g->w_pixel_minimap = ctx.w_pixel_minimap;
    g->w_terrain_ptr = ctx.w_terrain_ptr;
    g->w_minimap_ptr = ctx.w_minimap_ptr;
    // 4. Metrics.
    mp_apply_viewport_params( ctx );
    // The visibility cache is a single per-map object keyed on the avatar's
    // position and its character flags. Two seats acting on the same tile would
    // let the second one read the first one's computed visibility, so the
    // switch marks it dirty; the next draw rebuilds it for the new avatar. Only
    // a flag is set, so this is safe before the map has generated anything.
    get_map().invalidate_visibility_cache();
    // 5. UI stack.
    ui_manager::set_active_stack( &ctx.ui_stack );
    // 6. View state and input.
    mp_set_active_context( &ctx );
    // 7. ImGui. The current context is process-wide; point it at this seat's
    // own client so a direct read (focus, capture flags) before the next
    // redraw does not see the previous seat's. The client is created lazily by
    // the first draw, so a seat that never opens an ImGui UI pays nothing.
    if( idx == 0 ) {
        if( imclient ) {
            imclient->make_current();
        }
    } else if( ctx.imgui ) {
        ctx.imgui->make_current();
    }
}

void mp_resize_active_context()
{
    player_context &ctx = mp_active_context();

    // Re-capture the backend's fresh root: backends that replace stdscr on
    // resize (server, SDL) leave the context's stored window at the old size.
    ctx.stdscr = catacurses::stdscr;

    ctx.viewport.term_cols = TERMX;
    ctx.viewport.term_rows = TERMY;
    mp_apply_viewport_params( ctx );

    const int sidebar_left = panel_manager::get_manager().get_width_left();

    ctx.w_terrain = ctx.w_terrain_ptr = catacurses::newwin(
                       TERRAIN_WINDOW_HEIGHT, TERRAIN_WINDOW_WIDTH, point( sidebar_left, 0 ) );
    ctx.w_minimap = ctx.w_minimap_ptr = catacurses::newwin(
                        MINIMAP_HEIGHT, MINIMAP_WIDTH, point::zero );
    ctx.w_pixel_minimap = catacurses::newwin( 1, 1, point::zero );

    // Re-point game's window aliases to the active context's windows.
    catacurses::stdscr = ctx.stdscr;
    g->w_terrain = ctx.w_terrain;
    g->w_overmap = ctx.w_overmap;
    g->w_omlegend = ctx.w_omlegend;
    g->w_minimap = ctx.w_minimap;
    g->w_pixel_minimap = ctx.w_pixel_minimap;
    g->w_terrain_ptr = ctx.w_terrain_ptr;
    g->w_minimap_ptr = ctx.w_minimap_ptr;

    if( const shared_ptr_fast<ui_adaptor> ui = ctx.main_ui_adaptor.lock() ) {
        ui->position_from_window( ctx.stdscr );
    }
}

void mp_sync_context_count()
{
    const size_t want = g->player_slot_count();
    cata_assert( want >= 1 );
    // A shrink can free the element the active pointer names, so drop the
    // pointer first and re-point below.
    const size_t active = g->contexts.empty() ? 0 : g->active_slot();
    while( g->contexts.size() < want ) {
        g->contexts.emplace_back();
        player_context &fresh = g->contexts.back();
        fresh.slot_index = g->contexts.size() - 1;
        // Until this player's client reports its own terminal, borrow slot 0's:
        // a context with a zero-sized viewport would compute degenerate metrics.
        fresh.viewport = g->contexts[0].viewport;
        // Not a copy of the root window: the same window. Every context draws
        // into one stdscr, and that is safe as long as two things hold.
        //  - Only the baton holder (or, at teardown, the unwind-right holder)
        //    draws, so the window's cells and its per-line `touched` flags have
        //    one writer at a time.
        //  - A draw reaches a grid at refresh time, not at flush time:
        //    curses_drawwindow() copies the touched lines into the grid of the
        //    session active at that moment -- the drawing player's own -- and
        //    clears the flags. The UI redraws and refreshes before it blocks
        //    for input, which is where the baton leaves, so no touched line of
        //    one player's is left for the next player's refresh to carry into
        //    their grid. Each grid then keeps its own copy of whatever was last
        //    refreshed into it, which is all a client ever sees.
        // Checked by two_players_sit_in_different_heavy_menus: six full-screen
        // menus drawn into this one window, pairwise, and neither player's grid
        // carries the other's menu. What it does NOT cover is clients of
        // different sizes: one root sized for one terminal is wrong for the
        // other, so per-client terminal sizes need a root per context.
        fresh.stdscr = g->contexts[0].stdscr;
    }
    while( g->contexts.size() > want ) {
        // A context whose ui_stack is non-empty still has live ui_adaptors
        // whose owner points at it. Popping it out from under them (reachable
        // from toggle_coop_slot(), debug_menu.cpp) would leave owner dangling;
        // state the invariant here, loudly and locally, rather than let it
        // manifest later as a dangling-pointer read inside ~ui_adaptor().
        //
        // Some adaptors are the context's own, though: the retained AIM, the
        // activity progress popup it holds, the mouse-view hint and the
        // retained overmap adaptor. A session can end while an activity is
        // still running -- a player waiting out ten minutes, a server shut down
        // mid-craft -- and an AIM, a hint or an overmap can be up when a seat
        // goes, since a TIMEOUT does not hide them. The context owns all four,
        // so it can drop them safely here. Any other adaptor (a menu open on a
        // thread that did not unwind) still trips the assertion below.
        //
        // ~ui_adaptor requires its owner stack to be the active one, so point
        // the stack at this context for the drop. The pointer is re-pointed to
        // a surviving context at the end of this function, before anything can
        // use it again.
        player_context &dying = g->contexts.back();
        ui_manager::set_active_stack( &dying.ui_stack );
        dying.aim.reset();
        dying.wait_popup.reset();
        dying.liveview.reset();
        dying.overmap_ui.reset();
        cata_assert( dying.ui_stack.empty() );
        g->contexts.pop_back();
    }
    mp_activate_player( active < want ? active : 0 );
}

void mp_activate_world()
{
    g_world_phase = true;
    // Bring slot 0's avatar back into u before leaving the player phase. This
    // mirrors step 1 of mp_activate_player( 0 ) -- the avatar swap only, not
    // the screen/window/ui-stack steps, which must stay pointed at the world
    // stack rather than a player's. Without this, if the player loop's last
    // iteration left u on a different slot (do_turn()'s second call site does,
    // at N > 1), the world half would see two different players: g->u (last
    // slot) and mp_active_context() (forced to slot 0 below). mon_info_update()
    // is the proven case -- it reads get_avatar() to rebuild the shared
    // monster-visibility cache -- and roughly two dozen other call sites read
    // one alias or the other without knowing which phase they are in.
    const size_t current = g->active_slot();
    if( current != 0 ) {
        g->swap_slot_into_u( current );
    }
    g->set_active_slot( 0 );
    cata_assert( g->player_slots[g->active_slot()] == &g->u );

    // No player is acting. In a session -- player threads, or more than one
    // slot -- the ui stack becomes the world stack, so UI raised here lands
    // somewhere real instead of in a player's window set while that player may
    // be mid-menu on their own thread.
    //
    // Single-player keeps its one player's stack, as the game did before the
    // turn was split: there is one screen and nobody else to protect it from.
    // The world half draws there (shots and explosions over the map, an NPC's
    // dialogue) and NPC activity code resets that player's progress popup from
    // here, which must happen under the stack the popup registered in.
    //
    // The active context is NOT cleared, for the same reason the avatar aliases
    // are not: world code that still reads them must see live state rather than
    // a dangling one. Serialization is the proven case -- the autosave inside
    // world_turn_pre() writes mp_active_context().driving_view_offset -- and
    // roughly two dozen other call sites read the context without knowing which
    // phase they are in. "World phase" means nobody is acting, not that the
    // per-player state ceases to exist, so it stays on slot 0.
    if( mp_active_sched() != nullptr || g->player_slot_count() > 1 ) {
        ui_manager::activate_world_stack();
    } else {
        ui_manager::set_active_stack( &g->contexts[0].ui_stack );
    }
    mp_set_active_context( &g->contexts[0] );
    if( imclient ) {
        imclient->make_current();
    }
}

void mp_for_each_context( const std::function<void( player_context & )> &fn )
{
    // Capture the actual phase (which ui stack, and which player if any),
    // not just the active slot index: the world phase also rests on slot 0
    // (mp_activate_world() above), so the slot index alone cannot tell a
    // world-phase caller apart from a caller that had activated player 0.
    // Restoring by slot only would activate a player after a world-phase
    // call, silently leaving the world phase.
    ui_stack_t *const restore_stack = ui_manager::get_active_stack();
    bool restore_is_world = true;
    size_t restore_slot = 0;
    for( size_t i = 0; i < g->contexts.size(); ++i ) {
        if( restore_stack == &g->contexts[i].ui_stack ) {
            restore_is_world = false;
            restore_slot = i;
            break;
        }
    }

    for( size_t i = 0; i < g->contexts.size(); ++i ) {
        mp_activate_player( i );
        fn( g->contexts[i] );
    }

    if( restore_is_world ) {
        mp_activate_world();
    } else {
        mp_activate_player( restore_slot );
    }
}
