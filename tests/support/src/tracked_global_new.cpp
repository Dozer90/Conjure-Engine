// Global operator new/delete replacement for test executables (docs/design/08_testing.md D3).
//
// Compiled into every test executable by conjure_add_test_module(), never into the engine or the
// support library: here every heap allocation of the process (std containers included) goes through
// core::memory::tracked_allocate / tracked_free and therefore bumps the allocation counters, which
// gives memory_guard and allocation_scope exact counts. Shipped binaries keep the C runtime's
// operator new.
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
// constructs thread_locals lazily on first use from the thread's own code, so there everything is
// counted.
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
// it is an open core::memory API request. On POSIX posix_memalign memory is free()-compatible, so
// only the counters would skew there.

#include "conjure/core/memory/tracked_allocation.h"
#include "conjure/core/platform_detect.h"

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
// Routing

namespace {
    void *allocate(std::size_t size, std::size_t alignment) noexcept {
#if CONJURE_PLATFORM_WINDOWS
        void *uncounted = try_allocate_uncounted(size, alignment);
        if (uncounted != nullptr) {
            return uncounted;
        }
#endif
        return conjure::core::memory::tracked_allocate(size, alignment);
    }

    void release(void *pointer, std::size_t size) noexcept {
#if CONJURE_PLATFORM_WINDOWS
        if (try_free_uncounted(pointer)) {
            return;
        }
#endif
        conjure::core::memory::tracked_free(pointer, size);
    }

    void *allocate_or_terminate(std::size_t size, std::size_t alignment) noexcept {
        void *pointer = allocate(size, alignment);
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

void *operator new(std::size_t size) {
    return allocate_or_terminate(size, NEW_ALIGNMENT);
}

void *operator new[](std::size_t size) {
    return allocate_or_terminate(size, NEW_ALIGNMENT);
}

void *operator new(std::size_t size, std::align_val_t alignment) {
    return allocate_or_terminate(size, static_cast<std::size_t>(alignment));
}

void *operator new[](std::size_t size, std::align_val_t alignment) {
    return allocate_or_terminate(size, static_cast<std::size_t>(alignment));
}

void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
    return allocate(size, NEW_ALIGNMENT);
}

void *operator new[](std::size_t size, const std::nothrow_t &) noexcept {
    return allocate(size, NEW_ALIGNMENT);
}

void *operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    return allocate(size, static_cast<std::size_t>(alignment));
}

void *operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    return allocate(size, static_cast<std::size_t>(alignment));
}


/*===========================================================================*/
/*===========================================================================*/
// Deallocation (the size is informational for tracked_free, so the unsized forms pass 0)

void operator delete(void *pointer) noexcept {
    release(pointer, 0);
}

void operator delete[](void *pointer) noexcept {
    release(pointer, 0);
}

void operator delete(void *pointer, std::size_t size) noexcept {
    release(pointer, size);
}

void operator delete[](void *pointer, std::size_t size) noexcept {
    release(pointer, size);
}

void operator delete(void *pointer, std::align_val_t) noexcept {
    release(pointer, 0);
}

void operator delete[](void *pointer, std::align_val_t) noexcept {
    release(pointer, 0);
}

void operator delete(void *pointer, std::size_t size, std::align_val_t) noexcept {
    release(pointer, size);
}

void operator delete[](void *pointer, std::size_t size, std::align_val_t) noexcept {
    release(pointer, size);
}

void operator delete(void *pointer, const std::nothrow_t &) noexcept {
    release(pointer, 0);
}

void operator delete[](void *pointer, const std::nothrow_t &) noexcept {
    release(pointer, 0);
}

void operator delete(void *pointer, std::align_val_t, const std::nothrow_t &) noexcept {
    release(pointer, 0);
}

void operator delete[](void *pointer, std::align_val_t, const std::nothrow_t &) noexcept {
    release(pointer, 0);
}
