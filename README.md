# PhasmoSDK

SDK for Phasmophobia (Unity IL2CPP, `GameAssembly_CURSEDHOLLOW`): typed access to
the game's managed classes, fields and methods from native code.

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
    Math.h              Vector2/3/4, Quaternion, Color, Rect, Matrix4x4, Ray
    Object.h/.cpp       UnityEngine.Object
    Component.*         Component / Behaviour / MonoBehaviour
    GameObject.*        GameObject
    Transform.*         Transform
    Time.*              Time
    Camera.*            Camera
```

## Usage

```cpp
#include "Sdk.h"
#include "unity/GameObject.h"

if (!pha::Sdk::Initialize()) { /* not attached / wrong build */ }
if (!pha::Sdk::Validate()) { /* expected Unity classes are missing */ }

auto player = pha::unity::GameObject::Find("Player");
auto position = player.transform().position();
```

`Sdk::Initialize()` must run before any wrapper call: the wrappers cache the
resolved `MethodInfo` on first use.

## How class resolution works

`il2cpp::Class::Find("Namespace.Type")` walks the loaded assemblies and resolves
the class through `il2cpp_class_from_name`, caching the result.

src/il2cpp/Api.cpp documents two quirks of this build:

* it does **not** export `il2cpp_domain_get` / `il2cpp_thread_attach`; both are
  avoidable because `il2cpp_domain_assembly_open` / `il2cpp_domain_get_assemblies`
  ignore their `domain` argument (verified in the decompiled exports under
  `.decompiled/dump/decomp/`);
* the `Il2CppImage*` offset inside `Il2CppAssembly` is probed at startup
  (SEH-guarded, validated by resolving `System.Object`) instead of hardcoded,
  because Unity has moved that field between versions.

## Version sensitivity

Method bodies are resolved through IL2CPP metadata (`MethodInfo::methodPointer`),
never through hardcoded RVAs. Field offsets come from the game's own type
database (`.decompiled/sharpdump`, `.decompiled/dump/types.json`) and are pinned
in `src/game/` with `static_assert`, so a layout change fails the build instead
of corrupting memory.

The `GameAssembly.dll` used for static analysis and the SharpDump/i64 database
currently come from different rebuilds of the same game version: layouts match,
raw addresses do not. That is exactly why the SDK resolves by metadata.

## Building

```
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```
