/*
 * Independently authored corrections to user-supplied Awakening M08/M09.
 * SDK EULA; see LICENSES/QUAKE-4-SDK-EULA.rtf and docs/dev/awakening-missions.md.
 * These virtual v1 sources are immutable savegame inputs. Never rewrite the
 * original program: old saves must retain their original statement layout.
 */

static const char * const awakeningM08Source = "maps/game/m08_cryofac.script";
static const char * const awakeningM08Version1 = "maps/game/m08_cryofac.openq4-v1.script";
static const char * const awakeningM08Version2 = "maps/game/m08_cryofac.openq4-v2.script";
static const char * const awakeningM08Version3 = "maps/game/m08_cryofac.openq4-v3.script";
static const char * const awakeningM08Version4 = "maps/game/m08_cryofac.openq4-v4.script";
static const char * const awakeningM08Version5 = "maps/game/m08_cryofac.openq4-v5.script";
static const char * const awakeningM08Version6 = "maps/game/m08_cryofac.openq4-v6.script";
static const char * const awakeningM09Source = "scripts/maps/m09_valkaryne.script";
static const char * const awakeningM09Version1 = "maps/game/m09_valkaryne.openq4-v1.script";
static const char * const awakeningM09Version2 = "maps/game/m09_valkaryne.openq4-v2.script";
static const char * const awakeningM09Version3 = "maps/game/m09_valkaryne.openq4-v3.script";
static const char * const awakeningM09Version4 = "maps/game/m09_valkaryne.openq4-v4.script";
static const char * const awakeningM09Version5 = "maps/game/m09_valkaryne.openq4-v5.script";
static const char * const awakeningM09Version6 = "maps/game/m09_valkaryne.openq4-v6.script";
static idCVar g_awakeningLateMissions( "g_awakeningLateMissions", "1", CVAR_GAME | CVAR_BOOL,
	"Use openQ4 M08/M09 mission corrections on fresh starts; saves retain their selected revision" );

static bool Awakening_LateCampaignActive() {
	return !gameLocal.isMultiplayer && FS_AwakeningActive();
}

struct awakeningCorrection_t {
	const char *before;
	const char *after;
	int count;
};

static bool Awakening_ApplyCorrections( idStr &source, const awakeningCorrection_t *edits, int count ) {
	for ( int i = 0; i < count; ++i ) {
		int matches = 0;
		for ( int pos = source.Find( edits[i].before ); pos >= 0;
			pos = source.Find( edits[i].before, true, pos + idStr::Length( edits[i].before ) ) ) {
			++matches;
		}
		if ( matches != edits[i].count ) {
			gameLocal.DPrintf( "Awakening mission corrections: %d of %d expected matches for '%.60s'\n", matches, edits[i].count, edits[i].before );
			source.Clear();
			return false;
		}
		source.Replace( edits[i].before, edits[i].after );
	}
	return true;
}

// The recovered cold-breath placements are actor-relative offsets, not joint
// offsets: "legs_channel" names an animation channel, never a model joint.
// Read the user's placements rather than bundling the recovered script/table.
static bool Awakening_CorrectColdBreath( idStr &source ) {
	const char *header = "void coldInHere()\n{";
	const int start = source.Find( header );
	if ( start < 0 || source.Find( header, true, start + 1 ) >= 0 ) { return false; }
	const int end = source.Find( "}", true, start );
	if ( end < 0 ) { return false; }
	idStr body = source.Mid( start + idStr::Length( header ), end - start - idStr::Length( header ) );
	idLexer lexer( body.c_str(), body.Length(), "Awakening cold breath", LEXFL_NOERRORS | LEXFL_NOWARNINGS | LEXFL_ALLOWMULTICHARLITERALS );
	idStr replacement = "void openq4_attachBreath( entity effect, entity actor, vector offset ) {\n"
		"\tif ( !effect ) { return; }\n"
		"\tif ( !actor ) { effect.remove(); return; }\n"
		"\teffect.bind( actor );\n\teffect.setOrigin( offset );\n}\n\nvoid coldInHere()\n{\n";
	idToken token, effect, actor, repeated, offset;
	int count = 0;
	while ( lexer.ReadToken( &token ) ) {
		if ( token != "$" || !lexer.ReadToken( &effect ) || effect.type != TT_NAME || effect.Icmpn( "cold_breath_", 12 ) ||
			!lexer.ExpectTokenString( "." ) || !lexer.ExpectTokenString( "bindToJoint" ) || !lexer.ExpectTokenString( "(" ) ||
			!lexer.ExpectTokenString( "$" ) || !lexer.ReadToken( &actor ) || actor.type != TT_NAME ||
			!lexer.ExpectTokenString( "," ) || !lexer.ExpectTokenString( "legs_channel" ) || !lexer.ExpectTokenString( "," ) ||
			!lexer.ExpectTokenString( "1" ) || !lexer.ExpectTokenString( ")" ) || !lexer.ExpectTokenString( ";" ) ||
			!lexer.ExpectTokenString( "$" ) || !lexer.ReadToken( &repeated ) || repeated != effect ||
			!lexer.ExpectTokenString( "." ) || !lexer.ExpectTokenString( "setOrigin" ) || !lexer.ExpectTokenString( "(" ) ||
			!lexer.ReadToken( &offset ) || offset.type != TT_LITERAL ||
			!lexer.ExpectTokenString( ")" ) || !lexer.ExpectTokenString( ";" ) ) { return false; }
		// Only a vector literal is admitted into the generated call.
		idLexer vectorLexer( offset.c_str(), offset.Length(), "breath offset", LEXFL_NOERRORS | LEXFL_NOWARNINGS );
		for ( int component = 0; component < 3; ++component ) {
			if ( !vectorLexer.ReadToken( &token ) ) { return false; }
			if ( token == "-" && !vectorLexer.ReadToken( &token ) ) { return false; }
			if ( token.type != TT_NUMBER ) { return false; }
		}
		if ( vectorLexer.ReadToken( &token ) || vectorLexer.HadError() ) { return false; }
		replacement += va( "\topenq4_attachBreath( sys.getEntity( \"%s\" ), sys.getEntity( \"%s\" ), '%s' );\n", effect.c_str(), actor.c_str(), offset.c_str() );
		++count;
	}
	if ( count != 36 || lexer.HadError() ) { return false; }
	replacement += "}";
	source.Replace( source.Mid( start, end - start + 1 ), replacement );
	return true;
}

