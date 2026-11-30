/*
 * openQ4 corrections to names the Awakening's content mistypes.
 * See LICENSES/QUAKE-4-SDK-EULA.rtf and ContentRepairs.h. Nothing recovered is
 * bundled: every replacement is a name the player's own installed content defines.
 * Evidence for each pair: docs/dev/awakening-missions.md, "Silent names".
 */

#include "ContentRepairs.h"

static idCVar g_awakeningContentRepairs( "g_awakeningContentRepairs", "1", CVAR_GAME | CVAR_BOOL,
	"Resolve the dialogue, sound and joint names the Awakening's content mistypes. 0 leaves them as the alpha has them: silent lines, missing effects and eyes at the feet" );

static bool Awakening_ContentRepairsActive( void ) {
	return !gameLocal.isMultiplayer && g_awakeningContentRepairs.GetBool() && FS_AwakeningActive();
}

/*
===============================================================================

	Dialogue

	idAI::Speak looks its key up in the speaker's spawn arguments and returns
	quietly when the key is absent, so a mistyped key drops the line without a
	warning. The generated <mission>_vo files hold the writers' text for every
	recorded line, which identifies the take each stale name meant.

===============================================================================
*/

// A sound declaration the content really has: not one the engine made up for a
// name it was asked for, which a missing sound also gets.
static bool Awakening_SoundDeclared( const char *name ) {
	const idDecl *decl = declManager->FindType( DECL_SOUND, name, false );
	return decl != NULL && !decl->IsImplicit() && decl->GetState() != DS_DEFAULTED;
}

// A declaration, or a sample named by its path. Voice samples are stored under
// the language's folder, which only the sample loader maps.
static bool Awakening_SoundPlayable( const char *name ) {
	idStr path = name;
	if ( path.Find( '/' ) < 0 ) {
		return Awakening_SoundDeclared( name );
	}
	// file lookups ignore case; a lower-case request is the portable one
	path.ToLower();
	if ( fileSystem->ReadFile( path, NULL, NULL ) > 0 ) {
		return true;
	}
	return path.Replace( "/vo/", va( "/vo_%s/", cvarSystem->GetCVarString( "sys_lang" ) ) ) &&
		fileSystem->ReadFile( path, NULL, NULL ) > 0;
}

static const char *Awakening_RevoicedSound( const char *sound );

typedef struct awakeningDialogueKey_s {
	const char *map;		// maps/game/<map>, without extension
	const char *entity;		// the map entity that speaks
	const char *key;		// the key the mission script speaks, or the game reads when the speaker is talked to
	const char *source;		// the speaker's key that holds the line, or the line's decl
} awakeningDialogueKey_t;

static const awakeningDialogueKey_t awakeningDialogueKeys[] = {
	// Navajas calls "Strogg!" as Tak sets the bunker charge. The script names
	// Tak's take of the word, which Navajas cannot speak; his own is recorded.
	{ "maps/game/m01_stranarus_trench1",	"navajas",			"lipsync_tak_strg1",		"lipsync_nava_strgg1" },
	{ "maps/game/m01_stranarus_trench2",	"navajas",			"lipsync_tak_strg1",		"lipsync_nava_strgg1" },
	// Tak at the second cellblock door, and Darnell's "Above us!" as the gunner
	// drops in: both keys lost their lipsync_ prefix.
	{ "maps/game/m04_prison",				"tak",				"tak_pris_door2",			"lipsync_tak_pris_door2" },
	{ "maps/game/m04_prison",				"darnell",			"vo_darn_aboveus",			"lipsync_darn_aboveus" },
	// Private Hoff is placed as a generic unarmed marine, without the dialogue
	// definition that carries his mumbling.
	{ "maps/game/m04_prison",				"insane_marine",	"lipsync_insane1_mumble",	"vo_insane1_mumble" },
	// The two Fox marines' third reply when talked to. The game reads
	// lipsync_talk_loop1, as every retail map spells it; this map alone has
	// lipsync_talk_loop_1, so Meakim and Pappas fell silent after two replies.
	{ "maps/game/m04_prison",				"sq2_marine_2",		"lipsync_talk_loop1",		"lipsync_talk_loop_1" },
	{ "maps/game/m04_prison",				"sq2_marine_3",		"lipsync_talk_loop1",		"lipsync_talk_loop_1" },
	// Meakim is scripted from his first appearance to his last, and his class
	// says talks 0, so the game answers the player's use as busy (idAI::TalkTo)
	// and his three talk replies never played: he had no busy replies, so he
	// said nothing. They are his busy replies, in order. He has no persona and
	// retail's marine class no voice set, so he was silent when the player shot
	// him (idAI::AnnounceFriendlyFire) or hurt him with splash damage (the pain
	// animations speak lipsync_pain). openQ4 recorded a fourth reply, friendly-
	// fire calls and pain sounds in his new voice only; they join while it
	// speaks (g_awakeningMeakimVoice). See docs/dev/voice-generation-breakdown.md,
	// "Meakim re-voiced".
	{ "maps/game/m04_prison",				"sq2_marine_2",		"lipsync_busy_1",			"lipsync_talk_primary" },
	{ "maps/game/m04_prison",				"sq2_marine_2",		"lipsync_busy_2",			"lipsync_talk_secondary" },
	{ "maps/game/m04_prison",				"sq2_marine_2",		"lipsync_busy_3",			"lipsync_talk_loop_1" },
	{ "maps/game/m04_prison",				"sq2_marine_2",		"lipsync_busy_4",			"vo_fox2_enjoyview" },
	{ "maps/game/m04_prison",				"sq2_marine_2",		"lipsync_checkfire1",		"vo_fox2_watchfire" },
	{ "maps/game/m04_prison",				"sq2_marine_2",		"lipsync_checkfire2",		"vo_fox2_lookasquib" },
	{ "maps/game/m04_prison",				"sq2_marine_2",		"lipsync_checkfire3",		"vo_fox2_threehours" },
	{ "maps/game/m04_prison",				"sq2_marine_2",		"lipsync_pain1",			"vo_fox2_pain1" },
	{ "maps/game/m04_prison",				"sq2_marine_2",		"lipsync_pain2",			"vo_fox2_pain2" },
	{ "maps/game/m04_prison",				"sq2_marine_2",		"lipsync_pain3",			"vo_fox2_pain3" },
	// Three misspelt keys: Navajas's reply to Tak's sightseeing, his alarm as
	// the cryocene floods in, and Tak's death at the Valkaryne's hands.
	{ "maps/game/m08_cryofac",				"navajas",			"lipsync_nava_smrttak",		"lipsync_nava_smarttak" },
	{ "maps/game/m08_cryofac",				"navajas",			"lipsync_nava_whathll",		"lipsync_nava_whathellgo" },
	{ "maps/game/m08_cryofac",				"tak",				"lipsync_tak_deathscrm",	"lipsync_tak_die" },
	// Mitchell's combat callouts in bio-processing: recorded and keyed on him,
	// but his persona drops the retail marine voice set (lipsync_marine_act1_3
	// is commented out), so he had no callouts and nothing spoke these. The
	// keys are the ones retail's marines are given: first sight of a new
	// enemy, with the player or a squadmate beside him, called left, right,
	// behind or plain (idAI::AnnounceNewEnemy), and timed combat chatter
	// (idAI::UpdateChatter, rate below). Only redshirt2: mitchell_to_die is
	// the Pain Lord cutscene's, where a callout would talk over the scene.
	{ "maps/game/m05_bio",					"redshirt2",		"lipsync_enemy_default1",	"lipsync_mitch_theycom" },
	{ "maps/game/m05_bio",					"redshirt2",		"lipsync_enemy_left1",		"lipsync_mitch_tolft" },
	{ "maps/game/m05_bio",					"redshirt2",		"lipsync_enemy_right1",		"lipsync_mitch_comingin" },
	{ "maps/game/m05_bio",					"redshirt2",		"lipsync_enemy_back1",		"lipsync_mitch_check6" },
	{ "maps/game/m05_bio",					"redshirt2",		"lipsync_enemy_back2",		"lipsync_mitch_theyflnk" },
	{ "maps/game/m05_bio",					"redshirt2",		"lipsync_chatter_combat1",	"lipsync_mitch_takeco" },
	{ "maps/game/m05_bio",					"redshirt2",		"lipsync_chatter_combat2",	"lipsync_mitch_covm" },
	{ "maps/game/m05_bio",					"redshirt2",		"lipsync_chatter_combat3",	"lipsync_mitch_underhvyfr" },
	{ "maps/game/m05_bio",					"redshirt2",		"lipsync_chatter_combat4",	"lipsync_mitch_getdwn" },
};

typedef struct awakeningChatterRate_s {
	const char *map;		// maps/game/<map>, without extension
	const char *entity;		// the map entity given combat chatter above
	const char *seconds;	// chatter_rate_combat: a line about this often, give or take a quarter
} awakeningChatterRate_t;

// idAI::UpdateChatter says nothing without a rate. Retail's quickest chatterers
// grunt every 4 to 9 seconds; a squadmate's words would grate at that pace.
static const awakeningChatterRate_t awakeningChatterRates[] = {
	{ "maps/game/m05_bio",	"redshirt2",	"25" },
};

