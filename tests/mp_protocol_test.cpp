#include "cata_catch.h"

#if defined(MULTIPLAYER)
#include <string>
#include <vector>

#include "debug.h"
#include "input_enums.h"
#include "mp/mp_protocol.h"
#include "mp/mp_scene.h"
#include "mp/mp_turn.h"

TEST_CASE( "mp_wrap_tags_a_body_with_its_kind", "[mp]" )
{
    const std::vector<uint8_t> body = { 1, 2, 3 };
    const std::vector<uint8_t> wrapped = mp_wrap( mp_msg_kind::screen, body );

    mp_msg_kind kind = mp_msg_kind::control;
    std::vector<uint8_t> got;
    REQUIRE( mp_unwrap( wrapped, kind, got ) );
    CHECK( kind == mp_msg_kind::screen );
    CHECK( got == body );
}

TEST_CASE( "mp_unwrap_rejects_an_empty_payload", "[mp]" )
{
    mp_msg_kind kind = mp_msg_kind::control;
    std::vector<uint8_t> got;
    CHECK_FALSE( mp_unwrap( {}, kind, got ) );
}

TEST_CASE( "mp_unwrap_rejects_an_unknown_kind_byte", "[mp]" )
{
    mp_msg_kind kind = mp_msg_kind::control;
    std::vector<uint8_t> got;
    CHECK_FALSE( mp_unwrap( { 99, 1, 2 }, kind, got ) );
}

TEST_CASE( "mp_unwrap_accepts_scene_and_rejects_other_kinds", "[mp]" )
{
    const std::vector<uint8_t> body = { MP_SCENE_BODY_VERSION, 0, 0, 0, 1 };
    const std::vector<uint8_t> wrapped = mp_wrap( mp_msg_kind::scene, body );

    mp_msg_kind kind = mp_msg_kind::control;
    std::vector<uint8_t> got;
    REQUIRE( mp_unwrap( wrapped, kind, got ) );
    CHECK( kind == mp_msg_kind::scene );
    CHECK( got == body );

    CHECK_FALSE( mp_unwrap( { 99, 1, 2 }, kind, got ) );
}

TEST_CASE( "mp_control_round_trips_a_hello", "[mp]" )
{
    mp_control sent;
    sent.kind = mp_control_kind::hello;
    sent.hello.proto = MP_PROTOCOL_VERSION;
    sent.hello.name = "serg";
    sent.hello.width = 120;
    sent.hello.height = 40;
    sent.hello.colors_256 = true;

    mp_control got;
    REQUIRE( mp_control_from_json( mp_control_to_json( sent ), got ) );
    CHECK( got.kind == mp_control_kind::hello );
    CHECK( got.hello.proto == MP_PROTOCOL_VERSION );
    CHECK( got.hello.name == "serg" );
    CHECK( got.hello.width == 120 );
    CHECK( got.hello.height == 40 );
    CHECK( got.hello.colors_256 );
}

TEST_CASE( "mp_control_round_trips_a_rejection_with_its_reason", "[mp]" )
{
    mp_control sent;
    sent.kind = mp_control_kind::hello_ack;
    sent.hello_ack.accepted = false;
    sent.hello_ack.reason = "protocol version mismatch: server 1, client 2";

    mp_control got;
    REQUIRE( mp_control_from_json( mp_control_to_json( sent ), got ) );
    CHECK( got.kind == mp_control_kind::hello_ack );
    CHECK_FALSE( got.hello_ack.accepted );
    CHECK( got.hello_ack.reason == sent.hello_ack.reason );
}

TEST_CASE( "mp_control_round_trips_a_keyboard_input_event", "[mp]" )
{
    mp_control sent;
    sent.kind = mp_control_kind::input;
    sent.event.type = input_event_t::keyboard_code;
    sent.event.sequence = { 106 };
    sent.event.modifiers = { keymod_t::ctrl, keymod_t::shift };
    sent.event.text = "j";
    sent.event.edit = "";
    sent.event.edit_refresh = false;

    mp_control got;
    REQUIRE( mp_control_from_json( mp_control_to_json( sent ), got ) );
    CHECK( got.kind == mp_control_kind::input );
    CHECK( got.event.type == input_event_t::keyboard_code );
    CHECK( got.event.sequence == std::vector<int> { 106 } );
    CHECK( got.event.modifiers == std::set<keymod_t> { keymod_t::ctrl, keymod_t::shift } );
    CHECK( got.event.text == "j" );
    CHECK_FALSE( got.event.edit_refresh );
}

TEST_CASE( "mp_control_round_trips_a_mouse_input_event", "[mp]" )
{
    mp_control sent;
    sent.kind = mp_control_kind::input;
    sent.event.type = input_event_t::mouse;
    sent.event.sequence = { 0 };
    sent.event.mouse_pos = point( 37, 11 );

    mp_control got;
    REQUIRE( mp_control_from_json( mp_control_to_json( sent ), got ) );
    CHECK( got.event.type == input_event_t::mouse );
    CHECK( got.event.mouse_pos == point( 37, 11 ) );
}

TEST_CASE( "mp_control_round_trips_a_resize_and_a_cursor", "[mp]" )
{
    mp_control resize;
    resize.kind = mp_control_kind::resize;
    resize.resize.width = 90;
    resize.resize.height = 30;

    mp_control got_resize;
    REQUIRE( mp_control_from_json( mp_control_to_json( resize ), got_resize ) );
    CHECK( got_resize.resize.width == 90 );
    CHECK( got_resize.resize.height == 30 );

    mp_control cursor;
    cursor.kind = mp_control_kind::cursor;
    cursor.cursor.x = 4;
    cursor.cursor.y = 5;
    cursor.cursor.visible = true;

    mp_control got_cursor;
    REQUIRE( mp_control_from_json( mp_control_to_json( cursor ), got_cursor ) );
    CHECK( got_cursor.cursor.x == 4 );
    CHECK( got_cursor.cursor.y == 5 );
    CHECK( got_cursor.cursor.visible );
}

