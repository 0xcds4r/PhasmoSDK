# PhasmoSDK

Native C++ SDK for **Phasmophobia** (Unity IL2CPP, build `CURSEDHOLLOW`): typed
access to the game's managed classes, fields and methods from a DLL or an
injected module.

`src/game/` is generated from the game's own metadata, so the whole managed
class tree is available, not a hand-picked subset. Each type lives in its own
header under its real namespace, so any single type can be browsed or included
on its own.

## Surface

| | |
| --- | --- |
| layout structs | **16,286** (one header per type) |
| method / property wrappers | **94,028** |
| enums | **2,508** |
| `static_assert(offsetof(...))` | **45,558** offsets verified by `verify_sdk.py` |
| top-level namespaces | **~2,500 folders** |

## Quick start

```cmake
add_subdirectory(PhasmoSDK)
target_link_libraries(YourModule PRIVATE PhasmoSDK)
```

```cpp
#include "Sdk.h"
#include "game/Game.h"          // everything; or a single type header
#include "unity/Time.h"

if (!pha::Sdk::Initialize() || !pha::Sdk::Validate()) {
    return;  // not attached to GameAssembly.dll, or an unexpected build
}

// Version check: the layout is tied to the Unity runtime the game was built
// with. The player version is reported too; pass it to CheckVersion() to pin
// the exact game release as well.
const pha::Sdk::Version version = pha::Sdk::GetVersion();
std::printf("Phasmophobia %s | Unity %s | build %s\n", version.game.c_str(),
            version.unity.c_str(), version.build_guid.c_str());
if (!pha::Sdk::CheckVersion()) {
    return;  // engine version differs from what the SDK was generated for
}

auto* player = pha::unity::FindObjectOfType<pha::game::Player>();
if (player != nullptr && !player->isDead) {
    player->GetTransform()->SetPosition({0.0f, 1.0f, 0.0f});  // inherited Unity API
    player->movementSpeed = 5.0f;                              // direct field access
    player->Update();                                          // generated wrapper
    std::printf("%s in %s\n", player->GetName().ToUtf8().c_str(),
                pha::il2cpp::String(player->currentRoom->roomName).ToUtf8().c_str());
}
```

Build:

