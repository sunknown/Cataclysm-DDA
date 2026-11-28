#pragma once
#ifndef CATA_SRC_MP_MP_PROTOCOL_H
#define CATA_SRC_MP_MP_PROTOCOL_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "input_enums.h"

// Version of the wire protocol. Sent in the client's first message; a
// mismatch is refused with an explanation rather than tolerated, because the
// failure mode of a silent mismatch is a garbled screen.
constexpr int MP_PROTOCOL_VERSION = 6;

// Capability bits. A client asks for streams in its hello; the server answers
// with the set it can serve in the hello_ack, so a client never waits for a
// stream that will not come. Bits are independent.
constexpr uint32_t MP_CAP_SCENE = 1u;
constexpr uint32_t MP_CAP_LOG = 2u;
constexpr uint32_t MP_CAP_DESCRIBE = 4u;
// The native AIM inventory: structured snapshot, item detail, and a multi-round
// item plan. A client without it keeps the text `/` AIM.
constexpr uint32_t MP_CAP_INVENTORY = 8u;
// Everything this server can serve. Advertised in every hello_ack, accepted
// or refused, so a client never waits for a stream that will not come.
constexpr uint32_t MP_SERVER_CAPS =
    MP_CAP_SCENE | MP_CAP_LOG | MP_CAP_DESCRIBE | MP_CAP_INVENTORY;

// Every framed payload starts with one kind byte. Control traffic is JSON, so
// it can be read in a log by eye; screen traffic is the compact binary of
// mp_screen_codec, because it is the hot path.
enum class mp_msg_kind : uint8_t {
    control = 1,
    screen = 2,
    // A full 3D scene frame. Sent only to clients that negotiated `caps` bit0;
    // the server itself never receives one.
    scene = 3,
};

std::vector<uint8_t> mp_wrap( mp_msg_kind kind, const std::vector<uint8_t> &body );
bool mp_unwrap( const std::vector<uint8_t> &payload, mp_msg_kind &kind,
                std::vector<uint8_t> &body );

enum class mp_control_kind {
    hello,
    hello_ack,
    resize,
    input,
    cursor,
    bye,
    character_card,
    log,
    describe,
    plan,
    plan_cancel,
    plan_ready,
    plan_pass,
    party,
    phase,
    // Native AIM (capability MP_CAP_INVENTORY). Open/close/detail are
    // seat-local; plan/start/cancel are round controls the world owns.
    inventory_open,
    inventory_close,
    inventory_detail,
    inventory_plan,
    inventory_start,
    inventory_cancel,
    inventory_snapshot,
    inventory_detail_reply,
    inventory_result,
    // The seat's input context: a menu is on top, or a text prompt owns the
    // keyboard. Purely advisory to the client; input never depends on it.
    ui,
    // The sixteen sector labels of the seat's active input context, for the
    // pad's two rings. Display only; the action never depends on it.
    wheel,
};

struct mp_hello {
    int proto = 0;
    std::string name;
    // The save_id from the client's character card, empty when it has none.
    // The server looks the character up by it (Phase 3b), but only inside the
    // world the card was written in: see mp_card_save_id_in_world().
    std::string save_id;
    // The world that save_id belongs to, from the same card. A card is one per
    // server AND world, and the same address may serve another world whose
    // saves hold a character of the same name, so the save id alone is not
    // enough to say "this is you". Empty when the client has no card.
    std::string world;
    int width = 0;
    int height = 0;
    bool colors_256 = false;
    // Capability bits from MP_CAP_*; the client asks for the streams it can
    // draw. Absent means 0, so an old text client is served exactly as before.
    uint32_t caps = 0;
    // Requested encoded z-levels, 1..10. Absent means 10; the parser clamps out
    // of range requests rather than refusing the client.
    uint8_t z_levels = 10;
};

struct mp_hello_ack {
    bool accepted = false;
    std::string reason;
    // The capability bits the server will honour, from MP_SERVER_CAPS. Absent
    // from an older server means 0: the client must not expect any stream.
    uint32_t caps = 0;
};

struct mp_resize {
    int width = 0;
    int height = 0;
};

struct mp_cursor {
    int x = 0;
    int y = 0;
    bool visible = false;
};

