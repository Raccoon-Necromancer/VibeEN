/* TinySoundFont и TinyMidiLoader (M15d) и счётчик выделений памяти их реализации (third_party/tsf_impl.c). */
#ifndef RCCFRG_TSF_IMPL_H
#define RCCFRG_TSF_IMPL_H

#include <stddef.h>

#include <tml.h>
#include <tsf.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Сколько раз TinySoundFont и TinyMidiLoader выделяли или перевыделяли память с начала программы. */
size_t rccfrg_tsf_allocations(void);

/* SoundFont и мелодия MIDI из памяти (size байт): замена tsf_load_memory и tml_load_memory без вызова функции
 * через указатель другого типа (UBSan). NULL — файл испорчен. */
tsf* rccfrg_tsf_load_memory(const void* buffer, size_t size);
tml_message* rccfrg_tml_load_memory(const void* buffer, size_t size);

/* Банк и номер пресета с индексом index (у TinySoundFont нет такой функции). 0 — индекса нет. */
int rccfrg_tsf_preset_number(const tsf* f, int index, int* bank, int* number);

#ifdef __cplusplus
}
#endif

#endif
