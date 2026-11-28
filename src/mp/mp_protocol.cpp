#include "mp/mp_protocol.h"

#include <algorithm>
#include <limits>
#include <sstream>

#include "json.h"
#include "json_loader.h"
#include "mp/mp_describe.h"
#include "mp/mp_turn.h"
#include "point.h"

std::vector<uint8_t> mp_wrap( const mp_msg_kind kind, const std::vector<uint8_t> &body )
{
    std::vector<uint8_t> out;
    out.reserve( body.size() + 1 );
    out.push_back( static_cast<uint8_t>( kind ) );
    out.insert( out.end(), body.begin(), body.end() );
    return out;
}

bool mp_unwrap( const std::vector<uint8_t> &payload, mp_msg_kind &kind,
                std::vector<uint8_t> &body )
{
    if( payload.empty() ) {
        return false;
    }
    switch( payload[0] ) {
        case static_cast<uint8_t>( mp_msg_kind::control ):
            kind = mp_msg_kind::control;
            break;
        case static_cast<uint8_t>( mp_msg_kind::screen ):
            kind = mp_msg_kind::screen;
            break;
        case static_cast<uint8_t>( mp_msg_kind::scene ):
            kind = mp_msg_kind::scene;
            break;
        default:
            return false;
    }
    body.assign( payload.begin() + 1, payload.end() );
    return true;
}