TEST_CASE( "mp_control_from_json_rejects_malformed_input", "[mp]" )
{
    mp_control got;
    CHECK_FALSE( mp_control_from_json( "not json at all", got ) );
    CHECK_FALSE( mp_control_from_json( "{\"t\":\"nonsense\"}", got ) );
}

TEST_CASE( "mp_control_round_trips_a_bye_with_its_reason", "[mp]" )
{
    mp_control sent;
    sent.kind = mp_control_kind::bye;
    sent.bye_reason = "client quit";

    mp_control got;
    REQUIRE( mp_control_from_json( mp_control_to_json( sent ), got ) );
    CHECK( got.kind == mp_control_kind::bye );
    CHECK( got.bye_reason == "client quit" );
}

TEST_CASE( "mp_control_from_json_ignores_a_field_it_does_not_know", "[mp]" )
{
    // A peer one version ahead may add fields this build has never heard of.
    // Those must be skipped silently: JsonObject reports every member that
    // went unread as a debugmsg when it is destroyed, so without
    // allow_omitted_members() a peer could raise a debug error prompt on the
    // server just by adding a field. Round-tripping our own writer can never
    // catch this -- the writer and reader visit the same members by
    // construction -- so the payload here is hand-built with an extra one.
    mp_control got;
    bool parsed = false;
    const std::string dmsg = capture_debugmsg_during( [&got, &parsed]() {
        parsed = mp_control_from_json(
                     R"({"t":"bye","reason":"client quit","field_from_the_future":7})", got );
    } );

    CHECK( dmsg.empty() );
    REQUIRE( parsed );
    CHECK( got.kind == mp_control_kind::bye );
    CHECK( got.bye_reason == "client quit" );
}
TEST_CASE( "mp_control_round_trips_a_log_snapshot", "[mp]" )
{
    mp_control sent;
    sent.kind = mp_control_kind::log;
    sent.log.seq = 17;
    sent.log.ui = true;
    sent.log.x = 134;
    sent.log.y = 2;
    sent.log.w = 26;
    sent.log.h = 33;
    sent.log.top = false;

    mp_log_line first;
    first.runs.push_back( { "You hit the zombie for ", 8 } );
    first.runs.push_back( { "5", 1 } );
    first.runs.push_back( { " damage.", 8 } );
    sent.log.lines.push_back( first );

    mp_log_line second;
    second.runs.push_back( { "You hear a whack!", 8 } );
    sent.log.lines.push_back( second );

    mp_control got;
    REQUIRE( mp_control_from_json( mp_control_to_json( sent ), got ) );
    CHECK( got.kind == mp_control_kind::log );
    CHECK( got.log.seq == 17 );
    CHECK( got.log.ui );
    CHECK( got.log.x == 134 );
    CHECK( got.log.y == 2 );
    CHECK( got.log.w == 26 );
    CHECK( got.log.h == 33 );
    CHECK_FALSE( got.log.top );
    REQUIRE( got.log.lines.size() == 2 );
    REQUIRE( got.log.lines[0].runs.size() == 3 );
    CHECK( got.log.lines[0].runs[0].text == "You hit the zombie for " );
    CHECK( got.log.lines[0].runs[1].text == "5" );
    CHECK( got.log.lines[0].runs[1].color == 1 );
    CHECK( got.log.lines[1].runs[0].text == "You hear a whack!" );
}

TEST_CASE( "mp_control_rejects_a_malformed_log", "[mp]" )
{
    mp_control got;

    // A body missing the snapshot members is not a log message.
    CHECK_FALSE( mp_control_from_json( R"({"t":"log","seq":1})", got ) );

    // More than 200 lines.
    std::string many = R"({"t":"log","seq":1,"ui":true,"x":0,"y":0,"w":0,"h":0,"top":false,"lines":[)";
    for( int i = 0; i < 201; i++ ) {
        if( i > 0 ) {
            many += ",";
        }
        many += "[]";
    }
    many += "]}";
    CHECK_FALSE( mp_control_from_json( many, got ) );

    // More than 256 runs in one line.
    std::string runs = R"({"t":"log","seq":1,"ui":true,"x":0,"y":0,"w":0,"h":0,"top":false,"lines":[[)";
    for( int i = 0; i < 257; i++ ) {
        if( i > 0 ) {
            runs += ",";
        }
        runs += R"({"t":"x","c":1})";
    }
    runs += "]]}";
    CHECK_FALSE( mp_control_from_json( runs, got ) );

    // A palette index outside 0..255.
    CHECK_FALSE( mp_control_from_json(
                     R"({"t":"log","seq":1,"ui":true,"x":0,"y":0,"w":0,"h":0,"top":false,"lines":[[{"t":"x","c":256}]]})",
                     got ) );

    // More than 64 KiB of text.
    std::string big =
        R"({"t":"log","seq":1,"ui":true,"x":0,"y":0,"w":0,"h":0,"top":false,"lines":[[{"t":")";
    big.append( 65537, 'x' );
    big += R"(","c":1}]]})";
    CHECK_FALSE( mp_control_from_json( big, got ) );
}

TEST_CASE( "mp_control_round_trips_a_hello_ack_with_capabilities", "[mp]" )
{
    mp_control sent;
    sent.kind = mp_control_kind::hello_ack;
    sent.hello_ack.accepted = true;
    sent.hello_ack.caps = MP_SERVER_CAPS;

    mp_control got;
    REQUIRE( mp_control_from_json( mp_control_to_json( sent ), got ) );
    CHECK( got.kind == mp_control_kind::hello_ack );
    CHECK( got.hello_ack.accepted );
    CHECK( got.hello_ack.caps == 15u );
    CHECK( MP_CAP_SCENE == 1u );
    CHECK( MP_CAP_LOG == 2u );
    CHECK( MP_CAP_DESCRIBE == 4u );
    CHECK( MP_CAP_INVENTORY == 8u );
    CHECK( MP_SERVER_CAPS == 15u );

    // A server that predates capability advertisement accepts without caps.
    REQUIRE( mp_control_from_json( R"({"t":"hello_ack","ok":true,"reason":""})", got ) );
    CHECK( got.hello_ack.caps == 0u );
}