// m01's script sets the squad's talk replies to the names of other keys
// ($darnell.setKey( "lipsync_talk_primary", "lipsync_darn_theywait" )) where
// retail sets the line ("vo_1_1_1_46_1"). idAI::Speak reads the key once, so
// all 23 replies asked for a sound named after a key and sounded the
// missing-sample tone. Retail never stores a key name as a value.
const char *Awakening_DialogueValue( const idDict &args, const char *value ) {
	if ( !value || idStr::Icmpn( value, "lipsync_", 8 ) != 0 || !Awakening_ContentRepairsActive() ) {
		return value;
	}
	const char *line = args.GetString( value, "" );
	return line[ 0 ] ? line : value;
}

void Awakening_RestoreDialogueKeys( idDict &args ) {
	if ( !Awakening_ContentRepairsActive() ) {
		return;
	}
	const char *name = args.GetString( "name" );
	if ( !name[ 0 ] ) {
		return;
	}
	idStr map;
	for ( int i = 0; i < (int)( sizeof( awakeningDialogueKeys ) / sizeof( awakeningDialogueKeys[ 0 ] ) ); i++ ) {
		const awakeningDialogueKey_t &line = awakeningDialogueKeys[ i ];
		if ( idStr::Icmp( name, line.entity ) != 0 || args.FindKey( line.key ) != NULL ) {
			continue;
		}
		if ( !map.Length() ) {
			map = gameLocal.GetMapName();
			map.BackSlashesToSlashes();
			map.StripFileExtension();
		}
		if ( map.Icmp( line.map ) != 0 ) {
			continue;
		}
		// a key of the speaker's own definition, or the line's declaration in
		// the voice that speaks: a line recorded only in openQ4's voice has no
		// declaration under its own name, so it joins only while that voice speaks
		const char *recorded = idStr::Icmpn( line.source, "lipsync_", 8 ) == 0 ? args.GetString( line.source ) :
			Awakening_RevoicedSound( line.source );
		if ( !recorded[ 0 ] || !Awakening_SoundDeclared( recorded ) ) {
			continue;
		}
		args.Set( line.key, recorded );
		gameLocal.DPrintf( "Awakening: '%s' speaks '%s' as '%s'\n", name, line.key, recorded );
	}
	for ( int i = 0; i < (int)( sizeof( awakeningChatterRates ) / sizeof( awakeningChatterRates[ 0 ] ) ); i++ ) {
		const awakeningChatterRate_t &rate = awakeningChatterRates[ i ];
		if ( idStr::Icmp( name, rate.entity ) != 0 || args.FindKey( "chatter_rate_combat" ) != NULL ||
			args.MatchPrefix( "lipsync_chatter_combat" ) == NULL ) {
			continue;
		}
		if ( !map.Length() ) {
			map = gameLocal.GetMapName();
			map.BackSlashesToSlashes();
			map.StripFileExtension();
		}
		if ( map.Icmp( rate.map ) == 0 ) {
			args.Set( "chatter_rate_combat", rate.seconds );
		}
	}
}

// on_activate is a Doom 3 key no Quake 4 code reads. The races' riders name
// their seated pose in it; the race scripts loop that pose on the riders they
// script, but m07_race1 never does, so its Tak and Darnell stood upright on
// their speeders. A rider whose own model has the pose holds it once awake
// (idAI::State_WakeUp), until a script plays something else. Prisoner poses
// need a different model and are repaired per map (CampaignRepairs.inl).
void Awakening_RestoreActivationPose( idDict &args ) {
	if ( !Awakening_ContentRepairsActive() || args.FindKey( "oq4_activatePose" ) != NULL ) {
		return;
	}
	const char *pose = args.GetString( "on_activate" );
	if ( idStr::Icmp( pose, "speeder_idle" ) != 0 || !args.GetString( "bind" )[ 0 ] ) {
		return;
	}
	const idDeclModelDef *model = static_cast<const idDeclModelDef *>(
		declManager->FindType( DECL_MODELDEF, args.GetString( "model" ), false ) );
	if ( model != NULL && model->GetAnim( pose ) ) {
		args.Set( "oq4_activatePose", pose );
	}
}

/*
===============================================================================

	The Valkaryne's voice

	openQ4's own voice for her (docs/dev/voice-generation-breakdown.md, "The
	Valkaryne re-voiced"): original audio in content/baseoq4/pak0, declared in
	sound/openq4_valkaryne.sndshd as oq4_<name> for each of her sounds it
	replaces, with the original's distances, volume and caption. Her sounds
	reach the game by a speaker's s_shader, a radio call and her definition's
	snd_* keys, so each of those asks here. Content without an oq4_ declaration
	for a sound keeps the alpha's recording.

===============================================================================
*/

static idCVar g_awakeningValkaryneVoice( "g_awakeningValkaryneVoice", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
	"The Valkaryne's voice in The Awakening: 1 openQ4's synthesized voice, 0 the alpha's recordings. "
	"Speakers and her own sounds follow it when a level starts, radio lines at once" );

static const char *Awakening_ValkaryneSound( const char *sound ) {
	if ( !sound || !sound[ 0 ] || gameLocal.isMultiplayer || !g_awakeningValkaryneVoice.GetBool() || !FS_AwakeningActive() ||
		( idStr::Icmpn( sound, "vo_valk_", 8 ) != 0 && idStr::Icmpn( sound, "valkaryne_", 10 ) != 0 ) ) {
		return sound;
	}
	const idDecl *decl = declManager->FindType( DECL_SOUND, va( "oq4_%s", sound ), false );
	if ( decl == NULL || decl->IsImplicit() || decl->GetState() == DS_DEFAULTED ) {
		return sound;
	}
	return decl->GetName();
}

// A speaker's sound, and her definition's sound keys, set on the map entity:
// the definition's defaults never override a key the entity already has.
static void Awakening_SwapValkaryneSounds( idDict &args ) {
	const idKeyValue *speaker = args.FindKey( "s_shader" );
	if ( speaker != NULL ) {
		const char *swapped = Awakening_ValkaryneSound( speaker->GetValue().c_str() );
		if ( swapped != speaker->GetValue().c_str() ) {
			args.Set( "s_shader", swapped );
		}
	}
	const char *classname = args.GetString( "classname" );
	if ( idStr::Icmp( classname, "monster_q4x_valkaryne" ) != 0 ) {
		return;
	}
	const idDeclEntityDef *def = gameLocal.FindEntityDef( classname, false );
	if ( def == NULL ) {
		return;
	}
	for ( const idKeyValue *kv = def->dict.MatchPrefix( "snd_" ); kv != NULL; kv = def->dict.MatchPrefix( "snd_", kv ) ) {
		if ( args.FindKey( kv->GetKey() ) != NULL ) {
			continue;
		}
		const char *swapped = Awakening_ValkaryneSound( kv->GetValue().c_str() );
		if ( swapped != kv->GetValue().c_str() ) {
			args.Set( kv->GetKey(), swapped );
		}
	}
}

/*
===============================================================================

	Re-voiced characters

	Characters openQ4 gives a new voice for every line they speak (docs/dev/
	voice-generation-breakdown.md): Darnell, Strauss, Tak, Markswell, Mitchell, Navajas, Dekard, Meakim and
	Lieutenant Rose, who is only ever heard by radio. Each one's audio is in
	content/baseoq4/pak3, declared in sound/openq4_<character>.sndshd as
	oq4_<name> for each line it replaces, with the original's distances and
	volume, and lipsync/openq4_<character>.lipsync gives each oq4_<name> its
	caption and the original's mouth shapes retimed to the new take. A line
	reaches the game by a dialogue key the speaker holds (face to face), a
	speaker's s_shader or a radio call; each asks here. The declaration's file
	says whose line it is, so each character follows its own setting, and a
	name without an oq4_ declaration keeps the alpha's recording. A line both
	spoken face to face and played by radio also has oq4_<name>_radio, a copy
	through retail Quake 4's radio, which the radio plays.

===============================================================================
*/

static idCVar g_awakeningDarnellVoice( "g_awakeningDarnellVoice", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
	"Darnell's voice in The Awakening: 1 openQ4's new voice, 0 the alpha's recordings. "
	"Characters follow it when a level starts, radio lines at once" );

static idCVar g_awakeningStraussVoice( "g_awakeningStraussVoice", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
	"Strauss's voice in The Awakening: 1 openQ4's new voice, 0 the alpha's recordings. "
	"His combat barks stay retail Quake 4's. Characters follow it when a level starts" );

static idCVar g_awakeningTakVoice( "g_awakeningTakVoice", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
	"Tak's voice in The Awakening: 1 openQ4's new voice, 0 the alpha's recordings. "
	"Characters follow it when a level starts, radio lines at once" );

static idCVar g_awakeningMarkswellVoice( "g_awakeningMarkswellVoice", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
	"Lieutenant Markswell's voice in The Awakening: 1 openQ4's new voice, 0 the alpha's recordings. "
	"Characters follow it when a level starts, radio lines at once" );

static idCVar g_awakeningMitchellVoice( "g_awakeningMitchellVoice", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
	"Mitchell's voice in The Awakening: 1 openQ4's new voice, 0 the alpha's recordings. "
	"Characters follow it when a level starts, radio lines at once" );

static idCVar g_awakeningNavajasVoice( "g_awakeningNavajasVoice", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
	"Navajas's voice in The Awakening: 1 openQ4's new voice, 0 the alpha's recordings. "
	"Characters follow it when a level starts, radio lines at once" );

static idCVar g_awakeningDekardVoice( "g_awakeningDekardVoice", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
	"Dekard's voice in The Awakening: 1 openQ4's new voice, 0 the alpha's recordings. "
	"Characters follow it when a level starts, radio lines at once" );

