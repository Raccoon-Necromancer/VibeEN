#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rccfrg::core {
class Resources;
}

namespace rccfrg::audio {

// Шины громкости: общая и её две ветви — музыка и звуки.
enum class Bus { Master, Music, Sound };

struct AudioConfig {
    // false — без устройства вывода (тесты): всё работает, но ничего не слышно.
    bool device = true;
};

// Звук игры (docs/architecture/07-audio.md): miniaudio (WASAPI, PulseAudio/ALSA, AAudio/OpenSL ES),
// Ogg Vorbis через stb_vorbis. Файлы читаются через core::readFile (на Android — из APK)
// и декодируются из памяти.
//
// Музыка — один трек: новый плавно сменяет старый, тот же трек не перезапускается.
// Звуки — сколько угодно одновременно, закончившиеся убираются в update().
//
// Если устройства вывода нет (CI, сервер), система работает молча: вызовы ничего не делают,
// причина один раз пишется в лог.
// Музыка и место в ней (секунды от начала трека) — для возврата после боя.
struct MusicState {
    std::string path;
    float volume = 1.0f;
    double seconds = 0.0;
};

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

    // path — путь к файлу (как для core::readFile). Пустой путь — то же, что stopMusic().
    virtual void playMusic(const std::string& path, float volume = 1.0f, float fadeSeconds = 1.0f) = 0;
    virtual void stopMusic(float fadeSeconds = 1.0f) = 0;
    // Путь текущей музыки (пусто — тишина).
    [[nodiscard]] virtual const std::string& currentMusic() const = 0;
    // Сыграть один раз, без зацикливания (фанфары): по окончании — тишина, currentMusic() пусто.
    // Тот же трек начинается заново.
    virtual void playMusicOnce(const std::string& path, float volume = 1.0f, float fadeSeconds = 0.0f) = 0;
    // Текущая музыка и место в ней — запомнить перед боем и продолжить после (resumeMusic).
    [[nodiscard]] virtual MusicState musicState() const = 0;
    // Продолжить музыку с места state.seconds с плавным нарастанием. Если этот трек уже играет —
    // он не перезапускается. Пустой путь — тишина.
    virtual void resumeMusic(const MusicState& state, float fadeSeconds = 1.0f) = 0;

    // pitch — 1 обычная высота; 1.2 — выше и быстрее.
    virtual void playSound(const std::string& path, float volume = 1.0f, float pitch = 1.0f) = 0;
    // Сколько звуков сейчас звучит (для отладки и тестов).
    [[nodiscard]] virtual int activeSounds() const = 0;

    virtual void setVolume(Bus bus, float volume) = 0;
    [[nodiscard]] virtual float volume(Bus bus) const = 0;

    // Приложение ушло в фон и вернулось (Android): звук замолкает и продолжается с того же места.
    // Можно звать из наблюдателя событий SDL (SDL_AddEventWatch): на Android главный поток
    // блокируется сразу после постановки события ухода в фон в очередь, и до цикла событий оно
    // доходит только после возврата.
    virtual void pause() = 0;
    virtual void resume() = 0;
    [[nodiscard]] virtual bool paused() const = 0;

    // Раз в кадр: убрать закончившиеся звуки и затихшую музыку.
    virtual void update() = 0;

    // Файлы звуков — из реестра ресурсов (тип "sound", registerSoundResource): звук читается один раз и ждёт там,
    // пока его не выгрузят; изменённый на диске перечитывается (горячая перезагрузка). nullptr — свой кэш файлов
    // (тесты). Реестр должен жить, пока он задан.
    virtual void setResources(core::Resources* resources) = 0;

    // Забыть прочитанные файлы: следующий звук читается с диска (горячая перезагрузка плейтеста,
    // решение 4 плана M6e). С реестром — только предупреждения о непрочитанных: изменённые файлы перечитывает
    // реестр (Resources::reloadChanged). Звучащее доигрывает.
    virtual void forgetFiles() = 0;
};

} // namespace rccfrg::audio