TEST_CASE( "mp_control_round_trips_a_describe_request", "[mp]" )
{
    mp_control got;
    REQUIRE( mp_control_from_json( R"({"t":"describe","seq":12,"x":147,"y":39,"w":40})",
                                   got ) );
    CHECK( got.kind == mp_control_kind::describe );
    CHECK( got.describe.seq == 12 );
    CHECK( got.describe.frame == 0 );
    CHECK( got.describe.x == 147 );
    CHECK( got.describe.y == 39 );
    CHECK( got.describe.w == 40 );
    CHECK( got.describe.lines.empty() );

    // The writer names the response members too, so our own request survives
    // the trip with an explicit empty answer.
    REQUIRE( mp_control_from_json( mp_control_to_json( got ), got ) );
    CHECK( got.kind == mp_control_kind::describe );
    CHECK( got.describe.seq == 12 );
    CHECK( got.describe.x == 147 );
    CHECK( got.describe.y == 39 );
    CHECK( got.describe.w == 40 );
    CHECK( got.describe.lines.empty() );
}

TEST_CASE( "mp_control_round_trips_a_describe_response", "[mp]" )
{
    mp_control sent;
    sent.kind = mp_control_kind::describe;
    sent.describe.seq = 13;
    sent.describe.frame = 417;
    sent.describe.x = 20;
    sent.describe.y = 5;
    sent.describe.w = 30;

    mp_log_line first;
    first.runs.push_back( { "a zombie corpse", 2 } );
    first.runs.push_back( { " lies here.", 8 } );
    sent.describe.lines.push_back( first );
    // An empty inner line is a blank separator the tooltip renders as-is.
    sent.describe.lines.push_back( mp_log_line() );

    mp_control got;
    REQUIRE( mp_control_from_json( mp_control_to_json( sent ), got ) );
    CHECK( got.kind == mp_control_kind::describe );
    CHECK( got.describe.seq == 13 );
    CHECK( got.describe.frame == 417 );
    CHECK( got.describe.x == 20 );
    CHECK( got.describe.y == 5 );
    CHECK( got.describe.w == 30 );
    REQUIRE( got.describe.lines.size() == 2 );
    REQUIRE( got.describe.lines[0].runs.size() == 2 );
    CHECK( got.describe.lines[0].runs[0].text == "a zombie corpse" );
    CHECK( got.describe.lines[0].runs[0].color == 2 );
    CHECK( got.describe.lines[0].runs[1].text == " lies here." );
    CHECK( got.describe.lines[0].runs[1].color == 8 );
    CHECK( got.describe.lines[1].runs.empty() );
}

TEST_CASE( "mp_control_rejects_a_malformed_describe", "[mp]" )
{
    mp_control got;

    // Every required member must be present; none of them has a default.
    CHECK_FALSE( mp_control_from_json( R"({"t":"describe","seq":1,"y":0,"w":1})", got ) );
    CHECK_FALSE( mp_control_from_json( R"({"t":"describe","seq":1,"x":0,"w":1})", got ) );
    CHECK_FALSE( mp_control_from_json( R"({"t":"describe","seq":1,"x":0,"y":0})", got ) );
    CHECK_FALSE( mp_control_from_json( R"({"t":"describe","x":0,"y":0,"w":1})", got ) );

    // A hover answer is a tooltip, not a log: 24 lines, 256 runs, 16 KiB.
    std::string many = R"({"t":"describe","seq":1,"x":0,"y":0,"w":1,"lines":[)";
    for( int i = 0; i < 25; i++ ) {
        if( i > 0 ) {
            many += ",";
        }
        many += "[]";
    }
    many += "]}";
    CHECK_FALSE( mp_control_from_json( many, got ) );

    std::string runs =
        R"({"t":"describe","seq":1,"x":0,"y":0,"w":1,"lines":[[)";
    for( int i = 0; i < 257; i++ ) {
        if( i > 0 ) {
            runs += ",";
        }
        runs += R"({"t":"x","c":1})";
    }
    runs += "]]}";
    CHECK_FALSE( mp_control_from_json( runs, got ) );

    CHECK_FALSE( mp_control_from_json(
                     R"({"t":"describe","seq":1,"x":0,"y":0,"w":1,"lines":[[{"t":"x","c":256}]]})",
                     got ) );

    std::string big =
        R"({"t":"describe","seq":1,"x":0,"y":0,"w":1,"lines":[[{"t":")";
    big.append( 16u * 1024u + 1u, 'x' );
    big += R"(","c":1}]]})";
    CHECK_FALSE( mp_control_from_json( big, got ) );

    // A body that is not an object is not a message at all.
    CHECK_FALSE( mp_control_from_json( "[1,2,3]", got ) );
}

TEST_CASE( "mp_control_accepts_a_describe_at_the_limits", "[mp]" )
{
    // Exactly 24 lines, exactly 256 runs on one line and exactly 16 KiB of
    // text must pass; each rejection above is one past one of these.
    std::string at_limits =
        R"({"t":"describe","seq":1,"x":0,"y":0,"w":1,"lines":[[)";
    for( int i = 0; i < 256; i++ ) {
        if( i > 0 ) {
            at_limits += ",";
        }
        at_limits += R"({"t":")";
        if( i == 0 ) {
            at_limits.append( 16u * 1024u, 'x' );
        }
        at_limits += R"(","c":0})";
    }
    at_limits += "]";
    for( int i = 1; i < 24; i++ ) {
        at_limits += ",[]";
    }
    at_limits += "]}";

    mp_control got;
    REQUIRE( mp_control_from_json( at_limits, got ) );
    REQUIRE( got.describe.lines.size() == 24 );
    REQUIRE( got.describe.lines[0].runs.size() == 256 );
    CHECK( got.describe.lines[0].runs[0].text.size() == 16u * 1024u );
}

