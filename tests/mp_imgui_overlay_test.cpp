#if defined( MP_SERVER )

#include "cata_catch.h"

#include "mp/mp_cell.h"
#include "mp/mp_context.h"
#include "mp/mp_imgui_server.h"
#include "mp/mp_server_screen.h"

#include <string>
#include <vector>

namespace
{

std::vector<mp_cell> text_row( const std::string &text )
{
    std::vector<mp_cell> row;
    for( const char ch : text ) {
        mp_cell cell;
        cell.ch = std::string( 1, ch );
        row.push_back( cell );
    }
    return row;
}

player_context overlay_ctx;

} // namespace

// OB-18: the imgui screen is an overlay, not the base layer. Its glyphs used to
// be written straight into the grid, so closing the menu left the armour
// DescribeView over the map until something repainted those cells.
TEST_CASE( "an_imgui_overlay_restores_the_curses_cells_when_it_closes", "[mp]" )
{
    mp_set_active_context( &overlay_ctx );
    mp_server_reset_for_test();
    mp_server_set_terminal_size( 20, 4 );

    mp_server_blit_row( 2, 1, text_row( "hello" ) );
    REQUIRE( mp_server_grid().at( 2, 1 ).ch == "h" );

    mp_test_fill_imtui_screen( 20, 4, 'X', 1, 0 );
    mp_imgui_draw_screen();
    CHECK( mp_server_grid().at( 2, 1 ).ch == "X" );
    CHECK( mp_server_grid().at( 6, 1 ).ch == "X" );

    // The menu closes: the next imgui frame covers nothing. The cells under
    // the old one must come back from the curses layer.
    mp_test_fill_imtui_screen( 20, 4, 0, 0, 0 );
    mp_imgui_draw_screen();
    CHECK( mp_server_grid().at( 2, 1 ).ch == "h" );
    CHECK( mp_server_grid().at( 6, 1 ).ch == "o" );
    CHECK( mp_server_grid().at( 0, 0 ).ch == " " );
}

#endif // MP_SERVER