static idCVar g_awakeningMeakimVoice( "g_awakeningMeakimVoice", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
	"Private Meakim's voice in The Awakening: 1 openQ4's new voice, 0 the alpha's recordings. "
	"Characters follow it when a level starts" );

static idCVar g_awakeningRoseVoice( "g_awakeningRoseVoice", "1", CVAR_GAME | CVAR_ARCHIVE | CVAR_BOOL,
	"Lieutenant Rose's voice in The Awakening (Fox squad's radio in the prison): 1 openQ4's new voice, "
	"0 the alpha's recordings. Radio lines follow it at once" );

typedef struct awakeningRevoiced_s {
	const char *file;		// the declarations' file, without its folder
	idCVar *setting;
} awakeningRevoiced_t;

static const awakeningRevoiced_t awakeningRevoiced[] = {
	{ "openq4_darnell.sndshd",	&g_awakeningDarnellVoice },
	{ "openq4_strauss.sndshd",	&g_awakeningStraussVoice },
	{ "openq4_tak.sndshd",	&g_awakeningTakVoice },
	{ "openq4_markswell.sndshd",	&g_awakeningMarkswellVoice },
	{ "openq4_mitchell.sndshd",	&g_awakeningMitchellVoice },
	{ "openq4_navajas.sndshd",	&g_awakeningNavajasVoice },
	{ "openq4_dekard.sndshd",	&g_awakeningDekardVoice },
	{ "openq4_meakim.sndshd",	&g_awakeningMeakimVoice },
	{ "openq4_rose.sndshd",	&g_awakeningRoseVoice },
};

static const char *Awakening_RevoicedSound( const char *sound ) {
	if ( !sound || !sound[ 0 ] || gameLocal.isMultiplayer || !FS_AwakeningActive() ||
		idStr::Icmpn( sound, "oq4_", 4 ) == 0 || idStr::Icmpn( sound, "vo_", 3 ) != 0 ) {
		return sound;
	}
	const idDecl *decl = declManager->FindType( DECL_SOUND, va( "oq4_%s", sound ), false );
	if ( decl == NULL || decl->IsImplicit() || decl->GetState() == DS_DEFAULTED ) {
		return sound;
	}
	idStr file = decl->GetFileName();
	file.StripPath();
	for ( int i = 0; i < (int)( sizeof( awakeningRevoiced ) / sizeof( awakeningRevoiced[ 0 ] ) ); i++ ) {
		if ( file.Icmp( awakeningRevoiced[ i ].file ) == 0 ) {
			return awakeningRevoiced[ i ].setting->GetBool() ? decl->GetName() : sound;
		}
	}
	return sound;
}

// A line's radio copy and its caption, loaded with the level: nothing names
// them, so the media precache would not, and the radio would load them late.
static void Awakening_PrecacheRadioCopy( const char *revoiced ) {
	const idDecl *radio = declManager->FindType( DECL_SOUND, va( "%s_radio", revoiced ), false );
	if ( radio != NULL && !radio->IsImplicit() && radio->GetState() != DS_DEFAULTED ) {
		declManager->FindType( DECL_LIPSYNC, va( "subtitle/%s_radio", revoiced ), false );
	}
}

// A speaker's dialogue keys and sound, set on the map entity with the new
// names, so the level's media precache loads them; keys only the definition
// holds are copied onto the entity, which the definition never overrides.
static void Awakening_SwapRevoicedSounds( idDict &args ) {
	for ( int i = 0; i < args.GetNumKeyVals(); i++ ) {
		const idKeyValue *kv = args.GetKeyVal( i );
		if ( idStr::Icmpn( kv->GetKey().c_str(), "lipsync_", 8 ) != 0 && idStr::Icmp( kv->GetKey().c_str(), "s_shader" ) != 0 ) {
			continue;
		}
		const char *swapped = Awakening_RevoicedSound( kv->GetValue().c_str() );
		if ( swapped != kv->GetValue().c_str() ) {
			Awakening_PrecacheRadioCopy( swapped );
			args.Set( kv->GetKey(), swapped );
		}
	}
	const char *classname = args.GetString( "classname" );
	const idDeclEntityDef *def = classname[ 0 ] ? gameLocal.FindEntityDef( classname, false ) : NULL;
	if ( def == NULL ) {
		return;
	}
	for ( const idKeyValue *kv = def->dict.MatchPrefix( "lipsync_" ); kv != NULL; kv = def->dict.MatchPrefix( "lipsync_", kv ) ) {
		if ( args.FindKey( kv->GetKey() ) != NULL ) {
			continue;
		}
		const char *swapped = Awakening_RevoicedSound( kv->GetValue().c_str() );
		if ( swapped != kv->GetValue().c_str() ) {
			Awakening_PrecacheRadioCopy( swapped );
			args.Set( kv->GetKey(), swapped );
		}
	}
}

/*
===============================================================================

	The squad's combat barks

	Darnell's persona (persona_q4x_darnell_pfc) and Markswell's
	(persona_q4x_markswell_lt) inherit retail marine 2's voice set
	(lipsync_marine_act1_2): pain, death, the new-enemy calls, their kills, the
	player's kills, "man down" and friendly fire, all in retail's actor. A
	persona's keys are copied over the entity's own at spawn (idEntity::Spawn),
	so a map or class key cannot replace them. While a speaker's new voice
	speaks (g_awakeningDarnellVoice, g_awakeningMarkswellVoice), each of his
	families below is his own instead: his re-voiced takes where the alpha
	recorded one that fits, and openQ4's lines in his voice for the rest
	(docs/dev/voice-generation-breakdown.md, "Darnell's combat barks" and
	"Markswell's combat barks"). With his voice at 0 he keeps retail's set, as
	the alpha has it. Retail's enemy_behind keys are read by nothing: the game
	asks for enemy_back.

	The persona also overwrites a speaker's own replies when he is busy
	(Darnell in m02 and m04: "Darnell and Dekard, raising hell once again!";
	Markswell in m02: "I'd sure like to know how the EMP convoys are
	proceeding.", and m04: "Get moving Dekard, now!") with retail's "Move
	along. I'm busy."; a speaker with busy replies of its own keeps them.

===============================================================================
*/

typedef struct awakeningPersonaBark_s {
	const char *persona;	// the persona whose retail set the row replaces
	const char *family;		// the key family the game speaks: lipsync_<family>N
	const char *replaces;	// the persona's family it takes the place of
	const char *line;		// his line, by the alpha's name: the re-voice swap names his take
} awakeningPersonaBark_t;

