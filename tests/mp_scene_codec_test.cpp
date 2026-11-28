#include "cata_catch.h"

#if defined(MULTIPLAYER)

#include <cstdint>
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "get_version.h"
#include "mp/mp_cell.h"
#include "mp/mp_scene.h"
#include "mp/mp_scene_codec.h"
#include "mp/mp_screen_codec.h"

#include "mp_fixture_io.h"

namespace
{

// Field-by-field comparisons. The model has no equality operators on purpose:
// a defaulted one would need a manual field list anyway in C++17, and the codec
// is the part that must prove every field survives the wire.

bool same( const mp_scene_rect &a, const mp_scene_rect &b )
{
    return std::tie( a.x, a.y, a.w, a.h, a.role ) ==
           std::tie( b.x, b.y, b.w, b.h, b.role );
}

bool same( const mp_scene_vehicle &a, const mp_scene_vehicle &b )
{
    return std::tie( a.veh_id, a.heading ) == std::tie( b.veh_id, b.heading );
}

bool same( const mp_scene_point_id &a, const mp_scene_point_id &b )
{
    return std::tie( a.x, a.y, a.id_idx ) == std::tie( b.x, b.y, b.id_idx );
}

bool same( const mp_scene_point_id_aux &a, const mp_scene_point_id_aux &b )
{
    return std::tie( a.x, a.y, a.id_idx, a.aux ) ==
           std::tie( b.x, b.y, b.id_idx, b.aux );
}

bool same( const mp_scene_vpart &a, const mp_scene_vpart &b )
{
    return std::tie( a.x, a.y, a.id_idx, a.part_index, a.veh_id, a.dir ) ==
           std::tie( b.x, b.y, b.id_idx, b.part_index, b.veh_id, b.dir );
}

bool same( const mp_scene_creature &a, const mp_scene_creature &b )
{
    return std::tie( a.x, a.y, a.z_rel, a.id_idx, a.size_hint, a.flags ) ==
           std::tie( b.x, b.y, b.z_rel, b.id_idx, b.size_hint, b.flags );
}

bool same( const mp_scene_worn_item &a, const mp_scene_worn_item &b )
{
    return std::tie( a.creature_idx, a.id_idx ) == std::tie( b.creature_idx, b.id_idx );
}

bool same( const mp_scene_terrain_run &a, const mp_scene_terrain_run &b )
{
    return std::tie( a.repeat, a.terrain_idx, a.flags, a.lit ) ==
           std::tie( b.repeat, b.terrain_idx, b.flags, b.lit );
}

template <typename T>
bool same_vec( const std::vector<T> &a, const std::vector<T> &b,
               bool ( *eq )( const T &, const T & ) )
{
    if( a.size() != b.size() ) {
        return false;
    }
    for( size_t i = 0; i < a.size(); ++i ) {
        if( !eq( a[i], b[i] ) ) {
            return false;
        }
    }
    return true;
}

bool same( const mp_scene_level &a, const mp_scene_level &b )
{
    return a.z_rel == b.z_rel &&
           same_vec( a.terrain, b.terrain, same ) &&
           same_vec( a.furniture, b.furniture, same ) &&
           same_vec( a.items, b.items, same ) &&
           same_vec( a.fields, b.fields, same ) &&
           same_vec( a.vparts, b.vparts, same ) &&
           same_vec( a.traps, b.traps, same ) &&
           same_vec( a.constructions, b.constructions, same ) &&
           same_vec( a.graffiti, b.graffiti, same ) &&
           same_vec( a.creatures, b.creatures, same ) &&
           same_vec( a.worn, b.worn, same );
}

// A scene that exercises every block of the wire format at least once.
mp_scene fixture_full_scene()
{
    mp_scene s;
    s.body_version = MP_SCENE_BODY_VERSION;
    s.frame_seq = 4242;
    s.tiles_w = 8;
    s.tiles_h = 4;
    s.view_dx = -4;
    s.view_dy = -2;
    // The avatar may sit outside the rect while the player looks around.
    s.avatar_dx = 9;
    s.avatar_dy = 2;
    s.ui_x = 0;
    s.ui_y = 0;
    s.ui_w = 8;
    s.ui_h = 4;

    s.masks.push_back( { 0, 0, 5, 3, 0 } );
    s.masks.push_back( { 5, 0, 3, 1, 1 } );

    s.vehicles.push_back( { 5, 0x8000 } );

    s.ids = { "", "t_floor", "t_wall", "f_bench", "mon_zombie", "item_rock",
              "field_blood", "vpart_cart", "avatar", "longshirt", "pants", "hat_ball" };

    mp_scene_level ground;
    ground.z_rel = 0;
    // 2 + 20 + 10 cells: the same terrain twice in one run, and a neighbouring
    // run that only differs by flags and light.
    ground.terrain = { { 2, 1, 3, 4 }, { 20, 2, 2, 2 }, { 10, 1, 0, 1 } };
    ground.furniture = { { 1, 1, 3 }, { 6, 3, 3 } };
    ground.items = { { 2, 2, 5, 7 } };
    ground.fields = { { 4, 1, 6, 9 } };
    ground.vparts = { { 3, 3, 7, 2, 5, -3 } };
    ground.traps = { { 0, 3, 1 } };
    ground.constructions = { { 5, 2, 2, 62 } };
    ground.graffiti = { { 7, 3, 1 } };
    ground.creatures = { { 4, 2, 0, 8, 150, 1 },
        // A marker_only creature one level above the player.
        { 5, 1, 1, 4, 0, 0x04 } };
    // Equipment for the local avatar, outermost first. The co-op-owner wire
    // case is covered by dedicated codec and decoder tests.
    ground.worn = { { 0, 9 }, { 0, 10 }, { 0, 11 } };

    mp_scene_level below;
    below.z_rel = -1;
    below.terrain = { { 32, 2, 1, 0 } };
    below.creatures = { { 4, 2, -1, 4, 0, 0x0A } };

    s.levels = { ground, below };
    return s;
}

// The smallest scene the decoder accepts: one cell, the mandatory empty
// dictionary entry, one terrain run, no masks, vehicles, overlay entries or
// worn entries. Encoded it is 60 bytes on the wire.
mp_scene fixture_minimal_scene()
{
    mp_scene s;
    s.tiles_w = 1;
    s.tiles_h = 1;
    s.ids = { "" };
    mp_scene_level level;
    level.terrain = { { 1, 0, 0, 0 } };
    s.levels = { level };
    return s;
}

// Wire-building helpers for the hand-written minimal body below. Keeping the
// malformed-body fixtures independent of mp_scene_encode means an encoder bug
// cannot hide behind them.
void put_u8( std::vector<uint8_t> &out, const uint8_t value )
{
    out.push_back( value );
}

void put_u16( std::vector<uint8_t> &out, const uint16_t value )
{
    out.push_back( static_cast<uint8_t>( ( value >> 8 ) & 0xFF ) );
    out.push_back( static_cast<uint8_t>( value & 0xFF ) );
}

void put_i16( std::vector<uint8_t> &out, const int16_t value )
{
    put_u16( out, static_cast<uint16_t>( value ) );
}

void put_u32( std::vector<uint8_t> &out, const uint32_t value )
{
    out.push_back( static_cast<uint8_t>( ( value >> 24 ) & 0xFF ) );
    out.push_back( static_cast<uint8_t>( ( value >> 16 ) & 0xFF ) );
    out.push_back( static_cast<uint8_t>( ( value >> 8 ) & 0xFF ) );
    out.push_back( static_cast<uint8_t>( value & 0xFF ) );
}

void put_id( std::vector<uint8_t> &out, const std::string &text )
{
    put_u16( out, static_cast<uint16_t>( text.size() ) );
    out.insert( out.end(), text.begin(), text.end() );
}

// A complete, valid body: 2x2 tiles, two dictionary entries, one entry in
// every layer block. `bytes` is what a correct encoder would produce for the
// corresponding scene; the offsets record the fields the rejection tests
// corrupt in place.
struct minimal_body {
    std::vector<uint8_t> bytes;
    size_t tiles_w = 0;
    size_t tiles_h = 0;
    size_t id_count = 0;
    size_t first_id_len = 0;
    size_t mask_role = 0;
    size_t z_count = 0;
    size_t level_z_rel = 0;
    size_t terrain_repeat = 0;
    size_t furniture_x = 0;
    size_t furniture_id_idx = 0;
    size_t creature_z_rel = 0;
    size_t creature_id_idx = 0;
    size_t creature_flags = 0;
    size_t worn_count = 0;
    size_t worn_creature_idx = 0;
    size_t worn_id_idx = 0;
};

minimal_body make_minimal_body()
{
    minimal_body f;
    std::vector<uint8_t> &b = f.bytes;

    put_u8( b, MP_SCENE_BODY_VERSION );
    put_u32( b, 9 );
    f.tiles_w = b.size();
    put_u16( b, 2 );            // tiles_w
    f.tiles_h = b.size();
    put_u16( b, 2 );            // tiles_h
    put_i16( b, -1 );           // view_dx
    put_i16( b, -1 );           // view_dy
    put_i16( b, 0 );            // avatar_dx
    put_i16( b, 1 );            // avatar_dy
    put_u16( b, 1 );            // ui_x
    put_u16( b, 2 );            // ui_y
    put_u16( b, 3 );            // ui_w
    put_u16( b, 4 );            // ui_h

    put_u8( b, 1 );             // mask_count
    put_u16( b, 1 );            // x
    put_u16( b, 2 );            // y
    put_u16( b, 3 );            // w
    put_u16( b, 4 );            // h
    f.mask_role = b.size();
    put_u8( b, 0 );             // role: text over 3D

    put_u16( b, 1 );            // veh_count
    put_u16( b, 5 );            // veh_id
    put_u16( b, 0x8000 );       // heading

    f.id_count = b.size();
    put_u16( b, 4 );            // id_count
    f.first_id_len = b.size();
    put_id( b, "" );
    put_id( b, "t_floor" );
    put_id( b, "avatar" );
    put_id( b, "longshirt" );

    f.z_count = b.size();
    put_u8( b, 1 );             // z_count
    f.level_z_rel = b.size();
    put_u8( b, 0 );             // z_rel, as int8_t

    put_u16( b, 1 );            // terrain run count
    f.terrain_repeat = b.size();
    put_u16( b, 4 );            // repeat
    put_u16( b, 1 );            // terrain_idx
    put_u8( b, 3 );             // flags: visible | memorized
    put_u8( b, 4 );             // lit

    put_u16( b, 1 );            // furniture count
    f.furniture_x = b.size();
    put_u16( b, 1 );            // x
    put_u16( b, 1 );            // y
    f.furniture_id_idx = b.size();
    put_u16( b, 1 );            // id_idx

    put_u16( b, 1 );            // items count
    put_u16( b, 0 );            // x
    put_u16( b, 1 );            // y
    put_u16( b, 1 );            // id_idx
    put_u8( b, 3 );             // stack_size

    put_u16( b, 1 );            // fields count
    put_u16( b, 0 );            // x
    put_u16( b, 1 );            // y
    put_u16( b, 1 );            // id_idx
    put_u8( b, 2 );             // intensity

    put_u16( b, 1 );            // vparts count
    put_u16( b, 1 );            // x
    put_u16( b, 0 );            // y
    put_u16( b, 1 );            // id_idx
    put_u16( b, 2 );            // part_index
    put_u16( b, 5 );            // veh_id
    put_u8( b, 7 );             // dir

    put_u16( b, 1 );            // traps count
    put_u16( b, 0 );            // x
    put_u16( b, 0 );            // y
    put_u16( b, 1 );            // id_idx

    put_u16( b, 1 );            // constructions count
    put_u16( b, 1 );            // x
    put_u16( b, 1 );            // y
    put_u16( b, 1 );            // id_idx
    put_u8( b, 50 );            // percent

    put_u16( b, 1 );            // graffiti count
    put_u16( b, 0 );            // x
    put_u16( b, 1 );            // y
    put_u16( b, 1 );            // text_idx

    put_u16( b, 1 );            // creatures count
    put_u16( b, 1 );            // x
    put_u16( b, 1 );            // y
    f.creature_z_rel = b.size();
    put_i16( b, 0 );            // z_rel
    f.creature_id_idx = b.size();
    put_u16( b, 2 );            // id_idx: avatar
    put_u8( b, 2 );             // size_hint
    f.creature_flags = b.size();
    put_u8( b, 1 );             // flags: is_you

    f.worn_count = b.size();
    put_u16( b, 1 );            // worn count
    f.worn_creature_idx = b.size();
    put_u16( b, 0 );            // creature_idx
    f.worn_id_idx = b.size();
    put_u16( b, 3 );            // id_idx: longshirt

    return f;
}

std::vector<uint8_t> with_u8( const std::vector<uint8_t> &body, const size_t at,
                              const uint8_t value )
{
    std::vector<uint8_t> copy = body;
    copy[at] = value;
    return copy;
}

std::vector<uint8_t> with_u16( const std::vector<uint8_t> &body, const size_t at,
                               const uint16_t value )
{
    std::vector<uint8_t> copy = body;
    copy[at] = static_cast<uint8_t>( ( value >> 8 ) & 0xFF );
    copy[at + 1] = static_cast<uint8_t>( value & 0xFF );
    return copy;
}

// A destination scene with content, to prove a rejected body changes nothing.
mp_scene populated_destination()
{
    mp_scene s;
    s.body_version = MP_SCENE_BODY_VERSION;
    s.frame_seq = 77;
    s.tiles_w = 1;
    s.tiles_h = 1;
    s.ui_w = 1;
    s.ui_h = 1;
    s.ids = { "" };
    mp_scene_level level;
    level.terrain = { { 1, 0, 0, 0 } };
    s.levels = { level };
    return s;
}

// Every body the decoder must reject, paired with the fixture file name the
// client can use to reproduce the rejection. The names are part of the wire
// fixture contract, so they are stable and never derived from the message.
std::vector<std::pair<std::string, std::vector<uint8_t>>> fixture_bad_bodies()
{
    const minimal_body fixture = make_minimal_body();
    const std::vector<uint8_t> &valid = fixture.bytes;

    std::vector<std::pair<std::string, std::vector<uint8_t>>> bad;
    bad.emplace_back( "bad_empty.bin", std::vector<uint8_t> {} );
    for( size_t n = 0; n < valid.size(); ++n ) {
        bad.emplace_back( "bad_trunc_" + std::to_string( n ) + ".bin",
                          std::vector<uint8_t>( valid.begin(), valid.begin() + n ) );
    }
    bad.emplace_back( "bad_body_version_0.bin", with_u8( valid, 0, 0 ) );
    bad.emplace_back( "bad_body_version_1.bin", with_u8( valid, 0, 1 ) );
    bad.emplace_back( "bad_tiles_w_0.bin", with_u16( valid, fixture.tiles_w, 0 ) );
    bad.emplace_back( "bad_tiles_h_0.bin", with_u16( valid, fixture.tiles_h, 0 ) );
    bad.emplace_back( "bad_id_count_0.bin", with_u16( valid, fixture.id_count, 0 ) );
    // Index 0 carrying a name, not the empty id the contract requires.
    std::vector<uint8_t> named_first_id(
        valid.begin(), valid.begin() + fixture.first_id_len );
    put_u16( named_first_id, 1 );
    named_first_id.push_back( 'x' );
    named_first_id.insert( named_first_id.end(),
                           valid.begin() + fixture.first_id_len + 2, valid.end() );
    bad.emplace_back( "bad_id0_nonempty.bin", named_first_id );
    bad.emplace_back( "bad_z_count_11.bin", with_u8( valid, fixture.z_count, 11 ) );
    bad.emplace_back( "bad_coverage_short.bin",
                      with_u16( valid, fixture.terrain_repeat, 3 ) );
    bad.emplace_back( "bad_repeat_0.bin", with_u16( valid, fixture.terrain_repeat, 0 ) );
    bad.emplace_back( "bad_mask_role_2.bin", with_u8( valid, fixture.mask_role, 2 ) );
    bad.emplace_back( "bad_level_z_rel_m1.bin",
                      with_u8( valid, fixture.level_z_rel, 0xFF ) );
    std::vector<uint8_t> trailing = valid;
    trailing.push_back( 0 );
    bad.emplace_back( "bad_trailing.bin", trailing );
    // Out-of-range coordinates and indices, asserted by
    // mp_scene_decoder_rejects_out_of_range_indices.
    bad.emplace_back( "bad_id_idx_oob.bin",
                      with_u16( valid, fixture.furniture_id_idx, 4 ) );
    bad.emplace_back( "bad_tile_x_oob.bin", with_u16( valid, fixture.furniture_x, 2 ) );
    bad.emplace_back( "bad_creature_z_rel.bin",
                      with_u16( valid, fixture.creature_z_rel, 0xFFF5 ) );
    // Worn entries are as strict as every other block: both indices must name
    // real entries, the owner must be a non-marker avatar on its own level,
    // and the declared count must fit the bytes left.
    bad.emplace_back( "bad_worn_creature_idx.bin",
                      with_u16( valid, fixture.worn_creature_idx, 1 ) );
    bad.emplace_back( "bad_worn_id_idx.bin",
                      with_u16( valid, fixture.worn_id_idx, 4 ) );
    bad.emplace_back( "bad_worn_owner_nonavatar.bin",
                      with_u16( valid, fixture.creature_id_idx, 1 ) );
    bad.emplace_back( "bad_worn_owner_marker.bin",
                      with_u8( valid, fixture.creature_flags, 0x05 ) );
    // A non-marker body one level above is still not a valid equipment owner.
    bad.emplace_back( "bad_worn_owner_zrel.bin",
                      with_u16( valid, fixture.creature_z_rel, 1 ) );
    bad.emplace_back( "bad_worn_truncated.bin",
                      with_u16( valid, fixture.worn_count, 2 ) );
    return bad;
}

mp_cell fixture_cell( const std::string &ch, const uint8_t fg, const uint8_t bg )
{
    mp_cell c;
    c.ch = ch;
    c.fg = fg;
    c.bg = bg;
    return c;
}

} // namespace

