# Starlight Fusion — Nebula + sm64coopdx Route Map

> **Purpose:** Codebase navigation guide for integrating multiplayer networking into Nebula (Super Mario Galaxy port) using sm64coopdx as the network reference.
>
> **Scope:** Route map only — key files, function signatures, data structures. No modifications.

---

## 1. Main Game Loop

**File:** `refs/nebula/native/petari/src/Game/System/GameSystem.cpp`

| Line | Function | Role |
|------|----------|------|
| 194+ | `GameSystem::frameLoop()` | **Main loop** — called once per frame |
| ~94 | `pGameSystem->frameLoop()` | Entry point from host |

### Frame Order (inside `frameLoop()`)

```
1. NebulaFrameClock::sleepUntilFrame()       // Frame pacing
2. luma::time::beginFrame()                  // Mod timing start
3. update()                                  // Game logic update
4. calcAnim()                                // Animation calc
5. [extra world steps loop]                  // Additional physics steps
6. Cutscene skip check
7. NebulaFrameClock::beginFrame()            // Render timing start
8. drawFrame()                               // Scene setup
9. draw()                                    // Render + overlays
```

### Mod Service Calls (inside `update()`)

```cpp
luma::services::frameStart();
luma::content::fx::frame();
luma::content::model::frame();
luma::anim::frame();
luma::ui::frame();
luma::draw::frame();
luma::movie::frame();
NebulaMods::fire(NEBULA_MOD_EVENT_FRAME);
```

### Draw Hooks

| Hook | Constant | When |
|------|----------|------|
| Loading screen | `LUMA_DRAW_LOADING` | During scene/stage load |
| Present overlay | `LUMA_DRAW_PRESENT` | Every frame, over game screens |

---

## 2. Player / Mario Data Structures

### Hierarchy

```
MarioActor (~983 lines)           // Base — transforms, animation, collision
  └─ MarioModule                  // Physics/transform base class
       └─ MarioState              // Per-state logic class
            └─ MarioWall, MarioSwim, MarioWait, MarioClimb, ...  // 30+ concrete states
```

### MarioActor Key Fields (`refs/nebula/native/petari/include/Game/Player/Mario.hpp`)

| Field | Type | Meaning |
|-------|------|---------|
| `mPosition` | `Vec3f` | 3D world position |
| `mFloorHeight` | `float` | Floor Y at Mario's XZ |
| `mFloorAngle` | `float` | Floor slope angle |
| `mGravityInfo` | `GravityInfo*` | Gravity system pointer |
| `mAnimator` | `MarioAnimator*` | Animation controller |
| `mStatus` | `MarioState*` | Current state machine |
| `mHitSensors` | array | Collision sensor array |
| `mShadowPos` | `Vec3f` | Shadow projection position |

### MarioModule Key Fields (`refs/nebula/native/petari/include/Game/Player/MarioModule.hpp`)

| Field | Type | Meaning |
|-------|------|---------|
| `mActor` | `MarioActor*` | Back-pointer to owner |
| `mShadowPos` | `Vec3f` | Shadow position |
| `mJumpStompTimer` | int | Jump stomp countdown |
| `mJumpCount` | int | Consecutive jump count |
| `mQuakeCount` | int | Screen shake counter |
| `mDamageCount` | int | Damage flash counter |
| `mQuakeNum` | int | Quake number identifier |

**Key Methods:**
- `addVelocity(const Vec3f&)` — Apply velocity
- `getGravity()` — Get gravity value
- `getPlayer()` — Get MarioActor*
- `getAnimator()` — Get MarioAnimator*
- `getShadowPos()` — Get shadow position
- `getStickY()` — Get stick Y for platform sync

### MarioStatus Enum (`refs/nebula/native/petari/include/Game/Player/MarioState.hpp`)

