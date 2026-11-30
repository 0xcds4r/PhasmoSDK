# PhasmoSDK

SDK for Phasmophobia (Unity IL2CPP, build `CURSEDHOLLOW`): typed access to the
game's managed classes, fields and methods from native code.

Everything under `src/game/` is generated from the game's own metadata, so the
whole managed class tree is available, not just a hand-picked subset. Each type
lives in its own header (with its own includes and forward declarations), so a
file can be browsed or included on its own:

```cpp
#include "game/types/Game/Player.h"   // just Player and its dependencies
```

Summary of the generated surface:

* **22,900 layout structs** with absolute field offsets
* **5,266 method/property wrappers** for game code (115 of them resolved by exact
  parameter types where name+arity is ambiguous)
* **86 enums** with their values

## Layout

```
src/
  Sdk.h                 entry point: Initialize() / Validate()
  il2cpp/
    Types.h             Il2CppObject/Class/Type/MethodInfo/FieldInfo/Array/String
    Api.h/.cpp          GameAssembly.dll module + il2cpp_* bindings
    Class.h/.cpp        class lookup by "Namespace.Type", hierarchy/metadata
    Method.h/.cpp       MethodInfo handle + typed Invoke/InvokeStatic
    String.h/.cpp       System.String <-> UTF-8/UTF-16
    Array.h             ArrayView over managed arrays
  unity/
    Math.h              Vector2/3/4, Quaternion, Color(32), Rect, Matrix4x4,
                        Ray, RaycastHit, Bounds, Plane, LayerMask
    Object.h/.cpp       UnityEngine.Object
    Component.*         Component / Behaviour / MonoBehaviour
    GameObject.*        GameObject
    Transform.*         Transform
    Time.*              Time
    Camera.*            Camera
    Physics.*           Physics raycasts / overlap queries (exact overloads)
    Components.*        Renderer / Collider / Rigidbody / AudioSource /
                        NavMeshAgent (native-backed, no managed fields)
  game/                 generated, committed
    types/<namespace>/<Type>.h
                        one header per managed type (22,900 files), filed under
                        its real namespace: types/Game/Player.h,
                        types/UnityEngine/UI/Text.h,
                        types/System/Collections/Generic/List.h; nested types
                        live in a folder named after their declaring type
                        (types/Game/GhostAI/States.h)
    GameEnums.h         every enum
    Game.h              umbrella header including every type
examples/example.cpp    compile-checked usage example
tools/generate_sdk.py   regenerates src/game/
tools/verify_sdk.py     cross-checks offsets against a second source
```

## Usage

```cpp
#include "Sdk.h"
#include "game/Game.h"
#include "unity/Time.h"

if (!pha::Sdk::Initialize() || !pha::Sdk::Validate()) {
    return;  // not attached, or a different game build
}

auto* player = static_cast<pha::game::Player*>(
    pha::unity::Object::FindObjectOfType(pha::game::Player::StaticClass()));

if (player != nullptr && !player->isDead) {
    player->GetTransform()->SetPosition({0.0f, 1.0f, 0.0f});
    player->movementSpeed = 5.0f;          // direct field access
    std::printf("%s in %s\n", player->GetName().ToUtf8().c_str(),
                player->currentRoom->roomName ? "" : "");
}
```

Game classes are real layout types: they inherit the Unity hierarchy, so
`GetComponent<T>()`, `GetTransform()`, `SetName()` and the rest are inherited
from `unity::Object`/`Component`/`Behaviour`/`MonoBehaviour`.

Static fields are exposed as typed accessors (`Player::GetStatic_instance()`),
resolved through `il2cpp_field_static_get_value`.

Unity types outside Assembly-CSharp have no generated wrappers (there is no C#
dump for them). Either hand-write them like `unity::Physics`, which resolves
overloads by parameter types (`Class::GetMethodExact`), or call them directly:

