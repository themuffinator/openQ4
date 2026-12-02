//----------------------------------------------------------------
// ScorePlums.h
//
// openQ4 multiplayer score plums, replicated from Quake III Arena's
// cg_scorePlums / CG_ScorePlum / CG_AddScorePlum.
//----------------------------------------------------------------

#ifndef __GAME_MP_SCOREPLUMS_H__
#define __GAME_MP_SCOREPLUMS_H__

class idPlayer;

/*
===============================================================================

	rvScorePlums

	Client side slab of live score plums.  Each plum is anchored to the world
	position where points were earned or lost and floats straight upward over
	four seconds, perspective-sized in world space and fading over its final
	second, matching Quake III Arena's LE_SCOREPLUM local entities.

	Everything about a plum is a pure function of its spawn record and the
	elapsed time, so there is no update pass to keep in step with the draw.

===============================================================================
*/
class rvScorePlums {
public:
	rvScorePlums( void );

	void					Clear( void );

	// client side staging, either off the wire or straight from the server
	// on a listen server
	void					Add( const idVec3 &origin, int score );
	void					ClientReceive( const idBitMsg &msg );

	// 2D pass, after the scene has been submitted for this view
	void					Draw( const renderView_t *view );

	// server side.  Publishes one score delta to the scoring player (and any
	// spectators following them).  Suppressed during warmup / countdown.
	static void				ServerSend( idPlayer *scorer, const idVec3 &origin, int score );

private:
	static const int		MAX_PLUMS = 32;
	static const int		MAX_PLUM_TEXT = 12;

	typedef struct scorePlum_s {
		int					startTime;
		idVec3				origin;
		idVec4				color;
		char				text[ MAX_PLUM_TEXT ];
	} scorePlum_t;

	scorePlum_t				plums[ MAX_PLUMS ];
	int						nextPlum;
	const idMaterial *		charSetMaterial;
};

#endif	/* !__GAME_MP_SCOREPLUMS_H__ */