// Each persona's rows together, and each of its families' rows together.
static const awakeningPersonaBark_t awakeningPersonaBarks[] = {
	{ "persona_q4x_darnell_pfc",	"pain",				"pain",				"vo_darn_pain" },			// "Urrggh!" (m02)
	{ "persona_q4x_darnell_pfc",	"pain",				"pain",				"vo_darn_pain2" },			// "Ugh!" (m02)
	{ "persona_q4x_darnell_pfc",	"pain",				"pain",				"vo_darn_pain3" },			// "Hngh!"
	{ "persona_q4x_darnell_pfc",	"pain",				"pain",				"vo_darn_pain4" },			// "Agh! Damn it!"
	{ "persona_q4x_darnell_pfc",	"death",			"death",			"vo_darn_die2" },			// "Aaarrgh!"
	{ "persona_q4x_darnell_pfc",	"death",			"death",			"vo_darn_die3" },			// "Ugh... damn..."
	{ "persona_q4x_darnell_pfc",	"death",			"death",			"vo_darn_die4" },			// "Nnnaargh!"
	{ "persona_q4x_darnell_pfc",	"enemy_default",	"enemy_default",	"vo_darn_strg1" },			// "Strogg!" (m01)
	{ "persona_q4x_darnell_pfc",	"enemy_default",	"enemy_default",	"vo_darn_strogg3" },		// "Strogg!" (m02)
	{ "persona_q4x_darnell_pfc",	"enemy_default",	"enemy_default",	"vo_darn_incom3" },			// "Incoming!" (m04)
	{ "persona_q4x_darnell_pfc",	"enemy_default",	"enemy_default",	"vo_darn_openfire" },		// "Open fire!" (m04)
	{ "persona_q4x_darnell_pfc",	"enemy_default",	"enemy_default",	"vo_darn_contact" },		// "Contact! Light 'em up!"
	{ "persona_q4x_darnell_pfc",	"enemy_default",	"enemy_default",	"vo_darn_whowants" },		// "Come on! Who wants some?!"
	{ "persona_q4x_darnell_pfc",	"enemy_high",		"enemy_high",		"vo_darn_aboveus" },		// "Above us!" (m04)
	{ "persona_q4x_darnell_pfc",	"enemy_high",		"enemy_high",		"vo_darn_uptop" },			// "Up top! They're up high!"
	{ "persona_q4x_darnell_pfc",	"enemy_left",		"enemy_left",		"vo_darn_contleft" },		// "Contact left!"
	{ "persona_q4x_darnell_pfc",	"enemy_left",		"enemy_left",		"vo_darn_onleft" },			// "On your left, Dekard!"
	{ "persona_q4x_darnell_pfc",	"enemy_right",		"enemy_right",		"vo_darn_rightside" },		// "Right side! Right side!"
	{ "persona_q4x_darnell_pfc",	"enemy_right",		"enemy_right",		"vo_darn_onright" },		// "They're comin' in on the right!"
	{ "persona_q4x_darnell_pfc",	"enemy_back",		"enemy_behind",		"vo_darn_behindus" },		// "Behind us!"
	{ "persona_q4x_darnell_pfc",	"enemy_back",		"enemy_behind",		"vo_darn_checksix" },		// "Dekard, check your six!"
	{ "persona_q4x_darnell_pfc",	"mandown",			"mandown",			"vo_darn_mandown" },		// "Man down! Damn it!"
	{ "persona_q4x_darnell_pfc",	"mandown",			"mandown",			"vo_darn_gotours" },		// "They got one of ours!"
	{ "persona_q4x_darnell_pfc",	"mandown",			"mandown",			"vo_darn_lostmarine" },		// "We lost a marine! Keep firin'!"
	{ "persona_q4x_darnell_pfc",	"victory",			"victory",			"vo_darn_gotone" },			// "Ha! Got one!"
	{ "persona_q4x_darnell_pfc",	"victory",			"victory",			"vo_darn_talkinabout" },	// "That's what I'm talkin' about!"
	{ "persona_q4x_darnell_pfc",	"victory",			"victory",			"vo_darn_scratchone" },		// "Scratch one Strogg!"
	{ "persona_q4x_darnell_pfc",	"victory",			"victory",			"vo_darn_whosnext" },		// "Who's next?!"
	{ "persona_q4x_darnell_pfc",	"victory",			"victory",			"vo_darn_downyougo" },		// "Down you go."
	{ "persona_q4x_darnell_pfc",	"niceshot",			"niceshot",			"vo_darn_darndekrais" },	// "Darnell and Dekard, raising hell once again!" (m02)
	{ "persona_q4x_darnell_pfc",	"niceshot",			"niceshot",			"vo_darn_squibsdont" },		// "The Squibs don't stand a chance!" (m02)
	{ "persona_q4x_darnell_pfc",	"niceshot",			"niceshot",			"vo_darn_justlikeold" },	// "Just like the good old days eh Deckard?" (m04)
	{ "persona_q4x_darnell_pfc",	"niceshot",			"niceshot",			"vo_darn_niceshotsarge" },	// "Nice shot, Sarge!"
	{ "persona_q4x_darnell_pfc",	"niceshot",			"niceshot",			"vo_darn_hellyeah" },		// "Hell yeah, Dekard! Keep 'em comin'!"
	{ "persona_q4x_darnell_pfc",	"checkfire",		"checkfire",		"vo_dar_tre_whatdoing" },	// "Dekard, what are you doing?" (m01)
	{ "persona_q4x_darnell_pfc",	"checkfire",		"checkfire",		"vo_darn_watchfire" },		// "Whoa! Watch your fire!"
	{ "persona_q4x_darnell_pfc",	"checkfire",		"checkfire",		"vo_darn_onyourside" },		// "Hey! I'm on your side, Dekard!"

	{ "persona_q4x_markswell_lt",	"pain",				"pain",				"vo_marks_pain1" },			// "Ngh!"
	{ "persona_q4x_markswell_lt",	"pain",				"pain",				"vo_marks_pain2" },			// "Agh! I'm hit."
	{ "persona_q4x_markswell_lt",	"pain",				"pain",				"vo_marks_pain3" },			// "Ugh! Keep firing!"
	{ "persona_q4x_markswell_lt",	"death",			"death",			"vo_marks_die1" },			// "Aaagh!"
	{ "persona_q4x_markswell_lt",	"death",			"death",			"vo_marks_die2" },			// "Ugh... carry on..."
	{ "persona_q4x_markswell_lt",	"death",			"death",			"vo_marks_die3" },			// "Nnngh!"
	{ "persona_q4x_markswell_lt",	"enemy_default",	"enemy_default",	"vo_marks_takeout2" },		// "Take that thing out!" (m02)
	{ "persona_q4x_markswell_lt",	"enemy_default",	"enemy_default",	"vo_marks_contact" },		// "Contact! Weapons free!"
	{ "persona_q4x_markswell_lt",	"enemy_default",	"enemy_default",	"vo_marks_hostahead" },		// "Hostiles ahead! Engage!"
	{ "persona_q4x_markswell_lt",	"enemy_high",		"enemy_high",		"vo_marks_highgrnd" },		// "Above us! High ground!"
	{ "persona_q4x_markswell_lt",	"enemy_high",		"enemy_high",		"vo_marks_uphigh" },		// "Hostiles up high!"
	{ "persona_q4x_markswell_lt",	"enemy_left",		"enemy_left",		"vo_marks_leftflank" },		// "Contact, left flank!"
	{ "persona_q4x_markswell_lt",	"enemy_left",		"enemy_left",		"vo_marks_yourleft" },		// "Dekard, your left!"
	{ "persona_q4x_markswell_lt",	"enemy_right",		"enemy_right",		"vo_marks_rightflank" },	// "Right flank! Right flank!"
	{ "persona_q4x_markswell_lt",	"enemy_right",		"enemy_right",		"vo_marks_yourright" },		// "Dekard, on your right!"
	{ "persona_q4x_markswell_lt",	"enemy_back",		"enemy_behind",		"vo_marks_rearcontact" },	// "Rear contact! Behind us!"
	{ "persona_q4x_markswell_lt",	"enemy_back",		"enemy_behind",		"vo_marks_watchsix" },		// "Watch your six, marine!"
	{ "persona_q4x_markswell_lt",	"mandown",			"mandown",			"vo_marks_mandown" },		// "Man down! Hold the line!"
	{ "persona_q4x_markswell_lt",	"mandown",			"mandown",			"vo_marks_lostone" },		// "We lost one. Make it count."
	{ "persona_q4x_markswell_lt",	"victory",			"victory",			"vo_marks_hostdown" },		// "Hostile down."
	{ "persona_q4x_markswell_lt",	"victory",			"victory",			"vo_marks_tgtneut" },		// "Target neutralized."
	{ "persona_q4x_markswell_lt",	"victory",			"victory",			"vo_marks_oneless" },		// "That's one less."
	{ "persona_q4x_markswell_lt",	"niceshot",			"niceshot",			"vo_marks_goodjobdek" },	// "Good job Dekard!" (m01)
	{ "persona_q4x_markswell_lt",	"niceshot",			"niceshot",			"vo_marks_fineshoot" },		// "Fine shooting, Sergeant!"
	{ "persona_q4x_markswell_lt",	"niceshot",			"niceshot",			"vo_marks_nicework" },		// "Nice work, Dekard."
	{ "persona_q4x_markswell_lt",	"checkfire",		"checkfire",		"vo_marks_checkfire" },		// "Check your fire, marine!"
	{ "persona_q4x_markswell_lt",	"checkfire",		"checkfire",		"vo_marks_holdfire" },		// "Hold your fire! Friendly!"
};

static const int awakeningPersonaBarkCount = (int)( sizeof( awakeningPersonaBarks ) / sizeof( awakeningPersonaBarks[ 0 ] ) );

// The first row of the persona's barks, or -1 when the table has none for it.
static int Awakening_PersonaBarksFirst( const char *persona ) {
	for ( int i = 0; i < awakeningPersonaBarkCount; i++ ) {
		if ( idStr::Icmp( awakeningPersonaBarks[ i ].persona, persona ) == 0 ) {
			return i;
		}
	}
	return -1;
}

// Whether row i is one of the persona's that row first starts.
static bool Awakening_PersonaBarkOwn( int i, int first ) {
	return i < awakeningPersonaBarkCount &&
		idStr::Icmp( awakeningPersonaBarks[ i ].persona, awakeningPersonaBarks[ first ].persona ) == 0;
}

// Whether row i is in the family (of the same persona) that row first starts.
static bool Awakening_PersonaBarkSameFamily( int i, int first ) {
	return Awakening_PersonaBarkOwn( i, first ) &&
		idStr::Icmp( awakeningPersonaBarks[ i ].family, awakeningPersonaBarks[ first ].family ) == 0;
}

// Whether every line of the family that starts at row first speaks in his new voice.
static bool Awakening_PersonaFamilyRevoiced( int first ) {
	for ( int i = first; Awakening_PersonaBarkSameFamily( i, first ); i++ ) {
		if ( Awakening_RevoicedSound( awakeningPersonaBarks[ i ].line ) == awakeningPersonaBarks[ i ].line ) {
			return false;
		}
	}
	return true;
}

static void Awakening_DeletePrefix( idDict &args, const char *prefix ) {
	const idKeyValue *kv;
	while ( ( kv = args.MatchPrefix( prefix ) ) != NULL ) {
		args.Delete( kv->GetKey() );
	}
}

