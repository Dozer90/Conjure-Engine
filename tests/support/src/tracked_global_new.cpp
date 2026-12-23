// Global operator new/delete replacement for test executables (docs/design/08_testing.md D3).
//
// Compiled into every test executable by conjure_add_test_module(), never into the engine or the
// support library: here every operator new of the process (std containers included) bumps the
// allocation counters, which gives memory_guard and allocation_scope exact counts. On Windows and
// macOS it allocates through core::memory::tracked_allocate / tracked_free; on Linux it allocates with
// posix_memalign behind a header that records whether the block was counted, and counts with
// core::memory::record_allocation / record_free (the rule is below). Shipped binaries keep the C
// runtime's operator new.
//
// Not counted (Windows only, code sweep FT5): what the C runtime allocates while it constructs a new
// thread's thread_local objects and while it destroys them at that thread's exit. On Windows the C
// runtime constructs every thread_local of the executable (doctest's message streams among them) on
// every thread the process starts, from a TLS callback, so an operating-system thread pool thread
// that starts late (the loader's parallel-load workers) used to add allocations to any gate that was
// open at the time, and leave them live for as long as the thread lives. TLS callbacks placed before
// and after the C runtime's own (below) bracket that work; an allocation made inside the bracket is
// taken from the same allocator tracked_allocate uses (_aligned_malloc, tracked_allocation.h) without
// counting it and remembered in a small per-thread set, and only the free of a remembered block is
// left uncounted, wherever on that thread it happens. Everything else a thread allocates or frees
// stays counted, also a thread_local container the thread's own code grew and that the bracket at
// thread exit releases. Limits: a set that is full (UNCOUNTED_CAPACITY blocks) counts further
// allocations normally; a remembered block released on another thread is counted as a free there.
// The process's main thread is unchanged: its thread_locals are constructed before main() runs. POSIX
// constructs thread_locals lazily on first use from the thread's own code, so there that set-up is
// counted.
//
// Not counted (Linux only, #262): what a thread started by code from outside the build allocates. ELF
// symbol interposition sends every shared library's operator new here, not only the executable's (on
// Windows a DLL keeps the C runtime's), so a graphics driver's own C++ (Mesa's lavapipe and its LLVM,
// which JIT-compiles shaders on lavapipe's threads and keeps some of what it allocated there for the
// life of the process) counted as if the engine had allocated it. Each thread is placed once, at its
// first allocation, by the code it started in: the outermost frame of its stack outside the C and C++
// runtimes (libc, libstdc++, libgcc_s, the loader, the sanitizer runtimes and the thread trampoline a
// sanitizer linked into the executable adds, found once with a probe thread). A thread that started in
// the executable or in a shared library in or below the executable's directory (the build's own, such
// as libconjure_shared.so) is the build's and counted, as are the main thread and a thread whose start
// cannot be seen; any other thread is foreign and its allocations are not counted. Every block carries
// a header saying which it was, so its free matches wherever it happens: a foreign thread's block freed
// by the engine is not counted either, and an engine block a foreign thread frees is. Limit: what the
// engine's own code allocates on a foreign thread (a callback a driver or a system library runs on a
// thread of its own) is not counted; what driver code allocates on an engine thread still is. Limit: a
// block reallocated on the other kind of thread than the one that allocated it moves a gate by one, as
// the new block follows the thread and the free follows the old block's header: a std::vector the
// test thread made and a foreign thread grows reads as one free too many (-1), and one a foreign thread
// made and the test thread grows as one leak (+1). Classifying each allocation by its call site rather
// than by its thread's start would remove both limits, at a cost per allocation.
//
// Linux integration tests only (#378), also exercised in the support child: the hosted runtime
// keeps workers alive across cases. It can call operator new on the main thread, then free the block
// from a worker after another case took its baseline. Treat direct calls from that runtime as foreign
// on any thread. Its callbacks into the build still count, even on workers the runtime started.
// Other executables (in particular benchmarks) keep the thread-origin rule above.
//
// Engine code never throws, so an exhausted heap ends the process instead of raising
// std::bad_alloc; a test that runs out of memory has failed in any case.
//
// Constraint (Windows): every operator delete below releases through tracked_free, which is
// _aligned_free on Windows. That is only correct for memory that came from this executable's
// replaced operator new. A replacement of the global allocation functions never reaches code
// compiled into a DLL, whose operator new is the C runtime's (malloc-compatible), so a heap object
// allocated inside a shared library and released by the test executable (a std::string, std::vector
// or unique_ptr handed across the boundary) would be freed with _aligned_free on a malloc pointer:
// heap corruption. Today's test DLLs only pass integers across, so nothing breaks; before
// conjure_add_test_module(LINK_ENGINE_SHARED) links conjure::shared (07_modules D1) this backend has
// to become CRT-compatible: malloc/free for alignments <= __STDCPP_DEFAULT_NEW_ALIGNMENT__ (MSVC x64
// malloc already returns 16-byte aligned blocks, matching the CRT's operator new) and
// _aligned_malloc/_aligned_free only for the align_val_t overloads (matching the CRT's aligned
// operator new/delete). That needs either a tracked_free that knows the alignment or counting hooks
// (record_allocation / record_free) the delete overloads can pair with the matching system free;
// it is an open core::memory API request. On macOS posix_memalign memory is free()-compatible, so
// only the counters would skew there. On Linux it is not: every block starts after a header, so free()
// of a block from operator new corrupts the heap, and operator delete of a pointer it never made (one
// from malloc) finds no header and ends the process with a message.

