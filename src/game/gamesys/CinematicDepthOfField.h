// openQ4 additions to the SDK game sources; see src/game/LICENSE.
//
// Engine-driven dynamic depth of field for campaign cinematics (REN-13).
// Drives the renderer's thin-lens depth of field while a cinematic camera owns
// the view (gameLocal.GetCamera()), focusing on the framed or speaking actor
// with smooth log-space pulls on cuts and subject switches, and leaving stock
// scripts and savegames untouched. Explicit sys.setDepthOfField scripts always
// win over automatic cinematic focus, and the player's Depth of Field setting
// (r_depthOfField) gates rendering cleanly.

#ifndef __GAME_CINEMATIC_DEPTH_OF_FIELD_H__
#define __GAME_CINEMATIC_DEPTH_OF_FIELD_H__

namespace CinematicDepthOfField {
	void						Reset( void );
	void						NoteScriptedOverride( void );
	void						RegisterCommands( void );
	renderViewDepthOfField_t	Evaluate( const renderView_t &view );
}

#endif /* !__GAME_CINEMATIC_DEPTH_OF_FIELD_H__ */