// Server to client, sent the moment the character is established -- not at
// session end. The card does not change during play, and sending it early means
// it survives the server crashing.
struct mp_character_card_msg {
    std::string world_name;
    std::string save_id;
    std::string character_name;
};

// One styled run of a native log line. `color` is a palette index, the same
// byte the screen grid uses.
struct mp_log_run {
    std::string text;
    uint8_t color = 0;
};

// One visible sidebar log message, its runs in reading order.
struct mp_log_line {
    std::vector<mp_log_run> runs;
};

// The phase 4b-1 log snapshot. `ui` separates an in-game screen from join and
// character creation; the rect is a placement hint, zero when there is no
// source panel; `top` mirrors LOG_FLOW=new_top.
struct mp_log_msg {
    uint32_t seq = 0;
    bool ui = false;
    uint16_t x = 0;
    uint16_t y = 0;
    uint16_t w = 0;
    uint16_t h = 0;
    bool top = false;
    std::vector<mp_log_line> lines;
};

// Client to server: what is under a rectangle of the client's 3D screen. `w`
// bounds the answer's text width, so the server wraps exactly as the client
// will draw. This is a hover: the client sends it when the cursor rests.
struct mp_describe_request {
    uint32_t seq = 0;
    uint16_t x = 0;
    uint16_t y = 0;
    uint16_t w = 0;
};

// Server to client: the describe answer for request `seq`, rendered at `frame`
// (the scene frame the answer was computed from, so the client can discard an
// answer that outlived its world). Same run shape as the log, because both are
// drawn with the same palette and wrapping rules.
struct mp_describe_msg {
    uint32_t seq = 0;
    uint32_t frame = 0;
    uint16_t x = 0;
    uint16_t y = 0;
    uint16_t w = 0;
    std::vector<mp_log_line> lines;
};

// What a client intends to do this round. The plan is ephemeral: it lives in
// the round state on the server and is never saved. `cost` is the client's own
// estimate for its overlay only -- the server recomputes it and the client
// never decides what it can afford.
enum class mp_plan_kind : uint8_t {
    none,
    move,
    melee,
    ranged,
    use_item,
    interact,
    pass,
    // A multi-round native-AIM queue. It is committed through
    // mp_item_plan_start(); `mp_plan_cost` publishes the queue's estimate.
    items,
};

struct mp_plan_msg {
    // Client sequence number. The server stores it with the plan and never
    // sends it back: the party snapshot does not echo it (T7-C deferred that
    // deliberately), so the client's own bookkeeping is the only consumer.
    uint32_t seq = 0;
    mp_plan_kind kind = mp_plan_kind::none;
    int x = 0;
    int y = 0;
    int z = 0;
    int cost = 0;
    // Display label: the creature or item the plan names, empty for plain
    // movement.
    std::string label;
};

// One seat's public round state in the party snapshot. `moves` is the seat's
// current AP, `pcost` the server's cost of its plan (0 when it has none).
struct mp_party_seat {
    uint8_t slot = 0;
    int moves = 0;
    int speed = 0;
    bool ready = false;
    bool passed = false;
    bool connected = false;
    // Set while the seat is in a menu, so the client can draw the menu label
    // and forward raw keys instead of mapping them to plans.
    bool away = false;
    mp_plan_kind plan = mp_plan_kind::none;
    int px = 0;
    int py = 0;
    // The seat's own avatar bubble cell (`player_at( slot ).pos_bub()`), the
    // start of its route. Read without activating the seat; unlike the header's
    // `ax`/`ay` this is the same for every recipient.
    int sx = 0;
    int sy = 0;
    int pcost = 0;
    // The menu label while the seat is in one, empty otherwise.
    std::string menu;
    // The seat's character name, for the party panel.
    std::string name;
    // The last rejection text for this seat, empty when none: the client shows
    // it instead of guessing why a plan was refused.
    std::string error;
    // Why the seat can or cannot start an action, by name (see
    // mp_action_availability_name): mandatory, because a client that guessed
    // `available` would let a seat in recovery plan an action. Kept as a string
    // on the wire so an older peer's body cannot silently read as a default.
    std::string availability;
};