namespace
{

// A describe answer is one hover tooltip, so its caps are deliberately tighter
// than the log's whole-sidebar 200 lines / 64 KiB: remote input must not make
// the client allocate a screenful of text per request. The limits themselves
// live in mp_describe.h so the builder and this parser cannot drift apart.

const char *kind_to_string( const mp_control_kind kind )
{
    switch( kind ) {
        case mp_control_kind::hello:
            return "hello";
        case mp_control_kind::hello_ack:
            return "hello_ack";
        case mp_control_kind::resize:
            return "resize";
        case mp_control_kind::input:
            return "input";
        case mp_control_kind::cursor:
            return "cursor";
        case mp_control_kind::bye:
            return "bye";
        case mp_control_kind::character_card:
            return "character_card";
        case mp_control_kind::log:
            return "log";
        case mp_control_kind::describe:
            return "describe";
        case mp_control_kind::plan:
            return "plan";
        case mp_control_kind::plan_cancel:
            return "plan_cancel";
        case mp_control_kind::plan_ready:
            return "plan_ready";
        case mp_control_kind::plan_pass:
            return "plan_pass";
        case mp_control_kind::party:
            return "party";
        case mp_control_kind::phase:
            return "phase";
        case mp_control_kind::inventory_open:
            return "inventory_open";
        case mp_control_kind::inventory_close:
            return "inventory_close";
        case mp_control_kind::inventory_detail:
            return "inventory_detail";
        case mp_control_kind::inventory_plan:
            return "inventory_plan";
        case mp_control_kind::inventory_start:
            return "inventory_start";
        case mp_control_kind::inventory_cancel:
            return "inventory_cancel";
        case mp_control_kind::inventory_snapshot:
            return "inventory_snapshot";
        case mp_control_kind::inventory_detail_reply:
            return "inventory_detail_reply";
        case mp_control_kind::inventory_result:
            return "inventory_result";
        case mp_control_kind::ui:
            return "ui";
        case mp_control_kind::wheel:
            return "wheel";
    }
    return "bye";
}

bool string_to_kind( const std::string &text, mp_control_kind &out )
{
    if( text == "hello" ) {
        out = mp_control_kind::hello;
    } else if( text == "hello_ack" ) {
        out = mp_control_kind::hello_ack;
    } else if( text == "resize" ) {
        out = mp_control_kind::resize;
    } else if( text == "input" ) {
        out = mp_control_kind::input;
    } else if( text == "cursor" ) {
        out = mp_control_kind::cursor;
    } else if( text == "bye" ) {
        out = mp_control_kind::bye;
    } else if( text == "character_card" ) {
        out = mp_control_kind::character_card;
    } else if( text == "log" ) {
        out = mp_control_kind::log;
    } else if( text == "describe" ) {
        out = mp_control_kind::describe;
    } else if( text == "plan" ) {
        out = mp_control_kind::plan;
    } else if( text == "plan_cancel" ) {
        out = mp_control_kind::plan_cancel;
    } else if( text == "plan_ready" ) {
        out = mp_control_kind::plan_ready;
    } else if( text == "plan_pass" ) {
        out = mp_control_kind::plan_pass;
    } else if( text == "party" ) {
        out = mp_control_kind::party;
    } else if( text == "ui" ) {
        out = mp_control_kind::ui;
    } else if( text == "wheel" ) {
        out = mp_control_kind::wheel;
    } else if( text == "phase" ) {
        out = mp_control_kind::phase;
    } else if( text == "inventory_open" ) {
        out = mp_control_kind::inventory_open;
    } else if( text == "inventory_close" ) {
        out = mp_control_kind::inventory_close;
    } else if( text == "inventory_detail" ) {
        out = mp_control_kind::inventory_detail;
    } else if( text == "inventory_plan" ) {
        out = mp_control_kind::inventory_plan;
    } else if( text == "inventory_start" ) {
        out = mp_control_kind::inventory_start;
    } else if( text == "inventory_cancel" ) {
        out = mp_control_kind::inventory_cancel;
    } else if( text == "inventory_snapshot" ) {
        out = mp_control_kind::inventory_snapshot;
    } else if( text == "inventory_detail_reply" ) {
        out = mp_control_kind::inventory_detail_reply;
    } else if( text == "inventory_result" ) {
        out = mp_control_kind::inventory_result;
    } else {
        return false;
    }
    return true;
}

// The plans are their own enum but share the wire with the control kinds: a
// lowercase name per enumerator, refused when unknown rather than defaulted,
// because defaulting to none would silently drop a peer's intent.
const char *plan_kind_to_string( const mp_plan_kind kind )
{
    switch( kind ) {
        case mp_plan_kind::none:
            return "none";
        case mp_plan_kind::move:
            return "move";
        case mp_plan_kind::melee:
            return "melee";
        case mp_plan_kind::ranged:
            return "ranged";
        case mp_plan_kind::use_item:
            return "use_item";
        case mp_plan_kind::interact:
            return "interact";
        case mp_plan_kind::pass:
            return "pass";
        case mp_plan_kind::items:
            return "items";
    }
    return "none";
}

bool string_to_plan_kind( const std::string &text, mp_plan_kind &out )
{
    if( text == "none" ) {
        out = mp_plan_kind::none;
    } else if( text == "move" ) {
        out = mp_plan_kind::move;
    } else if( text == "melee" ) {
        out = mp_plan_kind::melee;
    } else if( text == "ranged" ) {
        out = mp_plan_kind::ranged;
    } else if( text == "use_item" ) {
        out = mp_plan_kind::use_item;
    } else if( text == "interact" ) {
        out = mp_plan_kind::interact;
    } else if( text == "pass" ) {
        out = mp_plan_kind::pass;
    } else if( text == "items" ) {
        out = mp_plan_kind::items;
    } else {
        return false;
    }
    return true;
}

void write_event( JsonOut &jo, const input_event &ev )
{
    jo.member( "etype", static_cast<int>( ev.type ) );
    jo.member( "seq" );
    jo.write( ev.sequence );
    jo.member( "mods" );
    jo.start_array();
    for( const keymod_t m : ev.modifiers ) {
        jo.write( static_cast<int>( m ) );
    }
    jo.end_array();
    jo.member( "mx", ev.mouse_pos.x );
    jo.member( "my", ev.mouse_pos.y );
    jo.member( "text", ev.text );
    jo.member( "edit", ev.edit );
    jo.member( "edit_refresh", ev.edit_refresh );
}

bool read_event( const JsonObject &obj, input_event &ev )
{
    // etype and mods are cast straight into scoped enums. Casting an
    // out-of-range int into an enum is undefined behaviour, and the values come
    // from the peer, so refuse instead of casting. The bounds mirror the
    // enumerators of input_event_t (error..mouse) and keymod_t (ctrl..shift) in
    // input_enums.h; the switch in input_event::long_description() would also
    // hit its default branch for a value that slips past.
    const int etype = obj.get_int( "etype" );
    if( etype < static_cast<int>( input_event_t::error ) ||
        etype > static_cast<int>( input_event_t::mouse ) ) {
        return false;
    }
    ev.type = static_cast<input_event_t>( etype );
    ev.sequence.clear();
    for( const int key : obj.get_int_array( "seq" ) ) {
        ev.sequence.push_back( key );
    }
    ev.modifiers.clear();
    for( const int mod : obj.get_int_array( "mods" ) ) {
        if( mod < static_cast<int>( keymod_t::ctrl ) ||
            mod > static_cast<int>( keymod_t::shift ) ) {
            return false;
        }
        ev.modifiers.insert( static_cast<keymod_t>( mod ) );
    }
    ev.mouse_pos = point( obj.get_int( "mx" ), obj.get_int( "my" ) );
    ev.text = obj.get_string( "text" );
    ev.edit = obj.get_string( "edit" );
    ev.edit_refresh = obj.get_bool( "edit_refresh" );
    return true;
}

// Writes a member that is a plain array of strings; the pad's ring labels are
// the only such control message.
void write_string_array( JsonOut &jo, const char *const member,
                         const std::vector<std::string> &values )
{
    jo.member( member );
    jo.start_array();
    for( const std::string &value : values ) {
        jo.write( value );
    }
    jo.end_array();
}

// Writes a `lines` member: a nested array of {t,c} runs. The log snapshot and
// the describe answer share the run shape because the client draws both with
// the same palette and wrapping rules.
void write_lines( JsonOut &jo, const char *const member,
                  const std::vector<mp_log_line> &lines )
{
    jo.member( member );
    jo.start_array();
    for( const mp_log_line &line : lines ) {
        jo.start_array();
        for( const mp_log_run &run : line.runs ) {
            jo.start_object();
            jo.member( "t", run.text );
            jo.member( "c", static_cast<int>( run.color ) );
            jo.end_object();
        }
        jo.end_array();
    }
    jo.end_array();
}

// Reads a `lines` member, which must be present. The caller supplies the caps:
// the log snapshot is a whole sidebar, the describe answer one tooltip. A
// malformed shape, an out-of-palette colour or an exceeded cap all fail the
// whole message -- a partly parsed answer could draw a lie.
bool read_lines( const JsonObject &obj, const size_t max_lines,
                     const size_t max_runs, const size_t max_text,
                     std::vector<mp_log_line> &out )
{
    JsonArray lines = obj.get_array( "lines" );
    if( lines.size() > max_lines ) {
        return false;
    }
    size_t text_bytes = 0;
    out.reserve( lines.size() );
    for( size_t i = 0; i < lines.size(); i++ ) {
        JsonArray runs = lines.get_array( i );
        if( runs.size() > max_runs ) {
            return false;
        }
        mp_log_line line;
        line.runs.reserve( runs.size() );
        for( size_t j = 0; j < runs.size(); j++ ) {
            JsonObject run = runs.get_object( j );
            const std::string text = run.get_string( "t" );
            const int color = run.get_int( "c" );
            if( color < 0 || color > 255 ) {
                return false;
            }
            text_bytes += text.size();
            if( text_bytes > max_text ) {
                return false;
            }
            line.runs.push_back( { text, static_cast<uint8_t>( color ) } );
        }
        out.push_back( std::move( line ) );
    }
    return true;
}

// --- Native inventory codec (capability MP_CAP_INVENTORY) ------------------

bool text_within( const std::string &value, const size_t max )
{
    return value.size() <= max;
}

bool read_text( const JsonObject &obj, const char *const name, const size_t max,
                std::string &out )
{
    if( !obj.has_string( name ) ) {
        return false;
    }
    out = obj.get_string( name );
    return text_within( out, max );
}

bool read_int( const JsonObject &obj, const char *const name, int &out )
{
    if( !obj.has_int( name ) ) {
        return false;
    }
    out = obj.get_int( name );
    return true;
}

bool read_uint32( const JsonObject &obj, const char *const name, uint32_t &out )
{
    int64_t value = 0;
    if( !obj.read( name, value ) || value < 0 ||
        value > static_cast<int64_t>( std::numeric_limits<uint32_t>::max() ) ) {
        return false;
    }
    out = static_cast<uint32_t>( value );
    return true;
}

// Choices are optional one by one: a step that answers no prompt emits the
// defaults (false/0/empty) and nothing here may infer an answer that was not
// sent. A member that is present must have its declared type.
bool optional_bool( const JsonObject &obj, const char *const name, bool &out )
{
    if( !obj.has_member( name ) ) {
        return true;
    }
    if( !obj.has_bool( name ) ) {
        return false;
    }
    out = obj.get_bool( name );
    return true;
}

bool optional_text( const JsonObject &obj, const char *const name, const size_t max,
                    std::string &out )
{
    if( !obj.has_member( name ) ) {
        return true;
    }
    if( !obj.has_string( name ) ) {
        return false;
    }
    out = obj.get_string( name );
    return text_within( out, max );
}

bool read_choices( const JsonObject &obj, mp_inventory_choices &out )
{
    obj.allow_omitted_members();
    return optional_bool( obj, "wear_instead_of_wield", out.wear_instead_of_wield ) &&
           optional_bool( obj, "spill_contents", out.spill_contents ) &&
           optional_bool( obj, "confirm_favorites", out.confirm_favorites ) &&
           optional_bool( obj, "move_as_much", out.move_as_much ) &&
           optional_bool( obj, "thief", out.thief ) &&
           ( !obj.has_member( "ammo" ) || obj.read( "ammo", out.ammo ) ) &&
           optional_text( obj, "action_id", MP_INVENTORY_MAX_TEXT, out.action_id ) &&
           optional_text( obj, "action_params", MP_INVENTORY_MAX_TEXT, out.action_params );
}

void write_step( JsonOut &jo, const mp_inventory_step &step )
{
    jo.start_object();
    jo.member( "step_id", static_cast<int64_t>( step.step_id ) );
    jo.member( "action", step.action );
    jo.member( "item_uid", step.item_uid );
    jo.member( "source", step.source );
    jo.member( "destination", step.destination );
    jo.member( "quantity", step.quantity );
    jo.member( "label", step.label );
    jo.member( "choices" );
    jo.start_object();
    jo.member( "wear_instead_of_wield", step.choices.wear_instead_of_wield );
    jo.member( "spill_contents", step.choices.spill_contents );
    jo.member( "confirm_favorites", step.choices.confirm_favorites );
    jo.member( "move_as_much", step.choices.move_as_much );
    jo.member( "thief", step.choices.thief );
    jo.member( "ammo", step.choices.ammo );
    jo.member( "action_id", step.choices.action_id );
    jo.member( "action_params", step.choices.action_params );
    jo.end_object();
    jo.end_object();
}

bool read_step( const JsonObject &obj, mp_inventory_step &out )
{
    obj.allow_omitted_members();
    if( !read_uint32( obj, "step_id", out.step_id ) ||
        !read_text( obj, "action", MP_INVENTORY_MAX_TEXT, out.action ) ||
        !obj.read( "item_uid", out.item_uid ) ||
        !read_text( obj, "source", MP_INVENTORY_MAX_TEXT, out.source ) ||
        !read_text( obj, "destination", MP_INVENTORY_MAX_TEXT, out.destination ) ||
        !read_int( obj, "quantity", out.quantity ) ||
        !read_text( obj, "label", MP_INVENTORY_MAX_TEXT, out.label ) ||
        !obj.has_object( "choices" ) ) {
        return false;
    }
    return read_choices( obj.get_object( "choices" ), out.choices );
}

void write_plan( JsonOut &jo, const mp_inventory_plan &plan )
{
    jo.member( "rev", static_cast<int64_t>( plan.rev ) );
    jo.member( "steps" );
    jo.start_array();
    for( const mp_inventory_step &step : plan.steps ) {
        write_step( jo, step );
    }
    jo.end_array();
}

bool read_plan( const JsonObject &obj, mp_inventory_plan &out )
{
    if( !read_uint32( obj, "rev", out.rev ) || !obj.has_array( "steps" ) ) {
        return false;
    }
    JsonArray steps = obj.get_array( "steps" );
    if( steps.size() > MP_INVENTORY_MAX_STEPS ) {
        return false;
    }
    out.steps.clear();
    for( size_t i = 0; i < steps.size(); i++ ) {
        mp_inventory_step step;
        if( !read_step( steps.get_object( i ), step ) ) {
            return false;
        }
        out.steps.push_back( std::move( step ) );
    }
    return true;
}

void write_actions( JsonOut &jo, const char *const member,
                    const std::vector<mp_inventory_action> &actions )
{
    jo.member( member );
    jo.start_array();
    for( const mp_inventory_action &action : actions ) {
        jo.start_object();
        jo.member( "action_id", action.action_id );
        jo.member( "label", action.label );
        jo.member( "available", action.available );
        jo.member( "reason", action.reason );
        jo.member( "required_choices" );
        jo.start_array();
        for( const mp_inventory_choice &choice : action.required_choices ) {
            jo.start_object();
            jo.member( "name", choice.name );
            jo.member( "item_options" );
            jo.start_array();
            for( const int64_t option : choice.item_options ) {
                jo.write( option );
            }
            jo.end_array();
            jo.end_object();
        }
        jo.end_array();
        jo.end_object();
    }
    jo.end_array();
}

bool read_actions( const JsonObject &obj, std::vector<mp_inventory_action> &out )
{
    if( !obj.has_array( "actions" ) ) {
        return false;
    }
    JsonArray actions = obj.get_array( "actions" );
    if( actions.size() > MP_INVENTORY_MAX_ACTIONS ) {
        return false;
    }
    out.clear();
    for( size_t i = 0; i < actions.size(); i++ ) {
        JsonObject action_obj = actions.get_object( i );
        action_obj.allow_omitted_members();
        if( !action_obj.has_string( "action_id" ) ||
            !action_obj.has_string( "label" ) ||
            !action_obj.has_bool( "available" ) ||
            !action_obj.has_string( "reason" ) ||
            !action_obj.has_array( "required_choices" ) ) {
            return false;
        }
        mp_inventory_action action;
        action.action_id = action_obj.get_string( "action_id" );
        action.label = action_obj.get_string( "label" );
        action.reason = action_obj.get_string( "reason" );
        action.available = action_obj.get_bool( "available" );
        if( !text_within( action.action_id, MP_INVENTORY_MAX_TEXT ) ||
            !text_within( action.label, MP_INVENTORY_MAX_TEXT ) ||
            !text_within( action.reason, MP_INVENTORY_MAX_REASON ) ) {
            return false;
        }
        JsonArray choices = action_obj.get_array( "required_choices" );
        if( choices.size() > MP_INVENTORY_MAX_CHOICES ) {
            return false;
        }
        action.required_choices.reserve( choices.size() );
        for( size_t j = 0; j < choices.size(); j++ ) {
            JsonObject choice_obj = choices.get_object( j );
            choice_obj.allow_omitted_members();
            mp_inventory_choice choice;
            if( !read_text( choice_obj, "name", MP_INVENTORY_MAX_TEXT, choice.name ) ||
                !choice_obj.has_array( "item_options" ) ) {
                return false;
            }
            JsonArray options = choice_obj.get_array( "item_options" );
            if( options.size() > MP_INVENTORY_MAX_OPTIONS ) {
                return false;
            }
            choice.item_options.reserve( options.size() );
            for( size_t k = 0; k < options.size(); k++ ) {
                int64_t option = 0;
                if( !options.read( k, option ) ) {
                    return false;
                }
                choice.item_options.push_back( option );
            }
            action.required_choices.push_back( std::move( choice ) );
        }
        out.push_back( std::move( action ) );
    }
    return true;
}

bool read_bool( const JsonObject &obj, const char *const name, bool &out )
{
    if( !obj.has_bool( name ) ) {
        return false;
    }
    out = obj.get_bool( name );
    return true;
}

void write_area( JsonOut &jo, const mp_inventory_area &area )
{
    jo.start_object();
    jo.member( "id", area.id );
    jo.member( "label", area.label );
    jo.member( "x", area.x );
    jo.member( "y", area.y );
    jo.member( "z", area.z );
    jo.member( "in_vehicle", area.in_vehicle );
    jo.member( "part", area.part );
    jo.member( "container", area.container );
    jo.member( "weight", area.weight );
    jo.member( "volume", area.volume );
    jo.end_object();
}

bool read_area( const JsonObject &obj, mp_inventory_area &out )
{
    obj.allow_omitted_members();
    return read_text( obj, "id", MP_INVENTORY_MAX_TEXT, out.id ) &&
           read_text( obj, "label", MP_INVENTORY_MAX_TEXT, out.label ) &&
           read_int( obj, "x", out.x ) && read_int( obj, "y", out.y ) &&
           read_int( obj, "z", out.z ) &&
           read_bool( obj, "in_vehicle", out.in_vehicle ) &&
           read_int( obj, "part", out.part ) &&
           obj.read( "container", out.container ) &&
           obj.read( "weight", out.weight ) && obj.read( "volume", out.volume );
}

void write_item( JsonOut &jo, const mp_inventory_item &item )
{
    jo.start_object();
    jo.member( "uid", item.uid );
    jo.member( "parent_uid", item.parent_uid );
    jo.member( "area", item.area );
    jo.member( "name", item.name );
    jo.member( "type", item.type );
    jo.member( "category", item.category );
    jo.member( "count", item.count );
    jo.member( "weight", item.weight );
    jo.member( "volume", item.volume );
    jo.member( "length", item.length );
    jo.member( "favorite", item.favorite );
    jo.member( "worn", item.worn );
    jo.member( "wielded", item.wielded );
    jo.member( "container", item.container );
    jo.member( "sealed", item.sealed );
    write_actions( jo, "actions", item.actions );
    jo.end_object();
}

bool read_item( const JsonObject &obj, mp_inventory_item &out )
{
    obj.allow_omitted_members();
    return obj.read( "uid", out.uid ) && obj.read( "parent_uid", out.parent_uid ) &&
           read_text( obj, "area", MP_INVENTORY_MAX_TEXT, out.area ) &&
           read_text( obj, "name", MP_INVENTORY_MAX_TEXT, out.name ) &&
           read_text( obj, "type", MP_INVENTORY_MAX_TEXT, out.type ) &&
           read_text( obj, "category", MP_INVENTORY_MAX_TEXT, out.category ) &&
           read_int( obj, "count", out.count ) &&
           obj.read( "weight", out.weight ) && obj.read( "volume", out.volume ) &&
           obj.read( "length", out.length ) &&
           read_bool( obj, "favorite", out.favorite ) &&
           read_bool( obj, "worn", out.worn ) &&
           read_bool( obj, "wielded", out.wielded ) &&
           read_bool( obj, "container", out.container ) &&
           read_bool( obj, "sealed", out.sealed ) &&
           read_actions( obj, out.actions );
}

void write_plan_row( JsonOut &jo, const mp_inventory_plan_row &row )
{
    jo.start_object();
    jo.member( "step_id", static_cast<int64_t>( row.step_id ) );
    jo.member( "action", row.action );
    jo.member( "item_uid", row.item_uid );
    jo.member( "source", row.source );
    jo.member( "destination", row.destination );
    jo.member( "quantity", row.quantity );
    jo.member( "label", row.label );
    jo.member( "status", row.status );
    jo.member( "reason", row.reason );
    jo.end_object();
}

bool read_plan_row( const JsonObject &obj, mp_inventory_plan_row &out )
{
    obj.allow_omitted_members();
    return read_uint32( obj, "step_id", out.step_id ) &&
           read_text( obj, "action", MP_INVENTORY_MAX_TEXT, out.action ) &&
           obj.read( "item_uid", out.item_uid ) &&
           read_text( obj, "source", MP_INVENTORY_MAX_TEXT, out.source ) &&
           read_text( obj, "destination", MP_INVENTORY_MAX_TEXT, out.destination ) &&
           read_int( obj, "quantity", out.quantity ) &&
           read_text( obj, "label", MP_INVENTORY_MAX_TEXT, out.label ) &&
           read_text( obj, "status", MP_INVENTORY_MAX_TEXT, out.status ) &&
           read_text( obj, "reason", MP_INVENTORY_MAX_REASON, out.reason );
}

void write_snapshot( JsonOut &jo, const mp_inventory_snapshot &snap )
{
    jo.member( "v", MP_INVENTORY_BODY_VERSION );
    jo.member( "rev", static_cast<int64_t>( snap.rev ) );
    jo.member( "x", snap.x );
    jo.member( "y", snap.y );
    jo.member( "z", snap.z );
    jo.member( "moves", snap.moves );
    jo.member( "carried_weight", snap.carried_weight );
    jo.member( "carried_volume", snap.carried_volume );
    jo.member( "areas" );
    jo.start_array();
    for( const mp_inventory_area &area : snap.areas ) {
        write_area( jo, area );
    }
    jo.end_array();
    jo.member( "items" );
    jo.start_array();
    for( const mp_inventory_item &item : snap.items ) {
        write_item( jo, item );
    }
    jo.end_array();
    jo.member( "plan" );
    jo.start_array();
    for( const mp_inventory_plan_row &row : snap.plan ) {
        write_plan_row( jo, row );
    }
    jo.end_array();
}

bool read_snapshot( const JsonObject &obj, mp_inventory_snapshot &out )
{
    if( !obj.has_int( "v" ) || obj.get_int( "v" ) != MP_INVENTORY_BODY_VERSION ||
        !read_uint32( obj, "rev", out.rev ) ||
        !obj.has_array( "areas" ) || !obj.has_array( "items" ) ||
        !obj.has_array( "plan" ) ) {
        return false;
    }
    // Position and totals are display hints, not identity: an older body that
    // omits them reads as zero rather than refusing the whole inventory.
    out.x = obj.get_int( "x", 0 );
    out.y = obj.get_int( "y", 0 );
    out.z = obj.get_int( "z", 0 );
    out.moves = obj.get_int( "moves", 0 );
    out.carried_weight = 0;
    out.carried_volume = 0;
    if( obj.has_member( "carried_weight" ) && !obj.read( "carried_weight", out.carried_weight ) ) {
        return false;
    }
    if( obj.has_member( "carried_volume" ) && !obj.read( "carried_volume", out.carried_volume ) ) {
        return false;
    }

    JsonArray areas = obj.get_array( "areas" );
    if( areas.size() > MP_INVENTORY_MAX_AREAS ) {
        return false;
    }
    out.areas.clear();
    out.areas.reserve( areas.size() );
    for( size_t i = 0; i < areas.size(); i++ ) {
        mp_inventory_area area;
        if( !read_area( areas.get_object( i ), area ) ) {
            return false;
        }
        out.areas.push_back( std::move( area ) );
    }

    JsonArray items = obj.get_array( "items" );
    if( items.size() > MP_INVENTORY_MAX_ITEMS ) {
        return false;
    }
    out.items.clear();
    out.items.reserve( items.size() );
    for( size_t i = 0; i < items.size(); i++ ) {
        mp_inventory_item item;
        if( !read_item( items.get_object( i ), item ) ) {
            return false;
        }
        out.items.push_back( std::move( item ) );
    }

    JsonArray plan = obj.get_array( "plan" );
    if( plan.size() > MP_INVENTORY_MAX_STEPS ) {
        return false;
    }
    out.plan.clear();
    out.plan.reserve( plan.size() );
    for( size_t i = 0; i < plan.size(); i++ ) {
        mp_inventory_plan_row row;
        if( !read_plan_row( plan.get_object( i ), row ) ) {
            return false;
        }
        out.plan.push_back( std::move( row ) );
    }
    return true;
}

void write_detail( JsonOut &jo, const mp_inventory_detail &detail )
{
    jo.member( "v", MP_INVENTORY_BODY_VERSION );
    jo.member( "rev", static_cast<int64_t>( detail.rev ) );
    jo.member( "item_uid", detail.item_uid );
    jo.member( "name", detail.name );
    jo.member( "info", detail.info );
    write_actions( jo, "actions", detail.actions );
}

bool read_detail( const JsonObject &obj, mp_inventory_detail &out )
{
    if( !obj.has_int( "v" ) || obj.get_int( "v" ) != MP_INVENTORY_BODY_VERSION ||
        !read_uint32( obj, "rev", out.rev ) ||
        !obj.read( "item_uid", out.item_uid ) ||
        !read_text( obj, "name", MP_INVENTORY_MAX_TEXT, out.name ) ||
        !read_text( obj, "info", MP_INVENTORY_MAX_INFO, out.info ) ) {
        return false;
    }
    return read_actions( obj, out.actions );
}

void write_result( JsonOut &jo, const mp_inventory_result &result )
{
    jo.member( "v", MP_INVENTORY_BODY_VERSION );
    jo.member( "rev", static_cast<int64_t>( result.rev ) );
    jo.member( "step_id", static_cast<int64_t>( result.step_id ) );
    jo.member( "status", result.status );
    jo.member( "reason", result.reason );
}

bool read_result( const JsonObject &obj, mp_inventory_result &out )
{
    return obj.has_int( "v" ) && obj.get_int( "v" ) == MP_INVENTORY_BODY_VERSION &&
           read_uint32( obj, "rev", out.rev ) &&
           read_uint32( obj, "step_id", out.step_id ) &&
           read_text( obj, "status", MP_INVENTORY_MAX_TEXT, out.status ) &&
           read_text( obj, "reason", MP_INVENTORY_MAX_REASON, out.reason );
}

} // namespace

