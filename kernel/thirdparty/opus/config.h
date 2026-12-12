/* Win95OS: libopus nur Dekoder, Festkomma */
#ifndef OPUS_CONFIG_H
#define OPUS_CONFIG_H
#define OPUS_BUILD 1
#define FIXED_POINT 1
#define DISABLE_FLOAT_API 1
#define NONTHREADSAFE_PSEUDOSTACK 1
#define OPUS_VERSION "1.5.2-win95os"
#define PACKAGE_VERSION "1.5.2"
#ifdef W95_KERNEL
#include <stddef.h>
void* kmalloc(unsigned long n);
void kfree(void* p);
#define OVERRIDE_OPUS_ALLOC
#define OVERRIDE_OPUS_FREE
static inline void* opus_alloc(size_t size) { return kmalloc(size); }
static inline void opus_free(void* ptr) { kfree(ptr); }
#endif
#endif