const idDict *Awakening_PersonaArgs( const idDict &args, const idDict &persona, idDict &edited ) {
	if ( gameLocal.isMultiplayer || !FS_AwakeningActive() ) {
		return &persona;
	}
	const int start = Awakening_PersonaBarksFirst( args.GetString( "def_persona" ) );
	if ( start < 0 ) {
		return &persona;
	}
	edited = persona;
	bool changed = false;
	if ( Awakening_ContentRepairsActive() && args.MatchPrefix( "lipsync_busy_" ) != NULL &&
		edited.MatchPrefix( "lipsync_busy_" ) != NULL ) {
		Awakening_DeletePrefix( edited, "lipsync_busy_" );
		changed = true;
	}
	int families = 0;
	for ( int first = start; Awakening_PersonaBarkOwn( first, start ); ) {
		int next = first;
		while ( Awakening_PersonaBarkSameFamily( next, first ) ) {
			next++;
		}
		if ( Awakening_PersonaFamilyRevoiced( first ) ) {
			Awakening_DeletePrefix( edited, va( "lipsync_%s", awakeningPersonaBarks[ first ].replaces ) );
			Awakening_DeletePrefix( edited, va( "lipsync_%s", awakeningPersonaBarks[ first ].family ) );
			for ( int i = first; i < next; i++ ) {
				edited.Set( va( "lipsync_%s%d", awakeningPersonaBarks[ i ].family, i - first + 1 ),
					Awakening_RevoicedSound( awakeningPersonaBarks[ i ].line ) );
			}
			families++;
			changed = true;
		}
		first = next;
	}
	if ( !changed ) {
		return &persona;
	}
	const bool ownBusy = persona.MatchPrefix( "lipsync_busy_" ) != NULL && edited.MatchPrefix( "lipsync_busy_" ) == NULL;
	gameLocal.DPrintf( "Awakening: '%s' keeps %s%s%s\n", args.GetString( "name" ), ownBusy ? "his own busy replies" : "",
		ownBusy && families ? " and " : "", families ? va( "%d combat families in his own voice", families ) : "" );
	return &edited;
}

// The level's media pass never sees persona keys: load a speaker's lines with
// the level wherever an entity wears his persona.
static void Awakening_PrecachePersonaBarks( const idDict &args ) {
	const char *persona = args.GetString( "def_persona", "" );
	if ( !persona[ 0 ] ) {
		const idDeclEntityDef *def = gameLocal.FindEntityDef( args.GetString( "classname" ), false );
		persona = def ? def->dict.GetString( "def_persona", "" ) : "";
	}
	const int start = Awakening_PersonaBarksFirst( persona );
	if ( start < 0 ) {
		return;
	}
	for ( int i = start; Awakening_PersonaBarkOwn( i, start ); i++ ) {
		const char *revoiced = Awakening_RevoicedSound( awakeningPersonaBarks[ i ].line );
		if ( revoiced != awakeningPersonaBarks[ i ].line ) {
			declManager->FindSound( revoiced );
			declManager->FindType( DECL_LIPSYNC, revoiced, false );
		}
	}
}

// A re-voiced line as the radio plays it: its radio copy when it has one (a
// line also spoken face to face keeps its dry take for the face).
static const char *Awakening_RevoicedRadio( const char *sound ) {
	const char *revoiced = Awakening_RevoicedSound( sound );
	if ( revoiced == sound ) {
		return revoiced;
	}
	const idDecl *radio = declManager->FindType( DECL_SOUND, va( "%s_radio", revoiced ), false );
	if ( radio == NULL || radio->IsImplicit() || radio->GetState() == DS_DEFAULTED ) {
		return revoiced;
	}
	return radio->GetName();
}

typedef struct awakeningRadioLine_s {
	const char *stale;		// the sound the mission script names
	const char *recorded;	// the same line under the name it was recorded as
} awakeningRadioLine_t;

static const awakeningRadioLine_t awakeningRadioLines[] = {
	// The MCC cannon defence (m06 invasion). The script's own comments quote
	// each call; the lines were re-recorded under speaker names and the script
	// kept the scene numbers, so the whole battle's radio traffic was silent.
	{ "vo_7_13_11",		"vo_marine6_theydroppte" },		// "they're dropping teleporters!"
	{ "vo_7_13_18",		"vo_marine1_gotcnt3" },			// "got contact, 3 incoming squadrons bearing..."
	{ "vo_7_13_2",		"vo_marine1_thereact" },		// "going for the reactor"
	{ "vo_7_13_6",		"vo_marine3_panthersq" },		// "panther squad requesting support on deck 12"
	{ "vo_7_13_12",		"vo_marine6_thatnegpan" },		// "that's a negative panther, they've locked down..."
	{ "vo_7_13_5",		"vo_marine3_nexassalms" },		// "nexus's assault's almost prepped"
	{ "vo_7_13_1",		"vo_marine1_contaceng" },		// "got contact, watch the engine room"
	{ "vo_7_13_9",		"vo_marine5_igotthreemen" },	// "3 men down on deck 5, requesting medical"
	{ "vo_7_13_3",		"vo_marine2_thecomport" },		// "coming from port, hold them off"
	// Darnell's death cry over the radio as the Valkaryne takes him (m08).
	{ "vo_darn_dir",	"vo_darn_die" },
};

const char *Awakening_RecordedLine( const char *sound ) {
	// her radio lines (Cryofac's monitor) follow the voice setting as they play;
	// a re-voiced character's follow theirs, after a repair has found the
	// line's recorded name
	sound = Awakening_ValkaryneSound( sound );
	if ( !sound || !sound[ 0 ] || !Awakening_ContentRepairsActive() ) {
		return Awakening_RevoicedRadio( sound );
	}
	for ( int i = 0; i < (int)( sizeof( awakeningRadioLines ) / sizeof( awakeningRadioLines[ 0 ] ) ); i++ ) {
		const awakeningRadioLine_t &line = awakeningRadioLines[ i ];
		if ( idStr::Icmp( sound, line.stale ) != 0 ) {
			continue;
		}
		// content that supplies the written name keeps it
		if ( Awakening_SoundDeclared( line.stale ) || !Awakening_SoundDeclared( line.recorded ) ) {
			return Awakening_RevoicedRadio( sound );
		}
		gameLocal.DPrintf( "Awakening: radio line '%s' plays '%s'\n", line.stale, line.recorded );
		return Awakening_RevoicedRadio( line.recorded );
	}
	return Awakening_RevoicedRadio( sound );
}

// A radio line a script names but nothing declares, such as Cryofac's
// vo_darn_dntwrryct (m08), recorded without a declaration. The sound system
// fills a missing sound with a 186 ms tone, so the alpha beeps over the radio
// there. A sample named by its path is left to the sound system, which
// reports it.
bool Awakening_UnwrittenLine( const char *sound ) {
	if ( !sound || !sound[ 0 ] || !Awakening_ContentRepairsActive() || idStr::FindChar( sound, '/' ) >= 0 ) {
		return false;
	}
	if ( Awakening_SoundDeclared( sound ) ) {
		return false;
	}
	gameLocal.DPrintf( "Awakening: radio line '%s' is not declared; the radio stays silent\n", sound );
	return true;
}

/*
===============================================================================

	Map entities

	The same slip in a map's own keys: a speaker or a character names a sound
	that does not exist, or one left over from the retail map it was built from.

===============================================================================
*/

typedef struct awakeningEntitySound_s {
	const char *map;		// maps/game/<map>, without extension
	const char *entity;
	const char *key;
	const char *written;	// the value the map has
	const char *intended;	// a declaration, or a sample by its path
	bool leftover;			// the written sound exists, but belongs to another scene
} awakeningEntitySound_t;

static const awakeningEntitySound_t awakeningEntitySounds[] = {
	// Cryofac was mission 9 when its music was delivered: the tracks are
	// m9_cryo_*, the speakers ask for m8_cryo_*, and the level had no music.
	{ "maps/game/m08_cryofac",	"music_intro",		"s_shader",	"sound/music/m8_cryo_intro.ogg",	"sound/music/m9_cryo_intro.ogg",	false },
	{ "maps/game/m08_cryofac",	"music_cryo_cue",	"s_shader",	"sound/music/m8_cryo_cue.ogg",		"sound/music/m9_cryo_cue.ogg",		false },
	{ "maps/game/m08_cryofac",	"music_cryo_exit",	"s_shader",	"sound/music/m8_cryo_exit.ogg",		"sound/music/m9_cryo_exit.ogg",		false },
	// Renner's radio call: "What is your position?" The first reply's speaker
	// kept retail MCC's line ("But a Strogg unit is headed directly for Cougar
	// squad."). Its twin talkRichards_2 has the recorded second reply, and the
	// script's commented-out call beside the trigger names the first.
	{ "maps/game/m06_mcc",		"talkRichards_1",	"s_shader",	"vo_1_1_11_360_2",					"vo_marine_noideawe",				true },
};

typedef struct awakeningDialogueCorrection_s {
	const char *map;		// maps/game/<map>, without extension
	const char *entity;		// the map entity that speaks
	const char *key;		// its dialogue key, on the entity or its definition
	const char *written;	// the line the content gives it
	const char *intended;	// the speaker's own line
} awakeningDialogueCorrection_t;

static const awakeningDialogueCorrection_t awakeningDialogueCorrections[] = {
	// Markswell's replies when talked to in the prison are "Get moving Dekard,
	// now!" and "Are you hard of hearing marine...", then Tak's "Once we get
	// Strauss..." in Markswell's mouth. His own third, recorded and keyed
	// nowhere, is "Dekard, we can't hold this position forever, go!"
	{ "maps/game/m04_prison",	"markswell",	"lipsync_busy_3",	"vo_tak_oncewegets",	"vo_marks_holdposition" },
};

/*
===============================================================================

	The m01 squad's combat barks

	The trench maps' sound and lip-sync files hold some 45 lines each for
	Darnell and Tak and a dozen for Navajas, recorded and never played: the
	generated m01_stranarus_trench_vo.def keys them, but no script speaks those
	keys. The short combat calls among them suit any firefight. Retail Quake 4's marines
	have no chatter keys, and the classes the m01 squad uses (m01_darnell,
	m01_tak, m01_navajas in m01_stranarus_trench.def) none either, so in a
	fight the three said nothing of their own. Each class gets them as the
	chatter idAI::UpdateChatter already speaks: a random line every
	chatter_rate_combat seconds while it has an enemy and is not speaking.
	A beach turret as the enemy picks the calls written for the turrets that
	pin the squad down. Tak's "I got one!" is his kill announcement.
	The lines are the alpha's names, set before the re-voice swap, so each
	takes its speaker's voice setting. Two exist only in openQ4's voices
	(the alpha declared them and never recorded them); they join only while
	the new voice speaks. See docs/dev/voice-generation-breakdown.md,
	"The m01 squad's combat barks".

===============================================================================
*/

