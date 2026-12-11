/* Единица трансляции с реализацией TinySoundFont (синтез по SoundFont) и TinyMidiLoader (разбор MIDI), M15d.
 * Память библиотеки выделяется через счётчик (third_party/tsf_alloc.cpp): после подготовки голоса синтез в потоке
 * звука не должен выделять память — тесты сравнивают счётчик до и после синтеза (rccfrg_tsf_allocations). */
#include <stdlib.h>
#include <string.h>

#include "tsf_impl.h"

void* rccfrg_tsf_malloc(size_t size);
void* rccfrg_tsf_realloc(void* pointer, size_t size);

#define TSF_MALLOC rccfrg_tsf_malloc
#define TSF_REALLOC rccfrg_tsf_realloc
#define TSF_FREE free
#define TSF_NO_STDIO
#define TSF_IMPLEMENTATION
#include <tsf.h>

int rccfrg_tsf_preset_number(const tsf* f, int index, int* bank, int* number) {
    if (f == TSF_NULL || index < 0 || index >= f->presetNum) {
        return 0;
    }
    *bank = f->presets[index].bank;
    *number = f->presets[index].preset;
    return 1;
}

#define TML_MALLOC rccfrg_tsf_malloc
#define TML_REALLOC rccfrg_tsf_realloc
#define TML_FREE free
#define TML_NO_STDIO
#define TML_IMPLEMENTATION
#include <tml.h>

/* Чтение из памяти — своё, а не tsf_load_memory и tml_load_memory: те зовут функцию чтения через указатель другого
 * типа (struct tsf_stream_memory* вместо void*), и UBSan (-fsanitize=function, задача CI «Linux · ASan + UBSan»)
 * останавливает такой вызов как неопределённое поведение. */
struct rccfrg_memory_stream {
    const unsigned char* buffer;
    size_t total;
    size_t pos;
};

static int rccfrg_memory_read(void* data, void* ptr, unsigned int size) {
    struct rccfrg_memory_stream* stream = (struct rccfrg_memory_stream*)data;
    size_t count = stream->total - stream->pos;
    if (count > size) {
        count = size;
    }
    if (count != 0) {
        memcpy(ptr, stream->buffer + stream->pos, count);
    }
    stream->pos += count;
    return (int)count;
}

static int rccfrg_memory_skip(void* data, unsigned int count) {
    struct rccfrg_memory_stream* stream = (struct rccfrg_memory_stream*)data;
    if (count > stream->total - stream->pos) {
        return 0;
    }
    stream->pos += count;
    return 1;
}

tsf* rccfrg_tsf_load_memory(const void* buffer, size_t size) {
    struct rccfrg_memory_stream memory = {(const unsigned char*)buffer, size, 0};
    struct tsf_stream stream = {&memory, rccfrg_memory_read, rccfrg_memory_skip};
    return tsf_load(&stream);
}

tml_message* rccfrg_tml_load_memory(const void* buffer, size_t size) {
    struct rccfrg_memory_stream memory = {(const unsigned char*)buffer, size, 0};
    struct tml_stream stream = {&memory, rccfrg_memory_read};
    return tml_load(&stream);
}