TEST_CASE( "mp_control_round_trips_a_plan", "[mp]" )
{
    mp_control sent;
    sent.kind = mp_control_kind::plan;
    sent.plan.seq = 7;
    sent.plan.kind = mp_plan_kind::melee;
    sent.plan.x = 33;
    sent.plan.y = 44;
    sent.plan.z = -1;
    sent.plan.cost = 65;
    sent.plan.label = "zombie";

    mp_control got;
    REQUIRE( mp_control_from_json( mp_control_to_json( sent ), got ) );
    CHECK( got.kind == mp_control_kind::plan );
    CHECK( got.plan.seq == 7 );
    CHECK( got.plan.kind == mp_plan_kind::melee );
    CHECK( got.plan.x == 33 );
    CHECK( got.plan.y == 44 );
    CHECK( got.plan.z == -1 );
    CHECK( got.plan.cost == 65 );
    CHECK( got.plan.label == "zombie" );
}

TEST_CASE( "mp_control_round_trips_a_party", "[mp]" )
{
    mp_control sent;
    sent.kind = mp_control_kind::party;
    sent.party.phase = 1;
    sent.party.you = 1;
    sent.party.anchor_known = true;
    sent.party.ax = -37;
    sent.party.ay = 42;
    mp_party_seat a;
    a.slot = 0; a.moves = 120; a.speed = 120; a.ready = true;
    a.plan = mp_plan_kind::move; a.px = 10; a.py = 11; a.pcost = 100; a.menu = "inventory";
    a.sx = -5; a.sy = 7;
    a.name = "Alice";
    a.availability = "available";
    mp_party_seat b;
    b.slot = 1; b.moves = 0; b.speed = 100; b.passed = true; b.connected = true;
    b.sx = 9; b.sy = -8;
    b.name = "Bob";
    b.error = "needs 100 AP, you have 65";
    b.availability = "recovering";
    sent.party.seats = { a, b };

    // The header's removed v4 names must never appear: an old peer has to be
    // refused at the handshake, not fed a body it would read as an anchor.
    const std::string json = mp_control_to_json( sent );
    CHECK( json.find( "\"vx\"" ) == std::string::npos );
    CHECK( json.find( "\"vy\"" ) == std::string::npos );
    CHECK( json.find( "\"view_known\"" ) == std::string::npos );
    CHECK( json.find( "\"anchor_known\":true" ) != std::string::npos );
    CHECK( json.find( "\"ax\":-37" ) != std::string::npos );
    CHECK( json.find( "\"ay\":42" ) != std::string::npos );

    mp_control got;
    REQUIRE( mp_control_from_json( json, got ) );
    CHECK( got.kind == mp_control_kind::party );
    CHECK( got.party.phase == 1 );
    CHECK( got.party.you == 1 );
    CHECK( got.party.anchor_known );
    CHECK( got.party.ax == -37 );
    CHECK( got.party.ay == 42 );
    REQUIRE( got.party.seats.size() == 2 );
    CHECK( got.party.seats[0].slot == 0 );
    CHECK( got.party.seats[0].moves == 120 );
    CHECK( got.party.seats[0].speed == 120 );
    CHECK( got.party.seats[0].ready );
    CHECK_FALSE( got.party.seats[0].passed );
    CHECK_FALSE( got.party.seats[0].connected );
    CHECK_FALSE( got.party.seats[0].away );
    CHECK( got.party.seats[0].plan == mp_plan_kind::move );
    CHECK( got.party.seats[0].px == 10 );
    CHECK( got.party.seats[0].py == 11 );
    CHECK( got.party.seats[0].sx == -5 );
    CHECK( got.party.seats[0].sy == 7 );
    CHECK( got.party.seats[0].pcost == 100 );
    CHECK( got.party.seats[0].menu == "inventory" );
    CHECK( got.party.seats[0].name == "Alice" );
    CHECK( got.party.seats[0].error.empty() );
    CHECK( got.party.seats[0].availability == "available" );
    CHECK( got.party.seats[1].passed );
    CHECK( got.party.seats[1].connected );
    CHECK( got.party.seats[1].name == "Bob" );
    CHECK( got.party.seats[1].error == "needs 100 AP, you have 65" );
    CHECK( got.party.seats[1].sx == 9 );
    CHECK( got.party.seats[1].sy == -8 );
    CHECK( got.party.seats[1].availability == "recovering" );
}

TEST_CASE( "mp_control_party_requires_known_seat_cells", "[mp][anchor]" )
{
    // The seat's own avatar cell is what a route starts from; a body without
    // it is one this client cannot draw, so it is refused like a missing
    // availability rather than read as cell 0,0.
    const std::string seat_start =
        R"({"t":"party","phase":0,"seats":[{"slot":0,"moves":5,"speed":100,)"
        R"("ready":false,"passed":false,"connected":true,"away":false,)"
        R"("plan":"none","px":0,"py":0,"pcost":0,"menu":"","name":"A","error":"",)"
        R"("availability":"available")";
    const std::string seat_end = "}]}";
    mp_control got;

    CHECK_FALSE( mp_control_from_json( seat_start + ",\"sy\":1" + seat_end, got ) );
    CHECK_FALSE( mp_control_from_json( seat_start + ",\"sx\":1" + seat_end, got ) );
    REQUIRE( mp_control_from_json(
                 seat_start + ",\"sx\":1,\"sy\":2" + seat_end, got ) );
    REQUIRE( got.party.seats.size() == 1 );
    CHECK( got.party.seats[0].sx == 1 );
    CHECK( got.party.seats[0].sy == 2 );
}

