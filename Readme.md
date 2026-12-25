# Character Gore (`plasma.gore`)

Wounds, real holes, lost limbs and blood for skinned characters in Plasma Engine. Characters need no preparation: no cut
meshes, no stump caps, no painted masks and no extra materials. The package reads the skeleton and the skin weights, finds
the places where a limb can be cut, and makes every cut at run time in the width, length and depth of the hit.

## Quick start

1. Install the package and add a **Gore** component to the object that has the character's health or its animated mesh,
   or to any parent of them.
2. Shoot it. `plMsgDamage` is all the component needs. With the FPS Framework, use `plasma.fpsgore` instead, which knows
   the size of each weapon's cut.

The first hit on a kind of character prepares it in the background. All characters with the same meshes share the result.

## What it does

| | |
| --- | --- |
| **Wounds** | Bullet, blade and blast wounds painted on the skin. They stay in place when the character moves. |
| **Holes** | Hits near the camera cut a real opening with fat, muscle and bone inside. Hits less than 3 cm wide are always painted. |
| **Limbs** | An arm, a leg or the head comes off when about a third of it is left. The stump is closed with flesh and bone, the limb falls as a physics object, and what was in the hand goes with it. The torso never splits. |
| **Life** | Losing a leg or the head kills, losing an arm doesn't. Both can be changed in the profile. |
| **Blood** | Drops, marks where they land, bleeding stumps and a pool under a body. |
| **Mist** | An exaggerated spray in the air for strong hits at close range. |

Hats, gloves, backpacks and hair stay with the piece they belong to. Characters can have several animated meshes and
levels of detail (`plLodAnimatedMeshComponent`).

## The Gore component

| Property | |
| --- | --- |
| Profile | What the character looks like inside and how much it takes to cut it up. |
| Important Character | Hits leave real holes at any distance. For bosses and close-ups. |

