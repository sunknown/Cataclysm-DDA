#if defined(MP_SERVER)

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "calendar.h"
#include "cata_utility.h"
#include "coordinates.h"
#include "cuboid_rectangle.h"
#include "cursesdef.h"
#include "cursesport.h"
#include "cata_imgui.h"
#include "game_constants.h"
#include "game_ui.h"
#include "input.h"
#include "input_context.h"
#include "map.h"
#include "mp/mp_cell.h"
#include "mp/mp_context.h"
#include "mp/mp_sched.h"
#include "mp/mp_session.h"
#include "mp/mp_server_input.h"
#include "mp/mp_server_log.h"
#include "mp/mp_server_main.h"
#include "mp/mp_server_mask.h"
#include "mp/mp_server_screen.h"
#include "mp/mp_session_ui.h"
#include "mp/mp_transport.h"
#include "mp/mp_turn.h"
#include "output.h"
#include "point.h"
#include "ui_manager.h"

// The fourth curses backend. Instead of a terminal it drives the composite
// screen of mp_server_screen; instead of a keyboard it reads the player's
// transport through mp_server_input.

// The imgui client the game drives (declared in ui_manager.h). The ncurses
// backend defines it too; that file is excluded from the server build, so this
// is the one the link resolves.
std::unique_ptr<cataimgui::client> imclient;

namespace
{
// The in-memory curses stores the line-drawing glyphs as single bytes from a
// private code page (output.h's LINE_*_C constants, 0xa0-0xaa). They are not
// valid UTF-8, so a window border would make the screen codec reject the whole
// frame on the client. Translate them to the box-drawing characters they stand
// for before they reach the grid. Everything else (empty continuation cells,
// ordinary text) passes through unchanged.
std::string mp_translate_line_glyph( const std::string &ch )
{
    if( ch.size() != 1 ) {
        return ch;
    }
    static constexpr std::array<std::string_view, 11> glyphs = { {
            "\xE2\x94\x82", // U+2502 │ LINE_XOXO_C 0xa0
            "\xE2\x94\x80", // U+2500 ─ LINE_OXOX_C 0xa1
            "\xE2\x94\x94", // U+2514 └ LINE_XXOO_C 0xa2
            "\xE2\x94\x8C", // U+250C ┌ LINE_OXXO_C 0xa3
            "\xE2\x94\x90", // U+2510 ┐ LINE_OOXX_C 0xa4
            "\xE2\x94\x98", // U+2518 ┘ LINE_XOOX_C 0xa5
            "\xE2\x94\x9C", // U+251C ├ LINE_XXXO_C 0xa6
            "\xE2\x94\xB4", // U+2534 ┴ LINE_XXOX_C 0xa7
            "\xE2\x94\xA4", // U+2524 ┤ LINE_XOXX_C 0xa8
            "\xE2\x94\xAC", // U+252C ┬ LINE_OXXX_C 0xa9
            "\xE2\x94\xBC", // U+253C ┼ LINE_XXXX_C 0xaa
        }
    };
    const unsigned char b = static_cast<unsigned char>( ch[0] );
    if( b >= 0xa0 && b <= 0xaa ) {
        return std::string( glyphs[b - 0xa0] );
    }
    return ch;
}
} // namespace