TEST_CASE( "mp_control_party_requires_a_known_availability", "[mp][ap_debt]" )
{
    // A seat with no state field is refused: the client cannot draw a state it
    // was never told, and guessing `available` would let it plan for a seat in
    // recovery.
    mp_control got;
    CHECK_FALSE( mp_control_from_json(
        R"({"t":"party","phase":0,"seats":[{"slot":0,"moves":5,"speed":100,"ready":false,"passed":false,"connected":true,"away":false,"plan":"none","px":0,"py":0,"sx":0,"sy":0,"pcost":0,"menu":"","name":"A","error":""}]})",
        got ) );
    // An unknown state is refused as well, not carried as text.
    CHECK_FALSE( mp_control_from_json(
        R"({"t":"party","phase":0,"seats":[{"slot":0,"moves":5,"speed":100,"ready":false,"passed":false,"connected":true,"away":false,"plan":"none","px":0,"py":0,"sx":0,"sy":0,"pcost":0,"menu":"","name":"A","error":"","availability":"tired"}]})",
        got ) );

    // Every state the server can send round-trips by name.
    for( const mp_action_availability state :
         { mp_action_availability::available, mp_action_availability::recovering,
           mp_action_availability::passed, mp_action_availability::busy,
           mp_action_availability::away, mp_action_availability::disconnected,
           mp_action_availability::dead, mp_action_availability::unavailable } ) {
        mp_control sent;
        sent.kind = mp_control_kind::party;
        mp_party_seat seat;
        seat.slot = 0;
        seat.name = "A";
        seat.availability = mp_action_availability_name( state );
        sent.party.seats = { seat };
        mp_control round_tripped;
        REQUIRE( mp_control_from_json( mp_control_to_json( sent ), round_tripped ) );
        REQUIRE( round_tripped.party.seats.size() == 1 );
        CHECK( round_tripped.party.seats[0].availability ==
               mp_action_availability_name( state ) );
    }
}

TEST_CASE( "mp_control_party_without_the_header_defaults_to_no_anchor", "[mp]" )
{
    // Bodies from before the header existed carry no you/anchor_known/ax/ay.
    // The decoder must default them rather than refuse the message: a client
    // (or an older peer) with no anchor simply does not place plans.
    mp_control got;
    REQUIRE( mp_control_from_json( R"({"t":"party","phase":2,"seats":[]})", got ) );
    CHECK( got.party.phase == 2 );
    CHECK( got.party.you == -1 );
    CHECK_FALSE( got.party.anchor_known );
    CHECK( got.party.ax == 0 );
    CHECK( got.party.ay == 0 );

    // The removed v4 members are unknown names to this reader, not an anchor:
    // they are ignored and the body still reads as "do not place".
    mp_control old;
    REQUIRE( mp_control_from_json(
                 R"({"t":"party","phase":2,"view_known":true,"vx":5,"vy":6,"seats":[]})",
                 old ) );
    CHECK_FALSE( old.party.anchor_known );
    CHECK( old.party.ax == 0 );
    CHECK( old.party.ay == 0 );
}

TEST_CASE( "mp_control_round_trips_plan_ready_and_phase", "[mp]" )
{
    // plan_cancel, plan_ready and plan_pass carry only the client sequence.
    for( const mp_control_kind kind :
         { mp_control_kind::plan_cancel, mp_control_kind::plan_ready,
           mp_control_kind::plan_pass } ) {
        mp_control sent;
        sent.kind = kind;
        sent.plan.seq = 19;

        mp_control got;
        REQUIRE( mp_control_from_json( mp_control_to_json( sent ), got ) );
        CHECK( got.kind == kind );
        CHECK( got.plan.seq == 19 );
    }

    mp_control sent;
    sent.kind = mp_control_kind::phase;
    sent.phase = 2;

    mp_control got;
    REQUIRE( mp_control_from_json( mp_control_to_json( sent ), got ) );
    CHECK( got.kind == mp_control_kind::phase );
    CHECK( got.phase == 2 );
}

TEST_CASE( "mp_control_rejects_an_unknown_plan_kind", "[mp]" )
{
    mp_control got;
    CHECK_FALSE( mp_control_from_json(
                     R"({"t":"plan","seq":1,"kind":"nonsense","x":0,"y":0,"z":0,"cost":0,"label":""})",
                     got ) );
    // The party seats carry the same enum, so an unknown value must fail there
    // too rather than falling back to none.
    CHECK_FALSE( mp_control_from_json(
                     R"({"t":"party","phase":1,"seats":[{"slot":0,"moves":0,"speed":0,"ready":false,)"
                     R"("passed":false,"connected":false,"away":false,"plan":"nonsense",)"
                     R"("px":0,"py":0,"sx":0,"sy":0,"pcost":0,"menu":"","name":"","error":"",)"
                     R"("availability":"available"}]})",
                     got ) );
}

TEST_CASE( "mp_control_from_json_ignores_an_unknown_describe_member", "[mp]" )
{
    mp_control got;
    bool parsed = false;
    const std::string dmsg = capture_debugmsg_during( [&got, &parsed]() {
        parsed = mp_control_from_json(
                     R"({"t":"describe","seq":1,"x":2,"y":3,"w":4,"field_from_the_future":7})",
                     got );
    } );

    CHECK( dmsg.empty() );
    REQUIRE( parsed );
    CHECK( got.kind == mp_control_kind::describe );
    CHECK( got.describe.x == 2 );
    CHECK( got.describe.y == 3 );
    CHECK( got.describe.w == 4 );
}