| Function (C++ and scripts) | |
| --- | --- |
| `Wound` | One cut: position, direction, direction of the blade, width, length and depth in metres. Length 0 makes a round wound. |
| `LoseLimb`, `HasLostLimb` | By the name of a joint on the limb. |
| `LoseLimbAt` | By a place in the world. For hits that don't tell the joint, like those on a ragdoll. |
| `Reset` | Makes the character whole again. |
| `SetDead`, `IsDead` | A limp ragdoll counts as dead by itself. Call `SetDead` for characters that die in another way. |
| `State` (property) | All wounds and lost limbs as a data buffer, at most about 800 bytes. |
| `SetShared` | See [Multiplayer](#multiplayer). |

Weapons that know the size of their cut send a `plMsgGoreHit` to the character instead of using `plMsgDamage`. It does no
damage by itself. The component sends the event `plMsgGoreLimbLost` when a limb comes off, `plMsgDamage` to the character
when that kills it, and `plMsgGoreLimbsRestored` when the character has all its limbs again.

## Profiles

A profile is a **Custom Data** asset of the type `plGoreProfile`. One is enough for all characters of a kind. Four are
ready in `Assets/Gore`:

| Profile | |
| --- | --- |
| `GoreHuman` | Fat, muscle and bone. The default. |
| `GoreRobot` | Metal, cables and dark oil. |
| `GoreCreature` | Another flesh and blood colour. |
| `GorePlain` | A clean, even filling without blood. |

For your own style, copy a material from `Assets/Materials/Gore`, change its colours and wetness, and name it in a new
profile.

The textures of a material only give muscle, fat, bone, marrow and burnt skin their structure. The colours come from the
material, so one set of textures serves every style. They are placed by position and need no texture coordinates. To use
your own, make them from any seamless height map with `Tools/MakeGoreTextures.py`. With **Use Textures** off, the material
computes its structure and needs no textures at all.

### Mist

Strong hits at close range throw out a cloud of spray in the colours of the flesh material. It is meant to look
over the top. How much there is depends on the size of the wound and on how far the shot travelled. Three properties
of the profile set it:

| Property | |
| --- | --- |
| Mist Amount | 0 turns it off, 1 is already a lot. New profiles start at 0. |
| Mist Full Distance | Shots from up to this far away throw out all of it. 2 m by default. |
| Mist End Distance | Shots from farther away throw out none. 9 m by default. |

A weapon says how far its shot travelled with `Range` in `plMsgGoreHit`. Without it, the distance to the camera counts.
That is the right choice for explosions. Characters use an edited profile from the next hit on, also while the game runs.
The mist is only drawn. It changes no wound, no drop and no damage, and only shows with the Gore setting Full.

## Turning it down or off

The strictest of these wins:

1. **Leave it out of an export.** Add `plasma.gore` to **Packages > Leave Out of Exports** in an asset profile. The exported
   game then has neither the plugin nor the assets, and scenes that use the component still load.
2. **Platform profile.** The section **Gore** in an asset profile rules out limbs, holes or blood, replaces the blood
   colour of every character, rules out damage to dead bodies (allowed by default) and limits loose limbs and blood marks.
3. **The player.** The game's settings menu gets a row **Gore** (`Game.Gore`) with Off, Reduced and Full. It never allows
   more than the platform profile does.

`Gore.Holes`, `Gore.Limbs` and `Gore.Blood` are console variables for testing. `Gore.Mist` and `Gore.MistDistance` scale
the amount and the distances of the mist for all profiles at once.

## Multiplayer

- Only the server decides what happens to a character. Replicate the property `State` of the Gore component, for example
  with a `plNetworkedPropertiesComponent` from a `plasma.networking` newer than 1.7.2. Players who join late see the same wounds.
- Call `SetShared(true)` on characters that several players see. The Gore setting of the player at the server then only
  decides what that player sees, and not what happens to the character. `plasma.fpsgore` does this by itself.
- Loose limbs, drops and marks are made by each machine and are not in the same place for everybody.
- The spray and the mist of a hit only show on the machine that gets the hit, which is usually the server. Other players see
  the wound. For them to see the spray as well, the game has to send them the hit.

## Limits

- Characters drawn in bulk on the GPU, like the distant members of a `plasma.crowd` crowd, can't be cut one by one.
- Skin that is simulated as cloth is not cut.
- `State` doesn't hold what hung on a loose limb. When a game is saved while a loose limb holds a weapon, `Reset` after
  loading doesn't bring that weapon back. The same goes for hair.
- A character keeps up to 28 wounds. After that, the oldest ones go.

## Packages it needs

| Package | Why |
| --- | --- |
| `plasma.jolt` | Hitboxes and ragdolls that lose joints, and loose limbs that fall. |

## Layout

```
Source/GorePlugin/Kernel/      cutting and carving, without any engine objects
Source/GorePlugin/Character/   what is prepared per kind of character, and the background job of one hit
Source/GorePlugin/Components/  the Gore component and the surfaces it draws
Source/GorePlugin/World/       blood, mist, loose limbs and their limits
Source/GorePlugin/Profile/     profiles, platform rules and the player's setting
Assets/                        the four styles, the flesh shader and its textures, blood decals and the viewport icon
Tests/GoreTest/                headless tests
Tools/GenerateBloodMarks.mjs   draws the textures of the decals BloodSplat1 to BloodSplat4
Tools/MakeGoreTextures.py      makes the flesh textures and the other blood decals from their CC0 originals
```

## Building

```bash
PLASMA_SDK_ROOT=<engine checkout> plasmabuild build GorePlugin
PLASMA_SDK_ROOT=<engine checkout> plasmabuild build GoreTest
```

`plasma.jolt` must be built first, side by side with this package. `GoreTest` is a console program without a window. Run it
from the engine's binaries folder (`Binaries/Windows_Development`), with that folder and the `Bin` folder of `plasma.jolt` on
`PATH`. It prints one line per check and returns the number of failures.

## Credits

Most textures are made from CC0 originals by ambientCG, 3dtextures.me and Texture Ninja. `Assets/Textures/Gore/CREDITS.txt`
lists every one of them.