Key states (partial): `MarioStatus_None`, `MarioStatus_Wall`, `MarioStatus_Damage`, `MarioStatus_Swim`, `MarioStatus_Fire`, `MarioStatus_Ice`, `MarioStatus_Freeze`, `MarioStatus_Stun`, `MarioStatus_Crush`, `MarioStatus_Step`, `MarioStatus_Warp`, `MarioStatus_Rabbit`, `MarioStatus_Sukekiyo`, `MarioStatus_Bury`, `MarioStatus_Wait`, `MarioStatus_Climb`, `MarioStatus_Bump`, `MarioStatus_Skate`, `MarioStatus_Talk`, `MarioStatus_Final`

### PlayerInputs (`refs/nebula/native/petari/include/Game/System/PlayerInputs.hpp`)

```cpp
struct PlayerInputSample {
    uint32_t mHold;
    uint32_t mTrigger;
    uint32_t mRelease;
    bool     mHasMoveStick;
    bool     mIsPointerOn;
    int16_t  mLean;
    int8_t   mSubLean;
    int8_t   mStick[2];       // X, Y
    Vec2f    mPointerPos;
    float    mHorizon;
    float    mDistance;
};

class PlayerInputs {
    PlayerInputSample mPad[2];     // Player 1 and 2 samples
    // ... read data info array, mode
};
```

**Access:** `MR::getPlayerInput(s32 playerIndex)` — main access point from game code.

**Input Chain:**
```
NebulaHostServices::input_read
  → PlayerInputReader::read (raw buttons/stick/lean/pointer)
  → PlayerInput::update (state machine: hold/trigger/release)
  → PlayerInputs::update()
  → GameSystem::update()
  → Mario state machine
```

---

## 3. Mod Loader System

### Core Host API (`refs/nebula/native/include/luma_host.h`)

| Function | Role |
|----------|------|
| `LumaLoadMod()` | Load a mod from disk |
| `LumaUnloadMod()` | Unload a mod |
| `LumaBeginMod()` | Begin mod initialization |
| `LumaStartBegun()` | Complete mod start sequence |
| `LumaDropBegun()` | Handle mod unload during session |
| `LumaTakeOutRequest()` | Request mod removal |
| `LumaQuitRequest()` | Request session quit |

### Mod API (`refs/nebula/native/include/nebula_mod_api.h`)

Version: `NEBULA_MOD_API_VERSION = 5`

| Method | Signature | Purpose |
|--------|-----------|---------|
| `subscribe` | `(NebulaModEvent, NebulaModCallback, void*)` | Listen to game events |
| `add_galaxy` | `(const NebulaGalaxy*)` | Register custom galaxy |
| `add_hungry_luma` | `(galaxy, slot, star_bits)` | Add Tico NPC |
| `add_text` | `(id, utf8)` | Add/replace dialogue |
| `add_power_up` | `(const NebulaPowerUpClass*)` | Register new form |
| `add_music` | `(name, file)` | Register audio track |
| `set_stage_music` | `(stage, scenario, name)` | Override stage BGM |
| `set_event_flag` | `(name, kind, a, b, first, second)` | Progression system |
| `set_player_constant` | `(char, name, index, value)` | Tune player physics |
| `add_player_animation` | `(name, file, rate, blend)` | Register animation |
| `unsubscribe` | `(event, callback, user)` | Remove event listener |

### Events (`NebulaModEvent` enum)

| Event | Value | Trigger |
|-------|-------|---------|
| `NEBULA_MOD_EVENT_FRAME` | 0 | Every frame |
| `NEBULA_MOD_EVENT_STAGE_FRAME` | 1 | Every stage frame (before objects move) |
| `NEBULA_MOD_EVENT_STAGE_START` | 2 | Stage begins |
| `NEBULA_MOD_EVENT_PLAYER_DAMAGE` | 3 | Player loses health |
| `NEBULA_MOD_EVENT_PLAYER_MISS` | 4 | Player loses a life |
| `NEBULA_MOD_EVENT_PLAYER_SPIN` | 12 | Player starts spinning |
| `NEBULA_MOD_EVENT_PLAYER_JUMP` | 13 | Player leaves ground |
| `NEBULA_MOD_EVENT_PLAYER_LAND` | 14 | Player lands |
| `NEBULA_MOD_EVENT_PLAYER_ACTION` | 38 | Player changes action (swim, hang, etc.) |
| `NEBULA_MOD_EVENT_STAR_GET` | 7 | Star collected |
| `NEBULA_MOD_EVENT_COIN` | 5 | Coins added |
| `NEBULA_MOD_EVENT_PAUSE` | 15 | Pause menu toggled |
| `NEBULA_MOD_EVENT_STAGE_END` | 18 | Stage ending |
| `NEBULA_MOD_EVENT_GAME_SAVE` | 19 | Game save written |