namespace
{

mp_inventory_action inventory_test_action()
{
    mp_inventory_action action;
    action.action_id = "unload";
    action.label = "Unload";
    action.available = false;
    action.reason = "Unload which source?";
    mp_inventory_choice choice;
    choice.name = "ammo";
    choice.item_options = { 11, 12, -3 };
    action.required_choices = { choice };
    return action;
}

std::string repeat_join( const std::string &value, const int count )
{
    std::string out;
    for( int i = 0; i < count; i++ ) {
        if( i > 0 ) {
            out += ',';
        }
        out += value;
    }
    return out;
}

std::string snapshot_body( const std::string &areas, const std::string &items,
                           const std::string &plan )
{
    return R"({"t":"inventory_snapshot","v":1,"rev":1,"areas":[)" + areas +
           R"(],"items":[)" + items + R"(],"plan":[)" + plan + "]}";
}

const std::string minimal_area =
    R"({"id":"inventory","label":"Inventory","x":0,"y":0,"z":0,"in_vehicle":false,)"
    R"("part":-1,"container":0,"weight":0,"volume":0})";

std::string item_with_actions( const std::string &actions )
{
    return R"({"uid":1,"parent_uid":0,"area":"inventory","name":"rock","type":"rock",)"
           R"("category":"","count":1,"weight":0,"volume":0,"length":0,"favorite":false,)"
           R"("worn":false,"wielded":false,"container":false,"sealed":false,)"
           R"("actions":[)" + actions + "]}";
}

std::string action_with_choices( const std::string &choices )
{
    return R"({"action_id":"wield","label":"Wield","available":true,"reason":"",)"
           R"("required_choices":)" + choices + "}";
}

std::string plan_body( const std::string &steps )
{
    return R"({"t":"inventory_plan","rev":1,"steps":[)" + steps + "]}";
}

const std::string minimal_step =
    R"({"step_id":1,"action":"transfer","item_uid":1,"source":"inventory",)"
    R"("destination":"worn","quantity":1,"choices":{},"label":"rock"})";

std::string snapshot_plan_row( const std::string &label, const std::string &reason )
{
    return R"({"step_id":1,"action":"transfer","item_uid":1,"source":"inventory",)"
           R"("destination":"worn","quantity":1,"label":")" + label +
           R"(","status":"queued","reason":")" + reason + R"("})";
}

} // namespace

TEST_CASE( "mp_inventory_snapshot_roundtrip", "[mp][inventory]" )
{
    mp_control sent;
    sent.kind = mp_control_kind::inventory_snapshot;
    mp_inventory_snapshot &snap = sent.inventory_snapshot;
    snap.rev = 17;
    snap.x = 97;
    snap.y = 51;
    snap.z = 0;
    snap.moves = 100;
    snap.carried_weight = 2400;
    snap.carried_volume = 1500;

    mp_inventory_area area;
    area.id = "vehicle:v1:3";
    area.label = "trunk";
    area.x = 97;
    area.y = 51;
    area.z = 0;
    area.in_vehicle = true;
    area.part = 3;
    area.container = 0;
    area.weight = 2400;
    area.volume = 1500;
    snap.areas = { area };

    mp_inventory_item item;
    item.uid = 42;
    item.parent_uid = 41;
    item.area = "inventory";
    item.name = "rock";
    item.type = "rock";
    item.category = "weapons";
    item.count = 2;
    item.weight = 1200;
    item.volume = 250;
    item.length = 30;
    item.favorite = true;
    item.container = true;
    item.actions = { inventory_test_action() };
    snap.items = { item };

    mp_inventory_plan_row row;
    row.step_id = 3;
    row.action = "unload";
    row.item_uid = 42;
    row.source = "inventory";
    row.destination = "map:97:51:0";
    row.quantity = 1;
    row.label = "rock";
    row.status = "skipped";
    row.reason = "destination full";
    snap.plan = { row };

    mp_control got;
    REQUIRE( mp_control_from_json( mp_control_to_json( sent ), got ) );
    CHECK( got.kind == mp_control_kind::inventory_snapshot );
    CHECK( got.inventory_snapshot.rev == 17 );
    CHECK( got.inventory_snapshot.x == 97 );
    CHECK( got.inventory_snapshot.moves == 100 );
    CHECK( got.inventory_snapshot.carried_weight == 2400 );
    CHECK( got.inventory_snapshot.carried_volume == 1500 );

    REQUIRE( got.inventory_snapshot.areas.size() == 1 );
    const mp_inventory_area &got_area = got.inventory_snapshot.areas[0];
    CHECK( got_area.id == "vehicle:v1:3" );
    CHECK( got_area.label == "trunk" );
    CHECK( got_area.in_vehicle );
    CHECK( got_area.part == 3 );
    CHECK( got_area.weight == 2400 );
    CHECK( got_area.volume == 1500 );

    REQUIRE( got.inventory_snapshot.items.size() == 1 );
    const mp_inventory_item &got_item = got.inventory_snapshot.items[0];
    CHECK( got_item.uid == 42 );
    CHECK( got_item.parent_uid == 41 );
    CHECK( got_item.area == "inventory" );
    CHECK( got_item.name == "rock" );
    CHECK( got_item.type == "rock" );
    CHECK( got_item.category == "weapons" );
    CHECK( got_item.count == 2 );
    CHECK( got_item.weight == 1200 );
    CHECK( got_item.volume == 250 );
    CHECK( got_item.length == 30 );
    CHECK( got_item.favorite );
    CHECK( got_item.container );
    CHECK_FALSE( got_item.sealed );

    REQUIRE( got_item.actions.size() == 1 );
    const mp_inventory_action &got_action = got_item.actions[0];
    CHECK( got_action.action_id == "unload" );
    CHECK( got_action.label == "Unload" );
    CHECK_FALSE( got_action.available );
    CHECK( got_action.reason == "Unload which source?" );
    REQUIRE( got_action.required_choices.size() == 1 );
    CHECK( got_action.required_choices[0].name == "ammo" );
    CHECK( got_action.required_choices[0].item_options ==
           std::vector<int64_t> { 11, 12, -3 } );

    REQUIRE( got.inventory_snapshot.plan.size() == 1 );
    const mp_inventory_plan_row &got_row = got.inventory_snapshot.plan[0];
    CHECK( got_row.step_id == 3 );
    CHECK( got_row.action == "unload" );
    CHECK( got_row.item_uid == 42 );
    CHECK( got_row.source == "inventory" );
    CHECK( got_row.destination == "map:97:51:0" );
    CHECK( got_row.quantity == 1 );
    CHECK( got_row.label == "rock" );
    CHECK( got_row.status == "skipped" );
    CHECK( got_row.reason == "destination full" );
}

