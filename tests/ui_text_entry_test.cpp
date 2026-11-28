#include "cata_catch.h"

#include "ui_manager.h"

TEST_CASE( "ui text entry flag tracks the guard", "[ui][text]" )
{
    REQUIRE_FALSE( ui_manager::ui_text_entry_active() );
    {
        const ui_manager::ui_text_entry_guard guard;
        CHECK( ui_manager::ui_text_entry_active() );
        const ui_manager::ui_text_entry_guard nested;
        CHECK( ui_manager::ui_text_entry_active() );
    }
    CHECK_FALSE( ui_manager::ui_text_entry_active() );
}