TEST_CASE( "mp_scene_codec_round_trips_every_block", "[mp]" )
{
    const mp_scene scene = fixture_full_scene();

    mp_scene decoded;
    REQUIRE( mp_scene_apply( decoded, mp_scene_encode( scene ) ) );

    CHECK( decoded.body_version == scene.body_version );
    CHECK( decoded.frame_seq == scene.frame_seq );
    CHECK( decoded.tiles_w == scene.tiles_w );
    CHECK( decoded.tiles_h == scene.tiles_h );
    CHECK( decoded.view_dx == scene.view_dx );
    CHECK( decoded.view_dy == scene.view_dy );
    CHECK( decoded.avatar_dx == scene.avatar_dx );
    CHECK( decoded.avatar_dy == scene.avatar_dy );
    CHECK( decoded.ui_x == scene.ui_x );
    CHECK( decoded.ui_y == scene.ui_y );
    CHECK( decoded.ui_w == scene.ui_w );
    CHECK( decoded.ui_h == scene.ui_h );
    REQUIRE( decoded.masks.size() == scene.masks.size() );
    CHECK( same_vec( decoded.masks, scene.masks, same ) );
    REQUIRE( decoded.vehicles.size() == scene.vehicles.size() );
    CHECK( same_vec( decoded.vehicles, scene.vehicles, same ) );
    CHECK( decoded.ids == scene.ids );
    REQUIRE( decoded.levels.size() == scene.levels.size() );
    for( size_t i = 0; i < scene.levels.size(); ++i ) {
        CHECK( same( decoded.levels[i], scene.levels[i] ) );
    }

    // An above-player marker lives in the player's level with z_rel +1; the
    // decoder must not reject the whole frame because of it.
    REQUIRE( decoded.levels[0].creatures.size() == 2 );
    CHECK( decoded.levels[0].creatures[1].z_rel == 1 );
    CHECK( decoded.levels[0].creatures[1].flags == 0x04 );
    // Equipment survives the wire and keeps its owner indices.
    REQUIRE( decoded.levels[0].worn.size() == 3 );
    CHECK( same( decoded.levels[0].worn[0], mp_scene_worn_item{ 0, 9 } ) );
    CHECK( same( decoded.levels[0].worn[1], mp_scene_worn_item{ 0, 10 } ) );
    CHECK( same( decoded.levels[0].worn[2], mp_scene_worn_item{ 0, 11 } ) );
    CHECK( decoded.levels[1].worn.empty() );

    // The encoder, not the decoder, is what turns equal neighbouring cells
    // into one run. A scene whose terrain vector still holds two adjacent
    // repeat-1 runs of the same cell must come back as one repeat-2 run.
    mp_scene split = fixture_full_scene();
    split.levels[0].terrain = { { 1, 1, 3, 4 }, { 1, 1, 3, 4 }, { 30, 2, 2, 2 } };
    mp_scene merged;
    REQUIRE( mp_scene_apply( merged, mp_scene_encode( split ) ) );
    REQUIRE( merged.levels[0].terrain.size() == 2 );
    CHECK( merged.levels[0].terrain[0].repeat == 2 );
    CHECK( merged.levels[0].terrain[0].terrain_idx ==
           split.levels[0].terrain[0].terrain_idx );

    // A scene that never interned anything still has to encode dictionary
    // entry 0, or the first id_idx on the wire would have nothing to name.
    mp_scene bare = fixture_minimal_scene();
    mp_scene bare_decoded;
    REQUIRE( mp_scene_apply( bare_decoded, mp_scene_encode( bare ) ) );
    REQUIRE( bare_decoded.ids.size() == 1 );
    CHECK( bare_decoded.ids[0].empty() );
}