std::string mp_control_to_json( const mp_control &msg )
{
    std::ostringstream stream;
    JsonOut jo( stream );
    jo.start_object();
    jo.member( "t", std::string( kind_to_string( msg.kind ) ) );
    switch( msg.kind ) {
        case mp_control_kind::hello:
            jo.member( "proto", msg.hello.proto );
            jo.member( "name", msg.hello.name );
            jo.member( "save_id", msg.hello.save_id );
            jo.member( "world", msg.hello.world );
            jo.member( "w", msg.hello.width );
            jo.member( "h", msg.hello.height );
            jo.member( "c256", msg.hello.colors_256 );
            jo.member( "caps", static_cast<int>( msg.hello.caps ) );
            jo.member( "zl", static_cast<int>( msg.hello.z_levels ) );
            break;
        case mp_control_kind::hello_ack:
            jo.member( "ok", msg.hello_ack.accepted );
            jo.member( "reason", msg.hello_ack.reason );
            jo.member( "caps", static_cast<int>( msg.hello_ack.caps ) );
            break;
        case mp_control_kind::resize:
            jo.member( "w", msg.resize.width );
            jo.member( "h", msg.resize.height );
            break;
        case mp_control_kind::input:
            write_event( jo, msg.event );
            break;
        case mp_control_kind::cursor:
            jo.member( "x", msg.cursor.x );
            jo.member( "y", msg.cursor.y );
            jo.member( "vis", msg.cursor.visible );
            break;
        case mp_control_kind::bye:
            jo.member( "reason", msg.bye_reason );
            break;
        case mp_control_kind::character_card:
            jo.member( "world", msg.character_card.world_name );
            jo.member( "save_id", msg.character_card.save_id );
            jo.member( "name", msg.character_card.character_name );
            break;
        case mp_control_kind::log:
            jo.member( "seq", static_cast<int>( msg.log.seq ) );
            jo.member( "ui", msg.log.ui );
            jo.member( "x", static_cast<int>( msg.log.x ) );
            jo.member( "y", static_cast<int>( msg.log.y ) );
            jo.member( "w", static_cast<int>( msg.log.w ) );
            jo.member( "h", static_cast<int>( msg.log.h ) );
            jo.member( "top", msg.log.top );
            write_lines( jo, "lines", msg.log.lines );
            break;
        case mp_control_kind::describe:
            jo.member( "seq", static_cast<int>( msg.describe.seq ) );
            jo.member( "frame", static_cast<int>( msg.describe.frame ) );
            jo.member( "x", static_cast<int>( msg.describe.x ) );
            jo.member( "y", static_cast<int>( msg.describe.y ) );
            jo.member( "w", static_cast<int>( msg.describe.w ) );
            write_lines( jo, "lines", msg.describe.lines );
            break;
        case mp_control_kind::plan:
            jo.member( "seq", static_cast<int>( msg.plan.seq ) );
            jo.member( "kind", std::string( plan_kind_to_string( msg.plan.kind ) ) );
            jo.member( "x", msg.plan.x );
            jo.member( "y", msg.plan.y );
            jo.member( "z", msg.plan.z );
            jo.member( "cost", msg.plan.cost );
            jo.member( "label", msg.plan.label );
            break;
        case mp_control_kind::plan_cancel:
        case mp_control_kind::plan_ready:
        case mp_control_kind::plan_pass:
            jo.member( "seq", static_cast<int>( msg.plan.seq ) );
            break;
        case mp_control_kind::party:
            jo.member( "phase", static_cast<int>( msg.party.phase ) );
            jo.member( "you", static_cast<int>( msg.party.you ) );
            jo.member( "anchor_known", msg.party.anchor_known );
            jo.member( "ax", msg.party.ax );
            jo.member( "ay", msg.party.ay );
            jo.member( "seats" );
            jo.start_array();
            for( const mp_party_seat &seat : msg.party.seats ) {
                jo.start_object();
                jo.member( "slot", static_cast<int>( seat.slot ) );
                jo.member( "moves", seat.moves );
                jo.member( "speed", seat.speed );
                jo.member( "ready", seat.ready );
                jo.member( "passed", seat.passed );
                jo.member( "connected", seat.connected );
                jo.member( "away", seat.away );
                jo.member( "plan", std::string( plan_kind_to_string( seat.plan ) ) );
                jo.member( "px", seat.px );
                jo.member( "py", seat.py );
                jo.member( "sx", seat.sx );
                jo.member( "sy", seat.sy );
                jo.member( "pcost", seat.pcost );
                jo.member( "menu", seat.menu );
                jo.member( "name", seat.name );
                jo.member( "error", seat.error );
                jo.member( "availability", seat.availability );
                jo.end_object();
            }
            jo.end_array();
            break;
        case mp_control_kind::phase:
            jo.member( "phase", static_cast<int>( msg.phase ) );
            break;
        case mp_control_kind::inventory_open:
        case mp_control_kind::inventory_close:
        case mp_control_kind::inventory_start:
        case mp_control_kind::inventory_cancel:
            // No body: each acts on the seat's existing screen/plan state.
            break;
        case mp_control_kind::inventory_detail:
            jo.member( "item_uid", msg.inventory_detail.item_uid );
            break;
        case mp_control_kind::inventory_plan:
            write_plan( jo, msg.inventory_plan );
            break;
        case mp_control_kind::inventory_snapshot:
            write_snapshot( jo, msg.inventory_snapshot );
            break;
        case mp_control_kind::inventory_detail_reply:
            write_detail( jo, msg.inventory_detail_reply );
            break;
        case mp_control_kind::inventory_result:
            write_result( jo, msg.inventory_result );
            break;
        case mp_control_kind::ui:
            jo.member( "menu", msg.ui.menu );
            jo.member( "text", msg.ui.text );
            break;
        case mp_control_kind::wheel:
            write_string_array( jo, "l", msg.wheel.l );
            write_string_array( jo, "r", msg.wheel.r );
            break;
    }
    jo.end_object();
    return stream.str();
}