#include "conjure/core/memory/tracked_allocation.h"
#include "conjure/core/platform_detect.h"

#if CONJURE_PLATFORM_LINUX
    #include "conjure/core/assert.h"
    #include "conjure/core/memory/allocation_counters.h"
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <new>

#if CONJURE_PLATFORM_WINDOWS
    #include <Windows.h>
    #include <malloc.h>
#endif

#if CONJURE_PLATFORM_LINUX
    #include <dlfcn.h>
    #include <execinfo.h>
    #include <limits.h>
    #include <link.h>
    #include <pthread.h>
    #include <stdlib.h>     // posix_memalign and realpath are POSIX, not ISO C
    #include <unistd.h>

    #include <cstdint>
    #include <cstring>
    #include <string_view>
#endif

namespace {
    // alignof(std::max_align_t) is 8 on MSVC x64 while operator new guarantees 16: pass the
    // guarantee explicitly (see the note on DEFAULT_ALIGNMENT in tracked_allocation.h).
    constexpr std::size_t NEW_ALIGNMENT = __STDCPP_DEFAULT_NEW_ALIGNMENT__;
}


/*===========================================================================*/
/*===========================================================================*/
// Thread-local set-up and teardown of the C runtime (Windows)

#if CONJURE_PLATFORM_WINDOWS

namespace {
    // Doctest's thread_locals take a handful of blocks per thread in Debug; the set only has to hold
    // what one thread's C runtime set-up allocates.
    constexpr std::size_t UNCOUNTED_CAPACITY = 32;

    struct uncounted_blocks {
        std::array<void *, UNCOUNTED_CAPACITY> pointers = {};
        std::size_t count = 0;
    };

    // Constant-initialised: the C runtime constructs nothing for them, so they are usable from the
    // first TLS callback on.
    constinit thread_local bool sInRuntimeTlsWork = false;
    constinit thread_local uncounted_blocks sUncountedBlocks = {};

    void *allocate_uncounted(std::size_t size, std::size_t alignment) noexcept {
        // tracked_allocate's backend and rounding, without the counters, so that a block that ever
        // reached tracked_free instead would still be released by the allocator it came from.
        if (size > conjure::core::memory::MAX_ALLOCATION_BYTES) {
            return nullptr;
        }
        const std::size_t actualSize = std::max<std::size_t>(size, 1);
        const std::size_t actualAlignment = std::max(alignment, conjure::core::memory::DEFAULT_ALIGNMENT);
        return _aligned_malloc(actualSize, actualAlignment);
    }

    // Returns nullptr when the block has to be counted: outside the bracket, or with a full set.
    void *try_allocate_uncounted(std::size_t size, std::size_t alignment) noexcept {
        uncounted_blocks &blocks = sUncountedBlocks;
        if (!sInRuntimeTlsWork || blocks.count == blocks.pointers.size()) {
            return nullptr;
        }

        void *pointer = allocate_uncounted(size, alignment);
        if (pointer == nullptr) {
            return nullptr;
        }
        blocks.pointers[blocks.count] = pointer;
        ++blocks.count;
        return pointer;
    }

