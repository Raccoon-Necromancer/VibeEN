#pragma once

#include <rccfrg/audio/decode.hpp>
#include <rccfrg/audio/effects.hpp>
#include <rccfrg/core/reflect.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace rccfrg::core {
class Resources;
}

namespace rccfrg::audio {

// Шины громкости игрока (настройки): общая и её ветви — музыка, фон, джинглы и звуки (M15a). Звук — звуки мира и
// интерфейса вместе (одна громкость «Звуки»), внутри он делится на две шины (SoundBus).
enum class Bus { Master, Music, Sound, Ambience, Jingle };
inline constexpr int kBusCount = 5;

// Куда идёт звук (M15a, решение 6 плана M15): мир — карта, события, бой; интерфейс — курсор, окна, меню. Эффекты
// (M15c) и позиционный звук (M15b) — только у мира: эхо пещеры не задевает щелчок курсора.
enum class SoundBus { World, Interface };

// Дорожек фона сразу (решение 3 плана M15): ручей, ветер, птицы.
inline constexpr int kAmbienceTracks = 4;
// Источников звука на карте сразу (M15b): ближние важнее — дальние не держат голоса.
inline constexpr int kMaxEmitters = 8;

// Громкость (1 — как в файле), высота (1 — обычная; 1,2 — выше и быстрее, у музыки и фона — тоже: как в MZ) и
// панорама (−1 — слева, 0 — посередине, 1 — справа).
struct SoundParams {
    float volume = 1.0f;
    float pitch = 1.0f;
    float pan = 0.0f;

    friend bool operator==(const SoundParams&, const SoundParams&) = default;
};

// Метаданные звука по пути файла (как в playMusic). Зовётся в главном потоке при первом звуке пути; ответ помнится до
// forgetFiles(). Модуль звука не разбирает файлы проекта сам: поставщика даёт логика (gameplay::soundTuningProvider)
// или редактор.
using SoundTuningProvider = std::function<SoundTuning(const std::string& path)>;

struct AudioConfig {
    // false — без устройства вывода (тесты): всё работает, но ничего не слышно.
    bool device = true;
    // Без устройства, но с графом miniaudio (тесты эффектов, M15c): звук считает тот, кто зовёт render(), — стерео,
    // 48 кГц. Важнее device.
    bool offline = false;
};

// Эффект шины (M15c): пресет и доля 0–1 (0 — эффекта нет).
struct EffectState {
    EffectPreset preset;
    float share = 0.0f;

    friend bool operator==(const EffectState&, const EffectState&) = default;
};

// Звук игры (docs/architecture/07-audio.md): miniaudio (WASAPI, PulseAudio/ALSA, AAudio/OpenSL ES),
// Ogg Vorbis через stb_vorbis, WAV, MP3 и FLAC — декодерами miniaudio, MIDI — синтезатором по SoundFont (M15d). Файлы
// читаются через core::readFile (на Android — из APK) и декодируются из памяти.
//
// Музыка — один трек: новый плавно сменяет старый, тот же трек не перезапускается. Фон — до четырёх зацикленных
// дорожек (M15a). Петля музыки и фона — из метаданных звука (M15b, setTuningProvider): вступление играет один раз,
// стык петли — без щели (второй декодер заранее стоит на её начале). Джингл — короткая фраза: на это время музыка стоит
// на паузе (или приглушена) и потом продолжается с того же места, фон приглушён. Звуки — сколько угодно одновременно,
// закончившиеся убираются в update().
//
// Если устройства вывода нет (CI, сервер), система работает молча: вызовы ничего не делают,
// причина один раз пишется в лог.
// Музыка и место в ней (секунды от начала трека) — для возврата после боя и команды «Вернуть музыку».
struct MusicState {
    std::string path;
    float volume = 1.0f;
    double seconds = 0.0;
    float pitch = 1.0f;
    float pan = 0.0f;
};

// Дорожка фона: путь (пусто — дорожка молчит) и громкость, высота, панорама.
struct AmbienceTrack {
    std::string path;
    SoundParams params;