bool mp_control_from_json( const std::string &text, mp_control &out )
{
    try {
        JsonValue value = json_loader::from_string( text );
        JsonObject obj = value.get_object();
        // Unknown fields are ignored rather than reported. Without this, the
        // JsonObject destructor calls report_unvisited() and fires a debugmsg
        // for every member this function did not read (src/json.cpp), which a
        // peer could trigger at will by adding one field -- on the server that
        // is a debug error prompt raised by remote input, which the input
        // module's contract (mp_server_input.cpp) forbids. It would also
        // freeze the wire format: `proto` exists so a later version can add
        // fields, and an older peer must skip what it does not recognise
        // instead of complaining about it.
        obj.allow_omitted_members();
        if( !obj.has_string( "t" ) ) {
            return false;
        }
        mp_control msg;
        if( !string_to_kind( obj.get_string( "t" ), msg.kind ) ) {
            return false;
        }
        switch( msg.kind ) {
            case mp_control_kind::hello:
                msg.hello.proto = obj.get_int( "proto" );
                msg.hello.name = obj.get_string( "name" );
                // Optional, so an older client's hello still parses and gets the
                // protocol-version refusal instead of being dropped unread.
                msg.hello.save_id = obj.get_string( "save_id", "" );
                msg.hello.world = obj.get_string( "world", "" );
                msg.hello.width = obj.get_int( "w" );
                msg.hello.height = obj.get_int( "h" );
                msg.hello.colors_256 = obj.get_bool( "c256" );
                // Both are optional so an old client still parses. A negative
                // capability mask must not turn into a full set of bits, and an
                // out-of-range level request clamps to the range the scene
                // builder can honour instead of refusing the connection.
                msg.hello.caps = static_cast<uint32_t>(
                                     std::max( 0, obj.get_int( "caps", 0 ) ) );
                msg.hello.z_levels = static_cast<uint8_t>(
                                         std::clamp( obj.get_int( "zl", 10 ), 1, 10 ) );
                break;
            case mp_control_kind::hello_ack:
                msg.hello_ack.accepted = obj.get_bool( "ok" );
                msg.hello_ack.reason = obj.get_string( "reason" );
                // Optional so an older server's ack still parses; it just
                // advertises no streams. A negative mask must not become a
                // full set of bits.
                msg.hello_ack.caps = static_cast<uint32_t>(
                                         std::max( 0, obj.get_int( "caps", 0 ) ) );
                break;
            case mp_control_kind::resize:
                msg.resize.width = obj.get_int( "w" );
                msg.resize.height = obj.get_int( "h" );
                break;
            case mp_control_kind::input:
                if( !read_event( obj, msg.event ) ) {
                    return false;
                }
                break;
            case mp_control_kind::cursor:
                msg.cursor.x = obj.get_int( "x" );
                msg.cursor.y = obj.get_int( "y" );
                msg.cursor.visible = obj.get_bool( "vis" );
                break;
            case mp_control_kind::bye:
                msg.bye_reason = obj.get_string( "reason" );
                break;
            case mp_control_kind::character_card:
                msg.character_card.world_name = obj.get_string( "world" );
                msg.character_card.save_id = obj.get_string( "save_id" );
                msg.character_card.character_name = obj.get_string( "name" );
                break;
            case mp_control_kind::log: {
                const auto dim = []( const int value ) {
                    return static_cast<uint16_t>( std::clamp( value, 0, 65535 ) );
                };
                msg.log.seq = static_cast<uint32_t>( std::max( 0, obj.get_int( "seq" ) ) );
                msg.log.ui = obj.get_bool( "ui" );
                msg.log.x = dim( obj.get_int( "x" ) );
                msg.log.y = dim( obj.get_int( "y" ) );
                msg.log.w = dim( obj.get_int( "w" ) );
                msg.log.h = dim( obj.get_int( "h" ) );
                msg.log.top = obj.get_bool( "top" );

                if( !read_lines( obj, 200, 256, 64u * 1024u, msg.log.lines ) ) {
                    return false;
                }
                break;
            }
            case mp_control_kind::describe: {
                // seq, x, y and w are required: a request without a rectangle
                // names nothing, and an answer without seq cannot be matched to
                // its request. `frame` and `lines` are the answer's, so both are
                // optional -- a request carries neither.
                if( !obj.has_int( "seq" ) || !obj.has_int( "x" ) || !obj.has_int( "y" ) ||
                    !obj.has_int( "w" ) ) {
                    return false;
                }
                const auto dim = []( const int value ) {
                    return static_cast<uint16_t>( std::clamp( value, 0, 65535 ) );
                };
                msg.describe.seq = static_cast<uint32_t>( std::max( 0, obj.get_int( "seq" ) ) );
                msg.describe.frame =
                    static_cast<uint32_t>( std::max( 0, obj.get_int( "frame", 0 ) ) );
                msg.describe.x = dim( obj.get_int( "x" ) );
                msg.describe.y = dim( obj.get_int( "y" ) );
                msg.describe.w = dim( obj.get_int( "w" ) );
                // An answer is all-or-nothing: a partly parsed tooltip could
                // draw a lie, so a bad line fails the whole message.
                if( obj.has_array( "lines" ) &&
                    !read_lines( obj, MP_DESCRIBE_MAX_LINES, MP_DESCRIBE_MAX_RUNS,
                                     MP_DESCRIBE_MAX_TEXT_BYTES, msg.describe.lines ) ) {
                    return false;
                }
                break;
            }
            case mp_control_kind::plan:
                if( !obj.has_string( "kind" ) ) {
                    return false;
                }
                if( !string_to_plan_kind( obj.get_string( "kind" ), msg.plan.kind ) ) {
                    // An intent this build does not understand must not be
                    // guessed at: defaulting to none would drop a real plan.
                    return false;
                }
                msg.plan.seq = static_cast<uint32_t>( std::max( 0, obj.get_int( "seq" ) ) );
                msg.plan.x = obj.get_int( "x" );
                msg.plan.y = obj.get_int( "y" );
                msg.plan.z = obj.get_int( "z" );
                msg.plan.cost = obj.get_int( "cost" );
                msg.plan.label = obj.get_string( "label" );
                break;
            case mp_control_kind::plan_cancel:
            case mp_control_kind::plan_ready:
            case mp_control_kind::plan_pass:
                msg.plan.seq = static_cast<uint32_t>( std::max( 0, obj.get_int( "seq" ) ) );
                break;
            case mp_control_kind::party: {
                const auto byte = []( const int value ) {
                    return static_cast<uint8_t>( std::clamp( value, 0, 255 ) );
                };
                msg.party.phase = byte( obj.get_int( "phase" ) );
                // Absent in a body from before the header existed: the default
                // -1/false/0 tells the client it has no anchor and must not
                // place plans. The removed v4 names are unknown members here
                // and are ignored, never read as an anchor.
                msg.party.you = static_cast<int8_t>(
                                    std::clamp( obj.get_int( "you", -1 ), -1, 127 ) );
                msg.party.anchor_known = obj.get_bool( "anchor_known", false );
                msg.party.ax = obj.get_int( "ax", 0 );
                msg.party.ay = obj.get_int( "ay", 0 );
                JsonArray seats = obj.get_array( "seats" );
                msg.party.seats.reserve( seats.size() );
                for( size_t i = 0; i < seats.size(); i++ ) {
                    JsonObject seat = seats.get_object( i );
                    // Same reasoning as the outer object: an early refusal
                    // below must not leave members unread, which would raise a
                    // debugmsg triggered by remote input.
                    seat.allow_omitted_members();
                    mp_party_seat out_seat;
                    out_seat.slot = byte( seat.get_int( "slot" ) );
                    out_seat.moves = seat.get_int( "moves" );
                    out_seat.speed = seat.get_int( "speed" );
                    out_seat.ready = seat.get_bool( "ready" );
                    out_seat.passed = seat.get_bool( "passed" );
                    out_seat.connected = seat.get_bool( "connected" );
                    out_seat.away = seat.get_bool( "away" );
                    if( !seat.has_string( "plan" ) ||
                        !string_to_plan_kind( seat.get_string( "plan" ), out_seat.plan ) ) {
                        return false;
                    }
                    out_seat.px = seat.get_int( "px" );
                    out_seat.py = seat.get_int( "py" );
                    // Mandatory like availability: a seat without its own
                    // cell has no route start, so the body cannot be drawn.
                    if( !seat.has_int( "sx" ) || !seat.has_int( "sy" ) ) {
                        return false;
                    }
                    out_seat.sx = seat.get_int( "sx" );
                    out_seat.sy = seat.get_int( "sy" );
                    out_seat.pcost = seat.get_int( "pcost" );
                    out_seat.menu = seat.get_string( "menu" );
                    out_seat.name = seat.get_string( "name" );
                    out_seat.error = seat.get_string( "error" );
                    // Mandatory and validated: a missing or unknown state is a
                    // body this client cannot draw, not a default to guess at.
                    mp_action_availability availability =
                        mp_action_availability::unavailable;
                    if( !seat.has_string( "availability" ) ||
                        !mp_action_availability_from_string(
                            seat.get_string( "availability" ), availability ) ) {
                        return false;
                    }
                    out_seat.availability = mp_action_availability_name( availability );
                    msg.party.seats.push_back( std::move( out_seat ) );
                }
                break;
            }
            case mp_control_kind::ui:
                if( !obj.has_member( "menu" ) || !obj.has_member( "text" ) ) {
                    return false;
                }
                msg.ui.menu = obj.get_bool( "menu" );
                msg.ui.text = obj.get_bool( "text" );
                break;
            case mp_control_kind::wheel:
                if( !obj.has_member( "l" ) || !obj.has_member( "r" ) ) {
                    return false;
                }
                msg.wheel.l = obj.get_string_array( "l" );
                msg.wheel.r = obj.get_string_array( "r" );
                if( msg.wheel.l.size() != 8 || msg.wheel.r.size() != 8 ) {
                    return false;
                }
                break;
            case mp_control_kind::phase:
                msg.phase = static_cast<uint8_t>(
                                std::clamp( obj.get_int( "phase" ), 0, 255 ) );
                break;
            case mp_control_kind::inventory_open:
            case mp_control_kind::inventory_close:
            case mp_control_kind::inventory_start:
            case mp_control_kind::inventory_cancel:
                // No body; the kind alone is the whole message.
                break;
            case mp_control_kind::inventory_detail:
                if( !obj.read( "item_uid", msg.inventory_detail.item_uid ) ) {
                    return false;
                }
                break;
            case mp_control_kind::inventory_plan:
                if( !read_plan( obj, msg.inventory_plan ) ) {
                    return false;
                }
                break;
            case mp_control_kind::inventory_snapshot:
                if( !read_snapshot( obj, msg.inventory_snapshot ) ) {
                    return false;
                }
                break;
            case mp_control_kind::inventory_detail_reply:
                if( !read_detail( obj, msg.inventory_detail_reply ) ) {
                    return false;
                }
                break;
            case mp_control_kind::inventory_result:
                if( !read_result( obj, msg.inventory_result ) ) {
                    return false;
                }
                break;
        }
        out = msg;
        return true;
    } catch( const JsonError & ) {
        return false;
    }
}
