#include "aim_snapshot.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "avatar.h"
#include "character.h"
#include "character_attire.h"
#include "enums.h"
#include "inventory.h"
#include "item.h"
#include "item_category.h"
#include "item_location.h"
#include "map.h"
#include "map_selector.h"
#include "string_formatter.h"
#include "translations.h"
#include "units.h"
#include "veh_type.h"
#include "vehicle.h"
#include "vehicle_selector.h"
#include "vpart_position.h"
#include "vpart_range.h"

namespace
{

std::unordered_map<const vehicle *, uint64_t> &aim_vehicle_token_map()
{
    static std::unordered_map<const vehicle *, uint64_t> tokens;
    return tokens;
}

uint64_t &aim_next_vehicle_token()
{
    static uint64_t next = 0;
    return next;
}

std::string aim_vehicle_token( const vehicle *veh )
{
    std::unordered_map<const vehicle *, uint64_t> &tokens = aim_vehicle_token_map();
    const auto found = tokens.find( veh );
    if( found != tokens.end() ) {
        return std::to_string( found->second );
    }
    const uint64_t token = ++aim_next_vehicle_token();
    tokens.emplace( veh, token );
    return std::to_string( token );
}

std::string aim_map_area_label( aim_location area )
{
    switch( area ) {
        case AIM_SOUTHWEST:
            return _( "South West" );
        case AIM_SOUTH:
            return _( "South" );
        case AIM_SOUTHEAST:
            return _( "South East" );
        case AIM_WEST:
            return _( "West" );
        case AIM_CENTER:
            return _( "Directly below you" );
        case AIM_EAST:
            return _( "East" );
        case AIM_NORTHWEST:
            return _( "North West" );
        case AIM_NORTH:
            return _( "North" );
        case AIM_NORTHEAST:
            return _( "North East" );
        default:
            return std::string();
    }
}

std::string aim_map_area_id( const tripoint_bub_ms &pos )
{
    return string_format( "map:%d:%d:%d", pos.x(), pos.y(), pos.z() );
}

class snapshot_builder
{
    public:
        snapshot_builder( Character &seat, uint32_t rev )
            : seat_( seat ), here_( get_map() )
        {
            snap_.rev = rev;
            snap_.pos = seat.pos_bub();
            snap_.carried_weight = seat.weight_carried();
            snap_.carried_volume = seat.volume_carried();
        }

        aim_snapshot build()
        {
            add_character_areas();
            add_map_areas();
            add_vehicle_areas();
            add_character_items();
            add_map_items();
            add_vehicle_items();
            sort_items();
            append_container_areas();
            return std::move( snap_ );
        }

    private:
        struct map_area {
            aim_location area;
            tripoint_rel_ms off;
        };

        static const std::array<map_area, 9> &map_areas()
        {
            static const std::array<map_area, 9> areas = {{
                    { AIM_SOUTHWEST, tripoint_rel_ms::south_west },
                    { AIM_SOUTH, tripoint_rel_ms::south },
                    { AIM_SOUTHEAST, tripoint_rel_ms::south_east },
                    { AIM_WEST, tripoint_rel_ms::west },
                    { AIM_CENTER, tripoint_rel_ms::zero },
                    { AIM_EAST, tripoint_rel_ms::east },
                    { AIM_NORTHWEST, tripoint_rel_ms::north_west },
                    { AIM_NORTH, tripoint_rel_ms::north },
                    { AIM_NORTHEAST, tripoint_rel_ms::north_east },
                }
            };
            return areas;
        }

        size_t add_area( aim_area_row area )
        {
            const auto found = area_index_.find( area.id );
            if( found != area_index_.end() ) {
                return found->second;
            }
            const size_t index = snap_.areas.size();
            area_index_.emplace( area.id, index );
            snap_.areas.push_back( std::move( area ) );
            return index;
        }

        void add_character_areas()
        {
            aim_area_row inventory;
            inventory.id = "inventory";
            inventory.label = _( "Inventory" );
            inventory.pos = seat_.pos_bub();
            add_area( inventory );

            aim_area_row worn;
            worn.id = "worn";
            worn.label = _( "Worn Items" );
            worn.pos = seat_.pos_bub();
            add_area( worn );

            aim_area_row wielded;
            wielded.id = "wielded";
            wielded.label = _( "Wielded" );
            wielded.pos = seat_.pos_bub();
            add_area( wielded );
        }

        void add_map_areas()
        {
            for( const map_area &area : map_areas() ) {
                aim_area_row row;
                const tripoint_bub_ms pos = seat_.pos_bub() + area.off;
                row.id = aim_map_area_id( pos );
                row.label = aim_map_area_label( area.area );
                row.pos = pos;
                add_area( row );
            }
        }