TEST_CASE( "mp_scene_decoder_rejects_malformed_bodies", "[mp]" )
{
    const minimal_body fixture = make_minimal_body();

    // The hand-written fixture must be a body the decoder accepts before any
    // of the corruptions below can mean anything.
    mp_scene accepted;
    REQUIRE( mp_scene_apply( accepted, fixture.bytes ) );

    mp_scene dest = populated_destination();
    const std::vector<uint8_t> before = mp_scene_encode( dest );
    for( const std::pair<std::string, std::vector<uint8_t>> &entry :
         fixture_bad_bodies() ) {
        INFO( entry.first );
        CHECK_FALSE( mp_scene_apply( dest, entry.second ) );
        CHECK( mp_scene_encode( dest ) == before );
    }
}

TEST_CASE( "mp_scene_decoder_rejects_out_of_range_indices", "[mp]" )
{
    const minimal_body fixture = make_minimal_body();
    const std::vector<uint8_t> &valid = fixture.bytes;

    mp_scene dest = populated_destination();
    const std::vector<uint8_t> before = mp_scene_encode( dest );

    // The fixture carries exactly four ids, so 4 == ids.size() is the first
    // out-of-range value.
    const std::vector<uint8_t> bad_id_idx =
        with_u16( valid, fixture.furniture_id_idx, 4 );
    const std::vector<uint8_t> bad_x = with_u16( valid, fixture.furniture_x, 2 );
    const std::vector<uint8_t> bad_z = with_u16( valid, fixture.creature_z_rel, 0xFFF5 );

    CHECK_FALSE( mp_scene_apply( dest, bad_id_idx ) );
    CHECK_FALSE( mp_scene_apply( dest, bad_x ) );
    CHECK_FALSE( mp_scene_apply( dest, bad_z ) );
    CHECK( mp_scene_encode( dest ) == before );
}