### Player Service (`refs/nebula/native/include/luma_player.h`)

```cpp
class LumaPlayerService {
    static LumaPlayer* get_player(int index);    // 0 = local, 1-3 = remote
    static Vec3f get_position(int index);
    static void set_position(int index, Vec3f pos);
    static Vec3f get_rotation(int index);
    static void set_rotation(int index, Vec3f rot);
    static uint32_t get_drawn(int index);
    static void set_drawn(int index, uint32_t bits);
};
```

Constants: `LUMA_PLAYER_MOST_EXTRA = 3` (up to 3 remote players)

Draw bits: `LUMA_PLAYER_DRAWN_BODY`, `LUMA_PLAYER_DRAWN_HAND_ITEM`, `LUMA_PLAYER_DRAWN_HAND_OBJECT`

### Animation Service (`refs/nebula/native/include/luma_anim.h`)

```cpp
void LumaAnimPlay(int mod, int how, const char* name, float rate, float blend);
void LumaAnimStop(int mod, int how, const char* name);
void LumaAnimFrame(int mod, int how, int handle, float blend);
```

Constants: 64 max plays per mod, 16 marks per play.
Event types: `LUMA_ANIM_EVENT_END`, `LUMA_ANIM_EVENT_MARK`

### Full Service Header List (`refs/nebula/native/include/luma_*.h`)