void cata_cursesport::curses_drawwindow( const catacurses::window &win_ )
{
    cata_cursesport::WINDOW *const win = win_.get<cata_cursesport::WINDOW>();
    if( win == nullptr ) {
        return;
    }
    // A terrain blit wipes the map, so no text covers it any more. Every other
    // window owns its whole rectangle once blitted, whether or not a line in
    // this call actually changed.
    player_context *const ctx = mp_active_context_ptr();
    if( ctx != nullptr && ctx->w_terrain == win_ ) {
        mp_scene_mask_clear();
        // This seat's map changed, so its next flush must build a scene even
        // if the mask set is unchanged. The session may be absent (world
        // phase, startup); only the seat that owns the terrain window is
        // marked.
        if( mp_session *const session = mp_active_session() ) {
            session->scene_terrain_dirty = true;
        }
    } else {
        mp_scene_mask_note( static_cast<uint16_t>( win->pos.x ),
                            static_cast<uint16_t>( win->pos.y ),
                            static_cast<uint16_t>( win->width ),
                            static_cast<uint16_t>( win->height ),
                            mp_scene_mask_role_for( win_ ) );
    }
    std::vector<mp_cell> row;
    for( int j = 0; j < win->height; ++j ) {
        if( !win->line[j].touched ) {
            continue;
        }
        win->line[j].touched = false;
        row.clear();
        row.reserve( win->width );
        for( int i = 0; i < win->width; ++i ) {
            catacurses::window_cell cell;
            // The loop bounds are the window's own size, so this cannot fail;
            // a default cell keeps the row at full width if it ever did.
            if( !catacurses::get_cell( win_, point( i, j ), cell ) ) {
                row.push_back( mp_cell() );
                continue;
            }
            mp_cell out;
            // An empty glyph is the second column of a double-width character;
            // it is carried through as-is so the client renders it the same way.
            out.ch = mp_translate_line_glyph( cell.ch );
            out.fg = cell.fg;
            out.bg = cell.bg;
            row.push_back( out );
        }
        mp_server_blit_row( win->pos.x, win->pos.y + j, row );
    }
}

void catacurses::init_interface()
{
    // The client told us its terminal size during the handshake, so the grid
    // is already sized; the game's root window must match it exactly.
    catacurses::stdscr = catacurses::newwin( mp_server_grid().height(), mp_server_grid().width(),
                          point::zero );

    // The game's shared startup (run_game) drives ImGui from the first frame,
    // so the client owning the ImGui context must exist before that.  Mirror the
    // TUI backend (ncurses_def.cpp) minus its terminal-only calls: create the
    // imgui client, then initialize the color table, which needs that client.
    imclient = std::make_unique<cataimgui::client>();
    init_colors();
}

void catacurses::endwin()
{
    // Nothing to tear down: the screen is a buffer, and the transport is owned
    // by mp_server_main.
}

bool catacurses::supports_256_colors()
{
    // Colours travel as indices and the client maps them; the server never
    // renders, so it never needs to know what a terminal can show.
    return true;
}

