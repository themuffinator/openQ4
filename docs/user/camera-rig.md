# Camera Rigs: Film Demos Like a Cinematographer

> **After 0.15.0.** See [release status](release-status.md) for what each download includes.

A camera rig is a scripted camera move for filming: crane shots, orbits round
a player, telephoto tracking, a pull-out from a player's eyes to over their
shoulder, close-ups on the monster nearest them. You write the move once as a
short text file, play it with one command, and record it with
[`recordVideo`](video-capture.md). Rigs work while watching a
[multi-view demo](multiview-demos.md) and in single player.

While a rig plays it replaces the view: no HUD, no weapon, every body visible,
and the sound follows the camera. A shot through a player's own eyes is the
exception: it keeps their weapon and, unless `g_showHud` is 0, their HUD. It sets [depth of field](depth-of-field.md) itself, so the subject
stays sharp while the room falls out of focus.

## Quick start

Watch a multi-view demo, then save this as `cameras/orbit.camrig` in your
save path's game folder (for example `baseoq4/cameras/orbit.camrig`):

```
// circle a player for six seconds, closing in, focus on them
key { seconds 0  orbit "Cortez" radius 320 height 130 yaw 0   clip track "Cortez" fov 60 focus track fstop 2 ease inout }
key { seconds 6  orbit "Cortez" radius 190 height 45  yaw 140 }
```

and in the console:

```
demoFollow Cortez
recordVideo orbit_take1
camRigPlay orbit then stopVideo
```

The shot plays, and when it ends `stopVideo` runs. Playback of a multi-view
demo records one exact demo step per video frame (`com_videoTiming fixed`, or
`auto`), so the move is smooth and identical every time you film it.

## Commands

| Command | What it does |
| --- | --- |
| `camRigPlay <rig> [then <commands>]` | Plays `cameras/<rig>.camrig`. When it ends, the commands after `then` run at once (use `exec` for several) |
| `camRigStop` | Ends the rig now; the view and lens go back to what they were |
| `camRigHere` | Prints a `key { ... }` line for the current view, to paste into a rig |
| `camRigScene` | Lists every player and living monster with its position and health |

`camRigPlay` works while watching a demo, in single player, and on a server
with cheats on. If a rig cannot load, the `then` commands still run, so a
scripted shot list never stalls.

## Writing a rig

A rig is a list of keys, each at a time after the rig starts. Between keys
the camera glides along a smooth curve. A key repeats everything from the key
before it except its time, so later keys need only what changes.

```
hold        // optional: keep the last view after the last key instead of ending
key { seconds 0 ... }
key { time 2500 ... }   // milliseconds
```

### Where the camera is

| Field | Meaning |
| --- | --- |
| `origin x y z` | A fixed point in the level |
| `orbit <target>` | Circle a target, at `radius`, `height` above its centre and `yaw` degrees round it |
| `local` | Count `yaw` from the target's own facing: 180 is always behind it |
| `clip` | Keep clear of walls (below) |
| `noclip` | Turn `clip` off again for later keys |
| `pov <player>` | That player's own eyes. A stretch between two `pov` keys of the same player is their real first-person view, weapon and all, with their HUD unless `g_showHud` is 0 |

A `pov` key followed by an `orbit` key pulls out of the player's eyes to the
orbit; the reverse pushes in. With `pov`, follow the same player with
`demoFollow` first.

**Walls.** An orbit with `clip` keeps a wall from coming between the camera
and its subject. The camera first swings round the subject, up to 80 degrees
either way, to a clear side, turning smoothly. Failing that it moves in short
of the wall and widens the lens so the subject keeps its size in the frame.
Moves between keys stay on the subject's side of walls too. An orbit never
goes inside its subject: a big monster keeps the camera further out.

### What it looks at

| Field | Meaning |
| --- | --- |
| `angles pitch yaw roll` | A fixed direction |
| `lookat x y z` | A fixed point |
| `track <target>` | A target, `aimheight` above its centre |
| `roll` | Tilts the frame, in degrees |

### Targets

| Target | Meaning |
| --- | --- |
| `Cortez` | A player, by name (colours ignored) |
| `monster_strogg_marine_1` | An entity, by name |
| `class:monster_` | The living monster whose class starts with this, nearest the camera |
| `class:monster_gladiator@Cortez` | The same, nearest a player or entity instead |

A `class:` target stays locked on the monster it chose until that monster
dies, then picks the next. Write targets in quotes.

### The lens and the motion

| Field | Meaning |
| --- | --- |
| `fov` | Field of view, in degrees |
| `focus off`, `focus track`, `focus auto`, `focus <distance>` | Depth of field: off, on whatever the camera tracks, autofocus, or a set distance |
| `fstop` | Aperture: lower is a shallower focus, 1.4 to 2.8 suits close-ups |
| `focal` | Focal length in millimetres; 0 follows the field of view |
| `ease linear`, `in`, `out`, `inout` | How the move leaving this key speeds up and slows down |
| `cut` | Jump to this key instead of moving to it |
| `shake` | A handheld wobble, in degrees (0.2 to 0.6 is subtle) |
| `speed` | Demo playback speed while the rig plays. Each speed change shows as a step, so for smooth slow motion film at normal speed and slow it in your editor |

## Filming a whole match

The openQ4 promotional kit films Horde matches this way: a hidden, input-free
client plays each multi-view demo, a scan lists where the fights are, a
planner writes a rig for each (orbit, pull-out, telephoto, low hero angle,
monster close-up, crane, boss wide), and a chain of console scripts seeks to
each shot, starts `recordVideo` and plays the rig, whose `then` hands on to
the next shot. A new `recordVideo` first finishes saving the previous file,
so shots can follow each other directly.

Record at the highest quality you can and edit elsewhere: with
`com_videoFormat mov` and `com_videoCodec prores` (through FFmpeg) the clips
go straight into a video editor for the cut, transitions and grade.

## Good to know

- Rig time is game time: pause the demo and the rig pauses with it.
- A rig that outlives its target holds the target's last position.
- `camRigHere` while following a player prints where you are looking from;
  build a rig from a few of those lines.
- The rig puts depth of field and the field of view back as they were when it
  ends.
