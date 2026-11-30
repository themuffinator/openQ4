# Match commands: CPMA, Muff Mode and Q4MAX parity (MP-12)

> **Development status:** This describes the current source tree, not the 0.15.0 package. See [release status](../user/release-status.md).

Roadmap item: [MP-12](roadmap.md#multiplayer-bots-arena-and-demos). The player's
guide is [Match commands](../user/multiplayer.md#match-commands).

On 30 November 2026 the multiplayer offering was checked again, this time
command by command, against the match functions and controls of CPMA, Muff
Mode and Q4MAX. The [15 November comparison](competitive-match-reference-audit.md#reference-comparison-against-quake-ii-rerelease-muff-mode-cpma-and-q4max-15-november-2026)
compared whole areas. Since then MP-12 to MP-19 have added votes, timeouts,
the map database, moderation and identity, so most rows below were already
covered. This record lists what was still missing and how it now fits.

## Sources

- **Muff Mode:** the local checkout (`E:\Repositories\MuffMode`), read from the
  source: `client_cmds[]` in `src/sgame/core/commands.cpp`, `vote_cmds[]` in
  `src/sgame/muffmode/mm_vote.cpp`, `mm_admin.cpp`, `mm_captain.cpp`,
  `mm_match.cpp`, `mm_duel.cpp` and the cvar defaults in `core/runtime.cpp`.
  Its documentation describes a `handicap` vote and admin commands that the
  code does not have. They are left out here.
- **CPMA:** the command and server-settings guides cited in the audit.
- **Q4MAX:** no primary source was reachable, as on 15 November. Its rows rest
  on the project's archived recon and are marked *recalled*.

## What openQ4 lacked

Votes, ready-up, team timeouts, pauses, map pools, the end-of-match pick,
spectating, moderation and identity already matched or went beyond the three
references. The remaining gaps were all match control on ordinary (casual)
servers:

1. **No team locks outside a managed match.** CPMA (captains), Muff Mode
   (`lockteam`, `g_match_lock`) and Q4MAX (`lockteam`, recalled) lock a team
   during live play. openQ4's lock was a managed-match lobby action only.
2. **No forfeit command.** Muff Mode's `forfeit` lets a Duel player who is
   losing or tied concede. openQ4's forfeit was a Match Control action in
   managed matches.
3. **No Duel timeouts on casual servers.** CPMA and Muff Mode give each Duel
   player timeouts. openQ4's casual timeouts were team-only.
4. **Admins could moderate but not run the match.** Muff Mode's admin
   (`startmatch`, `endmatch`, `resetmatch`, `setteam`, `shuffle`,
   `forcevote`, `setmap`, `readyall`, `lockteam`), CPMA's `ref` and Q4MAX's
   referee (recalled) run the match from the console. openQ4's admin (MP-18)
   could kick, mute and ban, and got the referee's Match Control card only
   while spectating. The host's equivalents were server-console commands a
   remote admin could not reach.
5. **No `players` list.** All three have one.

## How it fits

The audit's rule is that a match operation, not a command name, is the unit
of authority (see [why this is one framework](competitive-match-reference-audit.md#why-this-is-one-framework-not-a-mod-feature-collage)).
The new commands follow it:

- **Typed operations where one exists.** `forfeit`, `timeout` for a Duel
  seat, `lock`/`unlock`, `pause`, `timein` and `abort` submit the existing
  typed operations (`FORFEIT`, `TIMEOUT_REQUEST`, `TEAM_LOCK_SET`,
  `TECH_PAUSE_REQUEST`, `RESUME_REQUEST`, `ABORT`) through
  `SubmitConsoleMatchOperation`. Each peer's accepted match view says what it
  may ask for, and the server's executor checks again. A managed match keeps
  its own roles, and its roster lock stays a lobby decision.
- **Three narrow casual grants in the operation context**
  (`mp/match/MatchOperations.h`):
  - `casualTeamLock`: a player on a side may lock that side, where
    `g_teamLock 1`.
  - `casualOperator`: a logged-in admin on a casual server runs timeouts,
    pauses, resumes, aborts, forfeits and team locks, whether playing or
    watching. It never covers rules, proposals, rosters or series, which
    belong to managed matches.
  - `casualLeadingSideMask`: the sides that are ahead. A forfeit by a side that
    is ahead is refused, because the casual result is decided by score and a
    leader could not lose by forfeiting.
- **Bounded admin requests for the rest.** `allready`, `resetmatch`,
  `serverNextMap`, `setmap`, `setteam`, `shuffle` and `forcevote` change the map,
  the teams or a vote rather than the match state. They run on the server for
  the host and the console. From a logged-in admin they travel as new
  moderation request values (`MP_MOD_ADMIN_ALLREADY` to
  `MP_MOD_ADMIN_FORCEVOTE`, appended in `mp/Moderation.h`). The wire layout is
  unchanged, and a 0.15.0 server answers them as unknown requests. They are
  logged as `"event":"match"` in `logs/admin.ndjson`. A managed match refuses
  them from an admin.
- **Casual locks live in the game** (`casualTeamLocked[]`). They are enforced
  in `idPlayer::UserInfoChanged` on a spectator joining and on a team switch.
  Bots, and an operator's `setteam` (`matchTeamApplicationSlot`), pass them. A
  lock clears when its side has no human left playing on it, and with the map.
- **Duel forfeits** reuse the managed path's seat resolution and retire the
  forfeiting player in the casual turnover too
  (`rvDuelGameState::RotateLoser`), also from a tied score.

The code is `src/game/mp/MatchCommands.cpp`, with the hooks named above.
`tools/tests/mp_match_commands_contract.py` pins it,
`tools/tests/native/MpModerationTest.cpp` tests the request values and checks,
and `tools/tests/mp_match_commands_smoke.py` plays it with a hidden listen host
and a remote client.

## Comparison

"Casual" is an ordinary server. "Managed" is a `g_matchProfile` match with
Match Control.

| Function | CPMA | Muff Mode | Q4MAX (recalled) | openQ4 |
| --- | --- | --- | --- | --- |
| Ready, not ready, toggle | `ready`, `notready` | `ready`, `notready`, `readyup` | `ready`, `notready` | `ready`, `notready`, `readyup`; Match Control in managed |
| Team ready | captain | `readyteam` (captain, admin) | `teamready` | Managed: captain (`TEAM_READY_SET`). Casual has no captains |
| Force everyone ready | `ref allready`, vote | `readyall` (admin), vote | referee | `allready` (host, admin, console), `callvote readyall`, referee |
| Start, end, reset a match | `ref abort`, `ref restart` | `startmatch`, `endmatch`, `resetmatch` | referee | `abort` (stops the countdown or ends live play with no result), `resetmatch`, `callvote restart` |
| Team timeouts | per captain | one per player, any mode | `timeout`, `timein` | `timeout`/`timein`, `si_timeouts` a side; managed per profile |
| Duel timeouts | yes | yes | recalled | each seat gets `si_timeouts` (**new**) |
| Pause without a charge | `ref pause` | none | referee | `pause` (host, admin, referee, console) |
| Forfeit | none | Duel, while losing or tied | none | Duel seat while not ahead; an operator for a side (**new**); managed side ballots |
| Team lock | captain `lock` | `lockteam`, `g_match_lock` | `lockteam` | `lock`/`unlock` for a player's own team (`g_teamLock 1`) or by an operator, all phases (**new**); managed lobby lock |
| Spectator lock, invitations | `speclock`, `specinvite` | Arena rooms only | `lockspec`, `specinvite` | `si_spectatorLock` 1/2; managed matches close live POV to spectators; captain invitations stay fail-closed |
| Captains, coach | yes | captain (casual) | none | Managed: captain, coach, substitute, broadcaster, referee |
| Move a player | `ref` | `setteam` | referee | `setteam` (host, admin, console) (**new** for admins); `forceTeamChange` |
| Shuffle, balance | vote | `shuffle`, `balance`, votes | vote | `shuffle` (host, admin, console), `callvote shuffle`; `callvote balance` turns automatic balance on or off |
| Change the map | `ref map` | `setmap`, `nextmap`, votes | vote | `setmap`, `serverNextMap` (host, admin, console), `callvote map/nextmap/random`, `mymap`, `mappick` |
| Settle a vote | referee votes | `forcevote` | referee | `forcevote yes\|no` (host, admin, console) (**new**) |
| Vote set and rules | about forty, `vote_percent`, `vote_limit` | eighteen, flags, `g_vote_limit`, spectator voting | yes | twenty-five, `si_voteFlags`, `g_votePercent`, `g_voteLimit`, `si_spectatorVote` |
| Referee or admin login | `ref <password>` | `admin <password>` | `ref` | `admin` (challenge and proof; the password is never typed after the command), the referee's sign-in in Match Control |
| Kick, mute, ban | `ref` | `boot` | referee | `gameKick`, `mute`, `ban` for admins; votes |
| Player list | `players` | `players` | `players` | `players` (**new**), `status` on the server |
| Match statistics | `stats`, `topshots` | `stats` (CTF) | `stats` | End-of-match awards, managed JSON reports; a `stats` command stays open under MP-17 |
| Mercy, overtime, sudden death | yes | `mercylimit`, overtime | yes | `si_mercyLimit`, `si_overtime`, sudden death |
| Inactivity, pause on disconnect | `g_inactivity` | `g_inactivity`, `g_auto_ghost_timeout` | recalled | `g_inactivity`, `g_pauseOnDisconnect`, `ghost <code>` |
| Coin toss | none | vote | none | `callvote cointoss` |

## Left out, on purpose

- **Casual captains.** Muff Mode's casual `captain` gives one player a team's
  locks and team ready. On a casual openQ4 server, `g_teamLock 1` gives the
  lock to every player on the team, and captains stay a managed-match role
  with seats and invitations.
- **One-shot balance.** Muff Mode's `balance` moves the latest joiners once.
  openQ4's `callvote balance` keeps Quake 4's meaning, automatic balance on or
  off, so existing configs and menus keep working.
- **Locking both teams in one command.** A team action has a short cooldown
  per actor, so `lock` names one team at a time.
- **A `nextmap` command.** Muff Mode's admin types `nextmap`; here it is
  `serverNextMap`, which a logged-in admin's client forwards. Console commands
  are found whatever their case, and a game `nextmap` replaced the engine's
  `nextMap`, which a server runs for its own map changes (fixed 30 November;
  `mp_match_commands_contract.py` now refuses any match command that shares
  an engine command's name).

## Not verified

- Real input, a dedicated server and Vulkan. The smoke runs a hidden listen
  host and one client on OpenGL over loopback.
- The Match Control card now offers the lock toggle to casual players
  (`g_teamLock 1`) and to admins. Its layout in that state was not captured.