input_event input_manager::get_input_event( const keyboard_mode /*mode*/ )
{
    const mp_sched *const asking_sched = mp_active_sched();
    if( asking_sched && !asking_sched->stopping() &&
        asking_sched->holds( mp_sched::world ) ) {
        // The world is asking (see mp_input_must_not_wait). Nobody's wire is
        // read and no baton changes hands: the world holds it, and the slot
        // the active context names belongs to a player whose input lives on
        // that player's own thread. A shutdown is not this case even though
        // the world holds the baton through it: the players unwinding then ask
        // from their own threads, and the unwind path below serialises them. The answer is a cancel; routing the
        // question to the player it is about is later work, so say on the
        // console that one was skipped -- once a turn, because a menu asks
        // several times on its way to closing.
        static time_point last_logged = calendar::before_time_starts;
        if( calendar::turn != last_logged ) {
            last_logged = calendar::turn;
            mp_server_log( "the world asked for input while no player was acting; "
                           "answered with a cancel" );
        }
        input_event ev;
        ev.type = input_event_t::timeout;
        return ev;
    }
    // The party snapshot's `menu` flag comes from this seat's UI depth, and the
    // client's plan gate turns on it. Report a change before this wait parks on
    // the wire: the world wakes from its event wait and broadcasts a party body
    // without waiting for another seat's control, so opening or closing a menu
    // updates the client on the next snapshot.
    if( mp_active_sched() != nullptr ) {
        if( mp_session *const own = mp_active_session() ) {
            if( mp_session_ui_active( *own ) ) {
                const bool in_menu = mp_active_context().ui_stack.size() > 1;
                mp_server_note_menu_state( *own, in_menu );
            }
        }
    }
    while( true ) {
        int w = 0;
        int h = 0;
        if( mp_server_take_resize_request( w, h ) && handle_resize( w, h ) ) {
            // The same pair catacurses::resizeterm() runs in the ncurses
            // backend: handle_resize() rebuilt the windows, and this redraws
            // every UI into them. Without it the game repaints only whatever
            // it happens to invalidate next, and the flush below would carry a
            // blank grid to a client that has already cleared its terminal.
            ui_manager::screen_resized();
        }
        // This seat's own wire is gone. A dropped client no longer ends the
        // session: its seat is marked disconnected, so it stops holding the
        // barrier and banks no moves, and play continues for everyone still at
        // a terminal. Only the last client leaving ends the session, and that
        // decision lives in mp_server_mark_disconnected(), which asks
        // mp_server_end_if_no_clients() once the seat is marked.
        //
        // Keyed on the active seat rather than on mp_server_peer_connected()
        // alone: that one answers for the whole roster, so a healthy partner
        // whose menu asks for its next keystroke after somebody else dropped
        // would otherwise be marked disconnected itself.
        //
        // The join phase is excluded: the roster is not fixed until the party
        // starts, so a client that drops there costs only its own seat (the
        // world frees it and waits for a replacement). Its own menu is told to
        // cancel by the world, through the scheduler's per-seat quit mark.
        //
        // Idempotence lives in mp_server_mark_disconnected(): a menu several
        // frames up keeps asking for its next keystroke, and every trip round
        // this loop re-detects the same dead wire. Without that guard the
        // message, the console line and the close would repeat once per frame.
        const size_t own_slot = mp_active_context_ptr() ? mp_active_context().slot_index : 0;
        const mp_session *const own_session = mp_session_of_slot( own_slot );
        const bool own_wire_lost = !mp_server_peer_connected() && !mp_join_in_progress() &&
                                   ( own_session == nullptr || !own_session->transport ||
                                     !own_session->transport->connected() );
        if( own_wire_lost && !mp_sched_stopping() ) {
            if( mp_active_sched() ) {
                // Mark the seat and hand its next input wait the same QUIT
                // Escape gives, so whatever menu or action loop it sits in
                // unwinds instead of polling a transport nobody writes to any
                // more. The seat no longer holds the barrier, so the rest of
                // the session keeps playing while that unwind runs.
                mp_server_mark_disconnected( own_slot );
                mp_active_sched()->request_quit( own_slot );
            } else {
                // No scheduler: there is nobody else to keep playing for, and
                // returning a timeout forever would just make the game spin in
                // its input loops. Tear the process down through the entry
                // point; the stop itself is announced by exit_handler().
                mp_server_request_exit();
            }
        }
        // Read before the stopping check below as well as for the normal path:
        // during an unwind the active context IS this thread's own, because
        // unwind_if_stopping() is first reached from a place that knows its
        // slot for itself (the reacquire branch below, or the per-player loop
        // body), the activation that follows it repoints the context here, and
        // nobody else runs while this thread holds the unwind right.
        const size_t slot = mp_active_context_ptr() ? mp_active_context().slot_index : 0;
        mp_sched *const sched = mp_active_sched();
        if( sched && sched->unwind_if_stopping( slot ) ) {
            // wait_for_turn()'s own wait predicate is `holder_ == who ||
            // stopping_`: once shut_down() sets stopping_, every parked
            // wait_for_turn/yield_to wakes for that reason alone, with no
            // promise that this thread now holds the baton -- it is a
            // deliberate "wake up and unwind" broadcast, not a grant. A menu
            // loop several frames up (inventory_selector, the character
            // sheet, ...) has no idea a shutdown is underway and will call
            // straight back in here for its next keystroke; without this
            // check that call falls through to mp_assert_holds() below and
            // to release_to()/wait_for_turn() further down, both of which
            // assert real ownership this thread was never actually granted
            // during a stopping wake.
            //
            // What it holds instead is the unwind right, and this is where a
            // re-entering menu loop finds it already held (unwind_if_stopping
            // is idempotent). That right is also the throttle this branch used
            // to need a sleep for: every other unwinding thread is blocked on
            // it, not spinning, and the one holding it gets a timeout that
            // handle_input() turns into QUIT, so its loops end rather than ask
            // again. The activation is redundant on a re-entry and harmless.
            mp_activate_player( slot );
            input_event ev;
            ev.type = input_event_t::timeout;
            return ev;
        }
        mp_assert_holds( slot );

        const int timeout = mp_active_context_ptr() ?
                            mp_active_context().input_timeout_ms : -1;

        input_event ev;
        if( sched ) {
            // This is the only place in the game where the baton changes hands.
            // The screen goes out first, because the player must see what the
            // game drew before anyone waits on them; then the baton is
            // released, and this thread blocks on its own socket holding
            // nothing. A slow wire cannot stall the simulation, because whoever
            // holds the baton is somebody else.
            //
            // Which also means that from release_to() on, the active session
            // and context are no longer this player's: the world and the other
            // players repoint them as they run. So the flush and the lookups
            // happen here, while the baton is still held, and the wait is
            // handed this player's own session and context to read instead.
            mp_server_flush_screen();
            mp_session *const session = mp_active_session();
            player_context *const ctx = mp_active_context_ptr();
            mp_set_waiting_for_input( slot, true );
            sched->release_to( slot, mp_sched::world );
            ev = mp_server_wait_for_input_of( session, ctx, timeout );
            // An event that is not a timeout is now in this thread's hand: the
            // wait took it out of the seat's inbox, so the world's grant
            // predicate has nothing left to see and would never hand the baton
            // back. Say so before parking; the two branches below clear it once
            // this thread holds something that orders the write (the unwind
            // right or the baton). A timeout -- a resize or a due hover wakes
            // the wait as one -- is not an event to deliver and must not set
            // the flag: those stay this seat's own business.
            mp_server_set_input_in_hand( slot, ev.type != input_event_t::timeout );
            sched->wait_for_turn( slot );
            // Not cleared yet: wait_for_turn() can return without the baton
            // (below), and the flags are one shared vector<bool> -- every slot's
            // flag lives in the same word, so two players woken by the same
            // shutdown would write it at once. Each branch clears it once it
            // holds something that orders it: the unwind right or the baton.
            if( sched->unwind_if_stopping( slot ) ) {
                mp_set_waiting_for_input( slot, false );
                mp_server_set_input_in_hand( slot, false );
                // Woken by the shutdown broadcast, without the baton. This is
                // where a player sitting in a menu first learns of it, and it
                // learns it with its own slot in hand -- so it takes the unwind
                // right here, before any of the menu code it returns into can
                // run, and parks if another player is still unwinding. The
                // activation is the same one the normal path below does, for
                // the same reason: whoever unwound before this thread left its
                // own context active.
                mp_activate_player( slot );
                ev = input_event();
                ev.type = input_event_t::timeout;
                return ev;
            }
            // wait_for_turn() proves the scheduler's baton is ours again, but
            // it does not by itself repoint the active-context pointer: that
            // pointer is one process-wide global (mp_context.cpp), not
            // per-thread, and another player's own per-turn activation can
            // have repointed it to their slot while this thread sat parked
            // here. Every OTHER place that regains the baton (the per-player
            // thread body, mp_run_player_thread in mp_server_main.cpp)
            // re-activates immediately after its own wait_for_turn; this
            // reacquire is the one baton handoff that did not, and it is
            // exactly the one two interleaved players can race -- one
            // player's menu asking for a second keystroke while the other,
            // having since been activated and parked the same way, is still
            // mid-flight. Without this, the slot this function (or its
            // caller) next reads from mp_active_context() can be someone
            // else's, and the next mp_assert_holds() trips on a baton this
            // thread genuinely holds.
            mp_set_waiting_for_input( slot, false );
            mp_server_set_input_in_hand( slot, false );
            mp_activate_player( slot );
        } else {
            ev = mp_server_wait_for_input( timeout );
        }
        if( ev.type == input_event_t::timeout && mp_server_resize_pending() ) {
            // The wait ended on the client resizing, not on the clock. Go round
            // and apply it rather than handing the game a timeout it would sit
            // on until the player pressed a key.
            continue;
        }
        // The ncurses and SDL backends feed every key into the imgui client
        // before the game consumes it; the MP server owns a grid instead of a
        // terminal and had no such path, so an imgui text field (the uilist
        // filter, "How many?", every name prompt) never saw a character and
        // could only be closed. Feed the event here, on the thread that holds
        // the baton and owns the imgui context, skipping timeouts. Key events
        // and characters are both carried; imgui ignores them when no field
        // wants text.
        if( imclient && ev.type != input_event_t::timeout ) {
            imclient->process_cata_input( ev );
        }
        return ev;
    }
}

