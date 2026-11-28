// Copyright (C) 2026 DarkMatter Productions
#ifndef __SHADOWMAPCACHEWORLDS_H__
#define __SHADOWMAPCACHEWORLDS_H__

/*
===============================================================================

The render worlds a back end's shadow map cache holds entries for.

A cache entry is keyed by a light's index, and light indexes are only
meaningful inside one loaded render world: they are reused between maps. Both
back ends used to remember one world (its pointer, map CRC and map name) and
empty the whole cache whenever a view of any other world prepared. That is
right for a map change. It is wrong for two worlds drawn in the same frame, a
GUI's model window (idRenderWindow) or the level editor's preview beside the
game: each view emptied the other's maps, so the game's cached maps were gone
every frame and at most the per-view update budget of them was drawn again.

The entries carry their world. This table remembers each world's identity, so
a view empties only what its own world can no longer vouch for:

  SHADOWMAP_CACHE_WORLD_KNOWN    the world is as it was: keep its entries
  SHADOWMAP_CACHE_WORLD_CHANGED  the same world object holds another map:
                                 drop the entries filed under it
  SHADOWMAP_CACHE_WORLD_NEW      a world not seen before, or one whose slot
                                 was given away: drop anything filed under
                                 its pointer (a freed world's address is
                                 reused), and everything filed under
                                 `evicted`, the world that lost its slot

No entry is ever filed under a world that is not in the table, which is what
lets a pointer be trusted as an identity.

Pure, so it is tested natively (tools/tests/renderer_shadow_cache_worlds.py).

===============================================================================
*/

// More worlds than this drawn in one frame take turns: the least recently
// used gives up its slot and its entries.
static const int SHADOWMAP_CACHE_WORLDS = 16;

enum shadowMapCacheWorldResult_t {
	SHADOWMAP_CACHE_WORLD_KNOWN,
	SHADOWMAP_CACHE_WORLD_CHANGED,
	SHADOWMAP_CACHE_WORLD_NEW
};

struct shadowMapCacheWorld_t {
	const void *	world;
	unsigned int	mapFileCRC;
	int				mapNameHash;
	int				lastUsedFrame;
};

struct shadowMapCacheWorlds_t {
	shadowMapCacheWorld_t	worlds[ SHADOWMAP_CACHE_WORLDS ];
};

inline void R_ShadowMapCacheWorldsClear( shadowMapCacheWorlds_t &set ) {
	for ( int i = 0; i < SHADOWMAP_CACHE_WORLDS; i++ ) {
		set.worlds[ i ].world = 0;
		set.worlds[ i ].mapFileCRC = 0;
		set.worlds[ i ].mapNameHash = 0;
		set.worlds[ i ].lastUsedFrame = 0;
	}
}

// world must not be null: a view without a world owns no shadow resources.
inline shadowMapCacheWorldResult_t R_ShadowMapCacheWorldEnter( shadowMapCacheWorlds_t &set, const void *world,
		const unsigned int mapFileCRC, const int mapNameHash, const int frame, const void *&evicted ) {
	evicted = 0;
	shadowMapCacheWorld_t *slot = 0;
	for ( int i = 0; i < SHADOWMAP_CACHE_WORLDS; i++ ) {
		if ( set.worlds[ i ].world == world ) {
			shadowMapCacheWorld_t &known = set.worlds[ i ];
			known.lastUsedFrame = frame;
			if ( known.mapFileCRC == mapFileCRC && known.mapNameHash == mapNameHash ) {
				return SHADOWMAP_CACHE_WORLD_KNOWN;
			}
			known.mapFileCRC = mapFileCRC;
			known.mapNameHash = mapNameHash;
			return SHADOWMAP_CACHE_WORLD_CHANGED;
		}
	}
	for ( int i = 0; i < SHADOWMAP_CACHE_WORLDS; i++ ) {
		shadowMapCacheWorld_t &candidate = set.worlds[ i ];
		if ( candidate.world == 0 ) {
			slot = &candidate;
			break;
		}
		// frames are compared by their distance from now, in unsigned
		// arithmetic, so a wrapped counter still orders them
		const unsigned int now = static_cast<unsigned int>( frame );
		if ( slot == 0 || ( now - static_cast<unsigned int>( candidate.lastUsedFrame ) )
				> ( now - static_cast<unsigned int>( slot->lastUsedFrame ) ) ) {
			slot = &candidate;
		}
	}
	evicted = slot->world;
	slot->world = world;
	slot->mapFileCRC = mapFileCRC;
	slot->mapNameHash = mapNameHash;
	slot->lastUsedFrame = frame;
	return SHADOWMAP_CACHE_WORLD_NEW;
}

#endif /* !__SHADOWMAPCACHEWORLDS_H__ */