// A two-player level whose worn section can be filled to either cap. Both
// bodies are avatars on the player's own level; the second is a co-op slot.
namespace
{
mp_scene two_player_worn_scene()
{
    mp_scene s;
    s.tiles_w = 2;
    s.tiles_h = 1;
    s.ui_w = 2;
    s.ui_h = 1;
    s.ids = { "", "avatar", "longshirt", "pants" };
    mp_scene_level level;
    level.terrain = { { 2, 0, 0, 0 } };
    level.creatures = { { 0, 0, 0, 1, 0, 0x1 }, { 1, 0, 0, 1, 0, 0x2 } };
    s.levels = { level };
    return s;
}
} // namespace

TEST_CASE( "mp_scene_codec_accepts_two_capped_worn_owners", "[mp]" )
{
    mp_scene scene = two_player_worn_scene();
    for( int i = 0; i < static_cast<int>( MP_SCENE_MAX_WORN_PER_CREATURE ); ++i ) {
        scene.levels[0].worn.push_back( mp_scene_worn_item{ 0, 2 } );
        scene.levels[0].worn.push_back( mp_scene_worn_item{ 1, 3 } );
    }

    mp_scene decoded;
    REQUIRE( mp_scene_apply( decoded, mp_scene_encode( scene ) ) );
    REQUIRE( decoded.levels.size() == 1 );
    REQUIRE( decoded.levels[0].worn.size() ==
             2 * static_cast<size_t>( MP_SCENE_MAX_WORN_PER_CREATURE ) );
    CHECK( same_vec( decoded.levels[0].worn, scene.levels[0].worn, same ) );

    // 33 entries on one owner is over the cap even when the section count
    // itself is still small. The destination must not change.
    mp_scene over = two_player_worn_scene();
    for( int i = 0; i <= static_cast<int>( MP_SCENE_MAX_WORN_PER_CREATURE ); ++i ) {
        over.levels[0].worn.push_back( mp_scene_worn_item{ 0, 2 } );
    }
    over.levels[0].worn.push_back( mp_scene_worn_item{ 1, 3 } );

    mp_scene dest = populated_destination();
    const std::vector<uint8_t> before = mp_scene_encode( dest );
    CHECK_FALSE( mp_scene_apply( dest, mp_scene_encode( over ) ) );
    CHECK( mp_scene_encode( dest ) == before );
}