        void remember_container_area( const item &it, const std::string &area_id,
                                      const aim_area_row *parent_context )
        {
            if( !it.is_container() ) {
                return;
            }
            const int64_t uid = it.uid().get_value();
            if( container_areas_.count( uid ) != 0 ) {
                return;
            }
            aim_area_row area;
            area.id = "container:" + std::to_string( uid );
            area.label = it.tname();
            area.container_uid = uid;
            const aim_area_row *context = parent_context;
            if( context == nullptr ) {
                const auto top = area_index_.find( area_id );
                if( top != area_index_.end() ) {
                    context = &snap_.areas[top->second];
                }
            }
            if( context != nullptr ) {
                area.pos = context->pos;
                area.in_vehicle = context->in_vehicle;
                area.vehicle_part = context->vehicle_part;
            }
            container_areas_.emplace( uid, std::move( area ) );
        }

        void add_item_tree( const std::string &area_id, item_location loc,
                            int64_t parent_uid )
        {
            if( !loc || loc.get_item() == nullptr ) {
                return;
            }
            const item &it = *loc;
            const int64_t uid = it.uid().get_value();
            if( !emitted_.insert( uid ).second ) {
                return;
            }

            // A nested row belongs to its immediate parent container's own area,
            // so the client can project that container's direct children.
            const std::string row_area = parent_uid == 0 ? area_id :
                                         "container:" + std::to_string( parent_uid );

            aim_item_row row;
            row.uid = uid;
            row.parent_uid = parent_uid;
            row.area = row_area;
            row.count = it.count_by_charges() ? it.charges : 1;
            row.name = it.tname( row.count );
            row.type_id = it.typeId().str();
            row.category = it.get_category_of_contents().name_header();
            row.weight = it.weight();
            row.volume = it.volume();
            row.length = it.length();
            row.favorite = it.is_favorite;
            row.worn = seat_.is_worn( it );
            row.wielded = seat_.is_wielding( it );
            row.container = it.is_container();
            row.sealed = it.any_pockets_sealed();
            row.actions = aim_available_actions( seat_, loc );

            // Totals are credited once: a top-level item includes its charges
            // and contents, and a nested row goes to its direct parent container.
            if( parent_uid == 0 ) {
                if( const auto top = area_index_.find( area_id ); top != area_index_.end() ) {
                    aim_area_row &area = snap_.areas[top->second];
                    area.volume += row.volume;
                    area.weight += row.weight;
                }
            } else if( const auto container = container_areas_.find( parent_uid );
                       container != container_areas_.end() ) {
                container->second.volume += row.volume;
                container->second.weight += row.weight;
            }
            const aim_area_row *parent_context = nullptr;
            if( parent_uid != 0 ) {
                const auto parent = container_areas_.find( parent_uid );
                if( parent != container_areas_.end() ) {
                    parent_context = &parent->second;
                }
            }
            remember_container_area( it, row_area, parent_context );
            snap_.items.push_back( std::move( row ) );

            item &mutable_item = *loc.get_item();
            for( item *child : mutable_item.all_items_top( pocket_type::CONTAINER ) ) {
                add_item_tree( row_area, item_location( loc, child ), uid );
            }
        }

        void add_character_items()
        {
            std::vector<item *> inventory_items;
            seat_.inv->dump( inventory_items );
            for( item *it : inventory_items ) {
                add_item_tree( "inventory", item_location( seat_, it ), 0 );
            }

            std::vector<item *> worn_items;
            seat_.worn.inv_dump( worn_items );
            for( item *it : worn_items ) {
                add_item_tree( "worn", item_location( seat_, it ), 0 );
            }

            const item_location wielded = seat_.get_wielded_item();
            if( wielded ) {
                add_item_tree( "wielded", wielded, 0 );
            }
        }

        void add_map_items()
        {
            for( const map_area &area : map_areas() ) {
                const tripoint_bub_ms pos = seat_.pos_bub() + area.off;
                if( !here_.inbounds( pos ) ) {
                    continue;
                }
                const std::string area_id = aim_map_area_id( pos );
                for( item &it : here_.i_at( pos ) ) {
                    add_item_tree( area_id, item_location( map_cursor( pos ), &it ), 0 );
                }
            }
        }

        void add_vehicle_area( vehicle &veh, int part_index, bool dragged )
        {
            const std::string id = "vehicle:" + aim_vehicle_token( &veh ) + ":" +
                                   std::to_string( part_index );
            if( area_index_.count( id ) != 0 ) {
                return;
            }
            const tripoint_bub_ms pos = veh.bub_part_pos( here_, part_index );
            aim_area_row area;
            area.id = id;
            const std::string part_label = veh.part( part_index ).name( false );
            area.label = dragged ?
                         string_format( _( "Grabbed Vehicle: %s" ), part_label ) :
                         string_format( "%s: %s", veh.name, part_label );
            area.pos = pos;
            area.in_vehicle = true;
            area.vehicle_part = part_index;
            add_area( area );
        }