    // Releases 'pointer' uncounted when this thread allocated it uncounted; false otherwise.
    bool try_free_uncounted(void *pointer) noexcept {
        uncounted_blocks &blocks = sUncountedBlocks;
        for (std::size_t index = 0; index < blocks.count; ++index) {
            if (blocks.pointers[index] != pointer) {
                continue;
            }

            --blocks.count;
            blocks.pointers[index] = blocks.pointers[blocks.count];
            blocks.pointers[blocks.count] = nullptr;
            _aligned_free(pointer);
            return true;
        }
        return false;
    }

    // Only thread attach and thread detach open the bracket. The loader reports the main thread with
    // process attach and detach instead, so its thread_locals (constructed before main(), before any
    // gate) stay counted as before.
    void NTAPI open_runtime_tls_work(PVOID, DWORD reason, PVOID) noexcept {
        if (reason == DLL_THREAD_ATTACH || reason == DLL_THREAD_DETACH) {
            sInRuntimeTlsWork = true;
        }
    }

    void NTAPI close_runtime_tls_work(PVOID, DWORD, PVOID) noexcept {
        sInRuntimeTlsWork = false;
    }
}

// The loader calls an image's TLS callbacks in the order of the .CRT$XL* sections the linker merged
// (sorted by the text after the '$', between the C runtime's .CRT$XLA and .CRT$XLZ markers), for
// thread attach and thread detach alike. The C runtime's callbacks that construct and destroy the
// thread_locals sit in between: the support self-tests (test_tracked_global_new.cpp) fail when they
// run outside this bracket. The sections are declared with the C runtime's own attributes (long,
// read); different attributes would make the linker warn about a merged section.
#pragma section(".CRT$XLB", long, read)
#pragma section(".CRT$XLY", long, read)

extern "C" __declspec(allocate(".CRT$XLB")) const PIMAGE_TLS_CALLBACK CONJURE_TESTS_OPEN_RUNTIME_TLS_WORK =
  &open_runtime_tls_work;
extern "C" __declspec(allocate(".CRT$XLY")) const PIMAGE_TLS_CALLBACK CONJURE_TESTS_CLOSE_RUNTIME_TLS_WORK =
  &close_runtime_tls_work;

// Nothing references the callback pointers, so the linker's /OPT:REF could drop them; /INCLUDE keeps
// them, and _tls_used keeps the image's TLS directory through which the loader finds the callbacks.
// x64 and ARM64 (the only Windows targets) do not decorate C names.
#pragma comment(linker, "/INCLUDE:_tls_used")
#pragma comment(linker, "/INCLUDE:CONJURE_TESTS_OPEN_RUNTIME_TLS_WORK")
#pragma comment(linker, "/INCLUDE:CONJURE_TESTS_CLOSE_RUNTIME_TLS_WORK")

#endif


/*===========================================================================*/
/*===========================================================================*/
// Threads started by code from outside the build (Linux)

#if CONJURE_PLATFORM_LINUX

#if defined(CONJURE_TEST_RUNTIME_LIBRARY)
    // GNU and LLVM ELF linkers delimit the executable's text. Its allocations (the hot path) never
    // need to consult the loader. CoreCLR loads on demand, after the start-up probe has finished.
    extern "C" const char __executable_start[];
    extern "C" const char _etext[];
#endif

namespace {
    enum class thread_origin : unsigned char {
        UNKNOWN,
        BUILD,
        FOREIGN
    };

    // Enough frames for a thread's first allocation to see where the thread started; a deeper stack is
    // taken as the build's (counted), never as foreign.
    constexpr int ORIGIN_FRAMES = 256;

    // Written in the last 8 bytes of every block's header, so its free knows how the block was allocated;
    // anything else there is a block this operator new never made.
    constexpr std::uint64_t COUNTED_BLOCK = 0xC0A7'C0DE'0000'0001ULL;
    constexpr std::uint64_t UNCOUNTED_BLOCK = 0xC0A7'C0DE'0000'0002ULL;

    // The least header in front of a block: the tag's room, rounded to operator new's alignment. A block
    // aligned more strongly has a header as long as its alignment, so the block keeps it.
    constexpr std::size_t HEADER_BYTES = NEW_ALIGNMENT;

    constinit thread_local thread_origin sThreadOrigin = thread_origin::UNKNOWN;
    constinit thread_local bool sPlacingThread = false;

    // Filled once by find_build_objects (below): the executable's load address and the directory the
    // build's own shared libraries are found in (the executable's, resolved).
    constinit const void *sExecutableBase = nullptr;
    constinit std::array<char, PATH_MAX> sBuildDirectory = {};
    constinit std::size_t sBuildDirectoryLength = 0;