typedef struct awakeningSquadBark_s {
	const char *classname;	// the squad member's class in both m01 maps
	const char *key;		// the dialogue key family the line joins
	const char *line;		// the alpha's declaration
	bool revoicedOnly;		// recorded only in openQ4's voice
} awakeningSquadBark_t;

static const awakeningSquadBark_t awakeningSquadBarks[] = {
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_darn_strg1",			false },	// "Strogg!"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_darn_openfr1",			false },	// "Open Fire!"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_darn_letsgo",			false },	// "Let's go!"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_darn_okltsgo1",			false },	// "Ok, let's go!"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_darn_gonow1",			false },	// "Go! Now!"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_darn_keepmov",			false },	// "Keep movin'"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_darn_tkcov",			false },	// "Take cover!"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_darn_dekexposcvr",		false },	// "Dekard! You're exposed, get to cover!"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_darn_marinegtdwn",		false },	// "Marine! Get down! You're in their line of fire!"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_dar_tre_takecover",		false },	// "Take cover!"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_dar_tre_getcover",		false },	// "Get to cover!"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_dar_tre_moveup",		false },	// "Move up marines!"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_dar_tre_move",			false },	// "Move!"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_dar_tre_go",			false },	// "Go!"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_dar_tre_getdown",		false },	// "Dekard! Get down!"
	{ "m01_darnell",	"lipsync_chatter_combat",	"vo_dar_tre_stayback",		false },	// "Stay back!"
	{ "m01_darnell",	"lipsync_chatter_turret",	"vo_darn_strggturrdwn",		false },	// "The Strogg turrets are on us, get down!"
	{ "m01_darnell",	"lipsync_chatter_turret",	"vo_darn_holdon",			false },	// "Hold on, we need to stay back until those fire positions are off of us"
	{ "m01_darnell",	"lipsync_chatter_turret",	"vo_dar_tre_movereload",	false },	// "We need to move while they are reloading!"
	{ "m01_darnell",	"lipsync_chatter_turret",	"vo_dar_tre_reloading",		true },		// "They're reloading, go!"
	{ "m01_darnell",	"lipsync_chatter_turret",	"vo_dar_tre_getdown",		false },	// "Dekard! Get down!"
	{ "m01_darnell",	"lipsync_chatter_turret",	"vo_dar_tre_takecover",		false },	// "Take cover!"
	{ "m01_tak",		"lipsync_chatter_combat",	"vo_tak_openfr1",			false },	// "Open Fire!"
	{ "m01_tak",		"lipsync_chatter_combat",	"vo_tak_lookout1",			false },	// "Look out!"
	{ "m01_tak",		"lipsync_chatter_combat",	"vo_tak_deklkout1",			false },	// "Dekard! Look out!"
	{ "m01_tak",		"lipsync_chatter_combat",	"vo_tak_tkcov2",			false },	// "Take cover!"
	{ "m01_tak",		"lipsync_chatter_combat",	"vo_tak_kpmov2",			false },	// "Keep moving, we're almost there!"
	{ "m01_tak",		"lipsync_chatter_turret",	"vo_tak_strgturrs2",		false },	// "The Strogg turrets are on us, get down!"
	{ "m01_tak",		"lipsync_chatter_turret",	"vo_tak_tkcov2",			false },	// "Take cover!"
	{ "m01_tak",		"lipsync_chatter_turret",	"vo_tak_lookout1",			false },	// "Look out!"
	{ "m01_tak",		"lipsync_chatter_turret",	"vo_tak_tre_needocver",		true },		// "Dekard, we need cover!"
	{ "m01_tak",		"lipsync_victory",			"vo_tak_igotone2",			false },	// "I got one!"
	{ "m01_navajas",	"lipsync_chatter_combat",	"vo_nava_strgg1",			false },	// "Strogg!"
	{ "m01_navajas",	"lipsync_chatter_combat",	"vo_nava_strgincom1",		false },	// "Strogg incoming!"
};

typedef struct awakeningSquadChatterRate_s {
	const char *classname;
	const char *seconds;	// chatter_rate_combat; each bark lands within a quarter of it
} awakeningSquadChatterRate_t;

static const awakeningSquadChatterRate_t awakeningSquadChatterRates[] = {
	// two of the three fight together at a time: a call every 7 seconds or so
	{ "m01_darnell",	"14" },
	{ "m01_tak",		"14" },
	// two lines: rarer, so they do not repeat in every fight
	{ "m01_navajas",	"24" },
};

static void Awakening_AddSquadBarks( idDict &args ) {
	if ( !Awakening_ContentRepairsActive() ) {
		return;
	}
	const char *classname = args.GetString( "classname" );
	const char *rate = NULL;
	for ( int i = 0; i < (int)( sizeof( awakeningSquadChatterRates ) / sizeof( awakeningSquadChatterRates[ 0 ] ) ); i++ ) {
		if ( idStr::Icmp( classname, awakeningSquadChatterRates[ i ].classname ) == 0 ) {
			rate = awakeningSquadChatterRates[ i ].seconds;
			break;
		}
	}
	// content that gives the squad chatter of its own keeps it
	const idDeclEntityDef *def = rate != NULL ? gameLocal.FindEntityDef( classname, false ) : NULL;
	if ( def == NULL || args.FindKey( "chatter_rate_combat" ) != NULL || def->dict.FindKey( "chatter_rate_combat" ) != NULL ) {
		return;
	}
	int count = 0;
	for ( int i = 0; i < (int)( sizeof( awakeningSquadBarks ) / sizeof( awakeningSquadBarks[ 0 ] ) ); i++ ) {
		const awakeningSquadBark_t &bark = awakeningSquadBarks[ i ];
		if ( idStr::Icmp( classname, bark.classname ) != 0 || args.MatchPrefix( bark.key ) != NULL ||
			def->dict.MatchPrefix( bark.key ) != NULL || !Awakening_SoundDeclared( bark.line ) ) {
			continue;
		}
		// a line the alpha never recorded would sound the missing-sample tone
		if ( bark.revoicedOnly && Awakening_RevoicedSound( bark.line ) == bark.line ) {
			continue;
		}
		int n = 1;
		while ( args.FindKey( va( "oq4_%s%d", bark.key, n ) ) != NULL ) {
			n++;
		}
		// numbered apart from the family until every line is in, so the check
		// above sees only what the content itself gave
		args.Set( va( "oq4_%s%d", bark.key, n ), bark.line );
		count++;
	}
	if ( count == 0 ) {
		return;
	}
	idStrList moved;
	for ( const idKeyValue *kv = args.MatchPrefix( "oq4_lipsync_" ); kv != NULL; kv = args.MatchPrefix( "oq4_lipsync_", kv ) ) {
		moved.Append( kv->GetKey() );
	}
	for ( int i = 0; i < moved.Num(); i++ ) {
		args.Set( moved[ i ].c_str() + 4, args.GetString( moved[ i ] ) );
		args.Delete( moved[ i ] );
	}
	args.Set( "chatter_rate_combat", rate );
	args.SetBool( "oq4_squadChatter", true );
	gameLocal.DPrintf( "Awakening: '%s' (%s) has %d combat barks\n", args.GetString( "name" ), classname, count );
}

// Barks wait while a squadmate within earshot or the radio speaks, so they
// never talk over the story; a beach turret as the enemy picks its own set.
const char *Awakening_SquadChatter( const idAI *speaker, const char *chatter ) {
	if ( speaker == NULL || !speaker->spawnArgs.GetBool( "oq4_squadChatter" ) ) {
		return chatter;
	}
	if ( idFuncRadioChatter::IsPlaying() ) {
		return NULL;
	}
	const idVec3 &origin = speaker->GetPhysics()->GetOrigin();
	for ( idActor *actor = aiManager.GetAllyTeam( (aiTeam_t)speaker->team ); actor != NULL; actor = actor->teamNode.Next() ) {
		if ( actor == speaker || actor->fl.hidden || actor->health <= 0 || !actor->IsType( idAI::GetClassType() ) ) {
			continue;
		}
		if ( static_cast<idAI *>( actor )->IsSpeaking() &&
			( actor->GetPhysics()->GetOrigin() - origin ).LengthSqr() < Square( 1200.0f ) ) {
			return NULL;
		}
	}
	const idEntity *enemy = speaker->GetEnemy();
	if ( enemy != NULL && idStr::Icmp( chatter, "lipsync_chatter_combat" ) == 0 &&
		idStr::Icmpn( enemy->spawnArgs.GetString( "classname" ), "monster_q4x_beach_turret", 24 ) == 0 &&
		speaker->spawnArgs.MatchPrefix( "lipsync_chatter_turret" ) != NULL ) {
		return "lipsync_chatter_turret";
	}
	return chatter;
}