    friend bool operator==(const AmbienceTrack&, const AmbienceTrack&) = default;
};
using AmbienceState = std::array<AmbienceTrack, kAmbienceTracks>;

// Что джингл делает с музыкой (решение 4 плана M15): ставит на паузу и потом продолжает с того же места (как в MZ)
// или приглушает. Фон приглушается в обоих случаях.
enum class JingleMode { Pause, Duck };

// Сколько чего звучит — для панели отладки и тестов.
struct AudioStats {
    int sounds = 0; // звуков мира и интерфейса
    int ambience = 0; // дорожек фона
    int fading = 0; // затихающих музыки и фона
    bool jingle = false; // звучит джингл
    bool musicHeld = false; // музыка ждёт конца джингла
    int voices = 0; // голосов пула занято
    std::uint32_t musicLoops = 0; // сколько раз музыка прошла стык петли (M15b)
    int emitters = 0; // источников звука на карте звучит (M15b)
    int effects = 0; // шин с эффектом (M15c)
    float effectLoad = 0.0f; // время эффектов за последнюю секунду, % времени звука (M15c)
    int midi = 0; // мелодий MIDI звучит: музыка, джингл, фон, звуки (M15d)
};

// События шины (M15a): для плагинов уровня API 6 с разрешением "audio". Путь — от корня проекта
// (AudioSystem::setProjectRoot); пусто — тишина. MusicChanged ставит в очередь система звука, JingleEnded — логика
// (gameplay::GameAudio, M16c): конец джингла — по его длине в шагах логики, а не по потоку звука.
struct MusicChanged {
    std::string path;
    float volume = 1.0f;
    float pitch = 1.0f;
    float pan = 0.0f;
};
RCCFRG_REFLECT(MusicChanged, core::since(6), core::permission("audio"), core::hint("сменилась музыка"),
               RCCFRG_FIELD(path), RCCFRG_FIELD(volume), RCCFRG_FIELD(pitch), RCCFRG_FIELD(pan))

struct JingleEnded {
    std::string path;
};
RCCFRG_REFLECT(JingleEnded, core::since(6), core::permission("audio"), core::hint("джингл доиграл"), RCCFRG_FIELD(path))

// Звук в реестре ресурсов (тип "sound", шаг M12c): байты файла. Звучащий голос держит их сам — перезагрузка и
// выгрузка звука из реестра его не обрывают.
struct SoundData {
    std::shared_ptr<const std::vector<std::uint8_t>> bytes;
};

// Зарегистрировать тип "sound" в реестре.
void registerSoundResource(core::Resources& resources);

class AudioSystem {
public:
    // Никогда не возвращает nullptr.
    [[nodiscard]] static std::unique_ptr<AudioSystem> create(const AudioConfig& config = {});

    virtual ~AudioSystem() = default;

    // Устройство вывода работает.
    [[nodiscard]] virtual bool available() const = 0;

    // path — путь к файлу (как для core::readFile). Пустой путь — то же, что stopMusic(). Тот же трек не
    // перезапускается: меняются громкость, высота и панорама. Во время джингла с паузой новая музыка ждёт его конца.
    virtual void playMusic(const std::string& path, float volume = 1.0f, float fadeSeconds = 1.0f, float pitch = 1.0f,
                           float pan = 0.0f) = 0;
    virtual void stopMusic(float fadeSeconds = 1.0f) = 0;
    // Путь текущей музыки (пусто — тишина).
    [[nodiscard]] virtual const std::string& currentMusic() const = 0;
    // Сыграть один раз, без зацикливания (музыка поражения): по окончании — тишина, currentMusic() пусто.
    // Тот же трек начинается заново.
    virtual void playMusicOnce(const std::string& path, float volume = 1.0f, float fadeSeconds = 0.0f) = 0;
    // Текущая музыка и место в ней — запомнить перед боем и продолжить после (resumeMusic).
    [[nodiscard]] virtual MusicState musicState() const = 0;
    // Продолжить музыку с места state.seconds с плавным нарастанием. Если этот трек уже играет —
    // он не перезапускается. Пустой путь — тишина.
    virtual void resumeMusic(const MusicState& state, float fadeSeconds = 1.0f) = 0;

    // Фон (M15a): дорожка track — 0…kAmbienceTracks-1. Тот же файл на дорожке не перезапускается, другой — плавно
    // сменяет прежний. Пустой путь — то же, что stopAmbience(track).
    virtual void playAmbience(int track, const std::string& path, const SoundParams& params = {},
                              float fadeSeconds = 1.0f) = 0;
    // track < 0 — все дорожки.
    virtual void stopAmbience(int track, float fadeSeconds = 1.0f) = 0;
    [[nodiscard]] virtual AmbienceState ambience() const = 0;
    // Все дорожки сразу (после боя, загрузки, входа на карту): одинаковые не трогаются.
    virtual void setAmbience(const AmbienceState& state, float fadeSeconds = 1.0f) = 0;

    // Джингл (M15a): новый сменяет прежний. Пустой путь — ничего.
    virtual void playJingle(const std::string& path, const SoundParams& params = {},
                            JingleMode mode = JingleMode::Pause) = 0;
    // Джингл ещё звучит в потоке звука. Без устройства — false сразу. Логика игры (ожидание конца джингла) смотрит не
    // сюда, а на gameplay::GameAudio — длину в шагах (M16c).
    [[nodiscard]] virtual bool jinglePlaying() const = 0;
    // Оборвать джингл (выход на титул, поражение): затихает за fadeSeconds, музыка — как после его конца. Джингла нет —
    // ничего.
    virtual void stopJingle(float fadeSeconds = 0.5f) = 0;

