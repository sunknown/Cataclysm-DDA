#if defined( MP_SERVER )

#include "cata_catch.h"

#include "cata_imgui.h"
#include "cata_scope_helpers.h"
#include "game_test_helper.h"
#include "mp/mp_context.h"
#include "ui_manager.h"

#include <imgui/imgui.h>

TEST_CASE( "each_seat_draws_in_its_own_imgui_context", "[mp]" )
{
    // Point the active context/stack at the stack locals and restore the
    // previous state on exit; the guest's client is destroyed with it.
    restore_active_state restore;

    // The server's curses backend creates slot 0's client in
    // catacurses::init_interface(); a unit test has no backend.
    restore_on_out_of_scope restore_imclient( std::move( imclient ) );
    imclient = std::make_unique<cataimgui::client>();

    player_context host;
    host.slot_index = 0;
    player_context guest;
    guest.slot_index = 1;

    mp_set_active_context( &host );
    cataimgui::client &host_client = mp_active_imgui_client();
    CHECK( &host_client == imclient.get() );
    ImGuiContext *const host_context = ImGui::GetCurrentContext();
    REQUIRE( host_context != nullptr );

    mp_set_active_context( &guest );
    cataimgui::client &guest_client = mp_active_imgui_client();
    ImGuiContext *const guest_context = ImGui::GetCurrentContext();
    REQUIRE( guest_context != nullptr );
    CHECK( guest_context != host_context );
    CHECK( &guest_client != &host_client );
    CHECK( guest.imgui.get() == &guest_client );

    // A parked seat's ImGui state lives in its own context, so returning to it
    // restores its windows and focus instead of the other seat's.
    mp_set_active_context( &host );
    CHECK( &mp_active_imgui_client() == &host_client );
    CHECK( ImGui::GetCurrentContext() == host_context );
}

#endif // MP_SERVER
