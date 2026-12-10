/* Единица трансляции с реализацией miniaudio и декодером Ogg Vorbis stb_vorbis.
 * Порядок важен: сначала объявления stb_vorbis, затем miniaudio (он видит stb_vorbis и включает
 * декодер Vorbis), затем реализация stb_vorbis. Декодеры WAV, FLAC и MP3 (dr_wav, dr_flac, dr_mp3) — свои
 * у miniaudio (M15a). */
#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>

#define MA_NO_GENERATION
#define MA_NO_JACK /* JACK играм не нужен, а без сервера он только сыплет ошибками */
#define MA_NO_ENCODING
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

#undef STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>
