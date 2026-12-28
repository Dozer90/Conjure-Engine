# 10 - Core module design

Status: **binding** (owner: lead architect). Implements `ARCHITECTURE.md` 4.1 and the "Needs from core"
paragraphs of `01_ecs.md` ... `08_testing.md`, reconciled with the code that already exists in
`engine/src/core/foundation/`. Where an area document spells a core name differently, **this document
and the code win**; the area documents are corrected by the wave 1 documentation pass.

## 1. Overview and decisions

| Id | Decision |
|---|---|
| C1 | Core is one module (`conjure::core`) made of independently buildable **areas**, each a static library `conjure::core_<area>` with its own test executable. Areas: `foundation`, `math`, `containers`, `strings`, `memory`, `time`, `jobs`, `json`, `vfs`, `system`, `reflect`. Public headers live flat in `engine/include/conjure/core/` except the large areas `jobs`, `json`, `vfs`, `reflect`, `memory`, `containers`, `math`, which use `conjure/core/<area>/<name>.h`. |
| C2 | Area dependencies (public link): every area -> `foundation`; `memory` -> none else; `strings` -> none else; `containers` -> none else; `math` -> glm; `time` -> none else; `jobs` -> none else; `json` -> yyjson (private), `vfs` (private, for `document::write_file`, C11), `strings` (private); `vfs` -> none else; `system` -> `jobs` (private), `vfs` (private, for the runtime-loading gate), stb (private), ole32 on Windows (private, for `com_scope`); `reflect` -> `json`, `strings`, `math`, `containers`, `time`. No cycles. |
| C3 | Errors: `core::error {category, code, message}`; each module binds `enum class <module>_error : u16` with `CONJURE_DECLARE_ERROR_CATEGORY(enum, "name", name_fn)`. Core areas that fail at runtime (`json`, `vfs`, `system`, `jobs`) use the generic `core::error_code` and do **not** declare their own category. (Already implemented in `error.h`.) |
| C4 | No exceptions, no `new`/`delete` outside `memory`, no `std::thread` outside `jobs`. Code outside `jobs` that needs a thread of its own holds a `jobs::dedicated_thread`; in core that is `system::process`'s pipe readers (C14). |
| C5 | Hashing is FNV-1a (`hash.h`, implemented). `string_id` is the 64-bit FNV-1a of the name; interning keeps the name as metadata in every configuration (2.4), never freed, so `string_id` is for bounded vocabularies. |
| C6 | Public headers of core never include a third-party header; glm is the single exception through `conjure/core/math/math.h`. yyjson, stb, OS headers stay in `src/`. |
| C7 | Every API below is headless and deterministic given the same inputs; `jobs` with 0 workers runs everything inline on the caller. |
| C8 | Struct fields camelCase, class members `mCamelCase` (R31). Flags are `enum class <x>_flags` + `CONJURE_ENUM_FLAGS(...)`. |
| C9 | **`parse_log_level` returns `std::optional<log_level>`** (code sweep F209): one of the seven names of `to_string` in any case gives its level, `"off"` gives `log_level::OFF`, and anything else, the empty string included, gives `std::nullopt`. It no longer answers `OFF` for an unknown name, which made a typo indistinguishable from a request for silence and left every caller to compare the text again. No alias is accepted: `"err"` is unknown, the name is `"error"`. Callers decide about `OFF` themselves: `--log-level off` is accepted (`engine/command_line.cpp`), while the editor's `console.read` `minLevel` and `session.subscribe` `minLogLevel` reject `nullopt` and still reject `OFF` on purpose, because `OFF` is no level a line can have and so cannot be the minimum of a filter. |
| C10 | **`native_file_system::to_native` is checked** (code sweep F241): `[[nodiscard]] result<std::filesystem::path> to_native(std::string_view path) const` returns the same resolution the file methods start with, so a path that would leave the root (`../x`, `/../x`, `C:/x`, `//server/x`, and so a Windows absolute path to the root itself) is `PERMISSION_DENIED` and a successful result is always the root or below it. One leading separator means the backend root on every platform, so a POSIX absolute path is not refused: it maps below the root like any other path. The mapping is lexical (the path need not exist; a read-only instance maps too) and comes back in the extended-length form on Windows when the path needs it (from 248 characters on, or with a name that is not portable, C12). The unchecked mapping is the private `native_path_of`, called only with a path `internal::resolve_backend_path` accepted. This settles the contradiction of 2.9, which declared a plain path and promised a rejection it could not report: the class advertises a sandbox, and its one public way back to disk paths must not be the way out of it. |
| C11 | **`write_file_atomic` is durable on the native backend** (code sweep F243, option A: always flush before the rename). The temporary is flushed to its storage device (`FlushFileBuffers` on Windows, `fsync` on every POSIX platform) before it replaces the target, so after a crash or a power cut the path holds the old contents or the new ones, never a torn file. The directory entry is not flushed: a lost rename leaves the old file, which is an allowed outcome. Every caller pays one device flush per call: milliseconds on an idle volume and far more on a busy one (on Linux ext4 each flush waits for a whole journal commit, other programs' data included, measured at up to about half a second); there is no unflushed variant of the atomic write and no flag, and `write_file` stays unflushed for output that can be made again. A volume whose driver has no flush at all (`internal::flush_is_unsupported`) keeps the file without the guarantee and is reported once per process; any other flush error fails the write and leaves the target untouched. The memory backend has nothing to flush. macOS uses `fsync` like every POSIX platform, as decided: there `fsync` hands the data to the drive without waiting for the drive's own write cache, and `fcntl(F_FULLFSYNC)`, which does wait, is a slower class of request that would need its own decision and a measurement on that platform. The price is measured by `benchmark.assets.first_scan_100` (`tests/benchmarks/README.md`): a first scan that creates one `.meta` per source. **Extended to JSON saves** (final sweep batch): `json::document::write_file` replaces its file the same way, through the new free function `vfs::write_native_file_atomic(path, data)`, the durable replace of `write_file_atomic` for an on-disk path outside any VFS root (no normalising, no root, no portable-name check). Before, it truncated and wrote in place, so a failed save of the project file or `module.json` lost the file; `project::save` and every other `document::write_file` caller now pay one device flush per save. Both atomic writes share one body (`internal::replace_native_file_durably`), and `json` links `vfs` privately (C2). **Replacing is not writing through**, on every native atomic write. A read-only file is refused on every platform with `IO_FAILURE` naming it "read-only", the file and the folder left as they were (an atomic write removes its temporary again, a rename keeps its source): on POSIX a regular file whose mode has no write bit for anyone, whoever the process runs as (root included: the mode bits decide, not `access(2)`, because `rename(2)` asks only for a writable folder); on Windows a file with the read-only attribute. The check is in `internal::replace_file`, so it covers `write_file_atomic`, `write_native_file_atomic` (and so `json::document::write_file`), `write_private_file` and a native `rename` onto an existing file; the check and the rename are two steps, so a mode changed between them is not seen. A symbolic link at the path is judged as a link, not by the file it names, and is replaced by a regular file. Otherwise, on POSIX the new file has mode 0666 less the umask, and the old file's custom mode, ACLs, extended attributes and hard links are not kept; on Windows a file another program holds open without delete sharing is refused with `IO_FAILURE`, and the new file takes the folder's inherited ACL (amended 2026-12-11). |
| C12 | **Names of new entries are portable, on every platform and backend** (code sweep F753, option C: reject on creation only). `write_file`, `write_file_atomic`, `create_directories` and the destination of `rename` refuse with `INVALID_ARGUMENT` a path one of whose segments holds a control character (U+0000 to U+001F, U+007F) or one of `: * ? " < > \|`, ends with a dot or a space, or is a Windows device name in any case and with any extension (`CON`, `PRN`, `AUX`, `NUL`, `COM1`-`COM9`, `LPT1`-`LPT9`). The check is lexical (a segment that exists already is judged too), ranks after the escape and read-only checks and before any lookup, and is one shared validator (`internal::validate_new_path`) for the native and the memory backend and for the mount table's cross-backend move; `path_utils::is_portable_name` is its public form for one name. `read_file`, `open_read`, `stat`, `exists`, `enumerate`, `remove`, `remove_all` and the source of `rename` stay lenient, so an entry that already carries such a name can be read, renamed to a portable name and removed. On Windows the native backend addresses such a path in the extended-length form, whatever its length and whatever form the root was given in: in the classic form Win32 drops a trailing dot or space, so `report.` would address its neighbour `report`, and before Windows 11 it takes a device name in any directory for the device. New content is therefore portable, and Windows can no longer file a write under another name (an alternate data stream, a dropped trailing dot, a device). |
| C13 | **Core has no copy-control base class** (code sweep F212, option B: delete). `conjure/core/non_copyable.h` with `non_copyable` and `non_movable` is removed: no engine type derived from them, they had no test, and the style exception excusing the missing test described them wrongly. A type that must not be copied deletes its copy constructor and copy assignment itself and defaults (`noexcept`) or deletes its moves, in the class, where a reader of a learning engine sees standard C++ directly; game code does the same. `docs/CODE_STYLE.cpp` carries the example of a non-copyable but movable type and `docs/CONVENTIONS.md` section 3 the rule. No such base is to be added again. |
| C14 | **`system` depends on `jobs`, and the process pipe readers are `jobs::dedicated_thread`s** (code sweep F233, option B). C2 gains `system` -> `jobs` as a private link (no cycle: the `jobs` library links only `foundation`), which makes C4 true as written: nothing outside `jobs` creates a `std::thread` or `std::jthread`. Both process backends start their readers through `detail::pipe_reader` (`engine/src/core/system/system_internal.h`), which holds the `dedicated_thread`, registers it with the completion latch and joins it through `dedicated_thread::join()`. The threads are named `process-stdout` and `process-stderr` on Windows and `process-pipes` on POSIX (each within the 15 bytes Linux keeps). A stop token alone cannot interrupt a blocking read. A reader ends when the last writer of its pipe is gone, or when the engine cancels it: at once in the destructor, and up to 250 ms after a timeout in `wait()` (amended 2026-12-23, code sweep F235, #377). Windows cancels with `CancelIoEx`; on POSIX a byte in a private close-on-exec pipe wakes the reader's `poll()`. The destructor kills the process tree before joining and `wait()` does once its timeout has passed (without a timeout `wait()` waits for the last writer to go). A refused thread is handled where every `dedicated_thread` handles it: the `std::system_error` is not caught and ends the process (2.7, sweep F225). There is no new toolchain requirement, because `jobs` and its `std::jthread` check are part of every build already. |
| C15 | **Infinite floats are written as the strings `"inf"` and `"-inf"`** (code sweep F250, option B). The reflection JSON conversion (2.11) writes +infinity as `"inf"`, -infinity as `"-inf"`, NaN as `null` (unchanged) and every finite float as a number, for `F32`, `F64` and each component of `VEC2/3/4`, `QUAT`, `MAT4` and `TRANSFORM`; reading accepts a number, `null` and exactly those two strings, so all three round-trip and a "no limit" sentinel no longer comes back as NaN. Any other string for a float is `INVALID_ARGUMENT` naming the field path. Compatibility: data written before this decision stored an infinity as `null` and still loads, as NaN; data holding one of the strings does not load in an older build. Everything that reads the engine's JSON without going through reflection (tools reading scene files, the script-field paths of the scripting layer) must accept the two strings where it expects a float; the editor's property drawers read and write them (`04_editor.md`), and the script-field paths adopt the same encoding as a scripting follow-up. |
| C16 | **`same_rotation` compares per component** (code sweep F213, option B). `same_rotation(a, b, epsilon)` is `nearly_equal(a, dot(a, b) < 0 ? -b : b, epsilon)`: epsilon means what it means in `nearly_equal`, and `q` and `-q` stay equal. In angles, for a small epsilon, two rotations up to 2 epsilon radians apart always compare equal and two more than about 4 epsilon radians apart never do; in between it depends on the axis (`conjure/core/math/glm_types.h`). The former `\|dot\| >= 1 - epsilon` was a cosine tolerance, some 2800 times looser at the default 1e-6 (0.16 degrees), so one epsilon meant two different things in one header. Physics consequences: `14_physics.md` P19; the editor's cached Euler angles use the same check with a tolerance of their own (`engine/src/editor/ui/property_drawer.cpp`). |

## 2. Area contracts

Each subsection lists the public headers (all under `engine/include/conjure/core/`), the types with their
key signatures, behaviour that is binding, and the mandatory test file names (`tests/core/<area>/test_<header>.cpp`,
one per public header).

### 2.1 foundation (implemented; wave 1 only maintains it)

Headers: `platform_detect.h`, `types.h`, `api.h`, `build_info.h` (generated), `hash.h`, `error.h`, `result.h`,
`assert.h`, `log.h`, `uuid.h`, `enum_flags.h`. See the headers; they are documented. There is no copy-control base
class (C13): a type deletes or defaults its own copy and move operations.
Known mapping to the area documents: `add_log_sink/remove_log_sink/log_sink_handle` (04, 08) = `log::add_sink(std::shared_ptr<log_sink>)`
/ `log::remove_sink(...)`; `uuid::is_nil()` (05) = `uuid::is_null()`; `error_code::IO_ERROR/PARSE_FAILED` = `IO_FAILURE/PARSE_FAILURE`;
`CONJURE_DEFINE_LOG_CATEGORY(name)` takes a second display-name argument: `CONJURE_DEFINE_LOG_CATEGORY(LOG_ECS, "ecs")`.
`std::optional<log_level> parse_log_level(std::string_view name)` reports an unknown name as `std::nullopt` (C9).

### 2.2 math (`conjure/core/math/`)

Headers: `math.h` (umbrella + glm aliases), `transform.h`, `aabb.h`, `frustum.h`, `ray.h`, `rect.h`, `math_utils.h`.

```cpp
namespace conjure::math {
    using vec2 = glm::vec2;  using vec3 = glm::vec3;  using vec4 = glm::vec4;
    using ivec2 = glm::ivec2; using ivec3 = glm::ivec3; using uvec2 = glm::uvec2; using uvec3 = glm::uvec3;
    using quat = glm::quat;  using mat3 = glm::mat3;  using mat4 = glm::mat4;
    inline constexpr f32 PI = 3.14159265358979323846f;  inline constexpr f32 EPSILON = 1.0e-6f;
    [[nodiscard]] constexpr f32 radians(f32 degrees) noexcept; [[nodiscard]] constexpr f32 degrees(f32 radians) noexcept;
    [[nodiscard]] bool nearly_equal(f32 a, f32 b, f32 epsilon = EPSILON) noexcept;  // also vec2/3/4, quat, mat4
    // same_rotation(quat a, quat b, epsilon) for rotations: nearly_equal(a, dot(a, b) < 0 ? -b : b, epsilon), so q
    // and -q are equal; in angle, up to 2 epsilon rad apart compare equal, beyond about 4 epsilon rad never (C16)
    [[nodiscard]] constexpr u32 align_up(u32 value, u32 alignment) noexcept;        // also usize, u64; power-of-two helpers
    [[nodiscard]] constexpr bool is_power_of_two(u64 value) noexcept;

    // Right-handed, Y up, -Z forward (glTF convention). Depth 0..1 (GLM_FORCE_DEPTH_ZERO_TO_ONE).
    // Quaternion storage is x, y, z, w (glm 1.0.1 default; never define GLM_FORCE_QUAT_DATA_WXYZ, and do not define
    // GLM_FORCE_QUAT_DATA_XYZW either because it changes the constructor to (x, y, z, w)). C# mirrors memcpy quats, so
    // math.h must static_assert(offsetof(quat, x) == 0 && offsetof(quat, w) == 12) and test_math.cpp repeats it (R58).
    struct transform {                       // trivially copyable; layout mirrored in C# (float x10)
        vec3 position = vec3(0.0f);
        quat rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);   // identity (w, x, y, z)
        vec3 scale = vec3(1.0f);
        [[nodiscard]] mat4 to_matrix() const noexcept;
        [[nodiscard]] static transform from_matrix(const mat4 &matrix) noexcept;   // decomposes TRS (no shear)
        [[nodiscard]] transform operator*(const transform &child) const noexcept;  // parent * child
        [[nodiscard]] transform inverse() const noexcept;
        [[nodiscard]] vec3 forward() const noexcept; right(); up();
        [[nodiscard]] vec3 transform_point(vec3) const noexcept; transform_direction(vec3) const noexcept;
        [[nodiscard]] static transform look_at(vec3 eye, vec3 target, vec3 up) noexcept;
        [[nodiscard]] static transform lerp(const transform &a, const transform &b, f32 t) noexcept; // slerp rotation
    };
    static_assert(sizeof(transform) == 40 && std::is_trivially_copyable_v<transform>);

    struct aabb { vec3 min = vec3(FLT_MAX); vec3 max = vec3(-FLT_MAX);
        [[nodiscard]] bool is_valid() const noexcept; vec3 center() const noexcept; vec3 extents() const noexcept; vec3 size() const noexcept;
        void expand(vec3 point) noexcept; void expand(const aabb &other) noexcept;
        [[nodiscard]] bool contains(vec3 point) const noexcept; bool intersects(const aabb &other) const noexcept;
        [[nodiscard]] aabb transformed(const mat4 &matrix) const noexcept;   // 8-corner method
        [[nodiscard]] f32 surface_area() const noexcept;
        [[nodiscard]] static aabb from_center_extents(vec3 center, vec3 extents) noexcept; };

    struct plane { vec3 normal = vec3(0, 1, 0); f32 distance = 0; [[nodiscard]] f32 signed_distance(vec3 point) const noexcept;
        [[nodiscard]] static plane from_point_normal(vec3 point, vec3 normal) noexcept; void normalize() noexcept; };

    struct frustum { std::array<plane, 6> planes = {};   // LEFT, RIGHT, BOTTOM, TOP, NEAR, FAR (enum class frustum_plane : u8)
        [[nodiscard]] static frustum from_view_projection(const mat4 &viewProjection) noexcept;  // Gribb-Hartmann, 0..1 depth
        [[nodiscard]] bool intersects(const aabb &box) const noexcept;   // conservative, p-vertex test
        [[nodiscard]] bool intersects_sphere(vec3 center, f32 radius) const noexcept;
        [[nodiscard]] bool contains(vec3 point) const noexcept; };

    struct ray { vec3 origin = vec3(0); vec3 direction = vec3(0, 0, -1);   // direction normalised by callers
        [[nodiscard]] vec3 at(f32 t) const noexcept;
        [[nodiscard]] std::optional<f32> intersect(const aabb &box) const noexcept;         // slab method, t >= 0
        [[nodiscard]] std::optional<f32> intersect_sphere(vec3 center, f32 radius) const noexcept;
        [[nodiscard]] std::optional<f32> intersect_plane(const plane &plane) const noexcept;
        [[nodiscard]] std::optional<f32> intersect_triangle(vec3 a, vec3 b, vec3 c, bool cullBackFaces = true) const noexcept; // Moller-Trumbore
        [[nodiscard]] static ray from_viewport(vec2 pixel, uvec2 viewportSize, const mat4 &inverseViewProjection) noexcept; };

    struct rect { vec2 min = vec2(0); vec2 max = vec2(0); ... contains/intersects/size/center };   // float
    struct urect { u32 x = 0; u32 y = 0; u32 width = 0; u32 height = 0; };                         // viewport/scissor

    // Projection helpers (depth 0..1, right-handed): perspective(fovYRadians, aspect, near, far), orthographic(l, r, b, t, near, far),
    // infinite_perspective(fovY, aspect, near), look_at(eye, target, up) -> mat4 (view matrix).
}
```
`std::formatter` for vec2/3/4, quat, mat4, transform, aabb. Tests: `test_math.cpp`, `test_transform.cpp`, `test_aabb.cpp`,
`test_frustum.cpp`, `test_ray.cpp`, `test_rect.cpp`, `test_math_utils.cpp` (include frustum culling against a known
projection, TRS round trips, transform composition against glm matrices, ray/aabb edge cases: parallel, inside, behind).

### 2.3 containers (`conjure/core/containers/`)

Headers: `slot_map.h`, `small_vector.h`, `stable_vector.h`, `flat_hash_map.h`, `flat_map.h`, `containers.h` (umbrella).

- `template <typename T, typename Key = slot_key> class slot_map`: `slot_key {u32 index; u32 generation;}` (8 bytes,
  `is_valid()`, null = all zero, `to_u64/from_u64`); `insert(T&&) -> slot_key`, `emplace(args...)`, `erase(key) -> bool`,
  `find(key) -> T*` (nullptr for stale/invalid), `contains`, `size`, `capacity`, `reserve`, `clear` (bumps generations),
  iteration over live elements in storage order (`for (auto &[key, value] : map)`), dense storage with swap-remove and an
  indirection table (lookup is O(1) and allocation-free). Generation 0 never issued; generation wrap retires the slot.
- `template <typename T, usize N> class small_vector`: inline storage for N elements, heap beyond; `std::vector`-like
  API subset (`push_back`, `emplace_back`, `pop_back`, `insert`, `erase`, `resize`, `reserve`, `clear`, `data`, `size`,
  `capacity`, `empty`, `front/back`, `operator[]`, `at` asserting, iterators, `std::span` conversion, `is_inline()`);
  trivially relocatable types use memcpy; copy/move correct for non-trivial T.
- `template <typename T, usize ChunkSize = 64> class stable_vector`: elements never move (chunked storage);
  `emplace_back -> T&`, `operator[]`, `size`, iteration; used by assets for `asset_slot`.
- `template <typename K, typename V, typename Hash = std::hash<K>, typename Eq = std::equal_to<K>> class flat_hash_map`:
  open addressing (robin hood or linear probing with backward-shift deletion), power-of-two capacity, load factor 0.875
  max, `find`, `contains`, `insert`, `try_emplace`, `insert_or_assign`, `erase(key)`, `erase(iterator)`, `operator[]`,
  `reserve`, `clear`, `size`, iteration over `std::pair<const K, V>`-like values (`key()`/`value()` accessors are fine);
  pointers/iterators invalidated by rehash (an insertion past the load factor) and, for the elements that follow the
  erased one in the same probe run, by backward-shift `erase`; after `reserve(n)` the next `n` insertions move
  nothing. Also `flat_hash_set<K>`.
- `template <typename K, typename V, typename Compare = std::less<K>> class flat_map`: sorted `std::vector` of pairs,
  binary search, same insertion API subset; good for small maps and deterministic iteration order.

Tests: one file per header plus property-style tests against `std::unordered_map`/`std::vector` oracles with a seeded
PRNG (`std::mt19937_64(0x5EED)`), stale-key semantics, non-trivial element types (counting constructors/destructors,
asserting zero leaks), and `CONJURE_CHECK_NO_ALLOCATIONS`-style checks once `memory` lands (optional in stage 1).

### 2.4 strings (`conjure/core/`)

Headers: `string_id.h`, `string_utils.h`, `bit_vector.h`, `radix_sort.h`.

- `class string_id`: `constexpr string_id(std::string_view name)` (FNV-1a 64), `constexpr string_id() = default`
  (null, hash 0), `hash() -> u64`, `is_null()`, `operator<=>`/`==` by hash, `std::hash`, `std::formatter` (prints the
  interned name when known, else `#<hex>`), `c_str()`/`view()` returning the interned name or "" when unknown.
  Interning: runtime-constructed ids register their name in a global table **in every configuration** (names are
  needed by the editor and by modules resolving component names). The table is guarded by a `std::shared_mutex`:
  lookups take it shared, registration first looks under the shared lock and inserts a new name under the exclusive
  one. Entries are never erased (views stay valid for the process), so `string_id` is for bounded vocabularies;
  names generated per spawn grow memory for the life of the process. `constexpr` ids constructed in constant
  expressions are not interned until `intern()` is called or they are first formatted via a runtime construction.
  `string_id::intern(std::string_view) -> string_id` always interns. Collision detection: interning a different
  name with the same hash asserts and logs ERROR (`LOG_CORE`).
  Literal operator: `"ecs.component"_sid` in `inline namespace literals`.
- `string_utils.h` (`namespace conjure::core::str`): `to_lower/to_upper` (ASCII), `trim`, `starts_with/ends_with`
  (case-insensitive variants), `split(std::string_view, char) -> std::vector<std::string_view>` (not
  `small_vector`: C2 keeps `strings` independent of `containers`), `join`,
  `replace_all`, `iequals`, `parse_int/parse_float -> std::optional`, `format_bytes(u64) -> "1.5 MiB"`,
  `format_short_bytes(u64) -> "1.5 MB"`, UTF-8 <-> UTF-16 conversion (`to_wide/from_wide`, Windows paths),
  `is_valid_identifier`. `format_short_bytes` is for text a person reads in passing (the editor's prompts and
  progress): still steps of 1024, without a `.0`. `icontains_unicode` and `fold_case_unicode` ignore case in every
  language, by Unicode's simple case folding; the folded text is a key for lookups, never a name to show or open.
- `class bit_vector`: dynamic bitset: `resize`, `set/reset/test`, `any/none/all`, `count`, `find_first_set(from)`,
  `find_first_clear(from)`, bitwise ops with another `bit_vector` of equal size, iteration over set bits.
- `radix_sort.h`: `void radix_sort_u64(std::span<u64> keys, std::span<u32> values, std::span<u64> scratchKeys,
  std::span<u32> scratchValues)` (LSD, 8 passes of 8 bits or adaptive 11-bit passes; stable; caller-provided
  scratch so it is allocation-free); overload sorting keys only; `radix_sort_u32`.

Tests: `test_string_id.cpp` (constexpr, interning, collision assert via `assert_capture`, formatter, thread-safety of
interning from 8 threads), `test_string_utils.cpp`, `test_bit_vector.cpp`, `test_radix_sort.cpp` (random arrays vs
`std::stable_sort`, already sorted, all equal, empty, 1 element, 100k elements).

### 2.5 memory (`conjure/core/memory/`)

Headers: `allocation_counters.h`, `tracked_allocation.h`, `arena.h`, `pool_allocator.h`, `frame_allocator.h`, `memory.h` (umbrella).

- `struct allocation_counters { std::atomic<u64> allocationCount; std::atomic<u64> freeCount; std::atomic<u64> allocatedBytes; }`
  with `allocation_counters &counters() noexcept` (process-wide) and `memory_snapshot snapshot() noexcept`
  (`struct memory_snapshot { u64 allocationCount; u64 freeCount; u64 allocatedBytes; }`). Counting is cumulative.
- `void *tracked_allocate(usize bytes, usize alignment = alignof(std::max_align_t)) noexcept` /
  `void tracked_free(void *pointer, usize bytes) noexcept` (aligned via `_aligned_malloc`/`posix_memalign`
  behind `CONJURE_PLATFORM_*`), `tracked_reallocate`. These bump the counters; everything in the engine that needs
  heap memory outside the standard library and the core containers goes through them. The core containers (2.3:
  `small_vector`, `stable_vector`, `flat_hash_map`) allocate through `std::allocator` from isolated private
  functions, so their memory is not counted outside test executables. The test support library's
  `tracked_global_new.cpp` (wave 1 stage 2) routes global `operator new/delete` through them in test executables only.
- `class arena`: `explicit arena(usize blockBytes = 64 * KIB)`; `void *allocate(usize bytes, usize alignment) noexcept`
  (bump within the current block; a request larger than a block gets its own block); `template <typename T, typename... Args> T *construct(Args &&...)`
  (trivially destructible T only, asserted); `reset()` (keeps the first block whose capacity is the regular block size,
  if any, and frees every other block, so an oversized block never survives a reset; addresses invalid);
  `release()` frees everything; `bytes_allocated()`, `bytes_reserved()`, `block_count()`. Not thread-safe.
- `class pool_allocator`: `pool_allocator(usize blockSize, usize alignment, u32 blocksPerSlab)`; `void *allocate() noexcept`
  (returns nullptr when a new slab cannot be obtained; grows by slabs otherwise), `void deallocate(void *block) noexcept`
  (asserts the pointer belongs to the pool in Debug), `template <typename T> T *allocate_as()`, `live_count()`,
  `capacity()`, `slab_count()`, `shrink_to_fit()` (frees fully free slabs). Not thread-safe; the ECS wraps it under its lock.
  Optional `max_slabs` cap in the constructor so `allocate()` exhaustion can be tested.
- `class frame_allocator`: `frame_allocator(usize arenaBytes, usize threadBlockBytes)`; `void *allocate(usize bytes, usize alignment) noexcept`
  thread-safe and lock-free in the common case: each thread owns a `thread_local` block carved from the arena with one
  atomic bump; when the arena is exhausted it falls back to `tracked_allocate` and increments `overflow_count()`
  (overflow blocks are freed at reset). `template <typename T> std::span<T> allocate_span(usize count)`, `construct<T>`;
  `void reset()` (not thread-safe: callers guarantee no concurrent `allocate`; invalidates every thread-local block
  via an epoch counter so stale `thread_local` pointers are never reused); `high_water_bytes()`, `capacity_bytes()`,
  `overflow_count()`, `epoch()`. Implementation note: the `thread_local` slot stores `{frame_allocator *owner, u64 epoch, byte *cursor, byte *end}`;
  a mismatch of owner or epoch means "grab a new block".
- All allocators report their block acquisitions through the counters.

Tests: one per header; `frame_allocator` tested with `std::thread`s **in the test only** (allowed: the jobs area may not
exist yet) proving no two threads receive overlapping ranges and that `reset()` + epoch bump invalidates blocks;
pool exhaustion returns nullptr; arena alignment up to 256; counters monotonic.

### 2.6 time (`conjure/core/`)

Headers: `clock.h`, `random.h`, `event.h`, `delegate.h`, `event_bus.h`.

- `class clock { public: virtual ~clock(); [[nodiscard]] virtual f64 now_seconds() const noexcept = 0; virtual void sleep_until(f64 seconds) = 0; }`;
  `class steady_clock final : public clock` (std::chrono::steady_clock; `sleep_until` sleeps until 2 ms before the
  deadline then spins); `class manual_clock final : public clock` (`advance(f64 seconds)`, `set(f64)`, `sleep_until`
  advances the clock); `[[nodiscard]] u64 ticks_now() noexcept` / `f64 ticks_to_seconds(u64)` for profiling;
  `struct stopwatch { start(); elapsed_seconds(); restart(); }`.
  `steady_clock::sleep_until` takes the sleep, in steps of at most a second, through a per-OS backend chosen in
  CMake (the private `clock_platform.h`; `clock_windows.cpp`, `clock_posix.cpp`). POSIX uses
  `std::this_thread::sleep_for`. Windows waits on a high-resolution waitable timer
  (`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`, one per wait, so nothing stays alive between waits), falling back to
  `timeBeginPeriod(1)` around `Sleep` where the system has no such timer (before Windows 10 1803): a plain sleep
  wakes on the system timer tick, 15.6 ms for a process that does not raise it, so a frame pacer's 14 ms wait would
  take two ticks and a 60 Hz target would run near 30 Hz. The 2 ms spin and the public header are the same on every
  platform (amended 2026-12-11, code sweep F230).
- `random.h`: `using default_engine = std::mt19937_64;` `default_engine &random::default_engine() noexcept`
  (thread-local, seeded from `random::seed(u64)` which sets the seed every thread uses on first use, default
  `0x5EED`); helpers `random::uniform(engine, min, max)` for integral and floating types, `random::unit_vector3(engine)`,
  `random::chance(engine, probability)`; `class random_engine` wrapper around `default_engine` with `seed()`.
- `template <typename... Args> class event`: multicast; `[[nodiscard]] event_subscription subscribe(std::function<void(Args...)>)`;
  `void emit(Args...) const`; `subscriber_count()`; subscriptions are RAII (`event_subscription` is move-only,
  `release()`, `is_active()`; destroying it unsubscribes; destroying the event first leaves subscriptions inert).
  Emission is reentrancy-safe: subscribing/unsubscribing inside a handler takes effect after the emit. Not thread-safe
  (documented; main-thread objects).
- `template <typename Signature> class delegate`: single-target, non-owning, small (two pointers): binds free
  functions, member functions (`delegate<void(int)>::bind<&foo::bar>(&instance)`), and stateless/capture-small lambdas
  (fits 16 bytes inline, else `static_assert`); `operator()`, `is_bound()`, `reset()`, comparable. Equality compares
  the invoker and the raw storage: exact for free-function, member, function-pointer and stateless-lambda bindings; a
  capturing lambda is copied whole, so it compares exactly only when its closure has no padding
  (`has_unique_object_representations`) and equal captures with padding may compare unequal.
- `class event_bus`: typed pub/sub for engine-wide events: `template <typename Event> event_subscription subscribe(std::function<void(const Event &)>)`,
  `template <typename Event> void publish(const Event &)` (synchronous), `template <typename Event> void enqueue(Event)`
  + `void dispatch_queued()` (drained by the engine on the main thread); events are plain structs identified by
  `std::type_index`; thread-safe `enqueue`, everything else main-thread.

Tests: `test_clock.cpp` (manual clock, stopwatch with manual clock injection, steady clock monotonic; the `[timing]`
case of F230: 50 real sleeps of 5 ms overshoot by under 1.5 ms at the median, labelled `timing` and run serially),
`test_random.cpp` (seed reproducibility, ranges), `test_event.cpp` (RAII unsubscribe, reentrancy, order, dead event),
`test_delegate.cpp`, `test_event_bus.cpp`.

### 2.7 jobs (`conjure/core/jobs/`)

Headers: `job_system.h`, `job_handle.h`, `parallel_for.h`, `main_thread.h`, `dedicated_thread.h`, `jobs.h` (umbrella).

```cpp
namespace conjure::core::jobs {
    enum class job_priority : u8 { HIGH, NORMAL, LOW };
    inline constexpr u32 JOB_HELP_DEPTH_LIMIT = 16;   // helping depth past which a wait runs only its own jobs
    class job_handle { /* shared counter reference; is_complete(); valid(); */ };
    struct job_system_desc { u32 workerCount = 0; /* 0 = inline */ usize maxQueuedJobs = 16384; const char *threadNamePrefix = "conjure-worker"; };

    class job_system {
        public:
            job_system(); ~job_system();
            [[nodiscard]] result<void> start(const job_system_desc &desc);  // creates workerCount threads (named); idempotent error INVALID_STATE if started
            void stop();                                                   // waits for queued jobs, joins threads; safe to call twice
            [[nodiscard]] bool is_running() const noexcept;
            [[nodiscard]] u32 worker_count() const noexcept;               // 0 when inline
            [[nodiscard]] job_handle schedule(std::function<void()> job, job_priority priority = job_priority::NORMAL);
            [[nodiscard]] job_handle schedule(std::span<const std::function<void()>> jobs, job_priority priority = job_priority::NORMAL); // one handle for a batch
            void wait(const job_handle &handle);                           // helps: executes queued jobs on the caller until complete, within the two bounds below
            [[nodiscard]] bool wait_until(const job_handle &handle, std::chrono::steady_clock::time_point deadline); // true once complete, false when the deadline passed first; helps only with the handle's own jobs
            void wait_idle();                                              // until no job is queued or running; helps with every job (LOW included, no depth limit)
            void parallel_for(usize count, usize grain, const std::function<void(usize begin, usize end)> &body);  // blocks; inline when workerCount == 0 or count <= grain
            void parallel_for(usize count, const std::function<void(usize index)> &body);                           // grain = max(1, count / (workers * 4))
            [[nodiscard]] u32 parallel_slot_count(usize count, usize grain) const noexcept;  // scratch slots parallel_for_slots may use: 0 for no work, 1 inline
            void parallel_for_slots(usize count, usize grain, const std::function<void(usize begin, usize end, u32 slot)> &body);  // parallel_for with a private slot per thread
            [[nodiscard]] static u32 current_parallel_slot() noexcept;     // the innermost slotted body's slot on this thread, 0 outside one
            [[nodiscard]] static u32 thread_index() noexcept;              // 0 = main/calling non-worker thread, 1..workerCount for workers
            [[nodiscard]] static job_system *current() noexcept;           // the system whose worker is running, nullptr elsewhere
            [[nodiscard]] job_system_stats stats() const noexcept;         // scheduled, executed, stolen, maxQueueDepth, maxHelpDepth
    };

    [[nodiscard]] bool is_main_thread() noexcept;        // the thread that first called set_main_thread() / created the first job_system; default: the thread that first calls it
    void set_main_thread() noexcept;                    // called by the engine at startup; tests call it in test_main
    void post_to_main_thread(std::function<void()> task); // thread-safe queue
    usize drain_main_thread_queue();                    // main thread only; runs every queued task once (tasks posted during drain run next drain); returns count
    usize clear_main_thread_queue();                    // main thread only; drops every queued task unrun, destroyed outside the lock (a task posted meanwhile goes too); returns count; the engine calls it at shutdown (code sweep F582)
    usize discard_main_thread_tasks(const std::function<bool(const std::function<void()> &)> &selects); // main thread only; drops unrun the tasks selects chooses, keeps the others in their order; selects and the destructors run outside the lock; one pass (a task posted meanwhile is not looked at); returns count; the engine calls it before a module's library closes (#354)
    class dedicated_thread { public: dedicated_thread(std::string name, std::function<void(std::stop_token)> body); ~dedicated_thread(); /* request_stop + join */ void request_stop() noexcept; bool joinable() const noexcept; };
}
```
Binding behaviour: work-stealing deques per worker (or a shared MPMC queue with per-priority lanes; stealing preferred
for `parallel_for` locality) with a condition-variable sleep when idle (no busy spin beyond a short bounded spin);
`parallel_for` splits `[0, count)` into ranges of `grain` and the caller participates; nested `parallel_for` from
inside a job is allowed; `wait` never deadlocks when called from a worker (it helps). The dispatch of `parallel_for`
must be allocation-free in steady state after warm-up (ranges carried in a stack-allocated array or a pooled job
block; the `std::function` body is referenced, not copied). Exceptions thrown by jobs are not supported (engine code
never throws); a job that throws terminates via `std::terminate` by design. Thread creation failure is resource
exhaustion, like `std::bad_alloc`: when the operating system refuses a thread, the `std::system_error` from
`start()`'s `std::thread` or `dedicated_thread`'s `std::jthread` ends the process and is not a `result` error
(`docs/CONVENTIONS.md` section 3, sweep F225/F586). `thread_index()` is a `thread_local`.

Helping in `wait` (and so in `parallel_for`, whose caller waits for its ranges) has two bounds. A thread outside the
pool (the main thread, a dedicated thread, a worker of another system) never runs a LOW job it does not wait for,
so a frame's wait cannot be caught in a long LOW job; it runs the queued jobs of what it waits for in every lane,
past the depth limit too. The workers, `wait_idle()` and `stop()` run every LOW job, so none is starved. LOW is for
long or blocking work that must never stall a frame; work that blocks for seconds (a process, a network call)
belongs on a `dedicated_thread`, not on a worker. And a `wait` entered with `JOB_HELP_DEPTH_LIMIT` helped jobs
already on the calling thread's stack (counted per thread, across systems) runs only the queued jobs of the handle
or fence it waits for, newest first and from every lane, so helping cannot nest without bound; a helped job sits at
most that deep plus the nesting the program builds itself, which `job_system_stats::maxHelpDepth` reports. Neither
bound keeps a waiter from its own queued jobs, so every queued job has a thread that may run it: the one waiting
for it, or a free worker. Because the queue can hold jobs a waiter must not take, a waiter that finds none it may
run sleeps until what it waits for completes or the next push, not merely until the queue is non-empty (amended
2026-12-11, code sweep F005, F134).

**Waiting until a deadline** (amended 2026-12-22, #112, code sweep F584). `wait_until(handle, deadline)` returns `true`
once the handle is complete and `false` when the deadline passed first; an invalid or complete handle returns `true` at
once, whatever the deadline. It helps with less than `wait`: on any thread it takes only the handle's own queued jobs,
from every lane, and no other job, because an unrelated long job taken by the waiter could overrun the deadline by any
amount. It reads the deadline before it takes each job, so a passed deadline takes no job and the caller overruns a
deadline only by the handle's own work. That work includes what a job of the handle waits for: a job that calls `wait`,
`wait_idle` or `parallel_for` helps there under that call's own rules. When none of the handle's jobs is queued, the
caller sleeps on the completion monitor until the handle completes or the deadline passes. One search is enough:
`schedule` queues every job of a handle before it returns the handle, so the rest are running on other threads. There is
no fence overload, since a fence can be given more jobs while a thread waits. The call reads the handle object once and
holds its own reference to the counter, so a job of the handle that the calling thread runs inside the call may reset or
overwrite that object; no other thread may write it during the call. The first caller is `asset_manager::load_blocking`
(`05_assets.md` 3.3).

**Participant slots** (amended 2026-12-22, #298). `thread_index()` cannot index private scratch: every thread outside
the pool reads 0, as the caller does, and a worker of another pool keeps its own pool's index, so a thread helping in
a `wait` could write the caller's glyph scratch or contact buffer. `parallel_for_slots(count, grain, body)` runs the
ranges `parallel_for` would, with the same grain boundaries, and passes each call a slot private to the calling thread
for the rest of that dispatch:

- **Slots.** The caller has slot 0, even when it is a worker. Every other thread that runs a range (this pool's
  workers, another pool's, and a thread outside both that helps while waiting) takes the next slot from 1 the first
  time it arrives, from a table on the dispatching thread's stack behind a mutex. The dispatch allocates nothing on
  the heap for it.
- **Bound.** `parallel_slot_count(count, grain)` is 0 for no work, 1 when the dispatch runs inline, and otherwise
  1 + min(ranges - 1, min(`MAX_WORKER_COUNT`, 4 x workers)), so 4 x workers + 1 and 257 at most. Adjacent grains are
  grouped into that many groups: the first runs on the caller and is not queued, the others are queued jobs, so at
  most that many minus one other threads can take part, and the table is taken at most once per group. The count can
  exceed the pool's thread count, because threads that help while they wait can take groups too. Size the scratch
  with it before the dispatch, and keep the worker count unchanged until the join.
- **Callbacks.** `current_parallel_slot()` (a `thread_local`) returns the slot of the innermost slotted body on the
  thread, so a function the body calls synchronously, such as a physics engine's contact listener, finds its slot
  without an argument. It is 0 outside a body, and a nested dispatch restores the enclosing slot when it returns.
- **Reentry.** A body that waits can run another group of the same dispatch on the same thread, with the same slot.
  Finish with the slot's scratch before such a wait. The scratch may be read after the join.

Tests (`test_job_system.cpp`, `test_parallel_for.cpp`, `test_main_thread.cpp`, `test_dedicated_thread.cpp`): run every
behavioural test twice via `SUBCASE`s with 0 and 8 workers (`[parallel]` tag); counting with atomics; `wait` from inside
a job; nested parallel_for; stop with pending jobs completes them; `post_to_main_thread` from workers; stats; a stress
test scheduling 100k tiny jobs; determinism of `parallel_for` results with per-range writes; the helping bounds
(8000 schedule-and-wait jobs and a nested `parallel_for` stay within `JOB_HELP_DEPTH_LIMIT`, a wait at the limit runs
only its own jobs, a wait outside the pool leaves unrelated LOW jobs to the workers and runs the LOW job it waits
for, a worker waiting inside a LOW job runs its LOW child, `wait_idle` runs LOW jobs on a thread outside the pool;
amended 2026-12-11, code sweep F005, F134); and the participant slots (no work and an empty body, every grain covered
with a full queue, a nested caller taking slot 0 and resuming its worker slot, outside waiters numbered densely after
the caller, more waiters than groups staying within the bound, own workers and outside waiters sharing the table, a
worker of another pool keeping one slot across groups; amended 2026-12-22, #298); and `wait_until` (the handle's own
queued job and no other, no job once the deadline has passed, an invalid or complete handle, the deadline read again
before each job of a batch, a return only at the deadline while a worker holds the job, a queued job run and then a wait
for the one a worker holds, a job run by the waiter that resets the handle; amended 2026-12-22, code sweep F584).

### 2.8 json (`conjure/core/json/`)

Headers: `value.h`, `document.h`, `writer.h`, `json.h` (umbrella with `parse`/`to_string`).

- `enum class json_type : u8 { NULL_VALUE, BOOL, NUMBER, STRING, ARRAY, OBJECT }`.
- `class value`: a **non-owning view** into a `document` (wraps `yyjson_val *` + document pointer): `type()`,
  `is_null/is_bool/is_number/is_string/is_array/is_object/is_integer`, `as_bool(bool fallback = false)`,
  `as_i64(i64 fallback = 0)`, `as_u64`, `as_f64`, `as_f32`, `as_string(std::string_view fallback = {})`,
  `size()` (array/object), `operator[](usize)`, `operator[](std::string_view)` (returns an invalid `value` when
  missing, never asserts), `contains(key)`, `get(key) -> std::optional<value>`, iteration `for (value item : array)`
  and `for (auto [key, item] : object.members())`, `is_valid()`. Typed getters with error: `template <typename T> result<T> to() const`
  for bool, integers (range-checked), floats, `std::string`, `uuid`, `string_id`, `math::vec2/3/4`, `quat`
  (arrays of numbers), `std::vector<T>`. `operator==` structural equality.
- `class document`: owning, mutable (yyjson mutable doc): `document()` (null root), `static document object()`,
  `static document array()`, `static result<document> parse(std::string_view text)` (errors: `PARSE_FAILURE` with
  line/column in the message), `static result<document> parse_file(const std::filesystem::path &)`, `root() -> value`,
  copy = deep copy, move cheap; mutation API: `set(std::string_view key, <scalar|document|value>)`, `set_null`,
  `push_back(...)`, `erase(key)`, `erase(index)`, `clear()`, pointer-style access `at_pointer("/a/b/0") -> value` and
  `set_pointer("/a/b/0", ...)` (creates intermediate objects), `replace(target, item)` (a copy of the document `item`
  where the value `target` stands: a walk over a long array would count to each index again with a pointer from the
  root; `value::at_pointer` starts at any value for the same reason), `merge_patch(const value &)` (RFC 7386),
  `to_string(bool pretty = false) const`, `to_canonical_string() const` (**sorted keys, minified, shortest round-trip
  floats, integers without exponent**; stable across platforms, used for hashing), `write_file(path, pretty) -> result<void>`
  (replaces the file in one step through `vfs::write_native_file_atomic`, C11).
  Convenience builders: `json::object({{"a", 1}, {"b", "x"}})`, `json::array({1, 2, 3})` returning `document`.
- `class writer`: streaming builder over a `std::string` buffer: `begin_object/end_object`, `begin_array/end_array`,
  `key(std::string_view)`, `value(bool|i64|u64|f64|std::string_view|nullptr_t)`, `write_raw_json(std::string_view)`
  (inserts pre-serialised JSON verbatim, validated in Debug), `finish() -> std::string`, `reset()`, asserts on
  structural misuse (key outside object, unbalanced end). Output of `writer` and `document::to_canonical_string` for the
  same data must be byte-identical when keys are written in sorted order.
- Free functions: `result<document> parse(std::string_view)`, `std::string to_string(const value &, bool canonical)`.

Tests: `test_value.cpp`, `test_document.cpp`, `test_writer.cpp`, `test_json.cpp` (round trips, canonical stability
across float values like 0.1, 1e21, -0.0, large u64; UTF-8 strings with escapes; deep nesting 1000; parse errors
report position; merge_patch per RFC examples; pointer access; equality; `to<T>` range checks).

### 2.9 vfs (`conjure/core/vfs/`)

Headers: `file_system.h`, `native_file_system.h`, `memory_file_system.h`, `mount_table.h`, `path_utils.h`, `vfs.h` (umbrella).

```cpp
namespace conjure::core::vfs {
    struct file_stat { u64 size = 0; u64 writeTimeNanoseconds = 0; bool isDirectory = false; bool isRegular = false; };
    enum class enumerate_flags : u8 { NONE = 0, RECURSIVE = 1 << 0, FILES = 1 << 1, DIRECTORIES = 1 << 2, ALL = FILES | DIRECTORIES };
    class file { public: virtual ~file(); [[nodiscard]] virtual result<usize> read_at(u64 offset, std::span<std::byte> out) = 0; [[nodiscard]] virtual u64 size() const noexcept = 0; };
    class file_system {   // one backend; paths are UTF-8, '/' separated, relative to the backend root
        public: virtual ~file_system();
        [[nodiscard]] virtual result<std::vector<std::byte>> read_file(std::string_view path) = 0;
        [[nodiscard]] virtual result<std::string> read_text_file(std::string_view path);                 // default via read_file
        [[nodiscard]] virtual result<void> write_file(std::string_view path, std::span<const std::byte> data) = 0;    // creates parents; names of new entries must be portable (C12)
        [[nodiscard]] virtual result<void> write_file_atomic(std::string_view path, std::span<const std::byte> data) = 0;  // tmp + flush to the device + rename (C11)
        [[nodiscard]] virtual result<file_stat> stat(std::string_view path) = 0;                        // NOT_FOUND when missing
        [[nodiscard]] virtual bool exists(std::string_view path);
        [[nodiscard]] virtual result<void> enumerate(std::string_view directory, enumerate_flags flags, const std::function<void(std::string_view path, const file_stat &)> &callback) = 0;
        [[nodiscard]] virtual result<void> rename(std::string_view from, std::string_view to) = 0;   // 'to' is a new name (C12); 'from' may be any name
        [[nodiscard]] virtual result<void> remove(std::string_view path) = 0;                          // files and empty dirs; remove_all(path) recursive
        [[nodiscard]] virtual result<void> create_directories(std::string_view path) = 0;              // names must be portable (C12)
        [[nodiscard]] virtual result<std::unique_ptr<file>> open_read(std::string_view path) = 0;
        [[nodiscard]] virtual bool is_read_only() const noexcept; };
    class native_file_system final : public file_system { public: explicit native_file_system(std::filesystem::path root, bool readOnly = false); const std::filesystem::path &root() const noexcept; [[nodiscard]] result<std::filesystem::path> to_native(std::string_view path) const; /* checked like the file methods: an escape is PERMISSION_DENIED (C10) */ };
    // native_file_system.h also declares free functions on on-disk paths (code sweep F740, 09 R66; C11):
    [[nodiscard]] result<void> write_native_file_atomic(const std::filesystem::path &path, std::span<const std::byte> data);  // write_file_atomic's durable replace without any VFS rule (C11)
    [[nodiscard]] result<void> write_private_file(const std::filesystem::path &path, std::span<const std::byte> data);  // owner-only temporary, checked before data, renamed over path; UNSUPPORTED on FAT/exFAT; not flushed
    [[nodiscard]] result<bool> is_private_file(const std::filesystem::path &path);  // only the process user may open it
    [[nodiscard]] result<bool> is_file_in_use(const std::filesystem::path &path);  // Windows: open or running, so not replaceable; POSIX: always false
    [[nodiscard]] result<native_entry_kind> native_kind_of(const std::filesystem::path &path);  // links not followed; NOT_FOUND only for nothing there
    [[nodiscard]] result<void> move_native_entry(const std::filesystem::path &from, const std::filesystem::path &to);  // same volume, links as links, replaces nothing
    [[nodiscard]] result<void> flush_native_file(const std::filesystem::path &path);  // to the storage device, as write_file_atomic does with its own
    [[nodiscard]] result<std::vector<native_entry>> list_native_directory(const std::filesystem::path &directory);  // path and kind of each entry, links not followed
    [[nodiscard]] result<void> create_native_directory(const std::filesystem::path &path);  // one folder; ALREADY_EXISTS when anything has the name
    [[nodiscard]] result<void> remove_native_entry(const std::filesystem::path &path, read_only_files readOnly);  // a folder with its contents, a link as a link
    [[nodiscard]] result<void> move_native_entry_below(root, from, to, native_move mode = native_move::COMMIT);  // relative names below a trusted folder (below)
    [[nodiscard]] result<void> remove_native_entry_below(root, entry, ...);  // the same rules; native_cleanup ENTRY or TREE for undo
    [[nodiscard]] result<native_file_identity> identify_native_file(const std::filesystem::path &path);  // volume, file number, size, times: which file, in which state
    [[nodiscard]] result<native_file_identity> identify_native_directory(const std::filesystem::path &path);  // which folder; its size and times change with its contents
    class memory_file_system final : public file_system { /* in-memory tree; thread-safe via mutex; write times from a counter */ };
    class mount_table final : public file_system {   // "scheme://path" routing: project://, assets://, engine://, cooked://, modules://<name>/
        public: [[nodiscard]] result<void> mount(std::string_view scheme, std::shared_ptr<file_system> backend);   // ALREADY_EXISTS
                [[nodiscard]] result<void> unmount(std::string_view scheme);
                [[nodiscard]] file_system *find_mount(std::string_view scheme) const noexcept;
                [[nodiscard]] static result<std::pair<std::string_view, std::string_view>> split(std::string_view uri);  // {scheme, path}
                // every file_system method routes by scheme; a bare path without scheme is INVALID_ARGUMENT
    };
    // path_utils: normalize (collapse "//", "./", resolve "..", forward slashes), join, parent, filename, stem, extension (lower-case), has_extension, is_absolute, relative_to,
    //             is_portable_name (the rule for the name of a new entry, C12).
}
```
Tests: a **conformance suite** template run against `native_file_system` (in a `temp_directory`) and `memory_file_system`
(`test_file_system_conformance.cpp` with a `TEST_CASE_TEMPLATE` or shared function), plus `test_mount_table.cpp`,
`test_path_utils.cpp`, `test_native_file_system.cpp` (root escape rejected, atomic write leaves no temp file and
flushes its data, write time changes), `test_memory_file_system.cpp` (concurrent writers). The conformance suite
covers the names of new entries (C12) for both backends.

`write_private_file` exists for secrets other accounts of the machine must not read; its callers are the editor's
two token files, its audit log (which falls back to an ordinary file on `UNSUPPORTED`) and its trust store
(`04_editor.md` D23, D25, D26, D27). The per-OS creation and check live in `native_platform_windows.cpp` /
`native_platform_posix.cpp`; the decision, and why it lives in core rather than platform, is
`09_cross_area_resolutions.md` R66.

`move_native_entry_below` and `remove_native_entry_below` serve the editor's deletion and undo of folders
(`04_editor.md`). Both take names relative to a folder the caller trusts and refuse a name that is absolute, holds
`..`, or leads through a link or a junction, so nothing outside that folder moves or goes; a link at the end of the name
is the entry itself. A move never copies and never replaces, and it refuses to cross a mounted volume. `CHECK` answers
whether the move would be allowed and writes nothing, `COMMIT` moves an entry of the project, and `STORE` moves into
the undo store. Neither function locks the folders it checked against a program that swaps one for a link meanwhile.

### 2.10 system (`conjure/core/`)

Headers: `process.h`, `dynamic_library.h`, `image.h`, `executable_path.h`, `file_lock.h`, `com_scope.h`, and
`runtime_loading.h` (the gate of CONVENTIONS.md 9).

- `class process`: `struct process_desc { std::string executable; std::vector<std::string> arguments; std::filesystem::path workingDirectory; std::vector<std::pair<std::string, std::string>> environment; bool captureStdout = true; bool captureStderr = true; bool mergeStderr = false; f64 timeoutSeconds = 0; bool superviseTree = false; std::function<bool()> cancelLaunch; }`;
  `[[nodiscard]] static result<process_result> run(const process_desc &)` (blocking; `process_result { i32 exitCode; std::string standardOutput; std::string standardError; bool timedOut; f64 elapsedSeconds; }`),
  async: `[[nodiscard]] static result<process> start(const process_desc &)`, `bool is_running()`, `result<process_result> wait()`,
  `void kill()`, incremental `read_output(std::string &out)` (non-blocking). `run()` also takes a `std::stop_token`.
  `start_detached()` starts a program this process neither captures nor ends. Implementation per platform in
  `process_windows.cpp` (CreateProcessW, pipes, Job objects for kill tree) and `process_posix.cpp` (posix_spawn/fork+exec,
  pipes, waitpid). Arguments are passed as an array (no shell); Windows quoting follows the MSVCRT rules. Captured
  pipes are drained while the child runs by named `jobs::dedicated_thread`s, never by a `std::thread` of the area's
  own (C4, C14).
- `superviseTree` is for a program that may leave others behind, such as an exported game the export checks
  (`06_engine_loop.md` 3.6). The launch fails when the job object or process group for it cannot be made, the members
  that are left are stopped when the program ends by itself too, and the last read of the output has a limit.
  `cancelLaunch` is asked just before the start, on Windows once more while the new process is still suspended, since
  a virus scanner can hold it for long: true refuses the launch with `CANCELLED`, and the program never runs.
- `current_process_id()`, `is_process_running(id)`, and `computer_name()` tell one process and one computer from
  others that share a folder (the editor's undo store).
- `class dynamic_library`: `[[nodiscard]] static result<dynamic_library> load(const std::filesystem::path &)` (`LoadLibraryW` /
  `dlopen(RTLD_NOW | RTLD_LOCAL)`; error message includes the OS error text), move-only RAII unload, `void *symbol(const char *name) const noexcept`,
  `template <typename Fn> Fn symbol_as(const char *name) const noexcept`, `is_loaded()`, `path()`, `static std::string decorate_name(std::string_view baseName)`
  (`conjure_foo` -> `conjure_foo.dll` / `libconjure_foo.so` / `libconjure_foo.dylib`), `static std::string_view extension()`, `static std::string_view prefix()`.
  `[[nodiscard]] bool contains(const void *address) const noexcept`: the address lies inside the library's image (its
  code, its data or the type information the compiler emitted there); false for nullptr, for an address of the program
  or of another library, and when nothing is loaded (amended 2026-12-23, #354).
- `class image` (RGBA8 only in core; the renderer has its own formats): `image()`, `image(u32 width, u32 height)`
  (zero-filled), `width()`, `height()`, `pixels() -> std::span<std::byte>` (row-major, 4 bytes per pixel), `pixel(x, y) -> rgba8 {u8 r, g, b, a}`,
  `set_pixel`, `[[nodiscard]] static result<image> load_png(std::span<const std::byte>)` (stb_image, any channel count
  converted to RGBA8), `load_file(path)`, `[[nodiscard]] result<void> save_png(const std::filesystem::path &) const`,
  `result<std::vector<std::byte>> encode_png() const` (stb_image_write), `flip_vertical()`, `f64 compare(const image &other) const`
  (mean absolute difference 0..1, used by golden tests), `operator==`.

Tests: `test_process.cpp` (runs the test executable itself with a hidden `--conjure-child <mode>` flag or a tiny
`conjure_process_child` helper target added in `tests/core/system/CMakeLists.txt`: echo stdout, write stderr, exit codes,
timeout kill, environment variable visible, working directory), `test_dynamic_library.cpp` (missing file error,
`decorate_name` on all platforms, loading a tiny `conjure_test_shared_library` target built in the test dir and calling
an exported function), `test_image.cpp` (PNG round trip, channel conversion, compare, flip, invalid data error).

### 2.11 reflect (`conjure/core/reflect/`) - stage 2 (needs json, strings, math, containers)

Headers: `type_id.h`, `field_info.h`, `type_info.h`, `type_registry.h`, `reflect.h` (umbrella + macros), `json_conversion.h`.

```cpp
namespace conjure::core::reflect {
    struct type_id { u64 value = 0; /* fnv1a64 of the registered fully qualified name; stable across shared libraries */ constexpr bool is_null(); <=>; hash; formatter };
    template <typename T> [[nodiscard]] constexpr type_id type_id_of() noexcept;   // from reflect_traits<T>::NAME
    enum class field_kind : u8 { BOOL, I8, I16, I32, I64, U8, U16, U32, U64, F32, F64, STRING, STRING_ID, UUID, VEC2, VEC3, VEC4, QUAT, MAT4, TRANSFORM, ENUM, STRUCT, ARRAY, ENTITY, ASSET_REF, COUNT };
    struct field_attributes { std::optional<f64> min; std::optional<f64> max; f64 step = 0; std::string tooltip; bool hidden = false; bool readOnly = false; std::string category; };
    struct field_info { std::string name; type_id type; field_kind kind = field_kind::COUNT; u32 offset = 0; u32 size = 0; u32 arrayCount = 0; /* ARRAY: element kind in elementKind */ field_kind elementKind; std::string defaultValueJson; field_attributes attributes; const type_info *structType = nullptr; /* STRUCT/ARRAY-of-struct */ const enum_info *enumType = nullptr; std::string assetType; /* ASSET_REF: the asset's registered type name */ };
    struct enum_info { std::string name; type_id type; u32 underlyingSize; std::vector<std::pair<std::string, i64>> values; bool isFlags; };
    struct type_info { std::string name; type_id type; u32 size = 0; u32 alignment = 0; std::vector<field_info> fields; bool isTriviallyCopyable = true; /* helpers */ const field_info *find_field(std::string_view) const noexcept; u64 layout_hash() const noexcept; /* fnv1a64 over (name, kind, offset, size) of every field, in order; mirrored by C# */ };

    class type_registry {   // one per process by default (registry()), but constructible for tests
        public: [[nodiscard]] result<const type_info *> register_type(type_info info);   // ALREADY_EXISTS if same id with different layout; same layout returns existing
                [[nodiscard]] result<const enum_info *> register_enum(enum_info info);
                [[nodiscard]] const type_info *find(type_id) const noexcept; find(std::string_view name) const noexcept;
                [[nodiscard]] const enum_info *find_enum(type_id) const noexcept;
                [[nodiscard]] std::span<const type_info *const> types() const noexcept;   // registration order
                [[nodiscard]] event<const type_info &> &on_registered() noexcept;
                [[nodiscard]] result<void> unregister_type(type_id);   // for module unload; INVALID_STATE if referenced by another type
                // mutex-guarded; find is lock-free after registration (append-only pointer stable storage)
    };
    [[nodiscard]] type_registry &registry() noexcept;

    template <typename T> [[nodiscard]] const type_info *type_info_of() noexcept;   // registers lazily in registry() from the CONJURE_REFLECT description; nullptr for unreflected types
    // Runtime construction (dynamic C# components): type_info build_type_info(std::string name, u32 size, u32 alignment, std::span<const field_info> fields); layout validated (offsets within size, no overlap, alignment).

    // JSON conversion driven by type_info (no templates needed at the call site):
    [[nodiscard]] result<void> to_json(const type_info &type, const void *object, json::writer &out);
    [[nodiscard]] result<void> from_json(const type_info &type, void *object, const json::value &in);   // missing fields keep their current value; unknown fields ignored (returned as warnings via optional std::vector<std::string> *unknownFields)
    [[nodiscard]] result<json::document> to_json_document(const type_info &type, const void *object);
    template <typename T> result<void> to_json(const T &, json::writer &); template <typename T> result<void> from_json(T &, const json::value &);
    // Floats (scalars and every component of the math kinds): a finite value is a number, +infinity the string "inf",
    // -infinity the string "-inf", NaN null; each reads back as written and any other string is INVALID_ARGUMENT (C15).
    // Field access by path: result<field_ref> resolve_path(const type_info &, void *object, std::string_view path /* "a.b[2].c" */); field_ref { void *data; const field_info *field; }; result<void> set_from_json(field_ref, const json::value &); result<json::document> get_as_json(field_ref);
}
// Description macros (in reflect.h), usable in any module:
//   CONJURE_REFLECT_STRUCT(ns::my_struct, "ns.my_struct",
//       CONJURE_FIELD(position),
//       CONJURE_FIELD(speed, .min = 0.0, .max = 100.0, .tooltip = "Units per second"),
//       CONJURE_FIELD_HIDDEN(internalCounter))
//   CONJURE_REFLECT_ENUM(ns::my_enum, "ns.my_enum", VALUE_A, VALUE_B, VALUE_C)
// These specialise reflect_traits<T> with NAME and a `static type_info describe()` built from the field list; the
// field kind is derived from the member type at compile time (kind_of<T>()), including nested reflected structs,
// std::array<T, N>, enums with CONJURE_REFLECT_ENUM, and the ENTITY / ASSET_REF kinds via customisation points
// `reflect_kind_override<T>` that the ecs and assets modules specialise (core knows nothing about them). An ASSET_REF
// override may name the type of asset (`ASSET_TYPE`), which describe() puts into field_info::assetType: not part of
// layout_hash (added 2026-12-26, #417).
```
Tests: `test_type_id.cpp`, `test_type_info.cpp` (macro description, offsets vs `offsetof`, layout_hash stability
vector), `test_type_registry.cpp` (duplicate/same layout, different layout error, unregister, events, thread-safe
lookups), `test_json_conversion.cpp` (round trip of every field kind, missing/unknown fields, path resolution, arrays,
nested structs, enums by name and by value, flags), `test_reflect.cpp` (runtime-built type_info equals macro-built).

## 3. Test support (`conjure_test_support`) - stage 2, aligned with `08_testing.md` 2.2, 3.1, 4.1-4.3

Rework `tests/support/` into the headers `conjure/testing/doctest.h`, `approx.h`, `log_capture.h`,
`assert_capture.h` (`expect_assert`, `CONJURE_CHECK_ASSERTS`), `memory_guard.h`, `allocation_scope.h`,
`temp_directory.h`, `test_assets.h`, `test_environment.h`, plus `test_main.cpp` and `tracked_global_new.cpp`,
namespace `conjure::testing`. Keep the behaviours already implemented (quiet console, unexpected asserts fail the
case, re-entrancy-safe capture). `conjure_add_test_module` moves to `cmake/ConjureTesting.cmake` with the signature of
`08_testing.md` 3.8 (`doctest_discover_tests`, labels, timeout, `SKIP_RETURN_CODE 77`, `--conjure-isolated`), plus
`conjure_header_check(<target>)` compiling each public header in its own TU. Migrate every existing test file to
`#include "conjure/testing/doctest.h"` and the suite naming `TEST_SUITE("core/<header>")`. Add `tests/support/tests/`
self-tests (`conjure_support_tests`) and `tools/check_style.py` (line length, tabs, `#pragma once`, include order,
Windows-macro enumerator names, `using namespace` in headers, tests mirror headers) wired as a CTest test with label `style`.

## 4. Cross-area rules for implementers

1. You own exactly the directories of your area (`engine/include/conjure/core/<area-headers>`, `engine/src/core/<area>/`,
   `tests/core/<area>/`). Do not edit any other file. If foundation needs a change, write it in your report.
2. Build only your area: configure your own build directory (`cmake --preset windows-msvc-debug -B build/core_<area>`
   inside a developer shell, or `python tools/build.py --configure-only` once to verify the environment, then
   `cmake --build build/core_<area> --target conjure_core_<area>_tests` and run the executable).
3. Every public header compiles standalone, has `/// <summary>` docs on public methods, follows `CODE_STYLE.cpp` and
   `CONVENTIONS.md`, and is listed explicitly in your `CMakeLists.txt` (`conjure_add_core_area(<area> ...)`).
4. Tests include `conjure/testing/doctest.h` first and the `conjure/testing/<name>.h` headers they use
   (`conjure::testing::log_capture`, `expect_assert`, `memory_guard`, `temp_directory`, ...); the stage 1
   compatibility header `conjure_test.h` (`conjure::test::`) is gone, stage 2 migrated every test.
5. Write `engine/src/core/<area>/README.md` (purpose, types, threading, how to test).
6. Definition of done: `conjure_core_<area>_tests` passes in Debug with warnings as errors on the host, every
   behaviour in this document has a named test, no file outside your area touched.