    // The frames a thread start passes through between libc and the routine pthread_create was given, when
    // that code is linked into the executable: a sanitizer runtime's thread trampoline (Clang links ASan's
    // statically, and its pthread_create starts every thread in asan_thread_start, which then calls the
    // routine). find_build_objects finds them once with a probe thread; a frame at one of these return addresses
    // says nothing about who started the thread.
    constexpr std::size_t MAX_TRAMPOLINE_FRAMES = 8;
    constinit std::array<const void *, MAX_TRAMPOLINE_FRAMES> sTrampolineFrames = {};
    constinit std::size_t sTrampolineFrameCount = 0;

    bool build_objects_known() noexcept;

    std::size_t block_alignment(std::size_t alignment) noexcept {
        return std::max(alignment, conjure::core::memory::DEFAULT_ALIGNMENT);
    }

    std::size_t header_bytes(std::size_t alignment) noexcept {
        return std::max(alignment, HEADER_BYTES);
    }

    /// <summary>
    /// The C and C++ runtimes a thread passes through before its own code runs (libc's start_thread,
    /// libstdc++'s std::thread trampoline), and the sanitizer runtimes: a frame in one of them says nothing
    /// about who started the thread.
    /// </summary>
    bool is_runtime_object(std::string_view path) noexcept {
        constexpr std::array<std::string_view, 11> RUNTIMES = {
            "libc.so", "libstdc++.so", "libgcc_s.so", "libm.so", "libpthread.so", "ld-linux", "libasan.so",
            "libubsan.so", "libtsan.so", "liblsan.so", "libc++"
        };
        const std::size_t slash = path.rfind('/');
        const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
        return std::any_of(RUNTIMES.begin(), RUNTIMES.end(), [&](std::string_view runtime) {
            return name.starts_with(runtime);
        });
    }

#if defined(CONJURE_TEST_RUNTIME_LIBRARY)
    bool is_hosted_runtime(std::string_view path) noexcept {
        const std::size_t slash = path.rfind('/');
        const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
        return name == CONJURE_TEST_RUNTIME_LIBRARY;
    }

    // The CLR and its stand-in in the support child stay mapped until process exit. Once found,
    // keep the runtime's executable range per thread so allocating there need not take a loader
    // lock. Never remember a miss: a later test can be the first to load the runtime.
    struct code_range {
        std::uintptr_t begin = 0;
        std::uintptr_t end = 0;
    };

    int find_runtime_code(dl_phdr_info *object, std::size_t, void *context) noexcept {
        if (object->dlpi_name == nullptr || !is_hosted_runtime(object->dlpi_name)) {
            return 0;
        }
        code_range &range = *static_cast<code_range *>(context);
        for (std::size_t index = 0; index < object->dlpi_phnum; ++index) {
            const auto &segment = object->dlpi_phdr[index];
            if (segment.p_type == PT_LOAD && (segment.p_flags & PF_X) != 0) {
                if (range.end != 0) {
                    // More than one text segment. Never assume the gap between them belongs to it.
                    range = {};
                    break;
                }
                range.begin = object->dlpi_addr + segment.p_vaddr;
                range.end = range.begin + segment.p_memsz;
            }
        }
        return 1;
    }

    bool runtime_caller(const void *caller) noexcept {
        const auto address = reinterpret_cast<std::uintptr_t>(caller);
        if (address >= reinterpret_cast<std::uintptr_t>(__executable_start)
          && address < reinterpret_cast<std::uintptr_t>(_etext)) {
            return false;
        }
        constinit thread_local code_range runtime = {};
        if (runtime.end != 0) {
            return address >= runtime.begin && address < runtime.end;
        }
        Dl_info info = {};
        if (caller == nullptr || dladdr(caller, &info) == 0 || info.dli_fname == nullptr
          || !is_hosted_runtime(info.dli_fname)) {
            return false;
        }
        dl_iterate_phdr(&find_runtime_code, &runtime);
        return true;
    }
#endif