```cpp
auto klass = pha::il2cpp::Class::Find("UnityEngine.Physics");
auto raycast = klass.GetMethodExact("Raycast", {"UnityEngine.Ray", "UnityEngine.RaycastHit&",
                                                "System.Single", "System.Int32"});
bool hit = raycast.InvokeStatic<bool>(ray, &hitInfo, distance, mask);
```

`Sdk::Initialize()` must run before any wrapper call: wrappers cache the
resolved `MethodInfo` on first use.

## How it works

`il2cpp::Class::Find("Namespace.Type")` walks the loaded assemblies and resolves
the class through `il2cpp_class_from_name`, caching the result. Method wrappers
then call `MethodInfo::methodPointer`, i.e. they never depend on hardcoded
function addresses.

`src/il2cpp/Api.cpp` documents two quirks of this build:

* it does **not** export `il2cpp_domain_get` / `il2cpp_thread_attach`; both are
  avoidable because `il2cpp_domain_assembly_open` / `il2cpp_domain_get_assemblies`
  ignore their `domain` argument (verified in the decompiled exports under
  `.decompiled/dump/decomp/`);
* the `Il2CppImage*` offset inside `Il2CppAssembly` is probed at startup
  (SEH-guarded, validated by resolving `System.Object`) instead of hardcoded,
  because Unity has moved that field between versions.

## Generated code

`tools/generate_sdk.py` merges two independent static-analysis sources:

| Source | Used for |
| --- | --- |
| `.decompiled/sharpdump/` (C# decompilation, direct il2cpp metadata) | class kinds, method signatures, properties, enums, **exact field offsets** for game types |
| `.decompiled/dump/types.json` (IDA type database) | every type not in Assembly-CSharp (Unity, Photon, third party) and its field list |

Every game-class field offset ends up as a `static_assert(offsetof(...))`, so a
mismatch fails the build instead of corrupting memory at runtime.

Known caveat, handled explicitly: the IDA database flattened the explicit-layout
union behind `Color32` into eight sequential bytes, which shifted its
reconstruction of Unity structs. Game-type offsets come from SharpDump and win;
Unity/third-party types are laid out sequentially from their C++ types.

Generic classes (`PriorityQueue<T>`, `SerializableDictionary<TKey,TValue>`,
`MonoBehaviourSingleton<T>`) are aliased to their single IL2CPP instantiation in
the type database, so they exist as layouts but expose no methods (a closed
generic has no stable name to look up).

Engine types without a C# dump get their wrappers from a curated table in the
generator (`EXTRA_METHODS`) instead of hand-written classes: Animator, Light,
LineRenderer, ParticleSystem and TMPro.TMP_Text/TextMeshProUGUI (which inherit
each other's wrappers through the generated hierarchy). Their layout still comes
from the type database, so embedded fields such as `Light.m_BakedIndex` stay
intact.

`ErrorSystem.SetErrorMessage(Notification)` is wrapped too: the parameter type
lives in an assembly we have no dump for, so its type name is matched by suffix
(`*Notification` in `Class::GetMethodExact`). Nothing is skipped any more.

Regenerate after updating the static-analysis artifacts:

```
python3 tools/generate_sdk.py
python3 tools/verify_sdk.py     # 5723 fields cross-checked, expects 0 mismatches
```

## Verification

* `tools/verify_sdk.py` compares the generated offsets with the SharpDump
  `[FieldOffset]` attributes: 5723 instance fields, 0 mismatches, 0 missing
  classes/fields.
* The generator reports `overlaps: 0, truncated base fields: 0`.
* `examples/example.cpp` instantiates the generated classes, inherited Unity API,
  enums and properties, and is built by CMake as a compile-time check.
* The generated headers carry `static_assert` for every field offset and every
  game class size.

## Building

```
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The library itself is platform-neutral; the runtime bindings are Windows-only
(the game ships on Windows), and compiles as a no-op elsewhere.
