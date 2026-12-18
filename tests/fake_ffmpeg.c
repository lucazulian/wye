// A stand-in for ffmpeg, as screen recording runs it: `-encoders` lists libx264, and any other
// command line copies stdin (the Matroska stream) into the file named last, unencoded, for the
// tests to read back. A file name with "refuse" in it makes it leave at once with code 3, as
// an ffmpeg that cannot write would.
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-encoders") == 0) {
            printf("Encoders:\n V....D libx264               libx264 H.264 (stand-in)\n");
            return 0;
        }
    }
    if (argc < 2) return 2;
    const char *path = argv[argc - 1];
    if (strstr(path, "refuse")) return 3;
    FILE *out = fopen(path, "wb");
    if (!out) return 1;
    char buf[1 << 16];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, stdin)) > 0) fwrite(buf, 1, n, out);
    return fclose(out) == 0 ? 0 : 1;
}