// Server to client: the whole party's round state, sent whenever it changes.
//
// A scene cell exists only in its sender's rect -- each seat's frame is
// centred on that seat's own avatar and window -- so a partner's plan cannot be
// placed by cell index. Every seat's `px`/`py` are absolute bubble tiles, and
// the header carries where the receiver's own character stands in that same
// frame: `you` is its slot, and `ax`/`ay` are the avatar's bubble cell
// (`g->player_at( slot ).pos_bub()`). The client's target cell is therefore
// `frame.AvatarDx + px - ax`, and the same for y: the view centre, the examine
// cursor and any scene origin are not part of the geometry. Each seat also
// carries its own avatar cell in `sx`/`sy`, converted the same way, so a route
// starts at its owner on every recipient rather than at the observer. When
// `anchor_known` is false the client must draw no ghost rather than read the
// anchor as cell (0,0). Each recipient gets its own body; the seats are shared.
struct mp_party_msg {
    uint8_t phase = 0;
    // The recipient's slot, or -1 when it has no context behind it.
    int8_t you = -1;
    // Whether `ax`/`ay` are this recipient's avatar cell, or merely 0.
    bool anchor_known = false;
    // The recipient avatar's bubble cell, when `anchor_known`.
    int ax = 0;
    int ay = 0;
    std::vector<mp_party_seat> seats;
};

// --- Native inventory wire types -----------------------------------------
//
// These are value-only and independent of aim_action.h/aim_snapshot.h: the
// resolver converts the snapshot and action schema field by field, so the
// protocol never learns about item_location or the UI. Item ids are JSON
// integers; a vehicle area id is an opaque string.
//
// Every server body (snapshot, detail reply, result) carries this version. A
// client that does not know it rejects the whole body, as it does for a scene
// body version.
constexpr int MP_INVENTORY_BODY_VERSION = 1;

// Both parsers -- this server's and the client's -- enforce these; a body
// over any limit is dropped whole, matching the log snapshot's trust
// boundary. A large inventory is not truncated into a partly valid model.
constexpr size_t MP_INVENTORY_MAX_AREAS = 64;
constexpr size_t MP_INVENTORY_MAX_ITEMS = 4096;
constexpr size_t MP_INVENTORY_MAX_ACTIONS = 32;
constexpr size_t MP_INVENTORY_MAX_CHOICES = 8;
constexpr size_t MP_INVENTORY_MAX_OPTIONS = 64;
constexpr size_t MP_INVENTORY_MAX_STEPS = 64;
// Area ids, names, labels, action ids, type ids and statuses.
constexpr size_t MP_INVENTORY_MAX_TEXT = 128;
// Skip and unavailability reasons.
constexpr size_t MP_INVENTORY_MAX_REASON = 256;
// The detail reply's item description text.
constexpr size_t MP_INVENTORY_MAX_INFO = 4096;

// One required choice for an item action: `name` names the step-choices field
// the client must send, `item_options` the item UIDs accepted for an
// item-selection choice (empty for a boolean).
struct mp_inventory_choice {
    std::string name;
    std::vector<int64_t> item_options;
};

// One action the server will accept for an item. Mirrors aim_action_entry, so
// the resolver is a field copy.
struct mp_inventory_action {
    std::string action_id;
    std::string label;
    bool available = false;
    std::string reason;
    std::vector<mp_inventory_choice> required_choices;
};

// One selectable source or destination. `id` is the opaque stable wire id
// ("inventory", "worn", "wielded", "map:<x>:<y>:<z>",
// "vehicle:<token>:<part>", "container:<uid>"). The token is never parsed as
// an engine vehicle id.
struct mp_inventory_area {
    std::string id;
    std::string label;
    int x = 0;
    int y = 0;
    int z = 0;
    bool in_vehicle = false;
    int part = -1;
    // Container item UID for "container:<uid>" areas, 0 otherwise.
    int64_t container = 0;
    int64_t weight = 0; // grams
    int64_t volume = 0; // ml
};

// One flat item row. Containers precede their contents; the client rebuilds
// depth from `parent_uid` (0 for a top-level row).
struct mp_inventory_item {
    int64_t uid = 0;
    int64_t parent_uid = 0;
    std::string area;
    std::string name;
    std::string type;
    std::string category;
    int count = 0;
    int64_t weight = 0; // grams
    int64_t volume = 0; // ml
    int64_t length = 0; // mm
    bool favorite = false;
    bool worn = false;
    bool wielded = false;
    bool container = false;
    bool sealed = false;
    std::vector<mp_inventory_action> actions;
};

