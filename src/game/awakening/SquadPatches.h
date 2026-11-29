/* openQ4: squad patches for The Awakening's marines; see LICENSES/QUAKE-4-SDK-EULA.rtf. */
#ifndef __AWAKENING_SQUADPATCHES_H__
#define __AWAKENING_SQUADPATCHES_H__

// Dresses an armoured marine in the shoulder patch of the squad its
// description names. Call with the entity's final spawn arguments: its
// definition's defaults, the map's keys and its persona's, which may set a skin.
void Awakening_ApplySquadPatch( idDict &args );

// Corrects a persona the content gives the wrong marine. Call before the
// entity's def_persona is copied into its spawn arguments.
void Awakening_RepairPersona( idDict &args );

#endif /* !__AWAKENING_SQUADPATCHES_H__ */