    /// <summary>
    /// True when the shared object at 'path' lies in the build's directory or below it.
    /// </summary>
    bool is_build_object(const char *path) noexcept {
        if (sBuildDirectoryLength == 0 || path == nullptr || path[0] == '\0') {
            return false;
        }
        std::array<char, PATH_MAX> resolved = {};
        if (realpath(path, resolved.data()) == nullptr) {
            return false;
        }
        return std::strncmp(resolved.data(), sBuildDirectory.data(), sBuildDirectoryLength) == 0
          && resolved[sBuildDirectoryLength] == '/';
    }

    /// <summary>
    /// Where the calling thread started: from the outermost frame inwards, the first frame outside the
    /// runtimes decides. The main thread is the build's, and so is a thread whose start cannot be seen: its
    /// stack too deep, its frames all in the runtimes or in no shared object, or the executable or the
    /// build's directory unknown (build_objects_known).
    /// </summary>
    thread_origin place_thread() noexcept {
        if (gettid() == getpid() || !build_objects_known()) {
            return thread_origin::BUILD;
        }
        std::array<void *, ORIGIN_FRAMES> frames = {};
        const int count = backtrace(frames.data(), ORIGIN_FRAMES);
        if (count <= 0 || count == ORIGIN_FRAMES) {
            return thread_origin::BUILD;
        }
        const auto trampolineEnd = sTrampolineFrames.begin() + static_cast<std::ptrdiff_t>(sTrampolineFrameCount);
        for (int index = count - 1; index >= 0; --index) {
            const void *frame = frames[static_cast<std::size_t>(index)];
            Dl_info info = {};
            if (dladdr(frame, &info) == 0) {
                continue;   // code in no shared object (a JIT's output) tells nothing
            }
            if (std::find(sTrampolineFrames.begin(), trampolineEnd, frame) != trampolineEnd) {
                continue;
            }
            if (info.dli_fbase == sExecutableBase) {
                return thread_origin::BUILD;
            }
            if (info.dli_fname != nullptr && is_runtime_object(info.dli_fname)) {
                continue;
            }
#if defined(CONJURE_TEST_RUNTIME_LIBRARY)
            if (info.dli_fname != nullptr && is_hosted_runtime(info.dli_fname)) {
                // Check individual allocations on this thread too. A callback can be engine code.
                return thread_origin::BUILD;
            }
#endif
            return is_build_object(info.dli_fname) ? thread_origin::BUILD : thread_origin::FOREIGN;
        }
        return thread_origin::BUILD;
    }

    /// <summary>
    /// Whether an allocation on the calling thread is counted; the thread is placed at its first one.
    /// Allocations made while it is being placed are counted.
    /// </summary>
    bool counts_allocations([[maybe_unused]] const void *caller) noexcept {
        if (sPlacingThread) {
            return true;
        }
        if (sThreadOrigin == thread_origin::UNKNOWN) {
            sPlacingThread = true;
            sThreadOrigin = place_thread();
            sPlacingThread = false;
        }
#if defined(CONJURE_TEST_RUNTIME_LIBRARY)
        if (sThreadOrigin == thread_origin::BUILD) {
            sPlacingThread = true;
            const bool fromRuntime = runtime_caller(caller);
            sPlacingThread = false;
            return !fromRuntime;
        }
#endif
        return sThreadOrigin != thread_origin::FOREIGN;
    }

    void *allocate_tagged(std::size_t size, std::size_t alignment, const void *caller) noexcept {
        // As tracked_allocate: an alignment that is not a power of two asserts, then fails.
        const bool validAlignment = conjure::core::memory::is_power_of_two(alignment);
        CONJURE_ASSERT(validAlignment, "alignment {} is not a power of two", alignment);
        if (!validAlignment) {
            return nullptr;
        }
        const std::size_t actualAlignment = block_alignment(alignment);
        const std::size_t header = header_bytes(actualAlignment);
        if (size > conjure::core::memory::MAX_ALLOCATION_BYTES - header) {
            return nullptr;
        }
        void *block = nullptr;
        if (posix_memalign(&block, actualAlignment, header + std::max<std::size_t>(size, 1)) != 0) {
            return nullptr;
        }
        const bool counted = counts_allocations(caller);
        if (counted) {
            conjure::core::memory::record_allocation(size);
        }
        unsigned char *pointer = static_cast<unsigned char *>(block) + header;
        const std::uint64_t tag = counted ? COUNTED_BLOCK : UNCOUNTED_BLOCK;
        std::memcpy(pointer - sizeof(tag), &tag, sizeof(tag));
        return pointer;
    }