// One plan step as the snapshot reports it. Mirrors aim_plan_row.
struct mp_inventory_plan_row {
    uint32_t step_id = 0;
    std::string action;
    int64_t item_uid = 0;
    std::string source;
    std::string destination;
    int quantity = 0;
    std::string label;
    std::string status; // queued, active, done or skipped
    std::string reason;
};

// Server to client: the whole reachable inventory for one seat.
struct mp_inventory_snapshot {
    uint32_t rev = 0;
    int x = 0;
    int y = 0;
    int z = 0;
    // The seat's available moves, for the footer.
    int moves = 0;
    int64_t carried_weight = 0; // grams
    int64_t carried_volume = 0; // ml
    std::vector<mp_inventory_area> areas;
    std::vector<mp_inventory_item> items;
    std::vector<mp_inventory_plan_row> plan;
};

// The explicit answers a plan step carries. Every boolean defaults false; the
// resolver never answers a prompt the step did not answer.
struct mp_inventory_choices {
    bool wear_instead_of_wield = false;
    bool spill_contents = false;
    bool confirm_favorites = false;
    bool move_as_much = false;
    bool thief = false;
    // Source item UID for an unload, never an ammo type.
    int64_t ammo = 0;
    std::string action_id;
    std::string action_params;
};

// One step of a client-submitted plan.
struct mp_inventory_step {
    uint32_t step_id = 0;
    std::string action;
    int64_t item_uid = 0;
    std::string source;
    std::string destination;
    int quantity = 0;
    mp_inventory_choices choices;
    std::string label;
};

// Client to server: replace the seat's queued step list while it is idle.
struct mp_inventory_plan {
    uint32_t rev = 0;
    std::vector<mp_inventory_step> steps;
};

// Client to server: ask for one item's detail text and action list. The seat
// records only the newest request; the world builds the reply under the baton.
struct mp_inventory_detail_request {
    int64_t item_uid = 0;
};

// Server to client: one item's detail text and action schema.
struct mp_inventory_detail {
    uint32_t rev = 0;
    int64_t item_uid = 0;
    std::string name;
    std::string info;
    std::vector<mp_inventory_action> actions;
};

// Server to client: one step's outcome. `reason` is the server's skip text; a
// client shows it and never synthesizes the log line.
struct mp_inventory_result {
    uint32_t rev = 0;
    uint32_t step_id = 0;
    std::string status;
    std::string reason;
};

struct mp_control_ui {
    bool menu = false;
    bool text = false;
};

struct mp_control_wheel {
    // Fixed shape: eight sectors per ring, north first. The reader rejects any
    // other size, so the defaults are what a message looks like before it is
    // filled.
    std::vector<std::string> l = std::vector<std::string>( 8, "None" );
    std::vector<std::string> r = std::vector<std::string>( 8, "None" );
};

// One control message. Only the member matching `kind` is meaningful; this is
// a plain struct rather than a variant so that adding a message type later is
// a local edit.
struct mp_control {
    mp_control_kind kind = mp_control_kind::bye;
    mp_hello hello;
    mp_hello_ack hello_ack;
    mp_resize resize;
    mp_cursor cursor;
    input_event event;
    std::string bye_reason;
    mp_character_card_msg character_card;
    mp_log_msg log;
    mp_describe_msg describe;
    // plan and its three siblings (cancel/ready/pass) carry only the sequence.
    mp_plan_msg plan;
    mp_party_msg party;
    // The round phase, meaningful for the `phase` message.
    uint8_t phase = 0;
    // Native inventory. `inventory_open` and `inventory_close` carry no body;
    // `inventory_start` and `inventory_cancel` carry no body either, because
    // they act on the plan the seat already holds.
    mp_inventory_detail_request inventory_detail;
    mp_inventory_plan inventory_plan;
    mp_inventory_snapshot inventory_snapshot;
    mp_inventory_detail inventory_detail_reply;
    mp_inventory_result inventory_result;
    mp_control_ui ui;
    mp_control_wheel wheel;
};

std::string mp_control_to_json( const mp_control &msg );
bool mp_control_from_json( const std::string &text, mp_control &out );

#endif // CATA_SRC_MP_MP_PROTOCOL_H