static bool Awakening_LoadLateMissionScript( const char *filename, idStr &source ) {
	idStr path = filename;
	path.BackSlashesToSlashes();
	const bool cryoVersion6 = path.Icmp( awakeningM08Version6 ) == 0;
	const bool cryoVersion5 = cryoVersion6 || path.Icmp( awakeningM08Version5 ) == 0;
	const bool cryoVersion4 = cryoVersion5 || path.Icmp( awakeningM08Version4 ) == 0;
	const bool cryoVersion3 = cryoVersion4 || path.Icmp( awakeningM08Version3 ) == 0;
	const bool cryo = cryoVersion3 || path.Icmp( awakeningM08Version1 ) == 0 || path.Icmp( awakeningM08Version2 ) == 0;
	const bool version6 = path.Icmp( awakeningM09Version6 ) == 0;
	const bool version5 = version6 || path.Icmp( awakeningM09Version5 ) == 0;
	const bool version4 = version5 || path.Icmp( awakeningM09Version4 ) == 0;
	const bool version3 = version4 || path.Icmp( awakeningM09Version3 ) == 0;
	const bool version2 = cryoVersion3 || version3 || path.Icmp( awakeningM09Version2 ) == 0 || path.Icmp( awakeningM08Version2 ) == 0;
	if ( !Awakening_LateCampaignActive() || ( !cryo && !version2 && path.Icmp( awakeningM09Version1 ) != 0 ) ) {
		return false;
	}
	char *installed = NULL;
	if ( fileSystem->ReadFile( cryo ? awakeningM08Source : awakeningM09Source,
		reinterpret_cast<void **>( &installed ), NULL ) <= 0 ) {
		if ( installed ) { fileSystem->FreeFile( installed ); }
		return false;
	}
	source = installed;
	fileSystem->FreeFile( installed );
	source.Replace( "\r\n", "\n" );
	static const awakeningCorrection_t cryoEdits[] = {
		{ "$navahas,", "$navajas,", 2 },
		{ "frame_unlocked.setShaderParm( 7, 0 );", "frame_unlocked.setShaderParm( 7, 1 );", 1 },
		// The cooling button is reusable; concurrent calls used to toggle the
		// damage volumes back on and lower the fog more than once.
		{ "void TurnOffFreeze()\n{", "void TurnOffFreeze()\n{\n"
		  "\tif ( openq4_cryoShutdown ) { return; }\n\topenq4_cryoShutdown = 1;\n"
		  "\twhile ( !openq4_cryoReady ) { sys.waitFrame(); }", 1 },
		// An early button press must not race the window breach and re-enable
		// its cold damage after the shutdown thread has already toggled it off.
		{ "aiSpeak( $navajas, \"lipsync_nava_weneedloccryo\" );",
		  "openq4_cryoReady = 1;\n\taiSpeak( $navajas, \"lipsync_nava_weneedloccryo\" );", 1 },
		// The 201-frame attack was removed after just two seconds, taking its
		// bound victim with it. Let the authored animation finish first.
		// Keep this short-lived actor awake so its completion state advances
		// even if the player backs out of the scene's visibility area.
		{ "aiScriptedAnim( $valkaryne_1, \"cr_kill_tak\", 0, 0 );",
		  "$valkaryne_1.setNeverDormant( 1 );\n\taiScriptedAnim( $valkaryne_1, \"cr_kill_tak\", 0, 0 );", 1 },
		{ "$valkaryne_1.remove();", "while ( !$valkaryne_1.scriptedDone() ) { sys.waitFrame(); }\n\t$valkaryne_1.remove();", 1 },
	};
	static const awakeningCorrection_t finaleEdits[] = {
		// Default main.script already contains the original namespace. Compile
		// a separate map program and redirect only this fresh map's callbacks.
		{ "namespace map_m09", "namespace oq4_m09_v1", 1 },
		{ "for(t=0;t++;t<5)", "for(t=0;t<5;t++)", 2 },
		{ "aiScriptedMove( $navajas02, $navajas02_spot01, 8, 1 );",
		  "aiScriptedMove( $navajas03, $navajas02_spot01, 8, 1 );", 1 },
		{ "for(r=0;r<=30;r++)", "for(r=1;r<=63;r++)", 1 },
		{ "for(r=31;r>=1;r--)", "for(r=63;r>=1;r--)", 1 },
		{ "for(r=0;r<=14;r++)", "for(r=1;r<=14;r++)", 1 },
		{ "for(r=15;r>=1;r--)", "for(r=14;r>=1;r--)", 1 },
		{ "for(r=0;r<=10;r++)", "for(r=1;r<=10;r++)", 1 },
		{ "for(r=11;r>=1;r--)", "for(r=10;r>=1;r--)", 1 },
		// The shield itself owns this rotation; its old parent was deleted.
		{ "$mvr_makShields.rotate( '0 0 0' );", "$makShield01.rotate( '0 0 0' );", 1 },
		// This obsolete forcefield is absent from the recovered map. Preserve
		// its optional flicker if supplied, without calling a null entity.
		{ "$valk_forcefield.hide();", "if ( $valk_forcefield ) { $valk_forcefield.hide(); }", 2 },
		{ "$valk_forcefield.show();", "if ( $valk_forcefield ) { $valk_forcefield.show(); }", 2 },
		{ "$valk_forcefield.remove();", "if ( $valk_forcefield ) { $valk_forcefield.remove(); }", 1 },
		// The initial escort pickup removes this item. Later objectives must
		// not attempt to collect the consumed escort objective again.
		// Resolve it again: a script's cached entity number stays nonzero after
		// pickup, even though it no longer identifies a live entity.
		{ "sys.trigger( $obj_project_navajas );",
		  "p = sys.getEntity( \"obj_project_navajas\" );\n\tif ( p ) { sys.trigger( p ); }", 1 },
		// Establish phase one during the intro, independently of AI sight or
		// a player destroying the sphere before CheckActions gets to run.
		{ "void valkIntro()\n{", "void valkIntro()\n{\n\tthread valkaryne_dock();", 1 },
		{ "void valkaryne_dock()\n{", "void valkaryne_dock()\n{\n"
		  "\t$valk.setKey( \"openq4_dockingRequested\", \"1\" );", 1 },
		{ "void initValk();", "void initValk();\n\tvoid valkaryne_dock();", 1 },
		// Only the finale uses this exact opening: stop its hex spawners on
		// victory, leaving the unrelated factory encounter loops alone.
		{ "while( 1 )\n\t{\n\t\tsys.trigger( $firstHex_2 );",
		  "while( VALK_ALIVE )\n\t{\n\t\tsys.trigger( $firstHex_2 );", 1 },
		{ "sys.trigger( $secondHex_2 );", "if ( !VALK_ALIVE ) { return; }\n\t\tsys.trigger( $secondHex_2 );", 1 },
		{ "sys.trigger( $thirdHex_2 );", "if ( !VALK_ALIVE ) { return; }\n\t\tsys.trigger( $thirdHex_2 );", 1 },
		// The radio promises thirty seconds; the doors take forty-five. Give
		// the player those thirty, then reserve the departure rather than
		// letting boarding and abort threads fight over the same mover.
		{ "sys.wait( 20 );\n\t\n\tif( !PLAYER_ON_DROPSHIP )",
		  "sys.wait( 30 );\n\t\n\tif( !PLAYER_ON_DROPSHIP )", 1 },
		{ "if( !PLAYER_ON_DROPSHIP )\n\t{", "if( !PLAYER_ON_DROPSHIP )\n\t{\n\t\tGAME_OVER = true;", 1 },
		{ "void youAreTehWinnar()\n{", "void youAreTehWinnar()\n{\n"
		  "\tif ( GAME_OVER || PLAYER_ON_DROPSHIP ) { return; }", 1 },
		// Reuse the map's unused failure item with the active escape title.
		// Capture it before collecting the objective removes its source entity.
		{ "void main()\n{", "void main()\n{\n"
		  "\t$obj_failed01.setKey( \"objectivetitle\", $item_objective_2.getKey( \"objectivetitle\" ) );", 1 },
		// No new display string, content asset or permanent black-screen state.
		{ "sys.fadeOut( '0 0 0', 5);", "sys.fadeOut( '0 0 0', 5);\n\t\tsys.wait( 5 );\n"
		  "\t\tsys.trigger( $obj_failed01 );", 1 },
	};
	if ( cryo ) {
		if ( !Awakening_ApplyCorrections( source, cryoEdits, sizeof( cryoEdits ) / sizeof( cryoEdits[0] ) ) ) {
			return false;
		}
		source.Insert( "float openq4_cryoShutdown = 0;\nfloat openq4_cryoReady = 0;\n", 0 );
	} else if ( !Awakening_ApplyCorrections( source, finaleEdits, sizeof( finaleEdits ) / sizeof( finaleEdits[0] ) ) ) {
		return false;
	}
	if ( version2 ) {
		if ( cryo ) {
			static const awakeningCorrection_t secondCryoEdits[] = {
				// The 32-unit arrival tolerance leaves both marines in the
				// entrance throat; their two hulls can close the player's gap.
				{ "aiScriptedMove( $tak, $tak_intropos_4, 32, 1 );",
				  "aiScriptedMove( $tak, $tak_intropos_4, 8, 1 );", 1 },
				{ "aiScriptedMove( $navajas, $navajas_intropos_4, 32, 1 );",
				  "aiScriptedMove( $navajas, $navajas_intropos_4, 8, 1 );", 1 },
				// CoreMonitor is after the lift descent. Position 3 is back
				// upstairs; position 28 pairs with Tak at this console.
				{ "aiScriptedMove( $navajas, $navajas_pos_3, 8, 0 );",
				  "aiScriptedMove( $navajas, $navajas_pos_28, 8, 0 );", 1 },
			};
			if ( !Awakening_ApplyCorrections( source, secondCryoEdits, sizeof( secondCryoEdits ) / sizeof( secondCryoEdits[0] ) ) ) { return false; }
		} else {
			static const awakeningCorrection_t secondFinaleEdits[] = {
				// These optional effects/sounds were removed from the recovered
				// map. Do not terminate the fog/glass threads or warn during
				// successful extraction, but preserve them if supplied.
				{ "sys.trigger( $steam05_freeze04 );", "if ( $steam05_freeze04 ) { sys.trigger( $steam05_freeze04 ); }", 1 },
				{ "sys.trigger( $broken_glass_steam01 );", "if ( $broken_glass_steam01 ) { sys.trigger( $broken_glass_steam01 ); }", 1 },
				{ "$ent_amb6.remove();", "if ( $ent_amb6 ) { $ent_amb6.remove(); }", 1 },
				{ "$ent_amb7.remove();", "if ( $ent_amb7 ) { $ent_amb7.remove(); }", 1 },
			};
			if ( !Awakening_ApplyCorrections( source, secondFinaleEdits, sizeof( secondFinaleEdits ) / sizeof( secondFinaleEdits[0] ) ) ) { return false; }
			if ( !Awakening_CorrectColdBreath( source ) ) { source.Clear(); return false; }
			source.Replace( "namespace oq4_m09_v1", "namespace oq4_m09_v2" );
		}
	}
	if ( cryoVersion3 ) {
		// The player can reach the freezer trigger while FirstFreeze is still
		// speaking. Do not teleport its other fireteam or steal the marines'
		// move commands until that scene has operated the intervening door.
		static const awakeningCorrection_t thirdCryoEdits[] = {
			{ "void StartFreezerMaidens()\n{", "void StartFreezerMaidens()\n{\n"
			  "\twhile ( !openq4_firstThawComplete ) { sys.wait( 0.1 ); }", 1 },
			{ "sys.wait( 1.0 );\n\taiScriptedMove( $navajas, $cryodoor_6_navajas_pos_1, 16, 0 );",
			  "sys.wait( 1.0 );\n\taiScriptedMove( $navajas, $cryodoor_6_navajas_pos_1, 16, 0 );\n"
			  "\topenq4_firstThawComplete = 1;", 1 },
		};
		if ( !Awakening_ApplyCorrections( source, thirdCryoEdits, sizeof( thirdCryoEdits ) / sizeof( thirdCryoEdits[0] ) ) ) { return false; }
		source.Insert( "float openq4_firstThawComplete = 0;\n", 0 );
	}
	if ( cryoVersion4 ) {
		// Three recorded replies the writers placed directly after a line this
		// script speaks, in scenes that end on the line before. Evidence for
		// each: docs/dev/awakening-missions.md, "Replies the scenes stop short of".
		static const awakeningCorrection_t fourthCryoEdits[] = {
			// Navajas: "Then why is this place so poorly defended?" Tak: "Good question.."
			{ "aiSpeakWait( $navajas, \"lipsync_nava_whyisplc\" );",
			  "aiSpeakWait( $navajas, \"lipsync_nava_whyisplc\" );\n\taiSpeakWait( $tak, \"lipsync_tak_goodquest\" );", 1 },
			// Navajas: "...Darnell. He was a good soldier." Tak: "Good soldier?
			// Darnell was a good man." The alpha has this call commented out in
			// the scene before Darnell dies.
			{ "aiSpeakWait( $navajas, \"lipsync_nava_sorryserg\" );",
			  "aiSpeakWait( $navajas, \"lipsync_nava_sorryserg\" );\n\taiSpeakWait( $tak, \"lipsync_tak_darnman\" );", 1 },
			// Navajas's outburst over Tak's death, once the Valkaryne has gone
			// and before he turns for the ladder: "...Dekard, let's go."
			{ "aiScriptedAnimWait( $navajas, \"turn_180\", 0, 0 );",
			  "aiSpeakWait( $navajas, \"lipsync_nava_takthatbitch\" );\n\taiScriptedAnimWait( $navajas, \"turn_180\", 0, 0 );", 1 },
		};
		if ( !Awakening_ApplyCorrections( source, fourthCryoEdits, sizeof( fourthCryoEdits ) / sizeof( fourthCryoEdits[0] ) ) ) { return false; }
	}
	if ( cryoVersion5 ) {
		// docs/dev/awakening-missions.md, "M08 revision 5".
		static const awakeningCorrection_t fifthCryoEdits[] = {
			// trigger_once_16 gives "Cryogenic Security Station and Deep Freeze
			// Laboratory" and the map places its completion item, but nothing
			// collects it: the objective stayed open beside the next one. The
			// laboratory is secured when the cooling stops and its exit opens.
			// The item ignores the trigger unless the objective was given.
			{ "$freezer_doors2_frame.setShaderParm( 7, 1 );",
			  "$freezer_doors2_frame.setShaderParm( 7, 1 );\n"
			  "\tif ( $item_objectivecomplete_3 ) { sys.trigger( $item_objectivecomplete_3 ); }", 1 },
			// exit_trigger (target_exitareaalert_1, over the ladder down to
			// M09) waits to be armed (triggerFirst), as m03's and m06's do,
			// and nothing armed it: the HUD never pointed at the exit.
			// Navajas going down the ladder is where the level leads on.
			{ "aiScriptedAnimWait( $navajas, \"cr_ladder_descend\", 0, 0 );",
			  "if ( $exit_trigger ) { sys.trigger( $exit_trigger ); }\n"
			  "\taiScriptedAnimWait( $navajas, \"cr_ladder_descend\", 0, 0 );", 1 },
		};
		if ( !Awakening_ApplyCorrections( source, fifthCryoEdits, sizeof( fifthCryoEdits ) / sizeof( fifthCryoEdits[0] ) ) ) { return false; }
	}
	if ( cryoVersion6 ) {
		// docs/dev/awakening-missions.md, "Cryofac's ceiling drop". The
		// Valkaryne's Cryofac takes share one hanging pose: cr_idle_land_attack
		// holds it 235.2 units higher and 8.6 further forward than the
		// cr_idle_upside_down loop, then drops 51 units (feet 485 -> 434 above
		// its origin) and strikes below. Nothing played the drop, and the loop
		// hung her 70 units under the freezer's ceiling. She now hangs from the
		// real ceiling, facing the mark Darnell falls back to, and drops on him;
		// his death waits for her first thrust (frames 68-72, 2.8-3.0 s).
		// Both takes switch her collision and gravity back on (frames 193 and
		// 66), so she is held by a bind instead of by physics.
		static const awakeningCorrection_t sixthCryoEdits[] = {
			{ "void StartValkaryne()\n{", R"script(vector openq4_valkLandOrigin;

void openq4_valkCeilingHang()
{
	entity valk;
	vector origin;
	vector forward;
	valk = sys.getEntity( "valkaryne" );
	if ( !valk ) { return; }
	origin = valk.getWorldOrigin();
	forward = sys.angToForward( valk.getAngles() );
	sys.trace( origin, origin + '0 0 1024', '0 0 0', '0 0 0', 1, valk );
	// after the drop her feet meet the ceiling
	openq4_valkLandOrigin = sys.getTraceEndPos() - '0 0 434' - forward * 8.6;
	valk.disableClip();
	valk.setOrigin( openq4_valkLandOrigin + forward * 8.6 + '0 0 235.2' );
	valk.bind( $darnell_pos_6 );
}

void openq4_valkCeilingDrop()
{
	entity valk;
	valk = sys.getEntity( "valkaryne" );
	if ( !valk ) { return; }
	valk.unbind();
	valk.setOrigin( openq4_valkLandOrigin );
	valk.bind( $darnell_pos_6 );
	aiScriptedAnim( valk, "cr_idle_land_attack", 0, 0 );
	while ( 1 ) {
		sys.waitFrame();
		if ( !sys.getEntity( "valkaryne" ) ) { return; }
		if ( valk.scriptedDone() ) { break; }
	}
	aiScriptedAnimLoop( valk, "cr_ceiling_idle", 4 );
}

void StartValkaryne()
{)script", 1 },
			{ "aiScriptedAnim( $valkaryne, \"cr_idle_upside_down\", 0, 0 );",
			  "openq4_valkCeilingHang();\n\taiScriptedAnim( $valkaryne, \"cr_idle_upside_down\", 0, 0 );", 1 },
			{ "aiScriptedAnimWait( $darnell, \"pain1\", 0, 1 );",
			  "thread openq4_valkCeilingDrop();\n\tsys.wait( 2.9 );\n\taiScriptedAnimWait( $darnell, \"pain1\", 0, 1 );", 1 },
		};
		if ( !Awakening_ApplyCorrections( source, sixthCryoEdits, sizeof( sixthCryoEdits ) / sizeof( sixthCryoEdits[0] ) ) ) { return false; }
	}
	if ( version3 ) {
		static const awakeningCorrection_t thirdFinaleEdits[] = {
			// The bomb is ready at this warning. The ensuing scripted death must
			// not leave "protect Navajas while he plants the bomb" active for
			// the rest of the mission. Capture the authored/localized title
			// before collecting the objective removes its source entity.
			{ "void animateNavajas()\n{",
			  "float openq4_escortComplete = 0;\nstring openq4_escortTitle;\n"
			  "void openq4_completeEscort() {\n"
			  "\tentity completion;\n"
			  "\tif ( openq4_escortComplete || openq4_escortTitle == \"\" ) { return; }\n"
			  "\tsys.setSpawnArg( \"objectivetitle\", openq4_escortTitle );\n"
			  "\tsys.setSpawnArg( \"inv_objective\", \"1\" );\n"
			  "\tcompletion = sys.spawn( \"item_objectivecomplete\" );\n"
			  "\tif ( !completion ) { return; }\n"
			  "\tcompletion.setKey( \"objEnabled\", \"1\" );\n"
			  "\tsys.trigger( completion );\n\topenq4_escortComplete = 1;\n"
			  "}\n\nvoid animateNavajas()\n{", 1 },
			{ "void main()\n{", "void main()\n{\n\topenq4_escortTitle = $obj_project_navajas.getKey( \"objectivetitle\" );", 1 },
			{ "thread navaSpeaks08();", "thread navaSpeaks08();\n\topenq4_completeEscort();", 1 },
			// The approach trigger starts the collapse before the player can
			// cross: deleting this 128-unit stair section leaves a 64-unit rise
			// beyond the 48-unit jump. The existing far-landing trigger is the
			// clearance signal, so collapse behind the player instead.
			{ "void stairsBreak()\n{", "void stairsBreak()\n{\n"
			  "\twhile ( sys.getEntity( \"trigger_once_25\" ) ) { sys.wait( 0.1 ); }", 1 },
		};
		if ( !Awakening_ApplyCorrections( source, thirdFinaleEdits, sizeof( thirdFinaleEdits ) / sizeof( thirdFinaleEdits[0] ) ) ) { return false; }
		source.Replace( "namespace oq4_m09_v2", "namespace oq4_m09_v3" );
	}
	if ( version4 ) {
		// Keep every published revision immutable for save recompilation.
		source.Replace( "namespace oq4_m09_v3", "namespace oq4_m09_v4" );
		static const awakeningCorrection_t fourthFinaleEdits[] = {
			{ "void exitDoorOneDisable()\n{", R"script(void openq4_sealDoor( entity panel, entity first, entity second ) {
	if ( !panel || !first || !second || VALK_ALIVE || panel.getIntKey( "openq4_sealing" ) ) { return; }
	panel.setKey( "openq4_sealing", "1" );
	panel.setGuiParm( "noninteractive", "1" );
	// start_open swaps POS1/POS2: open() moves these doors to the authored
	// closed origins. Confirm BOTH leaves arrived, including after a blockage.
	first.open();
	while ( sys.vecLength( first.getOrigin() - first.getVectorKey( "origin" ) ) > 1 ||
	        sys.vecLength( second.getOrigin() - second.getVectorKey( "origin" ) ) > 1 ) {
		sys.wait( 0.1 );
		first.open();
	}
	panel.setKey( "openq4_sealed", "1" );
}

void exitDoorOneDisable()
{)script", 1 },
			{ "$exitdooronepanel.setGuiParm( \"noninteractive\", \"1\" );\n\tsys.wait( 2 );\n\tEXIT_DOOR_ONE_CLOSED = true;",
			  "if ( !$exitdooronepanel ) { return; }\n\topenq4_sealDoor( $exitdooronepanel, $func_door_144, $func_door_143 );\n\tEXIT_DOOR_ONE_CLOSED = $exitdooronepanel.getIntKey( \"openq4_sealed\" );", 1 },
			{ "$exitdoortwopanel.setGuiParm( \"noninteractive\", \"1\" );\n\tsys.wait( 2 );\n\tEXIT_DOOR_TWO_CLOSED = true;",
			  "if ( !$exitdoortwopanel ) { return; }\n\topenq4_sealDoor( $exitdoortwopanel, $func_door_145, $func_door_146 );\n\tEXIT_DOOR_TWO_CLOSED = $exitdoortwopanel.getIntKey( \"openq4_sealed\" );", 1 },
			{ "$exitdoorthreepanel.setGuiParm( \"noninteractive\", \"1\" );\n\tsys.wait( 2 );\n\tEXIT_DOOR_THREE_CLOSED = true;",
			  "if ( !$exitdoorthreepanel ) { return; }\n\topenq4_sealDoor( $exitdoorthreepanel, $func_door_147, $func_door_148 );\n\tEXIT_DOOR_THREE_CLOSED = $exitdoorthreepanel.getIntKey( \"openq4_sealed\" );", 1 },
		};
		if ( !Awakening_ApplyCorrections( source, fourthFinaleEdits, sizeof( fourthFinaleEdits ) / sizeof( fourthFinaleEdits[0] ) ) ) { return false; }
	}
	if ( version5 ) {
		source.Replace( "namespace oq4_m09_v4", "namespace oq4_m09_v5" );
		static const awakeningCorrection_t fifthFinaleEdits[] = {
			// The map places "Escape Cryo Facility" as a completion item beside
			// its objective, and nothing ever collected it: the campaign ended
			// with its last objective still open. Boarding is the escape; the
			// guard above has already reserved it.
			{ "\tPLAYER_ON_DROPSHIP = true;\n", "\tPLAYER_ON_DROPSHIP = true;\n\tthread m10_completeObjective( 2 );\n", 1 },
			// The second refinery tower waited on the first tower's part, which
			// is at rest, so its light faded while its own part still moved.
			{ "$steamer_2_part_2.move( DOWN, 60 );\n\t\tsys.waitFor( $steamer_1_part_2 );",
			  "$steamer_2_part_2.move( DOWN, 60 );\n\t\tsys.waitFor( $steamer_2_part_2 );", 1 },
			// Two entry points start the shaft explosions: the 15-second
			// timeout below and the trigger on the lift ride. A second run
			// toggles every trigger_hurt it reaches back off. Run it once.
			{ "void escapeSeqExplosions()\n{", "float openq4_escapeExplosions = 0;\n\nvoid escapeSeqExplosions()\n{\n"
			  "\tif ( openq4_escapeExplosions ) { return; }\n\topenq4_escapeExplosions = 1;", 1 },
			// trigger_once_77 is the first shaft's retreat: the fourth spline
			// takes her down the tunnel. The four triggers share one counter,
			// so a player who skipped an earlier one made the retreat replay an
			// earlier spline, and she stayed to fire on the exit pipes.
			// Past the counter's range, a skipped trigger reached later leaves
			// her at the tunnel instead of restarting a spline.
			{ "void valk01_attacks_player()\n{", "void openq4_valk01_retreat()\n{\n"
			  "\tintValk01_moving = 5;\n\t$mvr_valk01.time( 6 );\n\t$mvr_valk01.accelTime( 0.5 );\n"
			  "\t$mvr_valk01.decelTime( 0.5 );\n\t$valkaryne01.becomePassive( 1 );\n"
			  "\t$mvr_valk01.startSpline( $spline_valk04 );\n\tsys.waitFor( $mvr_valk01 );\n}\n\n"
			  "void valk01_attacks_player()\n{", 1 },
			// valk_speaker_15 to _26 are twelve recorded, global taunts the map
			// numbers in the writers' order between the dome room's line (_14)
			// and the boss's own three (_27 intro, _28 undock, _29 death), and
			// nothing plays them. The fight is where she still speaks: give
			// them to it, once each and in that order, clear of her own lines.
			{ "void initValk()\n{", R"script(float openq4_valkQuietUntil = 0;
float openq4_valkTaunt = 0;

void openq4_valkTaunts()
{
	float n;
	entity speaker;
	// the intro line (_27, 8 s) is still playing as the fight opens
	sys.wait( 14 );
	for ( n = 15; n <= 26; n++ ) {
		while ( VALK_ALIVE && sys.getTime() < openq4_valkQuietUntil ) { sys.wait( 0.5 ); }
		if ( !VALK_ALIVE ) { return; }
		speaker = sys.getEntity( "valk_speaker_" + n );
		if ( speaker ) {
			openq4_valkTaunt = n;
			sys.trigger( speaker );
		}
		// the longest take is 6.4 s
		sys.wait( 7 + 9 + sys.random( 6 ) );
	}
	openq4_valkTaunt = 0;
}

void openq4_valkSilence()
{
	entity speaker;
	if ( openq4_valkTaunt ) {
		speaker = sys.getEntity( "valk_speaker_" + openq4_valkTaunt );
		if ( speaker ) { speaker.Off(); }
	}
}

void initValk()
{
	thread openq4_valkTaunts();)script", 1 },
			// The sphere's death leads to her undock line 8 s later (3.7 s).
			{ "void makSphereDead()\n{", "void makSphereDead()\n{\n\topenq4_valkQuietUntil = sys.getTime() + 13;", 1 },
			// Her death line must not play over a taunt.
			{ "\tsys.trigger( $valk_speaker_29 );", "\topenq4_valkSilence();\n\tsys.trigger( $valk_speaker_29 );", 1 },
		};
		if ( !Awakening_ApplyCorrections( source, fifthFinaleEdits, sizeof( fifthFinaleEdits ) / sizeof( fifthFinaleEdits[0] ) ) ) { return false; }
	}
	if ( version6 ) {
		source.Replace( "namespace oq4_m09_v5", "namespace oq4_m09_v6" );
		static const awakeningCorrection_t sixthFinaleEdits[] = {
			// The first shaft's Valkaryne is placed plugged in (the map's own
			// preview pose) and passive, on an unseen mover. Until she attacks
			// at the z 672 floor the script never docked her, so she could be
			// shot dead from the first walkway, leaving every later call on
			// her to end its thread. Plugged in from the start she is immune,
			// as the script's two attacking Valkarynes are.
			{ "\t$valkaryne01.becomePassive( 1 );\n\t//aiScriptedAnimLoop( $valkaryne01, \"idle\", 10 );",
			  "\t$valkaryne01.becomePassive( 1 );\n\tentValkaryne = $valkaryne01;\n\tentValkaryne.docked();\n"
			  "\t//aiScriptedAnimLoop( $valkaryne01, \"idle\", 10 );", 1 },
			// Her four splines take six seconds each, and the first two are
			// about 650 units long: her walking pace (193 units a stride, 114
			// units a second). She rode them frozen in her standing pose. Her
			// legs now work for as long as a spline carries her; bound to the
			// mover, the walk's own travel is not applied.
			{ "void valk01_moves()\n{", R"script(void openq4_valk01_stride()
{
	entity valk;
	vector last;
	valk = sys.getEntity( "valkaryne01" );
	if ( !valk ) { return; }
	valk.scriptedAnim( "walk", 8, 1, 0 );
	// sys.waitFor returns at once for a spline: watch the mover itself
	sys.wait( 1 );
	last = $mvr_valk01.getWorldOrigin() + '0 0 64';
	while ( sys.vecLength( $mvr_valk01.getWorldOrigin() - last ) > 0.5 ) {
		last = $mvr_valk01.getWorldOrigin();
		sys.wait( 0.25 );
	}
	valk = sys.getEntity( "valkaryne01" );
	if ( valk ) { valk.scriptedStop(); }
}

void valk01_moves()
{)script", 1 },
			{ "$mvr_valk01.startSpline( $spline_valk01 );", "thread openq4_valk01_stride();\n\t\t$mvr_valk01.startSpline( $spline_valk01 );", 1 },
			{ "$mvr_valk01.startSpline( $spline_valk02 );", "thread openq4_valk01_stride();\n\t\t$mvr_valk01.startSpline( $spline_valk02 );", 1 },
			{ "$mvr_valk01.startSpline( $spline_valk03 );", "thread openq4_valk01_stride();\n\t\t$mvr_valk01.startSpline( $spline_valk03 );", 1 },
			// the fourth spline starts from her retreat as well as her counter
			{ "$mvr_valk01.startSpline( $spline_valk04 );", "thread openq4_valk01_stride();\n\t\t$mvr_valk01.startSpline( $spline_valk04 );", 2 },
			// Both opening objectives were given in one frame, and the HUD
			// announces only the newest: "Confront The Valkaryne", the level's
			// goal, was never shown. The escort objective follows it. Its own
			// thread keeps the opening's clock (the egg, the fog) as it was.
			{ "p = sys.getEntity( \"obj_project_navajas\" );\n\tif ( p ) { sys.trigger( p ); }",
			  "thread openq4_escortObjective();", 1 },
			{ "void m10_giveObjective( float n )\n{", R"script(void openq4_escortObjective()
{
	entity p;
	sys.wait( 4 );
	p = sys.getEntity( "obj_project_navajas" );
	if ( p ) { sys.trigger( p ); }
}

void m10_giveObjective( float n )
{)script", 1 },
			// The egg's descent owns $mover_icecube for about 81 seconds. The
			// bottom-of-shaft trigger rebinds and moves it at once, so a quick
			// descent left it stopped in mid-air beside the closed tube. The
			// hand-off waits for the descent, or for the time it takes.
			{ "void moveIceCubeDown()\n{", "float openq4_eggParked = 0;\n\nvoid moveIceCubeDown()\n{", 1 },
			{ "\t$mover_icecube_trackthing.moveTo( $cube_null_1 );\n\tsys.waitFor( $mover_icecube_trackthing );\n}",
			  "\t$mover_icecube_trackthing.moveTo( $cube_null_1 );\n\tsys.waitFor( $mover_icecube_trackthing );\n"
			  "\topenq4_eggParked = 1;\n}", 1 },
			{ "\t//Move the Valk into the tube\n\t$mover_icecube.bind( $mover_icecube_trackthing );",
			  "\twhile ( !openq4_eggParked && sys.getTime() < 100 ) { sys.wait( 0.25 ); }\n"
			  "\t//Move the Valk into the tube\n\t$mover_icecube.bind( $mover_icecube_trackthing );", 1 },
			// The second shaft's checkpoint is taken before Navajas's death, a
			// scene of about 45 seconds with no camera to skip: every death on
			// the descent replayed it. Take one more as the descent opens.
			// The exit door at the bottom unlocks only from trigger_once_105,
			// on the last pipe 296 units above it; a player who left the pipes
			// early and lived stood at a locked door with the fog coming down.
			// Reaching the floor unlocks it as the pipe does.
			{ "void navajasDies()\n{", R"script(void openq4_shaft2Floor()
{
	vector at;
	entity gone;
	while ( sys.getEntity( "trigger_once_105" ) ) {
		at = $player1.getWorldOrigin();
		if ( at_z < -1300 ) {
			gone = sys.getEntity( "trigger_once_105" );
			if ( gone ) { gone.remove(); }
			gone = sys.getEntity( "valk_attacker01" );
			if ( gone ) { gone.remove(); }
			$func_door_95.lock( 0 );
			return;
		}
		sys.wait( 0.5 );
	}
}

void navajasDies()
{)script", 1 },
			{ "\tentValkaryne = $valk_attacker01;\n\tentValkaryne.docked();\n}",
			  "\tentValkaryne = $valk_attacker01;\n\tentValkaryne.docked();\n"
			  "\tsys.trigger( $SAVEME_BITCH );\n\tthread openq4_shaft2Floor();\n}", 1 },
			// The lift's music (48 seconds) was left playing under the boss's.
			{ "\tsys.trigger( $music_valk_intro );", "\t$music_elevator.Off();\n\tsys.trigger( $music_valk_intro );", 1 },
			// Markswell's call ("...get out of there, double time") started
			// 12.75 seconds after her death, and the arena turns lethal at
			// 22.75, five seconds into that line. The call and the objective
			// start with the last explosion instead, four seconds sooner; the
			// arena's own timer is untouched.
			{ "\t//blow some shit up and stuff\n\tsys.wait( 4 );\n\tthread m10_giveObjective( 2 );\n\tthread markswellIsMrObvious();",
			  "\tthread m10_giveObjective( 2 );\n\tthread markswellIsMrObvious();\n\t//blow some shit up and stuff\n\tsys.wait( 4 );", 1 },
			// The shaft's "did not board" timeout fires 15 seconds in unless
			// the lift has carried the player past a trigger 4.5 seconds up.
			// Starting the lift late in that window ran the explosions with no
			// head start and killed the player on it. A lift already moving
			// is boarded: the trigger on the ride starts them with their 40.
			{ "\tsys.wait( 15 );\n\tif( !PLAYER_ON_EXIT_ELEVATOR ) {\n\t\tthread escapeSeqExplosions();",
			  "\tsys.wait( 15 );\n\tif( !PLAYER_ON_EXIT_ELEVATOR && !$exit_elevator.isMoving() ) {\n\t\tthread escapeSeqExplosions();", 1 },
			// The last checkpoint was taken two seconds into the dropship's
			// countdown, with the shaft's explosions already on their own
			// clock: a slow climb saved a position that could not be won. It
			// is taken as the lift arrives, where the margin is always the same.
			{ "\tsys.wait( 2 );\n\tsys.trigger( $SAVEME_BITCH );\n\tsys.waitFor( $mover_4door_5 );",
			  "\tsys.wait( 2 );\n\tsys.waitFor( $mover_4door_5 );", 1 },
			{ "void esc_elevatorUp()\n{", "void esc_elevatorUp()\n{\n\tsys.trigger( $SAVEME_BITCH );", 1 },
		};
		if ( !Awakening_ApplyCorrections( source, sixthFinaleEdits, sizeof( sixthFinaleEdits ) / sizeof( sixthFinaleEdits[0] ) ) ) { return false; }
	}
	return true;
}

static const char *Awakening_LateMissionScriptName( const char *filename ) {
	idStr path = filename;
	path.BackSlashesToSlashes();
	if ( g_awakeningLateMissions.GetBool() && Awakening_LateCampaignActive() && path.Icmp( awakeningM08Source ) == 0 ) {
		idStr source;
		if ( Awakening_LoadLateMissionScript( awakeningM08Version6, source ) ) {
			gameLocal.Printf( "Awakening M08: mission corrections v6 enabled\n" );
			return awakeningM08Version6;
		}
		gameLocal.Warning( "Awakening M08: unrecognized script; keeping installed mission behaviour" );
	}
	return filename;
}

void Awakening_PrepareLateMission( idDict &worldArgs ) {
	idStr map = gameLocal.GetMapName();
	map.BackSlashesToSlashes();
	map.StripFileExtension();

	if ( !g_awakeningLateMissions.GetBool() || !Awakening_LateCampaignActive() || map.Icmp( "maps/game/m09_valkaryne" ) != 0 ||
		idStr::Icmp( worldArgs.GetString( "call" ), "map_m09::main" ) != 0 ) {
		return;
	}
	// A custom sidecar owns the map; do not layer our revision over it.
	if ( fileSystem->ReadFile( "maps/game/m09_valkaryne.script", NULL, NULL ) > 0 ) { return; }
	idStr source;
	if ( !Awakening_LoadLateMissionScript( awakeningM09Version6, source ) ) {
		gameLocal.Warning( "Awakening M09: unrecognized script; keeping installed mission behaviour" );
		return;
	}
	gameLocal.program.CompileFile( awakeningM09Version6 );
	worldArgs.Set( "call", "oq4_m09_v6::main" );
	gameLocal.Printf( "Awakening M09: mission corrections v6 enabled\n" );
}

// True on Cryofac while it runs one of the corrected programs above.
static bool Awakening_CorrectedCryofac() {
	idStr map = gameLocal.GetMapName();
	map.BackSlashesToSlashes();
	map.StripFileExtension();
	if ( map.Icmp( "maps/game/m08_cryofac" ) != 0 ) { return false; }
	const function_t *main = gameLocal.program.FindFunction( "main" );
	idStr cryoProgram = main ? gameLocal.program.GetFilename( main->filenum ) : "";
	cryoProgram.BackSlashesToSlashes();
	return cryoProgram.Icmp( awakeningM08Version1 ) == 0 || cryoProgram.Icmp( awakeningM08Version2 ) == 0 ||
		cryoProgram.Icmp( awakeningM08Version3 ) == 0 || cryoProgram.Icmp( awakeningM08Version4 ) == 0 ||
		cryoProgram.Icmp( awakeningM08Version5 ) == 0 || cryoProgram.Icmp( awakeningM08Version6 ) == 0;
}

// Cryofac placements the recovered map gets wrong. Each repair names the
// value it replaces, so a custom map that moved the entity keeps its own.
static void Awakening_CorrectCryofacEntity( idDict &args ) {
	const idStr name = args.GetString( "name" );
	// Three speeders were parked over the squad's opening marks. Tak and
	// Navajas spawned inside two of them, and Navajas's first mark is 22 units
	// inside the third: he walked into it until the scripted-move watchdog
	// gave up 30 seconds later, holding the whole introduction. Each moves to
	// the nearest clear floor beside the same bike, keeping its facing.
	struct relocation_t { const char *name; const char *before; const char *after; };
	static const relocation_t relocations[] = {
		{ "tak",				"-2288 -6432 768",	"-2224 -6480 768" },
		{ "navajas",			"-2048 -6456 768",	"-2096 -6470 768" },
		{ "navajas_intropos_1",	"-2120 -6352 768",	"-2120 -6408 768" },
	};
	for ( int i = 0; i < sizeof( relocations ) / sizeof( relocations[0] ); ++i ) {
		if ( !name.Icmp( relocations[i].name ) && !idStr::Cmp( args.GetString( "origin" ), relocations[i].before ) ) {
			args.Set( "origin", relocations[i].after );
		}
	}
	// The cryodoors open from script (Tak's TakOpenDoor) or, for cryodoor 4,
	// on approach - never from their seal panels, which target nothing: a
	// player's press played the seal's "open" animation beside a shut door.
	const bool cryodoorSeal = !name.Icmpn( "cryodoor_", 9 ) && name.Length() > 15 && !name.Right( 6 ).Icmp( "_panel" ) &&
		!idStr::Icmp( args.GetString( "gui" ), "guis/common/strogg/generic_seal.gui" );
	if ( cryodoorSeal && args.FindKey( "target" ) == NULL ) {
		args.SetBool( "gui_noninteractive", true );
	}
	// Revision 6's ceiling drop: she faces darnell_pos_6, the mark Darnell
	// falls back to, from her recovered spot (yaw 111 = atan2( 104, -40 )),
	// so her land attack's thrusts reach him. Spawn facing sets both her
	// current and ideal yaw; a scripted turn would play while inverted.
	if ( !name.Icmp( "valkaryne" ) && !idStr::Cmp( args.GetString( "origin" ), "-1552 -584 -832" ) &&
		args.FindKey( "angle" ) == NULL && gameLocal.program.FindFunction( "openq4_valkCeilingDrop" ) != NULL ) {
		args.Set( "angle", "111" );
	}
}

void Awakening_DirectLateMissionEntity( idDict &args ) {
	if ( !Awakening_LateCampaignActive() ) { return; }
	idStr map = gameLocal.GetMapName();
	map.BackSlashesToSlashes();
	map.StripFileExtension();
	const bool correctedCryo = Awakening_CorrectedCryofac();
	const bool finaleVersion6 = gameLocal.program.FindFunction( "oq4_m09_v6::main" ) != NULL;
	const bool finaleVersion5 = finaleVersion6 || gameLocal.program.FindFunction( "oq4_m09_v5::main" ) != NULL;
	const bool finaleVersion4 = finaleVersion5 || gameLocal.program.FindFunction( "oq4_m09_v4::main" ) != NULL;
	const char *finaleNamespace = finaleVersion6 ? "oq4_m09_v6::" :
		gameLocal.program.FindFunction( "oq4_m09_v5::main" ) ? "oq4_m09_v5::" :
		gameLocal.program.FindFunction( "oq4_m09_v4::main" ) ? "oq4_m09_v4::" :
		gameLocal.program.FindFunction( "oq4_m09_v3::main" ) ? "oq4_m09_v3::" :
		gameLocal.program.FindFunction( "oq4_m09_v2::main" ) ? "oq4_m09_v2::" : "oq4_m09_v1::";
	const bool correctedFinale = map.Icmp( "maps/game/m09_valkaryne" ) == 0 &&
		gameLocal.program.FindFunction( va( "%smain", finaleNamespace ) ) != NULL;
	// These callbacks belong to encounters removed from the recovered maps.
	// Keep the trigger's surviving target chain (including escape frost and
	// taunt audio), but do not dispatch a nonexistent function. Never strip a
	// mapper's replacement implementation or affect the uncorrected baseline.
	if ( g_awakeningLateMissions.GetBool() && ( correctedCryo || correctedFinale ) ) {
		struct obsoleteCallback_t { const char *map; const char *entity; const char *key; const char *function; };
		static const obsoleteCallback_t obsolete[] = {
			{ "maps/game/m08_cryofac", "trigger_once_46", "call", "ValkaryneEscape" },
			{ "maps/game/m08_cryofac", "trigger_once_64", "call", "VO_9_5_1" },
			{ "maps/game/m08_cryofac", "trigger_relay_76", "call", "RemoveDoorIce3" },
			{ "maps/game/m08_cryofac", "lab1_scientist_1", "script_death", "FirstLabCleared" },
			{ "maps/game/m08_cryofac", "lab1_scientist_2", "script_death", "FirstLabCleared" },
			{ "maps/game/m09_valkaryne", "trigger_once_70", "call", "map_m09::spawnTactical02" },
			{ "maps/game/m09_valkaryne", "trigger_once_96", "call", "map_m09::spawnTrashCan01" },
		};
		for ( int i = 0; i < sizeof( obsolete ) / sizeof( obsolete[0] ); ++i ) {
			const obsoleteCallback_t &entry = obsolete[i];
			idStr correctedFunction = entry.function;
			if ( correctedFinale && correctedFunction.Icmpn( "map_m09::", 9 ) == 0 ) {
				correctedFunction = va( "%s%s", finaleNamespace, entry.function + 9 );
			}
			if ( map.Icmp( entry.map ) == 0 && !idStr::Icmp( args.GetString( "name" ), entry.entity ) &&
				!idStr::Icmp( args.GetString( entry.key ), entry.function ) && !gameLocal.program.FindFunction( entry.function ) &&
				!gameLocal.program.FindFunction( correctedFunction ) ) {
				args.Delete( entry.key );
			}
		}
	}
	if ( correctedFinale ) {
		if ( finaleVersion4 && !idStr::Icmpn( args.GetString( "team" ), "tunneldoors", 11 ) ) {
			args.SetBool( "no_touch", true );
			args.Set( "wait", "-1" );
		}
		if ( finaleVersion5 ) {
			// The lift call panel fires both relays on every press: its
			// ambush (dude1 walks back to the ledge and jumps again, in the
			// middle of the timed defence) and the third taunt (lights out,
			// the real panel hidden for 3.5 seconds). The puzzle's other
			// relays (trigger_relay_3/4/22/23) already fire once.
			if ( ( !idStr::Icmp( args.GetString( "name" ), "trigger_relay_7" ) &&
				   !idStr::Icmp( args.GetString( "call" ), "map_m09::domeRoomJump1" ) ) ||
				 ( !idStr::Icmp( args.GetString( "name" ), "trigger_relay_26" ) &&
				   !idStr::Icmp( args.GetString( "call" ), "map_m09::valktauntThree" ) ) ) {
				if ( args.FindKey( "wait" ) == NULL ) {
					args.Set( "wait", "-1" );
				}
			}
			// The retreat trigger always sends the first Valkaryne away.
			if ( !idStr::Icmp( args.GetString( "name" ), "trigger_once_77" ) &&
				 !idStr::Icmp( args.GetString( "call" ), "map_m09::valk01_moves" ) ) {
				args.Set( "call", va( "%sopenq4_valk01_retreat", finaleNamespace ) );
			}
		}
		if ( ( finaleVersion4 || gameLocal.program.FindFunction( "oq4_m09_v3::main" ) != NULL ) &&
			!idStr::Icmp( args.GetString( "name" ), "trigger_once_15" ) ) {
			// Both surviving actors lost their old leading underscore in the
			// recovered map; the trigger still points at the obsolete names.
			if ( !idStr::Icmp( args.GetString( "target" ), "_monster_iron_maiden_5" ) ) {
				args.Set( "target", "monster_iron_maiden_5" );
			}
			if ( !idStr::Icmp( args.GetString( "target2" ), "_env_wall_casket_5" ) ) {
				args.Set( "target2", "env_wall_casket_5" );
			}
		}
		for ( int i = 0; i < args.GetNumKeyVals(); ++i ) {
			const idKeyValue *kv = args.GetKeyVal( i );
			if ( kv->GetKey().Icmpn( "call", 4 ) == 0 && kv->GetValue().Icmpn( "map_m09::", 9 ) == 0 ) {
				idStr replacement = finaleNamespace;
				replacement += kv->GetValue().c_str() + 9;
				if ( gameLocal.program.FindFunction( replacement ) != NULL ) {
					args.Set( kv->GetKey(), replacement );
				}
			}
		}
		if ( !idStr::Icmp( args.GetString( "requestDocking" ), "valkaryne_dock" ) ) {
			args.Set( "requestDocking", va( "%svalkaryne_dock", finaleNamespace ) );
		}
	}
	if ( g_awakeningLateMissions.GetBool() && correctedCryo ) {
		Awakening_CorrectCryofacEntity( args );
	}
	if ( g_awakeningLateMissions.GetBool() && correctedCryo &&
		!idStr::Icmp( args.GetString( "name" ), "trigger_once_85" ) &&
		!idStr::Icmp( args.GetString( "call" ), "FlashLightsOut" ) &&
		gameLocal.program.FindFunction( "FlashLightsOff" ) != NULL ) {
		args.Set( "call", "FlashLightsOff" );
	}
}

#include "LateMissionDetails.inl"
