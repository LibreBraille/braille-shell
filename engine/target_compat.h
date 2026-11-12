#ifndef BRAILLE_SHELL_TARGET_COMPAT_H
#define BRAILLE_SHELL_TARGET_COMPAT_H
/* Modern ARM glibc headers redirect even non-time fcntl/ioctl requests to
 * time64 entry points absent from glibc2.26. These calls use only F_SETFL,
 * F_SETFD and TIOCSWINSZ, whose old ABI has no timestamps or large offsets. */
#if defined(__arm__) && !defined(__aarch64__)
extern int braille_compat_fcntl(int, int, ...) __asm__("fcntl");
extern int braille_compat_ioctl(int, unsigned long, ...) __asm__("ioctl");
/* Distribution linkers otherwise select fcntl@@GLIBC_2.28 even though these
 * F_SETFL/F_SETFD calls use the original ARM non-time, non-large-file ABI. */
__asm__(".symver fcntl,fcntl@GLIBC_2.4");
#define fcntl braille_compat_fcntl
#define ioctl braille_compat_ioctl
#endif
#endif