| Header | Purpose |
|--------|---------|
| `luma_anim.h` | Animation playback |
| `luma_audio.h` | Music/SFX control |
| `luma_capture.h` | Screenshot/capture |
| `luma_content.h` | Content management |
| `luma_content_fx.h` | Visual effects |
| `luma_content_model.h` | Player model parts |
| `luma_draw.h` | Draw primitives |
| `luma_draw_view.h` | View/camera draw |
| `luma_events.h` | Event system |
| `luma_fs.h` | File system |
| `luma_game.h` | Game state queries |
| `luma_guard.h` / `luma_guard_walk.h` | Guard/wall behavior |
| `luma_harness.h` | Core harness |
| `luma_hook.h` | Function hooking |
| `luma_host.h` | Mod loading pipeline |
| `luma_input.h` | Input services |
| `luma_inspect.h` | Debug inspection |
| `luma_modlog.h` | Mod logging |
| `luma_mods.h` | Mod management |
| `luma_movie.h` | Movie recording |
| `luma_net.h` | **Networking (Luma's built-in)** |
| `luma_player.h` | Player position/rotation/draw |
| `luma_refs.h` | Reference management |
| `luma_save.h` | Save system |
| `luma_services.h` | Service framework |
| `luma_system.h` | System utilities |
| `luma_text_tags.h` | Text formatting |
| `luma_time.h` | Timing utilities |
| `luma_types.h` | Common types |
| `luma_ui.h` | UI elements |

---

## 4. Network Reference (sm64coopdx)

### Network Core Files (`refs/sm64coopdx-ref/src/pc/network/`)

| File | Purpose |
|------|---------|
| `network.h` | Network API, types, extern MarioState |
| `network.c` | Socket setup, init, cleanup |
| `network_player.c` | Player connection management |
| `network_utils.c` | Utility functions |
| `sync_object.c` | Object sync primitives |
| `lag_compensation.h` | Lag comp helpers |
| `ban_list.h` | Player ban management |

### Packet Files (`refs/sm64coopdx-ref/src/pc/network/packets/`)

**50+ packet files total. Key ones for multiplayer:**

| File | Packet Type | Purpose |
|------|-------------|---------|
| `packet_player.c` | `PACKET_PLAYER` | **Player position/animation sync** |
| `packet_object.c` | `PACKET_OBJECT` | Object state sync |
| `packet_join.c` | `PACKET_JOIN` | Player join request |
| `packet_chat.c` | `PACKET_CHAT` | Chat messages |
| `packet_level.c` | `PACKET_LEVEL` | Level/area transitions |
| `packet_level_request.c` | `PACKET_LEVEL_REQUEST` | Request level data |
| `packet_level_spawn_info.c` | — | Spawn info sync |
| `packet_sync_valid.c` | — | Sync validity checks |
| `packet_death.c` | `PACKET_DEATH` | Death notifications |
| `packet_collect_coin.c` | — | Coin collection sync |
| `packet_collect_star.c` | — | Star collection sync |
| `packet_command_mod.c` | — | Admin commands |
| `packet_keep_alive.c` | — | Keep-alive pings |
| `packet_ping.c` | — | Latency measurement |
| `packet_save_file.c` | — | Save file transfer |

### Key Data Structures

**`PacketPlayerData`** (from `packet_player.c`):
```c
// Packed struct containing:
Vec3f pos;           // Player position
Vec3f vel;           // Player velocity
Vec3s faceAngle;     // Face direction (shorts)
int32_t action;      // Mario action/state ID
int32_t flags;       // Status flags
// Controller input (for deterministic sync)
int32_t heldKeys;
int32_t triggeredKeys;
int32_t stickX, stickY;
// Sync IDs for objects/platforms
int32_t heldObjectID;
int32_t riddenObjectID;
int32_t interactObjectID;
int32_t platformID;
int32_t area;
int32_t level;
// Validity flags
int32_t syncValid;
```

**`MarioState` extern** (from `network.h`):
```c
extern struct MarioState gMarioStates[];
```

**Network Types** (from `network.h`):
```c
typedef enum { NT_NONE, NT_CLIENT, NT_SERVER } NetworkType;
#define PACKET_LENGTH 3000
```

### Player Sync Rate (from `packet_player.c`)

- **Minimum interval:** 3 ticks between sends
- **Event-triggered sends:** On action change, button press, or stick movement > 5.0f
- **Effective rate:** ~20 Hz baseline, higher on input changes

---

## 5. Integration Points Summary

### Where to Hook for Player Sync

| Goal | Location | Method |
|------|----------|--------|
| Read local Mario position | `GameSystem::update()` | Access `gMarioStates[0].mActor->mPosition` |
| Read local Mario state | `GameSystem::update()` | Access `gMarioStates[0].mStatus->mStatus` |
| Read local input | `GameSystem::update()` | `MR::getPlayerInput(0)` |
| Set remote Mario position | After network receive | `LumaPlayerService::set_position(1, pos)` |
| Set remote Mario rotation | After network receive | `LumaPlayerService::set_rotation(1, rot)` |
| Trigger remote animation | After network receive | `LumaAnimPlay(mod, how, name, rate, blend)` |
| Subscribe to frame event | Mod init | `api->subscribe(NEBULA_MOD_EVENT_FRAME, cb, user)` |
| Send packet | Every frame | Custom UDP send via `luma_net.h` or raw socket |
| Receive packet | Every frame | Custom UDP recv via `luma_net.h` or raw socket |

### Key Headers to Include

```cpp
// Mod services
#include <luma_player.h>
#include <luma_anim.h>
#include <luma_host.h>
#include <nebula_mod_api.h>

// Game internals (from petari)
#include <Game/Player/Mario.hpp>
#include <Game/Player/MarioModule.hpp>
#include <Game/Player/MarioState.hpp>
#include <Game/System/PlayerInputs.hpp>
#include <Game/System/GameSystem.hpp>
```

---

## 6. Build System Notes

- **CMake 3.24+**, C++20, Windows x64 only
- **Game module:** Built via `refs/nebula/native/CMakeLists.txt` as `smg_game.dll` (clang)
- **Host/Runtime:** Built separately, links against game module
- **New code:** Goes in `src/` under starlight-fusion root
- **Patches:** Document in `src/patches/` — avoid modifying `refs/nebula/` directly

---

*Generated: 2026-12-12*