TEST_CASE( "mp_inventory_plan_roundtrip", "[mp][inventory]" )
{
    mp_control sent;
    sent.kind = mp_control_kind::inventory_plan;
    sent.inventory_plan.rev = 9;

    mp_inventory_step first;
    first.step_id = 1;
    first.action = "unload";
    first.item_uid = 9007199254740991LL;
    first.source = "inventory";
    first.destination = "container:42";
    first.quantity = 3;
    first.label = "rock";
    first.choices.wear_instead_of_wield = true;
    first.choices.spill_contents = true;
    first.choices.confirm_favorites = true;
    first.choices.move_as_much = true;
    first.choices.thief = true;
    first.choices.ammo = 1234567890123LL;
    first.choices.action_id = "read";
    first.choices.action_params = "ammo:77";

    mp_inventory_step second;
    second.step_id = 2;
    second.action = "transfer";

    sent.inventory_plan.steps = { first, second };

    mp_control got;
    REQUIRE( mp_control_from_json( mp_control_to_json( sent ), got ) );
    CHECK( got.kind == mp_control_kind::inventory_plan );
    CHECK( got.inventory_plan.rev == 9 );
    REQUIRE( got.inventory_plan.steps.size() == 2 );

    const mp_inventory_step &a = got.inventory_plan.steps[0];
    CHECK( a.step_id == 1 );
    CHECK( a.action == "unload" );
    CHECK( a.item_uid == 9007199254740991LL );
    CHECK( a.source == "inventory" );
    CHECK( a.destination == "container:42" );
    CHECK( a.quantity == 3 );
    CHECK( a.label == "rock" );
    CHECK( a.choices.wear_instead_of_wield );
    CHECK( a.choices.spill_contents );
    CHECK( a.choices.confirm_favorites );
    CHECK( a.choices.move_as_much );
    CHECK( a.choices.thief );
    CHECK( a.choices.ammo == 1234567890123LL );
    CHECK( a.choices.action_id == "read" );
    CHECK( a.choices.action_params == "ammo:77" );

    const mp_inventory_step &b = got.inventory_plan.steps[1];
    CHECK( b.step_id == 2 );
    CHECK( b.action == "transfer" );
    CHECK( b.item_uid == 0 );
    CHECK_FALSE( b.choices.thief );
}

TEST_CASE( "mp_inventory_control_kinds_round_trip", "[mp][inventory]" )
{
    for( const mp_control_kind kind :
         { mp_control_kind::inventory_open, mp_control_kind::inventory_close,
           mp_control_kind::inventory_start, mp_control_kind::inventory_cancel } ) {
        mp_control sent;
        sent.kind = kind;
        mp_control got;
        REQUIRE( mp_control_from_json( mp_control_to_json( sent ), got ) );
        CHECK( got.kind == kind );
    }

    mp_control detail;
    detail.kind = mp_control_kind::inventory_detail;
    detail.inventory_detail.item_uid = 42;
    mp_control got_detail;
    REQUIRE( mp_control_from_json( mp_control_to_json( detail ), got_detail ) );
    CHECK( got_detail.kind == mp_control_kind::inventory_detail );
    CHECK( got_detail.inventory_detail.item_uid == 42 );

    mp_control reply;
    reply.kind = mp_control_kind::inventory_detail_reply;
    reply.inventory_detail_reply.rev = 7;
    reply.inventory_detail_reply.item_uid = 42;
    reply.inventory_detail_reply.name = "rock";
    reply.inventory_detail_reply.info = "A heavy rock.";
    reply.inventory_detail_reply.actions = { inventory_test_action() };
    mp_control got_reply;
    REQUIRE( mp_control_from_json( mp_control_to_json( reply ), got_reply ) );
    CHECK( got_reply.inventory_detail_reply.rev == 7 );
    CHECK( got_reply.inventory_detail_reply.item_uid == 42 );
    CHECK( got_reply.inventory_detail_reply.name == "rock" );
    CHECK( got_reply.inventory_detail_reply.info == "A heavy rock." );
    REQUIRE( got_reply.inventory_detail_reply.actions.size() == 1 );
    CHECK( got_reply.inventory_detail_reply.actions[0].required_choices[0].name == "ammo" );

    mp_control result;
    result.kind = mp_control_kind::inventory_result;
    result.inventory_result.rev = 8;
    result.inventory_result.step_id = 3;
    result.inventory_result.status = "skipped";
    result.inventory_result.reason = "no space";
    mp_control got_result;
    REQUIRE( mp_control_from_json( mp_control_to_json( result ), got_result ) );
    CHECK( got_result.inventory_result.rev == 8 );
    CHECK( got_result.inventory_result.step_id == 3 );
    CHECK( got_result.inventory_result.status == "skipped" );
    CHECK( got_result.inventory_result.reason == "no space" );
}

TEST_CASE( "mp_inventory_unknown_kind_is_refused", "[mp][inventory]" )
{
    mp_control got;
    CHECK_FALSE( mp_control_from_json( R"({"t":"inventory_nonsense"})", got ) );
}

TEST_CASE( "mp_inventory_body_versions_are_v1", "[mp][inventory]" )
{
    for( const mp_control_kind kind :
         { mp_control_kind::inventory_snapshot, mp_control_kind::inventory_detail_reply,
           mp_control_kind::inventory_result } ) {
        mp_control sent;
        sent.kind = kind;
        std::string body = mp_control_to_json( sent );
        REQUIRE( body.find( "\"v\":1" ) != std::string::npos );
        const size_t at = body.find( "\"v\":1" );
        body.replace( at, 5, "\"v\":2" );

        mp_control got;
        CHECK_FALSE( mp_control_from_json( body, got ) );
    }
}

TEST_CASE( "mp_inventory_malformed_plan_is_dropped_whole", "[mp][inventory]" )
{
    mp_control got;
    // No item_uid: a step without its item names nothing.
    CHECK_FALSE( mp_control_from_json(
                     R"({"t":"inventory_plan","rev":1,"steps":[{"step_id":1,)"
                     R"("action":"transfer","source":"inventory","destination":"worn",)"
                     R"("quantity":1,"choices":{},"label":"rock"}]})",
                     got ) );
    // No choices object: explicit answers are part of the step, never implied.
    CHECK_FALSE( mp_control_from_json(
                     R"({"t":"inventory_plan","rev":1,"steps":[{"step_id":1,)"
                     R"("action":"transfer","item_uid":1,"source":"inventory",)"
                     R"("destination":"worn","quantity":1,"label":"rock"}]})",
                     got ) );
    // One bad step fails the whole plan, even with good steps around it.
    CHECK_FALSE( mp_control_from_json(
                     plan_body( minimal_step + "," +
                                R"({"step_id":2,"action":"transfer","source":"worn"})" ),
                     got ) );
}