    // pitch — 1 обычная высота; 1.2 — выше и быстрее. pan — −1…1.
    virtual void playSound(const std::string& path, float volume = 1.0f, float pitch = 1.0f, float pan = 0.0f,
                           SoundBus bus = SoundBus::World) = 0;
    // Источник звука на карте (M15b, позиционный звук): зацикленный звук мира (петля — из метаданных), громкость и
    // панорама меняются каждый кадр — их считает логика (gameplay::SoundSources). Громкость меняется плавно, без
    // щелчков. Источников сразу — не больше kMaxEmitters. Возвращает номер источника; 0 — не начался (нет файла или
    // свободного места).
    [[nodiscard]] virtual int startEmitter(const std::string& path, const SoundParams& params,
                                           float fadeSeconds = 0.3f) = 0;
    virtual void moveEmitter(int id, float volume, float pan) = 0;
    virtual void stopEmitter(int id, float fadeSeconds = 0.3f) = 0;

    // Эффект на шине мира (M15c, решение 9 плана M15): пресет и доля 0–1, смена плавная — за seconds; доля 0 — эффект
    // затихает, звук шины идёт мимо. Звуки интерфейса и джинглы эффектов не слышат. Параметры передаются в поток
    // звука очередью (последняя цель важнее): узлы меняет только он.
    virtual void setEffect(EffectBus bus, const EffectPreset& preset, float share, float seconds = 0.5f) = 0;
    [[nodiscard]] virtual EffectState effect(EffectBus bus) const = 0;

    // Остановить все звуки мира и интерфейса (команда «Остановить звуки»): музыка, фон и джингл звучат дальше.
    virtual void stopSounds() = 0;
    // Сколько звуков сейчас звучит (для отладки и тестов).
    [[nodiscard]] virtual int activeSounds() const = 0;
    [[nodiscard]] virtual AudioStats stats() const = 0;

    virtual void setVolume(Bus bus, float volume) = 0;
    [[nodiscard]] virtual float volume(Bus bus) const = 0;

    // Приложение ушло в фон и вернулось (Android): звук замолкает и продолжается с того же места.
    // Можно звать из наблюдателя событий SDL (SDL_AddEventWatch): на Android главный поток
    // блокируется сразу после постановки события ухода в фон в очередь, и до цикла событий оно
    // доходит только после возврата.
    virtual void pause() = 0;
    virtual void resume() = 0;
    [[nodiscard]] virtual bool paused() const = 0;

    // Раз в кадр: убрать закончившиеся звуки и затихшую музыку, по концу джингла — вернуть музыку и фон.
    virtual void update() = 0;

    // AudioConfig::offline: досчитать следующие out.size() / 2 отсчётов стерео (как поток звука). Без него — 0.
    virtual std::size_t render(std::span<float> out) = 0;

    // Файлы звуков — из реестра ресурсов (тип "sound", registerSoundResource): звук читается один раз и ждёт там,
    // пока его не выгрузят; изменённый на диске перечитывается (горячая перезагрузка). nullptr — свой кэш файлов
    // (тесты). Реестр должен жить, пока он задан.
    virtual void setResources(core::Resources* resources) = 0;

    // Метаданные звуков (M15b): петля и громкость по умолчанию. nullptr — петля весь файл, громкость 1.
    virtual void setTuningProvider(SoundTuningProvider provider) = 0;

    // SoundFont мелодий MIDI (M15d, audio/midi.hpp): путь файла .sf2 (как у звуков). Читается при первой мелодии MIDI;
    // тот же путь не перечитывается (изменённый файл — после forgetFiles()). Пусто — MIDI не звучит: при первой
    // мелодии — предупреждение в лог. Музыка, фон, джинглы и звуки могут быть файлами MIDI (петля — с метки CC111
    // или из метаданных, в тиках).
    virtual void setSoundFont(const std::string& path) = 0;

    // Корень проекта (data::ProjectPaths::resolve добавляет его к путям): события шины (MusicChanged, JingleEnded) и
    // лог дают пути без него — от корня проекта, как в данных.
    virtual void setProjectRoot(std::string root) = 0;

    // Забыть прочитанные файлы и метаданные: следующий звук читается с диска (горячая перезагрузка плейтеста,
    // решение 4 плана M6e; метаданные — M15b). С реестром — только предупреждения о непрочитанных: изменённые файлы
    // перечитывает реестр (Resources::reloadChanged). Звучащее доигрывает.
    virtual void forgetFiles() = 0;
};

} // namespace rccfrg::audio