```
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

`examples/example.cpp` is built by CMake as a compile-time check of the whole
surface: game classes, inherited Unity API, enums, static fields, engine
wrappers (`Renderer`, `Rigidbody`, `Animator`, `Light`, `TMP_Text`,
`ParticleSystem`, `LineRenderer`), `Physics` queries and `Time`.

## Running inside the game (Linux / Proton)

Two paths exist: the injected Windows plugin (below) and the Linux Vulkan layer
(`./run.sh --vk`, see the next subsection). On the build this repository was
last verified against, **injecting any PE module breaks the game** - audio dies
and contracts never finish loading - so the layer is the one that works
end-to-end.

`run.sh` cross-compiles a Windows plugin and injector with mingw, launches the
game through Steam/Proton and injects the plugin:

```
./run.sh              # build, launch, inject, tail the log
./run.sh --draw       # same, plus the in-game overlay
./run.sh --no-launch  # inject into a running game
./run.sh --build      # only build build-win/
./run.sh --log        # tail %USERPROFILE%\phasmosdk.log
```

The overlay is drawn by hooking `IDXGISwapChain::Present` (vtable slot 8) and
rendering with ImGui into the back buffer right before the original Present.
Nothing in the game is patched and the engine keeps rendering normally:

```
PhasmoSDK  |  78 fps
position  -3.03  0.75  -3.94
room      <none>
player    alive
```

Where the data comes from matters, because Unity only allows object lookup on
its own script thread:

* **No `FindObjectOfType`.** That call throws off-thread, and a managed throw
  from a `methodPointer` call has no handler and kills the process. The plugin
  reads the game's own singleton instead: `Network`'s private static instance
  field (found by type, since its name is obfuscated), then
  `Network.localPlayer`.
* **Every managed call is exception-safe.** `Method::InvokeRaw` routes through
  `il2cpp_runtime_invoke` and returns the exception object instead of
  unwinding into our frames. `Transform::TryGetPosition` and
  `Component::TryGetTransform` use it, so a refused call yields `-` on the
  overlay rather than a crash.
* **The main-thread tick is a window timer.** The plugin subclasses the game
  window's `WndProc` and asks for `WM_TIMER` every 50 ms, which runs on the
  thread that owns the window. That is where positions are read.
* `F8` hides/shows the overlay; the `phasmosdk.draw` marker file next to the
  log enables it without relaunching.

Injection waits for the game, not for its process: `run.sh` polls the game's
own `Player.log` until it says `Loaded Level: Main Menu` (and only after this
launch started, so a stale log is ignored). Hooking Present or the window
procedure during the loading screen leaves the game stuck at `Initializing`.

### Vulkan layer (recommended on this build)

Injecting any PE module breaks this Proton build: a 7 KB no-op DLL already
kills the audio and leaves contracts at 0%, whether it goes through
`LoadLibrary`, a manual map or an APC. The Linux layer avoids the module list
entirely - it is an ordinary `LD_PRELOAD` library plus a Vulkan layer, so the
game never sees a new module:

```
./run.sh --vk
```

It hooks `vkQueuePresentKHR`, draws into the swapchain with a buffer -> image
copy and reads the game's memory through `/proc/self/mem`.

The presenting thread makes **no managed call per frame**. Unity is only touched
from the game's own main thread: the layer swaps the function pointer in
`LocalPCPlayer.Update`'s `MethodInfo` and drains a job queue there, where the
target poll and the bone collection run. The presenting thread reads the cached
result and only projects it with the camera's matrices, which are plain memory
reads.

Scheduling: the layer raises the process to `nice -10` and widens the CPU
affinity (safe, always on). A real-time presenting thread is available behind
`PHASMO_RT=1`, but off by default - it turns brief lock contention with the main
thread into a hang.

Hotkeys (`/dev/input/event*`, evdev - work regardless of pointer lock):

| key | action |
| --- | --- |
| `F6` | hide/show the status panel |
| `F7` | ghost skeleton on/off |
| `F8` | EMF interaction markers on/off |
| `F9` | infinite sprint on/off |
| `F11` | control menu (also `ESC` to close) |

The panel is two lines:

```
FPS 74 | contract | Room: Outside | Sanity 82% | Stam 2.4
Ghost: Phantom (12 m) | Fav room: Kitchen | Room: Basement | Spd 1.70
```

The first line is the player, the second the ghost. `Spd` is the ghost's current speed measured from
successive positions (no managed calls), so it reflects hunts and multipliers. The hotkey states live in the
bottom-right corner as a single panel-less line: `[F6] Info: ON  [F7] Skeleton: ON
[F8] Emf: ON  [F9] Sprint: ON`.

The F11 menu lists every toggle, the player speed multiplier, Bone/Cursed ESP and
`UP/DOWN` picks a row (the list scrolls), `ENTER` flips it, `LEFT/RIGHT` adjust
the speed value,
`F11`/`ESC` closes. Settings persist in `$XDG_CONFIG_HOME/phasmosdk/overlay.conf`
(falling back to `~/.config/phasmosdk/overlay.conf`).

Player ESP (`Player skeleton`) draws remote players in blue with their nickname above
the head; it needs the multiplayer session list and is off by default. Nicknames are
rasterised from a system Unicode font through FreeType (loaded at runtime, Noto Sans
CJK preferred), so Cyrillic, CJK and Hangul all render; install `noto-fonts-cjk` on
Arch if it is missing.

The status panel also shows sanity, stamina and the ghost's base speed, and the
cursed markers show `*` (in use) or `X` (broken).


Ghost detector coverage. Every speed-based guess is intersected with a 30-entry
ghost->evidence table (orbs / UV / freezing - the only evidence the game stores as
readable flags), so an impossible combination is dropped (e.g. "Jinn / Raiju" with
orbs but no UV/ freezing becomes Raiju). It never reads the ghost type; the only evidence field used
is EvidenceController.isFreezingTemperatureGhost (+0x58), which confirms or rules out
Hantu (a Hantu without freezing evidence is reported as Raiju). It also counts the
GhostAI.currentState entries (0 idle, 1 wander, 2 hunting, 3 favouriteRoom, 4 light,
5 door, 6 throwing, 7 fusebox, 8 appear, 9 doorKnock, 10 windowKnock, 11 carAlarm,
12 flicker, 13 cctv, 14 randomEvent, 15 GhostAbility, 16 mannequin, 17 teleportObject,
18 interact, 19 summoningCircle, 20 musicBox, 21 dots, 22 salt, 23 ignite):

| signal | ghosts |
| --- | --- |
| roam ~1.0 + chase ~3.0 | Revenant |
| ~3.0 even outside hunts | Deildegast |
| fast far, slow near | Deogen |
| chase decays per hunt | Thaye |
| speed rises with low sanity | Moroi |
| fixed 1.36 / 1.96 states | Gallu |
| 1.45 <-> 1.96 between hunts | Obambo |
| 1.7 <-> 2.21 between hunts | Kormos |
| hunt at ~1.2 | Dayan |
| low start, fastest ramp | Aswang |
| two roam speeds | The Twins |
| fast hunt with the fuse off | Raiju |
| fast hunt with the fuse on | Jinn / Raiju |
| >=3 hunts in 5 min or a hunt >70% sanity | Demon |
| lights in its room go out on their own | Mare |
| doors in its room close on their own | Yurei |
| salt laid out and never disturbed | Wraith |
| a candle goes out right before the hunt | Onryo |
| an active fingerprint carries the Obake media | Obake |
| the same player is targeted in every hunt | Banshee (multiplayer) |
| slow while warm, fast with the fuse off, freezing evidence | Hantu |
| quiet contract, low activityMultiplier | Shade |
| many EMF interactions, repeated "throwing", high activityMultiplier | Poltergeist |
| standard speed, no orbs/UV/freezing | Spirit / Wraith |
| standard speed, orbs only | Yokai |
| standard speed, UV only | Phantom / Goryo / Myling |
| standard speed, freezing only | Oni |
| standard speed, UV + freezing | Mimic / Oni |
| everything else | Standard 1.7 |

Undetectable from memory alone: Spirit, Phantom, Oni, Yokai, Goryo, Myling, Mimic - their tells are audio, salt, candles,
door slams or evidence mechanics we do not read.

The phase is derived from memory alone: no `Network.instance` is the menu, no
`LevelController` the lobby, a level without a spawned ghost is loading, a level
with a ghost is a contract, and `Player.isDead` marks a dead player.

Crash diagnostics: the layer installs signal handlers for SIGSEGV/SIGBUS/SIGILL/
SIGFPE/SIGABRT/SIGTRAP and appends the signal, fault address, thread id, register
state, a backtrace and the last "phase" (present / panel / skeleton / emf / menu /
job-bones / hook-emf ...) to `/tmp/phasmosdk-crash.log`, then chains to Wine's own
handler.

Ghost skeleton: `GhostAI -> GhostModel -> Animator`, bone world positions are
collected at 25 Hz (5 Hz during a hunt) and projected **every frame** with the
camera's own `worldToCameraMatrix` / `projectionMatrix`, which are located inside
the native `Camera` object. Positions that come from the camera's matrices match
the rendered view exactly, pitch included.

Infinite sprint: `LocalPlayer+0x98` is a `PCStamina`; `+0x40` is
`currentStamina` (0..3), topped back up at 10 Hz.

Brightness was removed. Every route was tried and failed on this build: the URP
volume parameters (`ColorAdjustments.postExposure`/`contrast`) are written but the
volume stack is not re-evaluated, boosting `Light` components crashes from any
thread the layer can use, the X11 gamma ramp has no effect under the Wayland
compositor, and a full-screen Vulkan render pass loses the device on this driver.
The player's torch can be boosted by writing the native Light fields (+0xc8
intensity, +0xcc range) - that worked - but the feature is disabled for now.

Every pointer cached by the once-a-second state poll is a destroyed shell after
a scene change, so the layer checks `klass`, `m_CachedPtr` and the mapped native
object before any call into the game (`object_alive`, `native_alive`,
`class_name_contains`). Input never touches the game: Unity's `Input`/`Cursor`
crash this build from the presenting thread, an attached worker and a subclassed
window procedure alike.

### Injection methods, quietest first

| method | what the game can see |
| --- | --- |
| nothing (external `/proc` reads) | nothing at all - see below |
| **LD_PRELOAD of a Linux library** | no Windows module: ld.so maps it before `main`, it never enters the PEB, no `LoadLibrary`, no remote thread |
| APC into a game thread + PEB unlink | no remote thread, module unlinked from the loader lists, name buffers wiped |
| `CreateRemoteThread(LoadLibraryA)` | a new thread, a PEB entry, a kernel32 call, the file on disk |

There is one more level below that: a **Vulkan layer**. libvulkan loads it
inside the game process (DXVK included), so every frame that is presented passes
through `vkQueuePresentKHR` - again no Windows module, no code patch, no game
file touched:

```
./run.sh --vk        # frame log at /tmp/phasmosdk-vk.log
overlay: 74 fps
```

and it draws a live panel in the top-left corner of the game:

```
+---------------------------------+
| FPS 74                          |
| Room: Outside                   |
| Ghost: The Twins (Eva Halstead) |
| Ghost room: Foyer               |
+---------------------------------+
```

The two data lines come from `native/gamestate.c`, which reads the game's own
memory through `/proc/self/mem` (the layer already runs inside the process, so
no ptrace and no managed calls): the same class resolution as the external
reader - a name string in the mapped metadata, an `Il2CppClass` whose `name`
points at it, then the `static_fields[0].klass` self-check - followed by plain
field reads at the offsets from `src/game/types/Game/*.h`. A class whose
singleton is still null (the level controller outside a contract) is retried
every few seconds.

How the drawing works, since it has to survive a renderer it does not own:

* `vkCreateSwapchainKHR` is patched to add `VK_IMAGE_USAGE_TRANSFER_DST_BIT` -
  DXVK asks for colour attachment only, and a copy into the image is illegal
  without it;
* a host-visible staging buffer is allocated by trying each memory type the
  buffer accepts until one can be mapped (`vkGetPhysicalDeviceMemoryProperties`
  is not reachable through the layer chain);
* the badge is rasterised on the CPU with an embedded 5x7 font;
* in `vkQueuePresentKHR` a command buffer records
  `PRESENT_SRC -> TRANSFER_DST -> copy -> PRESENT_SRC` and submits to the
  presenting queue;
* the command pool is created for the **family of the queue passed to Present**.
  Using the family of whatever queue was seen last worked until the first
  submit and took the driver down - the game crashed every time.

The Linux preload is the quietest option that still puts code inside the
process. Build and run:

```
./run.sh --preload
```

or, the persistent way that keeps Steam's launch context and leaves the game
files untouched: Steam -> Phasmophobia -> Properties -> Launch options:

```
LD_PRELOAD=/home/alex/Projects/PhasmoSDK/build-native/libphasmosdk_preload.so %command%
```

It logs to `/tmp/phasmosdk-preload.log` and confirms it is inside the game:

```
preload: loaded into 1307232
preload: pid 1307232, game assembly: not mapped yet
```

(The library is loaded before Wine maps the PE image, which is exactly why the
Windows side has nothing to notice.)

Neither method changes anything on the server. Detection in this game is
behavioural - impossible knowledge, stats - so no injection trick makes cheating
"safe"; the only genuinely invisible mode is the read-only external one.

### Reading state without injecting a DLL

`tools/external_read.py` reads the game from outside. Under Proton the game is
an ordinary Linux process, so `/proc/<pid>/mem` covers everything the SDK reads
and nothing is loaded into the game:

```
$ tools/external_read.py --watch
Network: klass=0x31bb6a20 static_fields=0x682ac660
player=0x77bc8e00 room=Outside dead=0 dying=0 ghost=Obake (Russell Buckley)
```

It resolves a class without the il2cpp API:

1. the mapped `global-metadata.dat` gives the address of every `"Network"`
   string occurrence (and the heap is scanned as a fallback);
2. writable memory is scanned for an `Il2CppClass` whose `name` points at one
   of them;
3. the candidate is confirmed by self-consistency - `static_fields` must hold
   an object whose `klass` is that very class - which also yields the singleton;
4. everything after that is plain field reads at the offsets from
   `src/game/types/Game/*.h`.

The first resolution costs a full scan (a few seconds, 3.5 GB in this build);
afterwards a snapshot is a handful of reads. The ghost comes from `LevelController.currentGhost -> GhostAI.ghostInfo ->
GhostInfo` (the identity struct is embedded by value: type enum at +0x28, its
twin override at +0x2C, the ghost's name at +0x48), so `--ghost` prints what the
game knows even before any evidence is collected, including the room the ghost
currently occupies (`LevelController.currentGhostRoom`) and whether it is
hunting (`GhostAI.isHunting`).

Positions are not available this
way: they live in Unity's native `Transform`, not in managed memory.

### Naming unknown fields from behaviour

`phasmosdk.watch` next to the log turns the overlay into a naming aid. Every
change of a primitive field of the local player is logged with its offset and
type:

```
watch: Player+0x2a bool false -> true
watch: Player+0x98 int 100 -> 87
```

Play normally, then read the log: a bool that flips when you die is `isDead`, an
int that drops near the ghost is sanity. `FieldWatch` only reads primitives, so
it cannot dereference anything by accident.

## Repository layout

```
src/
  Sdk.h / Sdk.cpp          Initialize(), Validate() and required classes
  il2cpp/
    Types.h                Il2CppObject/Class/Type/MethodInfo/FieldInfo/
                           Array/String/Assembly, pinned with static_asserts
    Api.h / Api.cpp        GameAssembly.dll module + il2cpp_* bindings
    Class.h / Class.cpp    class lookup by "Namespace.Type", hierarchy, metadata
    Method.h / Method.cpp  MethodInfo handle + typed Invoke/InvokeStatic
    String.h / String.cpp  System.String <-> UTF-8/UTF-16
    Array.h                ArrayView over managed arrays
  unity/                   hand-written Unity layer
    Math.h                 Vector2/3/4, Quaternion, Color(32), Rect, Matrix4x4,
                           Ray, RaycastHit, Bounds, BoundsInt, Plane, LayerMask
    Object.h/.cpp          UnityEngine.Object
    Component.*            Component / Behaviour / MonoBehaviour
    GameObject.*           GameObject
    Transform.*            Transform
    Camera.*               Camera
    Time.*                 Time
    Physics.*              raycasts / overlap queries (exact overloads)
    Components.*           Renderer / Collider / Rigidbody / AudioSource /
                           NavMeshAgent (native-backed, no managed fields)
    Detail.h               overload resolution helper
  game/                    generated, committed
    types/<namespace>/<Type>.h
                           one header per managed type, filed under its real
                           namespace:
                             types/Game/Player.h
                             types/UnityEngine/UI/Text.h
                             types/System/Collections/Generic/List_T_.h
                           nested types live inside their declaring type:
                             types/Game/GhostAI/States.h
    GameEnums.h            every enum
    Game.h                 umbrella header including every type
examples/example.cpp       compiled usage example
tools/generate_sdk.py      regenerates src/game/
tools/verify_sdk.py        cross-checks offsets against a second source
tools/dumpcs.py            parses Il2CppDumper's dump.cs into a type model
tools/deobfuscate.py       recovers obfuscated names by structural matching
tools/convert_latest.py    rewrites a fresh dump into the generator's inputs
tools/report_changes.py    diffs a fresh dump against the reference build
```

## Usage

### One type at a time

```cpp
#include "game/types/Game/GhostAI.h"   // ~30 lines of includes, pulls deps only
```

### Fields

Fields are plain members at absolute offsets, verified by
`static_assert(offsetof(...))`. Value types come from `unity/Math.h`, references
are pointers to the generated layout type:

```cpp
player->currentRoom->temperature        // float
player->ghostRaycastMask.m_Mask         // unity::LayerMask
player->playerSanity->insanity          // float, via a generated pointer
player->currentRoom->roomName           // Il2CppString* (see below)
```

Managed `System.String` fields map to `Il2CppString*`, the same type
`il2cpp::String` wraps, so no casts are needed:

```cpp
std::string name = pha::il2cpp::String(player->currentRoom->roomName).ToUtf8();
```

### Methods

Every game method that exists in the build has a wrapper that resolves
`MethodInfo` once and calls `methodPointer`:

```cpp
player->Update();
ghost->Init(ghostTraits);
levelRoom->get_roomName();              // property wrappers keep get_/set_ names
```

### Static fields

```cpp
auto instance = pha::game::GameController::GetStatic_instance();
```

### Engine types

Unity types that ship in `GameAssembly.dll` but have no C# dump are covered by
the hand-written layer (`unity::Transform`, `unity::Renderer`, …) or by wrappers
injected from the generator's `EXTRA_METHODS` table
(`game::UnityEngine_Animator`, `game::UnityEngine_Light`,
`game::TMPro_TMP_Text`, …). Anything else can be called directly:

```cpp
auto klass = pha::il2cpp::Class::Find("UnityEngine.Physics");
auto raycast = klass.GetMethodExact("Raycast",
    {"UnityEngine.Ray", "UnityEngine.RaycastHit&", "System.Single", "System.Int32"});
pha::unity::RaycastHit hit{};
bool blocked = raycast.InvokeStatic<bool>(ray, &hit, distance, mask);
```

`Class::GetMethodExact` matches parameter type names (a leading `*` matches a
suffix, `&` marks a by-ref parameter). For same-arity overloads this is the only
reliable way to pick the right one — `Physics.Raycast` has several.

### Lifetime

`Sdk::Initialize()` must run before any wrapper call: wrappers cache the resolved
`MethodInfo` on first use. `Sdk::Validate()` resolves a set of Unity and game
classes and fails when the loaded build does not match the generated layout.

### Version

`Sdk::GetVersion()` reads `Application.version`, `Application.unityVersion` and
`Application.buildGUID` from the running game. `Sdk::CheckVersion()` compares the
engine version against `Sdk::ExpectedUnityVersion()` (`2022.3.40f1`, recovered
from the analyzed `GameAssembly.dll`); the player version can be pinned by
passing it explicitly:

```cpp
if (!pha::Sdk::CheckVersion("0.16.2.1")) {
    // different game release: layout may have moved
}
```

## How it works

`il2cpp::Class::Find("Namespace.Type")` walks the loaded assemblies and resolves
the class through `il2cpp_class_from_name`, caching the result. Method wrappers
then call `MethodInfo::methodPointer`, i.e. they never depend on hardcoded
function addresses.

`src/il2cpp/Api.cpp` documents two quirks of this build:

* it does **not** export `il2cpp_domain_get` / `il2cpp_thread_attach`; both are
  avoidable because `il2cpp_domain_assembly_open` / `il2cpp_domain_get_assemblies`
  ignore their `domain` argument (verified by decompiling both exports);
* the `Il2CppImage*` offset inside `Il2CppAssembly` is probed at startup
  (SEH-guarded, validated by resolving `System.Object`) instead of hardcoded,
  because Unity has moved that field between versions.

## Generated code

`tools/generate_sdk.py` merges two independent static-analysis sources:

| Source | Used for |
| --- | --- |
| C# decompilation of the game assembly (direct il2cpp metadata) | class kinds, method signatures, properties, enums, **exact field offsets** for game types |
| IDA type database | every type not in the game assembly (Unity, Photon, third party) and its field list |
| function symbol list | namespaces recovered from `Namespace.Class$$Method` symbols |

Every game-class field offset ends up as a `static_assert(offsetof(...))` and
every class as a `static_assert(sizeof(...))`, so a layout mismatch fails the
build instead of corrupting memory at runtime.

Two caveats are handled explicitly:

* the IDA type database flattened the explicit-layout union behind `Color32`
  into eight sequential bytes, which shifted its reconstruction of Unity
  structs. Game-type offsets come from the C# decompilation and win; Unity and
  third-party types are laid out sequentially from their C++ types.
* generic classes (`PriorityQueue<T>`, `SerializableDictionary<TKey,TValue>`,
  `MonoBehaviourSingleton<T>`) are aliased to their single IL2CPP instantiation,
  so they exist as layouts but expose no methods (a closed generic has no stable
  runtime name).

`ErrorSystem.SetErrorMessage(Notification)` is wrapped too: the parameter type
lives in an assembly we have no dump for, so its type name is matched by suffix
(`*Notification`). No method is skipped.

## Verification

```
$ python3 tools/verify_sdk.py
fields compared: 5723
missing classes: 0
missing fields:  0
offset mismatches: 0

$ python3 tools/generate_sdk.py
overlaps: 0, truncated base fields: 0, methods skipped: 0
wrote 22900 type headers, GameEnums.h, Game.h
```

* `tools/verify_sdk.py` compares the generated offsets with the
  `[FieldOffset]` attributes of the C# decompilation (a second, independent
  source).
* The generator itself fails loudly on overlapping fields and reports truncated
  base fields, missing classes and skipped methods.
* `examples/example.cpp` instantiates the generated classes and the whole Unity
  layer, so a compile failure surfaces immediately.
* Regenerating twice produces no diff: the output is deterministic.

## Latest build analysis

The installed game is newer than the build `src/game/` was generated from:

| | reference build | installed build |
| --- | --- | --- |
| Unity | 2022.3.40f1 | **6000.0.71f1** |
| metadata version | 29 | **31** |
| GameAssembly.dll | 95 MB | 111 MB |
| identifiers | readable | **obfuscated** |

`.latest_dumps/` (git-ignored) holds the extracted `GameAssembly.dll`,
`global-metadata.dat`, `UnityPlayer.dll` and the Il2CppDumper output
(`dump.cs`, `il2cpp.h`, `DummyDll/`).

Findings:

* the IL2CPP runtime structs (`Il2CppClass_1/_2`, `MethodInfo`, `FieldInfo`,
  `Il2CppObject`, arrays) are **shape-identical** to the ones modelled in
  `src/il2cpp/Types.h`, so the core does not change between the two builds;
* the game assembly is obfuscated: field and method identifiers are Unicode
  names, some type names too. Class names (`Player`, `GhostAI`, `LevelRoom`, ...)
  survived.

`tools/deobfuscate.py` recovers names by structural matching against the
reference build, precision first:

| signal | used for |
| --- | --- |
| type/member names that survived | direct match, seeds the type map |
| enum member names | identifies enums exactly (members usually survive) |
| base + field/method fingerprints | obfuscated type names |
| `[FormerlySerializedAs]` | ground-truth field names (282 hints), never overwritten |
| unique field types + offset-delta consistency | field names |
| unique method signatures (exact, then wildcard on obfuscated types) | method names |
| anchored equal-count segments | methods whose signature changed |

Measured on the build (reproduce with `tools/eval_deobfuscation.py`):

```
types matched:                    10197 / 23011
reference methods assigned:        528      precision 99.8% (455 verified against
                                            method names that survived obfuscation)
obfuscated fields named:          4076 / 5768   precision 99.1% (2376 verified)
FormerlySerializedAs hints used:   282
```

Two benchmark harnesses back the numbers:

* `tools/eval_deobfuscation.py` compares against names that survived obfuscation
  and against `FormerlySerializedAs` hints;
* `tools/simulate_deobfuscation.py` hides the surviving names and re-runs the
  matcher, which turns thousands of known answers into a recall test
  (currently 53,901 method cases).

Runtime extraction does not help here. Checked on the installed build:
`global-metadata.dat` holds only obfuscated identifiers, the string heap has no
surviving copies of renamed members (matches like `localPlayer` belong to other,
readable classes such as `localPlayerBadges`), and Beebyte rewrote the serialized
assets as well - `sharedassets0.assets` contains Malayalam identifiers and no
`*.cs` MonoScript names at all, so neither `MonoScript` nor `UnityEvent` method
names leak the originals. What is left is the reference build: its structure
survived obfuscation, and that is what the matcher exploits.

### Behavioural naming

`src/diagnostics/FieldWatch.*` and the plugin's `phasmosdk.watch` marker close
the gap for the fields the matcher refuses to guess: log what changes, then
name the offset. This is how `Player.field_2a` and friends get identified
without a false guess in the generated headers.

Method recall is inherently low: the update changed signatures in the classes
that matter and two same-shaped methods cannot be told apart once their names
are gone. The matcher therefore declines rather than guesses; a scoring-based
alignment pass (Needleman-Wunsch over signatures) was implemented and measured
but rejected because it traded ~40 extra names for 2.4 points of precision.

The deobfuscator deliberately declines when unsure: a wrong name would make a
wrapper call a different game method, which is worse than a missing wrapper.
That is why method recall is still limited — the update changed signatures in
the classes that matter, and no structural signal can tell two same-shaped
methods apart once their names are gone.

Fields are handled more liberally because a field name is only a label: access
goes through the offset. Where the structure makes a name plausible (type
sequence, dominant shift, `FormerlySerializedAs`) it is filled in, which is why
the main game classes read like the old SDK again:

```cpp
player->isDead; player->currentRoom; player->keys; player->ghostRaycastMask;
ghost->agent;   ghost->isHunting;   ghost->normalFlashValues;  // GhostAI
```

About 3.6k of ~62k fields still carry an offset name (`field_0xNN`) because no
plausible source name exists.

`tools/convert_latest.py` rewrites `dump.cs` into the generator's inputs with the
recovered names, and `tools/report_changes.py` writes the structural diff to
`.latest_dumps/deobfuscated/report.txt` (types added/removed, per-class field and
method changes).

A full regeneration is exercised end to end (`convert_latest.py` →
`generate_sdk.py` with `PHA_ANALYSIS_ROOT=.latest_dumps/model PHA_PACKED=1
PHA_SKIP_SIZE_ASSERT=1`): 16,286 headers, 0 overlapping fields (explicit-layout
fields become offset accessors), and it compiles. It is **not shipped** as
`src/game/` because the remaining name coverage is too low: whole classes such
as `Player` keep only a handful of recovered member names, so the regenerated
API would be much smaller than the reference one while still looking identical
in shape. `src/game/` therefore stays on the reference build, and
`Sdk::Validate()` rejects the obfuscated build instead of silently reading
wrong offsets.

The next step is a merge, not a replacement: keep the reference SDK and apply
the recovered names/offsets only for types whose alignment is fully verified.

## Requirements

* C++20 toolchain; the SDK builds on any platform, but the runtime bindings are
  Windows-only (the game ships on Windows) and compile to no-ops elsewhere.
* Regeneration needs the static-analysis inputs (game decompilation, IDA
  database export, function symbol list). They are large and proprietary and
  are not part of the repository; the generated headers are committed, so
  building does not need them.

## Limitations

* Engine types without a C# dump only have the wrappers that were written or
  injected by hand; their fields are modelled from the IDA database.
* Custom attributes, generics and delegates are not surfaced — only instance
  and static fields, methods and properties of concrete types.
* The layout matches the `CURSEDHOLLOW` build. `Sdk::Validate()` catches a
  mismatched build at startup rather than letting calls corrupt memory.
