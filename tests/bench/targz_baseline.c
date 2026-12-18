#include "targz_baseline.h"

#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <zlib.h>

// 与 transfer::TarGz 相同的 ustar 布局、压缩参数和分块；只处理基准用的普通文件。
enum { chunk = 65536 };
static const unsigned char zeros[1024];

struct writer {
    FILE* out;
    z_stream stream;
    unsigned char buffer[chunk];
};

static int start(struct writer* w, FILE* out) {
    w->out = out;
    w->stream = (z_stream){0};
    return out && deflateInit2(&w->stream, 6, Z_DEFLATED, 31, 8, Z_DEFAULT_STRATEGY) == Z_OK;
}

static int emit(struct writer* w, const void* bytes, unsigned n, int flush) {
    z_stream* z = &w->stream;
    z->next_in = (Bytef*)bytes;
    z->avail_in = n;
    do {
        z->next_out = w->buffer;
        z->avail_out = chunk;
        const int rc = deflate(z, flush);
        if (rc != Z_OK && rc != Z_STREAM_END) return 0;
        const unsigned produced = chunk - z->avail_out;
        if (produced && fwrite(w->buffer, 1, produced, w->out) != produced) return 0;
        if (rc == Z_STREAM_END) return 1;
    } while (z->avail_in || flush == Z_FINISH);
    return 1;
}

static int finish(struct writer* w, int ok) {
    ok = ok && emit(w, zeros, sizeof zeros, Z_NO_FLUSH) && emit(w, NULL, 0, Z_FINISH);
    return deflateEnd(&w->stream) == Z_OK && ok;
}

static void octal(unsigned char* field, unsigned digits, uint64_t value) {
    while (digits) {
        field[--digits] = '0' + (value & 7);
        value >>= 3;
    }
}

static int member(struct writer* w, const char* name, size_t size, time_t mtime,
                  const char* data, FILE* in) {
    unsigned char h[512] = {0};
    if (strlen(name) > 100 || size >= (1ULL << 33)) return 0;
    memcpy(h, name, strlen(name));
    octal(h + 100, 7, 0644);
    octal(h + 108, 7, 0);
    octal(h + 116, 7, 0);
    octal(h + 124, 11, size);
    octal(h + 136, 11, mtime);
    memset(h + 148, ' ', 8);
    h[156] = '0';
    memcpy(h + 257, "ustar", 5);
    memcpy(h + 263, "00root", 6);
    memcpy(h + 297, "root", 4);
    octal(h + 329, 7, 0);
    octal(h + 337, 7, 0);
    unsigned sum = 0;
    for (unsigned i = 0; i < sizeof h; ++i) sum += h[i];
    octal(h + 148, 6, sum);
    h[154] = 0;
    if (!emit(w, h, sizeof h, Z_NO_FLUSH)) return 0;
    char buf[chunk];
    for (size_t pos = 0; pos < size; ) {
        const unsigned n = size - pos > chunk ? chunk : (unsigned)(size - pos);
        if (in && fread(buf, 1, n, in) != n) return 0;
        if (!emit(w, in ? buf : data + pos, n, Z_NO_FLUSH)) return 0;
        pos += n;
    }
    const unsigned padding = (512 - size % 512) % 512;
    return !padding || emit(w, zeros, padding, Z_NO_FLUSH);
}

static int select_file(const struct dirent* e) {
    return strcmp(e->d_name, ".") && strcmp(e->d_name, "..");
}

int tar_disk(const char* dir, const char* dest) {
    struct dirent** items;
    const int count = scandir(dir, &items, select_file, alphasort);
    if (count < 0) return 0;
    struct writer w;
    FILE* out = fopen(dest, "wb");
    const int initialized = start(&w, out);
    int ok = initialized;
    for (int i = 0; i < count; ++i) {
        const char* name = items[i]->d_name;
        char path[4096];
        struct stat st;
        const int len = snprintf(path, sizeof path, "%s/%s", dir, name);
        ok = ok && len > 0 && (size_t)len < sizeof path && !lstat(path, &st) && S_ISREG(st.st_mode);
        if (ok) {
            FILE* in = fopen(path, "rb");
            ok = in && member(&w, name, st.st_size, st.st_mtime, NULL, in);
            if (in && fclose(in)) ok = 0;
        }
        free(items[i]);
    }
    free(items);
    if (initialized) ok = finish(&w, ok);
    return out && !fclose(out) && ok;
}

static int compare(const void* a, const void* b) {
    return strcmp(((const struct tar_input*)a)->name, ((const struct tar_input*)b)->name);
}

int tar_memory(const struct tar_input* files, size_t count, char** out, size_t* size) {
    struct tar_input* sorted = malloc(count * sizeof *sorted);
    if (!sorted) return 0;
    memcpy(sorted, files, count * sizeof *sorted);
    qsort(sorted, count, sizeof *sorted, compare);
    struct writer w;
    FILE* fp = open_memstream(out, size);
    const int initialized = start(&w, fp);
    int ok = initialized;
    for (size_t i = 0; ok && i < count; ++i) {
        const struct tar_input* file = &sorted[i];
        ok = member(&w, file->name, file->size, time(NULL), file->data, NULL);
    }
    free(sorted);
    if (initialized) ok = finish(&w, ok);
    return fp && !fclose(fp) && ok;
}