    void release_tagged(void *pointer, std::size_t alignment) noexcept {
        if (pointer == nullptr) {
            return;
        }
        unsigned char *bytes = static_cast<unsigned char *>(pointer);
        std::uint64_t tag = 0;
        std::memcpy(&tag, bytes - sizeof(tag), sizeof(tag));
        if (tag != COUNTED_BLOCK && tag != UNCOUNTED_BLOCK) {
            std::fprintf(stderr, "conjure tests: operator delete of a block operator new did not make\n");
            std::fflush(stderr);
            std::abort();
        }
        if (tag == COUNTED_BLOCK) {
            conjure::core::memory::record_free();
        }
        std::free(bytes - header_bytes(block_alignment(alignment)));
    }

    /// <summary>
    /// The routine of build_objects' probe thread: records the frames outside it up to the first one in a
    /// runtime library (libc's start_thread), which are the trampolines every started thread passes through.
    /// </summary>
    void *find_trampolines(void *) noexcept {
        // Room for the trampolines, this routine's own frame and the runtime frames past them (libc's
        // start_thread and clone), with some to spare: the walk stops at the first runtime frame.
        std::array<void *, MAX_TRAMPOLINE_FRAMES + 8> frames = {};
        const int count = backtrace(frames.data(), static_cast<int>(frames.size()));
        // frames[0] is in this routine; the trampolines, if any, follow until the runtime's start_thread.
        for (int index = 1; index < count && sTrampolineFrameCount < MAX_TRAMPOLINE_FRAMES; ++index) {
            Dl_info info = {};
            if (dladdr(frames[static_cast<std::size_t>(index)], &info) == 0) {
                break;
            }
            if (info.dli_fname != nullptr && is_runtime_object(info.dli_fname)) {
                break;
            }
            sTrampolineFrames[sTrampolineFrameCount] = frames[static_cast<std::size_t>(index)];
            ++sTrampolineFrameCount;
        }
        return nullptr;
    }

    /// <summary>
    /// Finds the executable's load address, the build's directory and the thread trampolines (with a probe
    /// thread that allocates nothing), and loads the unwinder backtrace() uses, so placing a thread never
    /// loads a library from inside operator new. Runs once, through build_objects_known.
    /// </summary>
    void find_build_objects() noexcept {
        Dl_info info = {};
        if (dladdr(reinterpret_cast<const void *>(&header_bytes), &info) != 0) {
            sExecutableBase = info.dli_fbase;
        }
        std::array<char, PATH_MAX> executable = {};
        if (realpath("/proc/self/exe", executable.data()) != nullptr) {
            const char *slash = std::strrchr(executable.data(), '/');
            if (slash != nullptr) {
                sBuildDirectoryLength = static_cast<std::size_t>(slash - executable.data());
                std::memcpy(sBuildDirectory.data(), executable.data(), sBuildDirectoryLength);
            }
        }
        std::array<void *, 4> frames = {};
        static_cast<void>(backtrace(frames.data(), static_cast<int>(frames.size())));
        pthread_t probe = {};
        if (pthread_create(&probe, nullptr, &find_trampolines, nullptr) == 0) {
            pthread_join(probe, nullptr);
        }
    }

    constinit pthread_once_t sBuildObjectsOnce = PTHREAD_ONCE_INIT;

    /// <summary>
    /// Finds the build's objects on the first call, from whichever thread makes it, and says whether the
    /// executable and the build's directory are known; when they are not, every thread is the build's.
    /// </summary>
    bool build_objects_known() noexcept {
        pthread_once(&sBuildObjectsOnce, &find_build_objects);
        return sExecutableBase != nullptr && sBuildDirectoryLength != 0;
    }

    // Found at start-up too, while the main thread is the only one, so the probe thread runs then.
    [[maybe_unused]] const bool sBuildObjectsFound = build_objects_known();
}

#endif


/*===========================================================================*/
/*===========================================================================*/
// Routing

namespace {
    void *allocate(std::size_t size, std::size_t alignment, [[maybe_unused]] const void *caller) noexcept {
#if CONJURE_PLATFORM_WINDOWS
        void *uncounted = try_allocate_uncounted(size, alignment);
        if (uncounted != nullptr) {
            return uncounted;
        }
#endif
#if CONJURE_PLATFORM_LINUX
        return allocate_tagged(size, alignment, caller);
#else
        return conjure::core::memory::tracked_allocate(size, alignment);
#endif
    }