TEST_CASE( "mp_scene_body_hash_covers_equipment", "[mp]" )
{
    mp_scene scene = two_player_worn_scene();
    scene.levels[0].worn = { { 0, 2 } };
    const uint64_t shirt_hash = mp_scene_body_hash( mp_scene_encode( scene ) );

    // Same dictionary and same owner, different garment: only one wire field
    // changes, so this pins the equipment section as part of the body hash.
    scene.levels[0].worn = { { 0, 3 } };
    const uint64_t pants_hash = mp_scene_body_hash( mp_scene_encode( scene ) );
    CHECK( pants_hash != shirt_hash );

    // And an unchanged outfit hashes identically.
    scene.levels[0].worn = { { 0, 2 } };
    CHECK( mp_scene_body_hash( mp_scene_encode( scene ) ) == shirt_hash );
}

TEST_CASE( "mp_codec_fixtures_export_when_requested", "[mp]" )
{
    const std::optional<std::filesystem::path> dir = mp_fixture_dir();
    if( !dir ) {
        return; // opt-in generator: a normal run stays silent
    }
    std::filesystem::create_directories( *dir );
    // A renamed rejection case would otherwise leave an old body behind that
    // the client still tests. The directory is test-owned and generated.
    for( const std::filesystem::directory_entry &entry :
         std::filesystem::directory_iterator( *dir ) ) {
        const std::string name = entry.path().filename().string();
        if( name.rfind( "bad_", 0 ) == 0 && entry.path().extension() == ".bin" ) {
            std::filesystem::remove( entry.path() );
        }
    }

    // Sorted by name so manifest.json is byte-identical across runs.
    std::map<std::string, size_t> sizes;
    const auto write = [&]( const std::string & name,
                            const std::vector<uint8_t> & bytes ) {
        mp_fixture_write( *dir, name, bytes );
        sizes[name] = bytes.size();
    };

    const std::vector<uint8_t> full_body = mp_scene_encode( fixture_full_scene() );
    mp_scene full_decoded;
    REQUIRE( mp_scene_apply( full_decoded, full_body ) );
    CHECK( full_decoded.levels.size() == 2 );
    REQUIRE( full_decoded.levels[0].worn.size() == 3 );
    CHECK( full_decoded.levels[0].worn[0].creature_idx == 0 );
    CHECK( full_decoded.levels[0].worn[2].creature_idx == 0 );
    write( "scene_full.bin", full_body );

    const std::vector<uint8_t> minimal = mp_scene_encode( fixture_minimal_scene() );
    // The minimal fixture must be the smallest body the decoder accepts, not
    // the richer corpus the corruption fixtures are derived from.
    REQUIRE( minimal.size() < make_minimal_body().bytes.size() );
    mp_scene minimal_decoded;
    REQUIRE( mp_scene_apply( minimal_decoded, minimal ) );
    CHECK( minimal_decoded.ids.size() == 1 );
    CHECK( minimal_decoded.masks.empty() );
    CHECK( minimal_decoded.vehicles.empty() );
    REQUIRE( minimal_decoded.levels.size() == 1 );
    REQUIRE( minimal_decoded.levels[0].terrain.size() == 1 );
    CHECK( minimal_decoded.levels[0].terrain[0].repeat == 1 );
    CHECK( minimal_decoded.levels[0].worn.empty() );
    write( "scene_minimal.bin", minimal );

    for( const std::pair<std::string, std::vector<uint8_t>> &entry :
         fixture_bad_bodies() ) {
        mp_scene rejected;
        INFO( entry.first );
        CHECK_FALSE( mp_scene_apply( rejected, entry.second ) );
        write( entry.first, entry.second );
    }

    // An 80x24 screen resized to the same size, which marks every row dirty:
    // mp_screen_encode then puts the whole screen on the wire as one update.
    mp_screen_grid screen( 80, 24 );
    screen.resize( 80, 24 );
    screen.set( 0, 0, fixture_cell( "A", 7, 0 ) );
    screen.set( 1, 0, fixture_cell( "B", 4, 0 ) );
    screen.set( 2, 0, fixture_cell( "\u0416", 2, 1 ) );
    screen.set( 4, 0, fixture_cell( "\u6f22", 6, 0 ) );
    // The second column of the wide glyph above, as curses records it.
    screen.set( 5, 0, fixture_cell( "", 6, 0 ) );
    screen.set( 0, 1, fixture_cell( "X", 237, 0 ) );
    screen.set( 79, 23, fixture_cell( "Z", 15, 0 ) );

    const std::vector<uint8_t> screen_body = mp_screen_encode( screen );
    mp_screen_grid screen_decoded( 80, 24 );
    REQUIRE( mp_screen_apply( screen_decoded, screen_body ) );
    CHECK( screen_decoded.at( 2, 0 ) == fixture_cell( "\u0416", 2, 1 ) );
    CHECK( screen_decoded.at( 4, 0 ) == fixture_cell( "\u6f22", 6, 0 ) );
    CHECK( screen_decoded.at( 5, 0 ) == fixture_cell( "", 6, 0 ) );
    CHECK( screen_decoded.at( 79, 23 ) == fixture_cell( "Z", 15, 0 ) );
    write( "screen_full.bin", screen_body );

    std::ostringstream manifest;
    manifest << "{\n";
    manifest << "  \"game_commit\": \"" << getVersionString() << "\",\n";
    manifest << "  \"body_version\": "
             << static_cast<int>( MP_SCENE_BODY_VERSION ) << ",\n";
    manifest << "  \"files\": {";
    bool first = true;
    for( const std::pair<const std::string, size_t> &entry : sizes ) {
        manifest << ( first ? "\n" : ",\n" );
        first = false;
        manifest << "    \"" << entry.first << "\": " << entry.second;
    }
    manifest << "\n  }\n}\n";
    const std::string text = manifest.str();
    mp_fixture_write( *dir, "manifest.json",
                      std::vector<uint8_t>( text.begin(), text.end() ) );
}

