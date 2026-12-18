#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct tar_input {
    const char* name;
    const char* data;
    size_t size;
};

// 仅用于基准生成的单层目录，文件名不超过 100 字节。
int tar_disk(const char* dir, const char* dest);
int tar_memory(const struct tar_input* files, size_t count, char** out, size_t* size);

#ifdef __cplusplus
}
#endif
