/* Force-included into kernel host tools when building on macOS */
#ifndef A40_MACOS_COMPAT_H
#define A40_MACOS_COMPAT_H
#include <sys/types.h>
#include <errno.h>
#ifndef O_LARGEFILE
#define O_LARGEFILE 0
#endif
static inline ssize_t copy_file_range(int a, off_t *b, int c, off_t *d, size_t e, unsigned f)
{ (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; errno = ENOSYS; return -1; }
#endif
