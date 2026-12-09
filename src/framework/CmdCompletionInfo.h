// Copyright (C) 2026 DarkMatter Productions
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef __CMD_COMPLETION_INFO_H__
#define __CMD_COMPLETION_INFO_H__

// Engine-private helpers used by the in-game console completion popup.
// Kept out of CmdSystem.h so the mirrored game-module ABI stays untouched.
bool Cmd_GetCommandInfo( const char *name, const char **description, int *flags );
void Cmd_InvalidateCompletionCache( void );

#endif /* !__CMD_COMPLETION_INFO_H__ */