void input_manager::pump_events()
{
    mp_server_pump();
}

void input_manager::set_timeout( const int delay )
{
    // Mirrors the ncurses backend: a negative delay means "block". load_static_data
    // resets the timeout (via inp_mngr.init) before any player context exists; the
    // write is then the -1 default anyway, so only touch the context when there is
    // one to touch.
    if( player_context *ctx = mp_active_context_ptr() ) {
        ctx->input_timeout_ms = delay;
    }
    input_timeout = delay;
}

int get_terminal_width()
{
    return mp_server_grid().width();
}

int get_terminal_height()
{
    return mp_server_grid().height();
}

int projected_window_width()
{
    return mp_server_grid().width();
}

int projected_window_height()
{
    return mp_server_grid().height();
}

bool handle_resize( const int w, const int h )
{
    // The lower bound keeps the grid big enough for the game's windows; the
    // upper bound keeps the grid small enough to allocate. dispatch() already
    // drops oversized peer resizes, but handle_resize is also reached directly
    // via resize_term(), so it re-checks the cap rather than trusting its
    // callers. Refusing leaves the current terminal in place, which cannot
    // crash anything.
    if( w < EVEN_MINIMUM_TERM_WIDTH || h < EVEN_MINIMUM_TERM_HEIGHT ||
        w > MP_MAX_TERMINAL_WIDTH || h > MP_MAX_TERMINAL_HEIGHT ) {
        return false;
    }
    mp_server_set_terminal_size( w, h );
    catacurses::stdscr = catacurses::newwin( h, w, point::zero );
    game_ui::init_ui();
    return true;
}