TEST_CASE( "mp_inventory_parser_bounds_drop_the_whole_body", "[mp][inventory]" )
{
    mp_control got;

    CHECK( mp_control_from_json( snapshot_body( repeat_join( minimal_area, 64 ), "", "" ),
                                 got ) );
    CHECK_FALSE( mp_control_from_json(
                     snapshot_body( repeat_join( minimal_area, 65 ), "", "" ), got ) );

    const std::string item = item_with_actions( "" );
    CHECK( mp_control_from_json( snapshot_body( "", repeat_join( item, 4096 ), "" ), got ) );
    CHECK_FALSE( mp_control_from_json(
                     snapshot_body( "", repeat_join( item, 4097 ), "" ), got ) );

    const std::string action =
        R"({"action_id":"wield","label":"Wield","available":true,"reason":"",)"
        R"("required_choices":[]})";
    CHECK( mp_control_from_json(
               snapshot_body( "", item_with_actions( repeat_join( action, 32 ) ), "" ), got ) );
    CHECK_FALSE( mp_control_from_json(
                     snapshot_body( "", item_with_actions( repeat_join( action, 33 ) ), "" ),
                     got ) );

    const std::string choice = R"({"name":"ammo","item_options":[]})";
    CHECK( mp_control_from_json(
               snapshot_body( "",
                              item_with_actions( action_with_choices(
                                      "[" + repeat_join( choice, 8 ) + "]" ) ),
                              "" ),
               got ) );
    CHECK_FALSE( mp_control_from_json(
                     snapshot_body( "",
                                    item_with_actions( action_with_choices(
                                            "[" + repeat_join( choice, 9 ) + "]" ) ),
                                    "" ),
                     got ) );

    CHECK( mp_control_from_json(
               snapshot_body( "",
                              item_with_actions( action_with_choices(
                                      R"([{"name":"ammo","item_options":[)" +
                                      repeat_join( "7", 64 ) + "]}]" ) ),
                              "" ),
               got ) );
    CHECK_FALSE( mp_control_from_json(
                     snapshot_body( "",
                                    item_with_actions( action_with_choices(
                                            R"([{"name":"ammo","item_options":[)" +
                                            repeat_join( "7", 65 ) + "]}]" ) ),
                                    "" ),
                     got ) );

    CHECK_FALSE( mp_control_from_json(
                     snapshot_body( "", "",
                                    snapshot_plan_row( std::string( 129, 'l' ), "" ) ),
                     got ) );
    CHECK_FALSE( mp_control_from_json(
                     snapshot_body( "", "",
                                    snapshot_plan_row( "rock", std::string( 257, 'r' ) ) ),
                     got ) );

    CHECK( mp_control_from_json( plan_body( repeat_join( minimal_step, 64 ) ), got ) );
    CHECK_FALSE( mp_control_from_json( plan_body( repeat_join( minimal_step, 65 ) ), got ) );

    const std::string detail_prefix =
        R"({"t":"inventory_detail_reply","v":1,"rev":1,"item_uid":1,"name":"rock",)"
        R"("info":")";
    CHECK( mp_control_from_json( detail_prefix + std::string( 4096, 'i' ) +
                                 R"(","actions":[]})", got ) );
    CHECK_FALSE( mp_control_from_json( detail_prefix + std::string( 4097, 'i' ) +
                                       R"(","actions":[]})", got ) );
}

TEST_CASE( "mp_inventory_caps_advertised", "[mp][inventory]" )
{
    CHECK( MP_CAP_INVENTORY == 8u );
    CHECK( ( MP_SERVER_CAPS & MP_CAP_INVENTORY ) != 0u );

    mp_control ack;
    ack.kind = mp_control_kind::hello_ack;
    ack.hello_ack.accepted = true;
    ack.hello_ack.caps = MP_SERVER_CAPS;

    mp_control got;
    REQUIRE( mp_control_from_json( mp_control_to_json( ack ), got ) );
    CHECK( ( got.hello_ack.caps & MP_CAP_INVENTORY ) != 0u );
}

TEST_CASE( "mp protocol ui control round trips", "[mp][protocol]" )
{
    mp_control msg;
    msg.kind = mp_control_kind::ui;
    msg.ui.menu = true;
    msg.ui.text = false;
    const std::string json = mp_control_to_json( msg );
    REQUIRE( json.find( "\"t\":\"ui\"" ) != std::string::npos );
    REQUIRE( json.find( "\"menu\":true" ) != std::string::npos );
    REQUIRE( json.find( "\"text\":false" ) != std::string::npos );

    mp_control back;
    REQUIRE( mp_control_from_json( json, back ) );
    CHECK( back.kind == mp_control_kind::ui );
    CHECK( back.ui.menu );
    CHECK_FALSE( back.ui.text );
}

TEST_CASE( "mp protocol wheel control round trips", "[mp][protocol]" )
{
    mp_control msg;
    msg.kind = mp_control_kind::wheel;
    msg.wheel.l[0] = "Craft";
    msg.wheel.l[7] = "None";
    msg.wheel.r[3] = "Inventory";
    const std::string json = mp_control_to_json( msg );
    mp_control back;
    REQUIRE( mp_control_from_json( json, back ) );
    CHECK( back.kind == mp_control_kind::wheel );
    CHECK( back.wheel.l[0] == "Craft" );
    CHECK( back.wheel.l[7] == "None" );
    CHECK( back.wheel.r[3] == "Inventory" );
    CHECK( back.wheel.l.size() == 8 );
}
#endif // MULTIPLAYER