TEST_CASE( "mp_scene_encoder_truncates_masks_to_the_wire_limit", "[mp]" )
{
    mp_scene scene;
    scene.tiles_w = 16;
    scene.tiles_h = 16;
    scene.ui_w = 16;
    scene.ui_h = 16;
    scene.ids = { "" };
    mp_scene_level level;
    level.terrain = { { 256, 0, 0, 0 } };
    scene.levels = { level };
    for( int i = 0; i < 256; ++i ) {
        scene.masks.push_back( { static_cast<uint16_t>( i % 16 ),
                                 static_cast<uint16_t>( i / 16 ), 1, 1,
                                 static_cast<uint8_t>( i % 2 ) } );
    }

    const std::vector<uint8_t> body = mp_scene_encode( scene );
    mp_scene decoded;
    REQUIRE( mp_scene_apply( decoded, body ) );
    REQUIRE( decoded.masks.size() == 255 );
    CHECK( decoded.masks.size() == MP_SCENE_MAX_MASKS );
    for( size_t i = 0; i < decoded.masks.size(); ++i ) {
        CHECK( same( decoded.masks[i], scene.masks[i] ) );
    }
}

TEST_CASE( "mp_scene_body_hash_ignores_the_frame_prefix", "[mp]" )
{
    const mp_scene scene = fixture_full_scene();
    const std::vector<uint8_t> body = mp_scene_encode( scene );

    // Independent FNV-1a over the body from offset 5, so the test pins the
    // hash as well as the equality it is used for.
    uint64_t expected = 14695981039346656037ULL;
    for( size_t i = 5; i < body.size(); ++i ) {
        expected ^= static_cast<uint64_t>( body[i] );
        expected *= 1099511628211ULL;
    }
    CHECK( mp_scene_body_hash( body ) == expected );

    mp_scene reframed = scene;
    reframed.body_version = 1;
    reframed.frame_seq = scene.frame_seq + 1;
    const std::vector<uint8_t> reframed_body = mp_scene_encode( reframed );
    REQUIRE( reframed_body.size() == body.size() );
    REQUIRE( reframed_body[0] != body[0] );
    CHECK( mp_scene_body_hash( reframed_body ) == mp_scene_body_hash( body ) );

    mp_scene changed = scene;
    changed.levels[0].terrain[0].terrain_idx = 2;
    CHECK( mp_scene_body_hash( mp_scene_encode( changed ) ) != expected );
}

#endif // MULTIPLAYER
