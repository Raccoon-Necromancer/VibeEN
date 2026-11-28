/* Единица трансляции с реализацией miniaudio и декодером Ogg Vorbis stb_vorbis.
 * Порядок важен: сначала объявления stb_vorbis, затем miniaudio (он видит stb_vorbis и включает
 * декодер Vorbis), затем реализация stb_vorbis. */
#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>

#define MA_NO_GENERATION
#define MA_NO_JACK /* JACK играм не нужен, а без сервера он только сыплет ошибками */
#define MA_NO_ENCODING
#define MA_NO_FLAC
#define MA_NO_MP3
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

#undef STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>