// Before the re-voice swap, so the corrected line takes its speaker's voice.
static void Awakening_CorrectDialogue( idDict &args ) {
	if ( !Awakening_ContentRepairsActive() ) {
		return;
	}
	const char *name = args.GetString( "name" );
	if ( !name[ 0 ] ) {
		return;
	}
	idStr map;
	for ( int i = 0; i < (int)( sizeof( awakeningDialogueCorrections ) / sizeof( awakeningDialogueCorrections[ 0 ] ) ); i++ ) {
		const awakeningDialogueCorrection_t &line = awakeningDialogueCorrections[ i ];
		if ( idStr::Icmp( name, line.entity ) != 0 ) {
			continue;
		}
		const char *written = args.GetString( line.key, "" );
		if ( !written[ 0 ] ) {
			const char *classname = args.GetString( "classname" );
			const idDeclEntityDef *def = classname[ 0 ] ? gameLocal.FindEntityDef( classname, false ) : NULL;
			written = def ? def->dict.GetString( line.key, "" ) : "";
		}
		if ( idStr::Icmp( written, line.written ) != 0 ) {
			continue;
		}
		if ( !map.Length() ) {
			map = gameLocal.GetMapName();
			map.BackSlashesToSlashes();
			map.StripFileExtension();
		}
		if ( map.Icmp( line.map ) != 0 || !Awakening_SoundDeclared( line.intended ) ) {
			continue;
		}
		args.Set( line.key, line.intended );
		gameLocal.DPrintf( "Awakening: '%s' speaks '%s' for '%s'\n", name, line.intended, line.written );
	}
}

void Awakening_CorrectEntitySounds( idDict &args ) {
	Awakening_CorrectDialogue( args );
	Awakening_AddSquadBarks( args );
	Awakening_PrecachePersonaBarks( args );
	Awakening_SwapValkaryneSounds( args );
	Awakening_SwapRevoicedSounds( args );
	if ( !Awakening_ContentRepairsActive() ) {
		return;
	}
	const char *name = args.GetString( "name" );
	if ( !name[ 0 ] ) {
		return;
	}
	idStr map;
	for ( int i = 0; i < (int)( sizeof( awakeningEntitySounds ) / sizeof( awakeningEntitySounds[ 0 ] ) ); i++ ) {
		const awakeningEntitySound_t &sound = awakeningEntitySounds[ i ];
		if ( idStr::Icmp( name, sound.entity ) != 0 || idStr::Icmp( args.GetString( sound.key ), sound.written ) != 0 ) {
			continue;
		}
		if ( !map.Length() ) {
			map = gameLocal.GetMapName();
			map.BackSlashesToSlashes();
			map.StripFileExtension();
		}
		if ( map.Icmp( sound.map ) != 0 || !Awakening_SoundPlayable( sound.intended ) ||
			( !sound.leftover && Awakening_SoundPlayable( sound.written ) ) ) {
			continue;
		}
		args.Set( sound.key, sound.intended );
	}
}

/*
===============================================================================

	Speech

	A line can have its key, its lip-sync declaration and its recording and
	still be silent: its sound declaration names a folder or a file that is
	spelt differently on disk. The speech starts under the lip-sync
	declaration that carries its mouth shapes and plays the recording by path.

===============================================================================
*/

typedef struct awakeningSpeech_s {
	const char *map;		// maps/game/<map>, without extension: where the line is preloaded
	const char *speech;		// the name the speaker's dialogue key holds
	const char *lipSync;	// the lip-sync declaration of the line
	const char *declared;	// the sample its sound declaration asks for, which does not exist
	const char *sample;		// the recording
} awakeningSpeech_t;

static const awakeningSpeech_t awakeningSpeech[] = {
	// Navajas sets and blows the charges (m08). These six declarations alone
	// spell the mission's folder with a hyphen, which also ends the path for
	// the declaration parser; every other m08 line has M08_Cryo.
	{ "maps/game/m08_cryofac",	"vo_nava_herewegset2",		"vo_nava_herewegset2",		"sound/vo/M08-Cryo/nava_herewegset2.wav",		"sound/vo/m08_cryo/nava_herewegset2.wav" },
	{ "maps/game/m08_cryofac",	"vo_nava_seconchrg2",		"vo_nava_seconchrg2",		"sound/vo/M08-Cryo/nava_seconchrg2.wav",		"sound/vo/m08_cryo/nava_seconchrg2.wav" },
	{ "maps/game/m08_cryofac",	"vo_nava_thatsit2",			"vo_nava_thatsit2",			"sound/vo/M08-Cryo/nava_thatsit2.wav",			"sound/vo/m08_cryo/nava_thatsit2.wav" },
	{ "maps/game/m08_cryofac",	"vo_nava_demvawaychrg2",	"vo_nava_demvawaychrg2",	"sound/vo/M08-Cryo/nava_demvawaychrg2.wav",		"sound/vo/m08_cryo/nava_demvawaychrg2.wav" },
	{ "maps/game/m08_cryofac",	"vo_nava_thosechrglive2",	"vo_nava_thosechrglive2",	"sound/vo/M08-Cryo/nava_thosechrglive2.wav",	"sound/vo/m08_cryo/nava_thosechrglive2.wav" },
	{ "maps/game/m08_cryofac",	"vo_nava_detonat2",			"vo_nava_detonat2",			"sound/vo/M08-Cryo/nava_detonat2.wav",			"sound/vo/m08_cryo/nava_detonat2.wav" },
	// Private Pappas's second reply when talked to (m04). The map and the
	// definitions name vo_fox3_prismed; the line was generated as vo_fox_prismed
	// over fox_prismed.wav, and recorded as fox3_prismed.wav.
	{ "maps/game/m04_prison",	"vo_fox3_prismed",			"vo_fox_prismed",			"sound/vo/M04_Prison/fox_prismed.wav",			"sound/vo/m04_prison/fox3_prismed.wav" },
	// The Pain Lord's three tube marines scream as the machine processes each
	// one (m05). Their lines are declared, keyed and captioned "(Screams of
	// agony)", but no take was ever recorded. These are stand-in screams with
	// no words: the expansion's unused take of a screaming marine for the
	// first, and two of retail Quake 4's Stroggification screams (medlabs) for
	// the others, so the three men do not share one voice.
	{ "maps/game/m05_bio",		"vo_marine1_agony1",		"vo_marine1_agony1",		"sound/vo/M05_Bio/marine1_agony1.wav",			"sound/vo/m05_bio/scrmar4_pain.wav" },
	{ "maps/game/m05_bio",		"vo_marine2_agony1",		"vo_marine2_agony1",		"sound/vo/M05_Bio/marine2_agony1.wav",			"sound/vo/medlabs_1/2_1_1_01_5.ogg" },
	{ "maps/game/m05_bio",		"vo_marine3_agony1",		"vo_marine3_agony1",		"sound/vo/M05_Bio/marine3_agony1.wav",			"sound/vo/medlabs_1/2_1_1_01_7.ogg" },
};

// Whether each row applies to the installed content: 0 not yet asked, 1 yes,
// -1 no. Asked once a map (the precache clears it), not on every spoken line.
static signed char awakeningSpeechApplies[ sizeof( awakeningSpeech ) / sizeof( awakeningSpeech[ 0 ] ) ];

bool Awakening_SpeechNames( const char *speech, const char *&lipSync, const char *&sound ) {
	// a re-voiced character's line that reached the speaker under its old
	// name (a key a script set): its new take and the mouth shapes retimed to it
	const char *revoiced = Awakening_RevoicedSound( speech );
	if ( revoiced != speech && declManager->FindType( DECL_LIPSYNC, revoiced, false ) != NULL ) {
		lipSync = revoiced;
		sound = revoiced;
		return true;
	}
	if ( !speech || !speech[ 0 ] || !Awakening_ContentRepairsActive() ) {
		return false;
	}
	for ( int i = 0; i < (int)( sizeof( awakeningSpeech ) / sizeof( awakeningSpeech[ 0 ] ) ); i++ ) {
		const awakeningSpeech_t &line = awakeningSpeech[ i ];
		if ( idStr::Icmp( speech, line.speech ) != 0 ) {
			continue;
		}
		if ( awakeningSpeechApplies[ i ] == 0 ) {
			// content whose declaration reaches a sample keeps it
			const bool applies = !Awakening_SoundPlayable( line.declared ) && Awakening_SoundPlayable( line.sample );
			awakeningSpeechApplies[ i ] = applies ? 1 : -1;
			if ( applies ) {
				gameLocal.DPrintf( "Awakening: speech '%s' plays '%s'\n", line.speech, line.sample );
			}
		}
		if ( awakeningSpeechApplies[ i ] < 0 ) {
			return false;
		}
		lipSync = line.lipSync;
		sound = line.sample;
		return true;
	}
	return false;
}

/*
===============================================================================

	Joints

	A missing joint fails as quietly as a missing dialogue key: an actor
	without its eye joint and without an eye_height sees from its origin, at
	its feet, and a frame command's effect on a missing joint is not played.

===============================================================================
*/

typedef struct awakeningJoint_s {
	const char *written;
	const char *intended;
} awakeningJoint_t;

static const awakeningJoint_t awakeningJoints[] = {
	// monster_q4x_tank "joint_eyeOffset": the mesh's eyelids are l_/r_uplid.
	{ "rt_up_lid",		"r_uplid" },
	// monster_q4x_retch "joint_eyeOffset": the mesh's skull is one joint, head.
	{ "jaw",			"head" },
	// Tank rocket_attack: "ai_attack rocket tube1" and "fx fx_rocket_flash
	// gunBarrelReal" share each launch frame; the flash belongs to the launch.
	{ "gunBarrelReal",	"tube1" },
};

