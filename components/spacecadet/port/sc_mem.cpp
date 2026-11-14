/*
 * Global allocation policy for the engine.
 *
 * The decompiled game allocates its 32-bit RGBA surfaces with new/delete.
 * The Full Tilt table alone is ~1 MB, so everything goes to PSRAM, aligned to
 * the P4 data cache line (PPA needs well aligned source buffers).
 */
#include <cstddef>
#include <cstdlib>
#include <new>

#include "esp_heap_caps.h"

#define SC_ALLOC_ALIGN 128

void* operator new(size_t size)
{
	void* p = heap_caps_aligned_alloc(SC_ALLOC_ALIGN, size ? size : 1,
	                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
	if (!p)
	{
		/* Fall back to internal RAM for small late allocations. */
		p = heap_caps_aligned_alloc(SC_ALLOC_ALIGN, size ? size : 1,
		                            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	}
	if (!p)
		abort();
	return p;
}

void* operator new[](size_t size)
{
	return operator new(size);
}

void* operator new(size_t size, const std::nothrow_t&) noexcept
{
	void* p = heap_caps_aligned_alloc(SC_ALLOC_ALIGN, size ? size : 1,
	                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
	return p;
}

void* operator new[](size_t size, const std::nothrow_t&) noexcept
{
	return operator new(size, std::nothrow);
}

void operator delete(void* p) noexcept
{
	if (p)
		heap_caps_free(p);
}

void operator delete[](void* p) noexcept
{
	if (p)
		heap_caps_free(p);
}

void operator delete(void* p, size_t) noexcept
{
	if (p)
		heap_caps_free(p);
}

void operator delete[](void* p, size_t) noexcept
{
	if (p)
		heap_caps_free(p);
}
