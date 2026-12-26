#include <errno.h>
#include <sys/uio.h>
#include <unistd.h>
#include <stdint.h>

/* The renderer reads back potentially decommitted memory in this process.
 * A pipe copies through the OS and returns EFAULT on an unreadable page. */
ssize_t ps5_readv_self(pid_t pid, const struct iovec *dst, unsigned long ndst,
                       const struct iovec *src, unsigned long nsrc, unsigned long flags) {
    if (pid != getpid() || ndst != 1 || nsrc != 1 || flags) { errno = EINVAL; return -1; }
    size_t size = dst->iov_len < src->iov_len ? dst->iov_len : src->iov_len;
    int fds[2];
    if (pipe(fds) < 0) { errno = EFAULT; return -1; }
    size_t copied = 0;
    while (copied < size) {
        size_t chunk = size - copied;
        if (chunk > 512) chunk = 512;
        ssize_t sent;
        do { sent = write(fds[1], (uint8_t *)src->iov_base + copied, chunk); } while (sent < 0 && errno == EINTR);
        if (sent <= 0) break;
        ssize_t got;
        do { got = read(fds[0], (uint8_t *)dst->iov_base + copied, sent); } while (got < 0 && errno == EINTR);
        if (got <= 0) break;
        copied += got;
        if (sent != got) break;
    }
    close(fds[0]);
    close(fds[1]);
    if (!copied && size) { errno = EFAULT; return -1; }
    return (ssize_t)copied;
}