jointHandle_t Awakening_IntendedJoint( const idAnimator *animator, const char *name ) {
	if ( !animator || !name || !name[ 0 ] || !Awakening_ContentRepairsActive() ) {
		return INVALID_JOINT;
	}
	for ( int i = 0; i < (int)( sizeof( awakeningJoints ) / sizeof( awakeningJoints[ 0 ] ) ); i++ ) {
		if ( idStr::Icmp( name, awakeningJoints[ i ].written ) == 0 ) {
			const jointHandle_t joint = animator->GetJointHandle( awakeningJoints[ i ].intended );
			static int noted = 0;
			if ( joint != INVALID_JOINT && !( noted & ( 1 << i ) ) ) {
				noted |= 1 << i;
				gameLocal.DPrintf( "Awakening: joint '%s' is '%s'\n", name, awakeningJoints[ i ].intended );
			}
			return joint;
		}
	}
	return INVALID_JOINT;
}

typedef struct awakeningEffect_s {
	const char *model;		// the model declaration whose frame commands name the key
	const char *key;		// an fx_ key no definition using that model supplies
	const char *effect;		// the effect those frame commands were written for
} awakeningEffect_t;

static const awakeningEffect_t awakeningEffects[] = {
	// The Tank's rocket_attack frame commands are the Iron Maiden's: retail's
	// "ai_attack rocket gunBarrelReal" + "fx fx_rocket_flash gunBarrelReal",
	// with the attack moved to tube1. The Maiden's "fx_rocket_flash" key was not
	// carried over, and no Tank rocket flash was ever authored.
	{ "model_monster_tank",	"fx_rocket_flash",	"effects/monsters/iron_maiden/muzzleflash.fx" },
};

const idDecl *Awakening_IntendedEffect( idEntity *ent, const char *key ) {
	if ( !ent || !key || !key[ 0 ] || !Awakening_ContentRepairsActive() || ent->spawnArgs.FindKey( key ) != NULL ) {
		return NULL;
	}
	for ( int i = 0; i < (int)( sizeof( awakeningEffects ) / sizeof( awakeningEffects[ 0 ] ) ); i++ ) {
		const awakeningEffect_t &effect = awakeningEffects[ i ];
		if ( idStr::Icmp( key, effect.key ) != 0 || idStr::Icmp( ent->spawnArgs.GetString( "model" ), effect.model ) != 0 ) {
			continue;
		}
		const idDecl *decl = declManager->FindType( DECL_EFFECT, effect.effect, false );
		static int noted = 0;
		if ( decl != NULL && !( noted & ( 1 << i ) ) ) {
			noted |= 1 << i;
			gameLocal.DPrintf( "Awakening: '%s' on %s plays '%s'\n", key, effect.model, effect.effect );
		}
		return decl;
	}
	return NULL;
}

// The definitions that would precache these effects do not name them.
void Awakening_PrecacheContentRepairs( void ) {
	if ( !Awakening_ContentRepairsActive() ) {
		return;
	}
	// a few small effects: cheaper to load with every campaign map than to
	// parse a model declaration to learn whether the map will use it
	for ( int i = 0; i < (int)( sizeof( awakeningEffects ) / sizeof( awakeningEffects[ 0 ] ) ); i++ ) {
		declManager->FindType( DECL_EFFECT, awakeningEffects[ i ].effect, false );
	}
	// the recordings a map's speech plays by path
	memset( awakeningSpeechApplies, 0, sizeof( awakeningSpeechApplies ) );
	idStr map = gameLocal.GetMapName();
	map.BackSlashesToSlashes();
	map.StripFileExtension();
	for ( int i = 0; i < (int)( sizeof( awakeningSpeech ) / sizeof( awakeningSpeech[ 0 ] ) ); i++ ) {
		const char *lipSync = NULL, *sound = NULL;
		if ( map.Icmp( awakeningSpeech[ i ].map ) == 0 && Awakening_SpeechNames( awakeningSpeech[ i ].speech, lipSync, sound ) ) {
			declManager->FindSound( sound );
		}
	}
	// lines the dialogue keys above give by declaration: the media precache
	// reads the map's keys before they are restored
	for ( int i = 0; i < (int)( sizeof( awakeningDialogueKeys ) / sizeof( awakeningDialogueKeys[ 0 ] ) ); i++ ) {
		const awakeningDialogueKey_t &line = awakeningDialogueKeys[ i ];
		if ( map.Icmp( line.map ) != 0 || idStr::Icmpn( line.source, "lipsync_", 8 ) == 0 ) {
			continue;
		}
		const char *sound = Awakening_RevoicedSound( line.source );
		if ( Awakening_SoundDeclared( sound ) ) {
			declManager->FindSound( sound );
			declManager->FindType( DECL_LIPSYNC, sound, false );
		}
	}
}

typedef struct awakeningMirroredJoint_s {
	const char *written;		// the joint the frame command names
	const char *counterpart;	// its mirror image, which the mesh has
	const char *pairLeft;		// a left/right pair that fixes the mirror plane
	const char *pairRight;
} awakeningMirroredJoint_t;

static const awakeningMirroredJoint_t awakeningMirroredJoints[] = {
	// The opening's three dropships light fx_thrusters on "engine_righ" and then
	// engine_left. Retail's dropship mesh has engine_left and engine_center but
	// never had a right engine joint, so only the left plume showed.
	{ "engine_righ",	"engine_left",	"gun_left_01",	"gun_right_01" },
};

jointHandle_t Awakening_IntendedEffectJoint( idEntity *ent, const char *name, idVec3 &jointOffset ) {
	jointOffset.Zero();
	if ( !ent || !name || !name[ 0 ] || !Awakening_ContentRepairsActive() ) {
		return INVALID_JOINT;
	}
	idAnimator *animator = ent->GetAnimator();
	if ( !animator ) {
		return INVALID_JOINT;
	}
	const jointHandle_t intended = Awakening_IntendedJoint( animator, name );
	if ( intended != INVALID_JOINT ) {
		return intended;
	}
	for ( int i = 0; i < (int)( sizeof( awakeningMirroredJoints ) / sizeof( awakeningMirroredJoints[ 0 ] ) ); i++ ) {
		const awakeningMirroredJoint_t &mirror = awakeningMirroredJoints[ i ];
		if ( idStr::Icmp( name, mirror.written ) != 0 ) {
			continue;
		}
		const jointHandle_t counterpart = animator->GetJointHandle( mirror.counterpart );
		const jointHandle_t pairLeft = animator->GetJointHandle( mirror.pairLeft );
		const jointHandle_t pairRight = animator->GetJointHandle( mirror.pairRight );
		idVec3 origin, left, right;
		idMat3 axis, unused;
		if ( counterpart == INVALID_JOINT || pairLeft == INVALID_JOINT || pairRight == INVALID_JOINT ||
			!animator->GetJointTransform( counterpart, gameLocal.time, origin, axis ) ||
			!animator->GetJointTransform( pairLeft, gameLocal.time, left, unused ) ||
			!animator->GetJointTransform( pairRight, gameLocal.time, right, unused ) ) {
			return INVALID_JOINT;
		}
		// reflect the counterpart through the plane midway between the pair
		idVec3 normal = right - left;
		if ( normal.Normalize() < 1.0f ) {
			return INVALID_JOINT;
		}
		const idVec3 mirrored = origin - normal * ( 2.0f * ( ( origin - ( left + right ) * 0.5f ) * normal ) );
		jointOffset = ( mirrored - origin ) * axis.Transpose();
		static int noted = 0;
		if ( !( noted & ( 1 << i ) ) ) {
			noted |= 1 << i;
			gameLocal.DPrintf( "Awakening: effect joint '%s' mirrors '%s' %.1f units across '%s'/'%s'\n", name,
				mirror.counterpart, jointOffset.Length(), mirror.pairLeft, mirror.pairRight );
		}
		return counterpart;
	}
	return INVALID_JOINT;
}

/*
===============================================================================

	Clips the content exports and never declares

	The Valkaryne's export block lists ranged_wave_attack.ma and
	plugin_wave_attack.ma, and both md5anims ship, but her model definition
	has no anim for either. They are a four-second charge and one violent
	recoil of both gun arms (frame 97 on foot, 96 plugged in). Her
	"projectile spread" recording is 5.3 seconds, the plugged-in clip 5.5.
	See riMonsterValkaryne for the attack they belong to.

	idDeclModelDef::Parse adds a listed clip after the definition's own, only
	when the definition has no anim of that name and the file is there with
	the mesh's joint count. Added last, they leave the anim numbers that saved
	games carry where they were.

===============================================================================
*/
const awakeningAuthoredAnim_t *Awakening_AuthoredAnims( const char *modelDef, int &count ) {
	static const awakeningAuthoredAnim_t valkaryne[] = {
		{ "plugin_wave_attack", "models/monsters/valkaryne/plugin_wave_attack.md5anim",
		  "frame 1 sound_weapon snd_projectilespread\n"
		  "frame 96 object_call Frame_BlastWave\n" },
		{ "ranged_wave_attack", "models/monsters/valkaryne/ranged_wave_attack.md5anim",
		  "frame 1 sound_weapon snd_projectilespread\n"
		  "frame 97 object_call Frame_BlastWave\n" },
	};
	count = 0;
	if ( !idStr::Icmp( modelDef, "model_monster_q4x_valkaryne" ) ) {
		count = sizeof( valkaryne ) / sizeof( valkaryne[0] );
		return valkaryne;
	}
	return NULL;
}