        void add_vehicle_areas()
        {
            std::vector<vehicle *> vehicles;
            std::set<vehicle *> seen;
            const avatar *av = seat_.as_avatar();
            if( av != nullptr && av->get_grab_type() == object_type::VEHICLE ) {
                const tripoint_bub_ms pos = seat_.pos_bub() + av->grab_point;
                if( here_.inbounds( pos ) ) {
                    if( const optional_vpart_position vp = here_.veh_at( pos ) ) {
                        vehicle *veh = &vp->vehicle();
                        if( seen.insert( veh ).second ) {
                            dragged_vehicle_ = veh;
                            vehicles.push_back( veh );
                        }
                    }
                }
            }
            // Multiple vehicles can share a tile (e.g. a cart and a wheelchair),
            // and each cargo part is its own area.
            const tripoint_bub_ms start = seat_.pos_bub() + tripoint_rel_ms( -1, -1, 0 );
            const tripoint_bub_ms end = seat_.pos_bub() + tripoint_rel_ms( 1, 1, 0 );
            std::vector<vehicle *> nearby;
            for( const wrapped_vehicle &wv : here_.get_vehicles( start, end ) ) {
                if( seen.insert( wv.v ).second ) {
                    nearby.push_back( wv.v );
                }
            }
            std::sort( nearby.begin(), nearby.end(), []( const vehicle *lhs, const vehicle *rhs ) {
                if( lhs->pos_abs() != rhs->pos_abs() ) {
                    return lhs->pos_abs() < rhs->pos_abs();
                }
                return lhs->name < rhs->name;
            } );
            vehicles.insert( vehicles.end(), nearby.begin(), nearby.end() );
            vehicles_ = std::move( vehicles );
        }

        bool part_is_visible( const vehicle &veh, int part_index, bool dragged ) const
        {
            if( dragged ) {
                return true;
            }
            const tripoint_bub_ms pos = veh.bub_part_pos( here_, part_index );
            for( const map_area &area : map_areas() ) {
                if( seat_.pos_bub() + area.off == pos ) {
                    return true;
                }
            }
            return false;
        }

        void add_vehicle_items()
        {
            for( vehicle *veh : vehicles_ ) {
                const bool dragged = veh == dragged_vehicle_;
                for( const vpart_reference &vp : veh->get_parts_including_carried( VPFLAG_CARGO ) ) {
                    const int part_index = static_cast<int>( vp.part_index() );
                    if( !part_is_visible( *veh, part_index, dragged ) ) {
                        continue;
                    }
                    add_vehicle_area( *veh, part_index, dragged );
                    const std::string area_id = "vehicle:" + aim_vehicle_token( veh ) + ":" +
                                                std::to_string( part_index );
                    vehicle_stack stack = veh->get_items( vp.part() );
                    for( item &it : stack ) {
                        add_item_tree( area_id,
                                       item_location( vehicle_cursor( *veh, part_index ), &it ), 0 );
                    }
                }
            }
        }

        void sort_items()
        {
            std::stable_sort( snap_.items.begin(), snap_.items.end(),
            [this]( const aim_item_row & lhs, const aim_item_row & rhs ) {
                const auto lhs_area = area_index_.find( lhs.area );
                const auto rhs_area = area_index_.find( rhs.area );
                const size_t lhs_rank = lhs_area == area_index_.end() ? 0 : lhs_area->second;
                const size_t rhs_rank = rhs_area == area_index_.end() ? 0 : rhs_area->second;
                if( lhs_rank != rhs_rank ) {
                    return lhs_rank < rhs_rank;
                }
                if( lhs.category != rhs.category ) {
                    return lhs.category < rhs.category;
                }
                if( lhs.name != rhs.name ) {
                    return lhs.name < rhs.name;
                }
                return lhs.uid < rhs.uid;
            } );
        }

        void append_container_areas()
        {
            for( const auto &entry : container_areas_ ) {
                add_area( entry.second );
            }
        }

        Character &seat_;
        map &here_;
        aim_snapshot snap_;
        std::map<std::string, size_t> area_index_;
        std::map<int64_t, aim_area_row> container_areas_;
        std::set<int64_t> emitted_;
        std::vector<vehicle *> vehicles_;
        vehicle *dragged_vehicle_ = nullptr;
};

} // namespace

vehicle *aim_vehicle_from_token( const uint64_t token )
{
    // A raw pointer in the table goes stale the moment map::destroy_vehicle()
    // deletes the vehicle, and the same address can be reused. Prove liveness
    // against the map's live wrappers, never by dereferencing the stored
    // pointer, and prune everything that is no longer on the map so a reused
    // address cannot inherit an old token.
    std::set<const vehicle *> live;
    for( const wrapped_vehicle &wv : get_map().get_vehicles() ) {
        if( wv.v != nullptr ) {
            live.insert( wv.v );
        }
    }
    vehicle *found = nullptr;
    std::unordered_map<const vehicle *, uint64_t> &tokens = aim_vehicle_token_map();
    for( auto it = tokens.begin(); it != tokens.end(); ) {
        if( live.count( it->first ) == 0 ) {
            it = tokens.erase( it );
            continue;
        }
        if( it->second == token ) {
            found = const_cast<vehicle *>( it->first );
        }
        ++it;
    }
    return found;
}

void aim_reset_vehicle_tokens()
{
    aim_vehicle_token_map().clear();
    aim_next_vehicle_token() = 0;
}

aim_snapshot aim_build_snapshot( const Character &who, uint32_t rev )
{
    // The snapshot only reads the seat. The action service takes a non-const
    // Character for the same read-only checks.
    Character &seat = const_cast<Character &>( who );
    return snapshot_builder( seat, rev ).build();
}
