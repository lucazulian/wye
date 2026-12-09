#include "platform/os.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif

u64 os_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u64)ts.tv_sec * 1000000000ull + (u64)ts.tv_nsec;
}

void os_sleep_ms(u32 ms) {
    struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {
    }
}

u32 os_cpu_count(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? (u32)n : 1;
}

FileInfo os_file_info(const char *path) {
    FileInfo info = {0};
    struct stat st;
    if (stat(path, &st) != 0) return info;
    info.exists = true;
    info.is_dir = S_ISDIR(st.st_mode);
    info.size = (u64)st.st_size;
#ifdef __APPLE__
    info.mtime_ns = (i64)st.st_mtimespec.tv_sec * 1000000000ll + st.st_mtimespec.tv_nsec;
#else
    info.mtime_ns = (i64)st.st_mtim.tv_sec * 1000000000ll + st.st_mtim.tv_nsec;
#endif
    return info;
}

bool os_read_file(Arena *arena, const char *path, Str *out) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || S_ISDIR(st.st_mode)) {
        close(fd);
        errno = EISDIR;
        return false;
    }
    usize cap = (usize)st.st_size;
    ArenaMark mark = arena_mark(arena);
    char *buf = arena_push(arena, cap + 1, 1);
    usize len = 0;
    while (len < cap) {
        ssize_t n = read(fd, buf + len, cap - len);
        if (n < 0) {
            if (errno == EINTR) continue;
            int saved = errno;
            close(fd);
            arena_reset_to(mark);
            errno = saved;
            return false;
        }
        if (n == 0) break;
        len += (usize)n;
    }
    close(fd);
    buf[len] = 0;
    *out = (Str){buf, len};
    return true;
}

bool os_write_file(const char *path, Str data) {
    usize path_len = strlen(path);
    char *tmp = malloc(path_len + 16);
    ASSERT(tmp);
    snprintf(tmp, path_len + 16, "%s.wye-XXXXXX", path);
    int fd = mkstemp(tmp);
    if (fd < 0) {
        free(tmp);
        return false;
    }
    bool ok = true;
    usize written = 0;
    while (ok && written < data.len) {
        ssize_t n = write(fd, data.ptr + written, data.len - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            ok = false;
        } else {
            written += (usize)n;
        }
    }
    struct stat st;
    if (ok && stat(path, &st) == 0)
        fchmod(fd, st.st_mode & 07777);
    else if (ok)
        fchmod(fd, 0644);
    if (ok && fsync(fd) != 0) ok = false;
    if (close(fd) != 0) ok = false;
    if (ok && rename(tmp, path) != 0) ok = false;
    if (!ok) {
        int saved = errno;
        unlink(tmp);
        errno = saved;
    }
    free(tmp);
    return ok;
}

bool os_remove_file(const char *path) {
    return unlink(path) == 0;
}

bool os_make_dir(const char *path) {
    return mkdir(path, 0755) == 0 || (errno == EEXIST && os_file_info(path).is_dir);
}

bool os_temp_file(char *path) {
    int fd = mkstemp(path);
    if (fd >= 0) close(fd);
    return fd >= 0;
}

bool os_process_usage(OsUsage *out) {
    *out = (OsUsage){0};
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) return false;
    out->cpu_ns = ((u64)ru.ru_utime.tv_sec + (u64)ru.ru_stime.tv_sec) * 1000000000ull +
                  ((u64)ru.ru_utime.tv_usec + (u64)ru.ru_stime.tv_usec) * 1000ull;
#ifdef __APPLE__
    // The physical footprint, as Activity Monitor's "Memory" column: resident
    // size would count shared libraries and leave out compressed pages.
    task_vm_info_data_t vm;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&vm, &count) != KERN_SUCCESS)
        return false;
    out->memory = vm.phys_footprint;
#else
    FILE *f = fopen("/proc/self/statm", "r");
    if (!f) return false;
    unsigned long long size = 0, resident = 0;
    int got = fscanf(f, "%llu %llu", &size, &resident);
    fclose(f);
    if (got != 2) return false;
    out->memory = (u64)resident * (u64)sysconf(_SC_PAGESIZE);
#endif
    return true;
}