    void release(void *pointer, std::size_t size, std::size_t alignment) noexcept {
#if CONJURE_PLATFORM_WINDOWS
        if (try_free_uncounted(pointer)) {
            return;
        }
#endif
#if CONJURE_PLATFORM_LINUX
        static_cast<void>(size);
        release_tagged(pointer, alignment);
#else
        static_cast<void>(alignment);
        conjure::core::memory::tracked_free(pointer, size);
#endif
    }

    void *allocate_or_terminate(std::size_t size, std::size_t alignment, const void *caller) noexcept {
        void *pointer = allocate(size, alignment, caller);
        if (pointer == nullptr) {
            std::fprintf(stderr, "conjure tests: out of memory (%zu bytes, alignment %zu)\n", size, alignment);
            std::fflush(stderr);
            std::abort();
        }
        return pointer;
    }
}


/*===========================================================================*/
/*===========================================================================*/
// Allocation

// Capture the immediate return address in the replacement itself. A helper's caller would
// be operator new, and looking any further up the stack would also hide engine callbacks.
#if CONJURE_PLATFORM_LINUX && defined(CONJURE_TEST_RUNTIME_LIBRARY)
    #define CONJURE_ALLOCATION_CALLER __builtin_extract_return_addr(__builtin_return_address(0))
#else
    #define CONJURE_ALLOCATION_CALLER nullptr
#endif

void *operator new(std::size_t size) {
    return allocate_or_terminate(size, NEW_ALIGNMENT, CONJURE_ALLOCATION_CALLER);
}

void *operator new[](std::size_t size) {
    return allocate_or_terminate(size, NEW_ALIGNMENT, CONJURE_ALLOCATION_CALLER);
}

void *operator new(std::size_t size, std::align_val_t alignment) {
    return allocate_or_terminate(size, static_cast<std::size_t>(alignment), CONJURE_ALLOCATION_CALLER);
}

void *operator new[](std::size_t size, std::align_val_t alignment) {
    return allocate_or_terminate(size, static_cast<std::size_t>(alignment), CONJURE_ALLOCATION_CALLER);
}

void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
    return allocate(size, NEW_ALIGNMENT, CONJURE_ALLOCATION_CALLER);
}

void *operator new[](std::size_t size, const std::nothrow_t &) noexcept {
    return allocate(size, NEW_ALIGNMENT, CONJURE_ALLOCATION_CALLER);
}

void *operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    return allocate(size, static_cast<std::size_t>(alignment), CONJURE_ALLOCATION_CALLER);
}

void *operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    return allocate(size, static_cast<std::size_t>(alignment), CONJURE_ALLOCATION_CALLER);
}

#undef CONJURE_ALLOCATION_CALLER


/*===========================================================================*/
/*===========================================================================*/
// Deallocation (the size is informational for tracked_free, so the unsized forms pass 0)

void operator delete(void *pointer) noexcept {
    release(pointer, 0, NEW_ALIGNMENT);
}

void operator delete[](void *pointer) noexcept {
    release(pointer, 0, NEW_ALIGNMENT);
}

void operator delete(void *pointer, std::size_t size) noexcept {
    release(pointer, size, NEW_ALIGNMENT);
}

void operator delete[](void *pointer, std::size_t size) noexcept {
    release(pointer, size, NEW_ALIGNMENT);
}

void operator delete(void *pointer, std::align_val_t alignment) noexcept {
    release(pointer, 0, static_cast<std::size_t>(alignment));
}

void operator delete[](void *pointer, std::align_val_t alignment) noexcept {
    release(pointer, 0, static_cast<std::size_t>(alignment));
}

void operator delete(void *pointer, std::size_t size, std::align_val_t alignment) noexcept {
    release(pointer, size, static_cast<std::size_t>(alignment));
}

void operator delete[](void *pointer, std::size_t size, std::align_val_t alignment) noexcept {
    release(pointer, size, static_cast<std::size_t>(alignment));
}

void operator delete(void *pointer, const std::nothrow_t &) noexcept {
    release(pointer, 0, NEW_ALIGNMENT);
}

void operator delete[](void *pointer, const std::nothrow_t &) noexcept {
    release(pointer, 0, NEW_ALIGNMENT);
}

void operator delete(void *pointer, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    release(pointer, 0, static_cast<std::size_t>(alignment));
}

void operator delete[](void *pointer, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    release(pointer, 0, static_cast<std::size_t>(alignment));
}
