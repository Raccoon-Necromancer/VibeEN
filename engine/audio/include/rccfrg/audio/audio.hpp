#pragma once

#include <memory>
#include <string>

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
};

} // namespace rccfrg::audio
