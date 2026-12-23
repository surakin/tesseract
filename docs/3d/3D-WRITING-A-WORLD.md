# Writing a 3D world

A guide for someone who wants to make their own world for a room. It is a very early prototype (see [README.md](README.md)), so expect rough edges
and changes. You need to be comfortable with Lua and with making glTF models; Tesseract gives you the call, the camera and the people, and
the world decides everything else.

Reference pages: the manifest and the limits are in [3D-WORLD-BUNDLES.md](3D-WORLD-BUNDLES.md), the model conventions of the sample world in
[`assets/worlds/README.md`](../../assets/worlds/README.md), the wire format of the pose data in [3D-DATA-STREAMS.md](3D-DATA-STREAMS.md).

## What a world is

A world is a zip of files. Tesseract starts a small 3D engine, loads the files, and draws the result into the call. It does not know what a
meadow, a player or a robot is: all of that is in the world.

| Part | Is a | Does |
|---|---|---|
| **Field** (`field_asset`) | glTF model | The place: ground, trees, lights. The ground must be solid (see [The field](#the-field)). |
| **Avatar** (`user_asset`) | glTF model | What each *other* participant looks like. One copy is spawned per remote participant. |
| **Scripts** (`scripts`) | Lua | Run once each, on an entity of their own or on the camera: your own player (walking, camera), the sky, and the shared state of the room. |
| **Avatar script** (`user_script`) | Lua | Runs on every spawned avatar: puts it where its participant is, plays its animations, shows the participant's video. |
| **Manifest** (`world.json`) | JSON | Names the above. |

The host (Tesseract) only does four things for the world: it forwards the keyboard and mouse as an `input` event, it tells the scripts who is in
the call, it carries bytes between your scripts and the other participants, and it puts each participant's video into a texture. The rest is
your scripts.

## First change: edit the meadow

The quickest start is to change the built-in world.

1. Start a call in a room where you may set state (a moderator or admin), switch it to **World**, and press **B** to show the button bar.
2. **Export** the meadow to a folder. You get `world.json`, two `.glb` files and four `.lua` files.
3. Open `player.lua` and change `WALK_SPEED` (2.8 m/s) to `6`.
4. **Import folder**. Everyone in the call sees "The world changed"; press **Reload**. You now walk faster.

Anyone else in the room is asked before your scripts run (see [Testing with a second account](#testing-and-debugging)).

## The manifest, in practice

```json
{
  "format": 1,
  "name": "Meadow",
  "field_asset": "green_field.glb",
  "user_asset": "robot.glb",
  "scripts": [
    { "file": "player.lua",   "attach": "local_player", "on_camera": true },
    { "file": "daylight.lua", "attach": "daylight", "params": { "clock": -1 } },
    { "file": "world.lua",    "attach": "world" }
  ],
  "user_script": { "file": "robot.lua", "attach": "robot" },
  "events_out": ["pose", "send"]
}
```

- **`attach` is the name of a behavior, and the name is yours.** A Lua file declares behaviors with `behavior('local_player', { ... })`;
  `attach` says which one of them to run. `local_player`, `daylight`, `world` and `robot` are just the names the meadow chose. If `attach`
  names a behavior the file does not declare, nothing runs (see [Debugging](#testing-and-debugging)).
- **`on_camera`.** `true` puts the script on the camera entity (the player uses this: the camera is the player's eye); otherwise it gets an
  entity of its own. `self.entity` is the entity either way.
- **`params`.** Numbers and strings only. A script reads them as `self.params.name`, for example `self.params.clock`. The avatar script also gets
  four from the host: `id` (the participant), `prefix` (the name prefix of that avatar's entities, `"<prefix>/<name>"`), `screen` (the name of the
  texture to put on the screen), `animations` (the clip paths of the model, one per line).
- **Order.** `scripts` load and attach in the order listed; `user_script` is loaded last and attached to each avatar when it is spawned.
- **`events_out`.** The script events the host listens to. The only one the app acts on today is **`send`** (bytes your scripts want sent to
  everyone in the call): leave it out and nothing you say reaches the others. Other names are collected but not used by the app yet.
- Paths must stay inside the bundle; unknown fields are refused; a newer `format` than the app knows is refused ("needs a newer Tesseract").

## What the host and the scripts say to each other

The scripts run in the engine; the host and they exchange named events (`event.on(name, fn)` and `event.emit(name, payload)` in Lua).

| Event | Direction | Payload | When |
|---|---|---|---|
| `input` | host → scripts | `[forward, strafe, turn, look_dx, look_dy, jump]` | every frame while the world is shown |
| `participants` | host → scripts | `[local_id, id, id, ...]` | when someone joins or leaves the call; only participants whose app has the 3D world are listed |
| `frame` | host → scripts | `[sender_id, bytes]` | a frame from another participant arrived |
| `robot_screen` | host → one avatar | `[w, h]` | every frame: the size of the picture in the avatar's screen texture |
| `send` | scripts → host | `bytes` | send a frame to everyone in the call (see below) |

Everything else the meadow's scripts say to each other (`pose`, `reset`, `nudge`, `robot_pose`) is their own business: change or drop it. The
four files are written to be read: each starts with a header comment listing its events and params. A good order to read them in is
`robot.lua` (short), `player.lua`, `world.lua`, `daylight.lua`.

The host does not move anyone: even a remote participant's avatar appears at the origin until your scripts place it, from the frames they
received. A world that does nothing with `participants` and `frame` shows everyone standing in one spot.

### Talking to the others

You define the format. The host forwards at most **1024 bytes** per frame, only from participants whose app advertises the world, and only
while the 3D view is shown. Everyone in the world must understand each other: put a version byte first and ignore what you do not understand.
Tesseract does not check that the others run the same world; if someone has not reloaded after a change, their scripts receive frames they
cannot read. The meadow's format, with its send rates, is in [3D-DATA-STREAMS.md](3D-DATA-STREAMS.md).

## The models

### The field

- A glTF binary (`.glb`) that the engine's importer accepts: no vertex colours or morph targets, no extensions beyond `KHR_lights_punctual`
  and `KHR_materials_unlit`, base-colour textures only (PNG), at most one joint per vertex. The full list is in
  [`assets/worlds/README.md`](../../assets/worlds/README.md).
- Metres, +Y up.
- **It needs solid ground.** Collision comes from node names (Blender's convention): a mesh node named `<name>-col` is drawn and collides; a
  node named `<name>-colonly` collides but is not drawn. The meadow's `player.lua` finds the ground with a ray cast; with no collider under
  the start it waits a moment, then starts you at height 0 and you fall and start again.
- A node called **`Spawn`** is expected at the origin (a note is logged if it is missing or elsewhere). The meadow's `world.lua` places people
  on a circle of 3 m around the origin.
- Lights and the sky are yours: the meadow's `daylight.lua` moves two directional lights and two discs every frame.

### The avatar

- The same format. The meadow's robot is 1.27 m tall, faces +Z, and its `robot.lua` expects: a skinned mesh whose material is called
  **`Screen`** (it puts the participant's picture into that slot), an optional joint called **`head`** (nodded to follow where the participant
  looks), and optional clips whose paths contain **`Idle`** and **`Walk`**.
- Whatever you do not provide, your script does not use: nothing in the host requires a robot. Both models must import and contain at least one resource,
  or the whole world is refused.

## The scripting environment

- Scripts are Lua behaviors: a table of callbacks (`on_create`, `on_update(self, dt)`, `on_destroy`, ...) registered with `behavior(name, {...})`.
  `self.params` holds the manifest `params`; other fields on `self` persist between callbacks.
- **They run in a sandbox.** No `io`, `os`, `package`, `debug`, `ffi` or `jit`; no JIT. Each callback has an instruction and a time budget, and
  a state has a memory cap (64 MiB by default in the engine); a script that runs past one is stopped.
- The engine's own documentation is the reference for everything a script can call (entities, components, physics, animation, events,
  input, sky and lights, random numbers, time): the
  [scripting guide](https://github.com/surakin/vse/blob/cb34602688ee6a64bc77d4ad4e89d3c0639eaea3/docs/guide/scripting.md) and the generated
  [script API reference](https://github.com/surakin/vse/blob/cb34602688ee6a64bc77d4ad4e89d3c0639eaea3/docs/reference/script-api.md). The
  links point at the engine commit this version of Tesseract is built against; a newer engine may differ.

## Testing and debugging

- **The loop:** Export, edit, Import folder, Reload. Importing an unchanged folder produces the same hash, reuses the upload and keeps
  everyone's trust decision; any change asks again.
- **A second account.** Everyone but you (and the people who already trust the hash, or have verified you) gets the consent dialog before
  your scripts run. Test with another account to see what people see.
- **Errors are not shown.** A callback that fails is reported once and then, by default, the behavior is *disabled*: it gets no more
  callbacks, the rest of the world keeps running. As far as the code shows, Tesseract displays nothing for this: it turns the engine's console
  output off and sets up no log of its own, so a broken script looks like a world where one thing has stopped (the player does not move, the sky is frozen, the
  avatars stand at the origin). A wrong `attach` name or a Lua syntax error looks the same. Test small changes, one at a time, and keep the
  last working folder.
- **To see the real messages**, run your scripts in the engine's own tools, where the log is printed (see its scripting guide, "Debugging").
- **Models:** the importer's `asset_mint import-gltf` tool (in the engine) checks a `.glb` and names what it dislikes; the sample files import
  with no warnings.

## Before you publish

- Total size at most 64 MiB, at most 2000 files, 32 MiB per file, paths at most 255 bytes and 16 levels deep; plain, case-distinct names with no
  odd characters. The full list is in [3D-WORLD-BUNDLES.md](3D-WORLD-BUNDLES.md).
- Everything the manifest names must exist; only files it names are used, but all files count against the limits and travel with the world.
- **Remember who runs your scripts:** other people's computers, after one click. They are sandboxed but they can draw what they like and send
  frames to everyone in the call. Do not hide anything in a world, and expect people to read the scripts.
- The world is part of a room: you need the power level to set room state, and anyone in the room with that level can replace it.
- **Nothing here is stable.** The manifest format, the events, the sandbox limits and the engine itself may change; a newer app may refuse
  an older world, and an older app a newer one.
