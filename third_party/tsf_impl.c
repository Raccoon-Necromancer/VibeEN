/* Единица трансляции с реализацией TinySoundFont (синтез по SoundFont) и TinyMidiLoader (разбор MIDI), M15d.
 * Память библиотеки выделяется через счётчик (third_party/tsf_alloc.cpp): после подготовки голоса синтез в потоке
 * звука не должен выделять память — тесты сравнивают счётчик до и после синтеза (rccfrg_tsf_allocations). */
#include <stdlib.h>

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