void resize_term( const int cell_w, const int cell_h )
{
    // ncurses resizes the real terminal; on the server the equivalent is to
    // resize the grid, which is what the client's resize request would trigger.
    handle_resize( cell_w, cell_h );
}

void refresh_display()
{
    // Deliberately empty: the screen goes out when the game blocks for input,
    // not on every refresh. See mp_server_screen.h.
}

void drain_renderer_recovery()
{
    // There is no renderer to recover on a graphics-less server.
}

void refresh_mouse_config()
{
    // Mouse config lives on the client; the server never owns a mouse.
}

int get_scaling_factor()
{
    // The server has no font to scale; cells map one-to-one to the client.
    return 1;
}

bool is_draw_tiles_mode()
{
    // The server never draws tiles; the client renders the cell grid.
    return false;
}

bool gamepad_available()
{
    // Input devices belong to the client; the server never polls one.
    return false;
}

void set_title( const std::string & )
{
    // The window title is the client terminal's business, not the server's.
}

// Mirrors the ncurses/TUI implementation in input_context.cpp: the mouse
// position recorded by the input loop is turned into map coordinates the same
// way, so clicks work for the connected client.
std::optional<tripoint_bub_ms> input_context::get_coordinates( const catacurses::window
        &capture_win, const point &offset, const bool center_cursor ) const
{
    if( !coordinate_input_received ) {
        return std::nullopt;
    }
    const point view_size( getmaxx( capture_win ), getmaxy( capture_win ) );
    const point win_min( getbegx( capture_win ), getbegy( capture_win ) );
    const half_open_rectangle<point> win_bounds( win_min, win_min + view_size );
    if( !win_bounds.contains( coordinate ) ) {
        return std::nullopt;
    }

    point p = coordinate + offset;
    // If no offset is specified, account for the window location
    if( offset == point::zero ) {
        p -= win_min;
    }
    // Some windows (notably the overmap) want 0,0 to be the center of the screen
    if( center_cursor ) {
        p -= view_size / 2;
    }
    return tripoint_bub_ms( p.x, p.y, get_map().get_abs_sub().z() );
}

#endif // MP_SERVER
