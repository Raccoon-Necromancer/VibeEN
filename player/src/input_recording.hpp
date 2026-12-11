#pragma once

// Запись и воспроизведение ввода в плеере (M16c, решения 6–8 плана M16; формат — gameplay/input_record.hpp).
//
// Запись начинается со старта игры — новой игры, загрузки или снимка «с этого места» (PlayerFlow зовёт started в
// сборке сцены, на шаге, где новая карта встаёт на место). Шаг записи — шаг игры плеера (без ожидания загрузки и
// снимка мира) от этого старта. Главный цикл зовёт beforeStep перед обновлением сцен и afterStep после каждого шага
// игры: запись берёт ввод шага (input::StepInput, снятый до обновления), окно, отметки предела времени плагинов и
// раз в секунду — контрольный хеш состояния.
//
// Воспроизведение (--replay) ставит ввод шага из записи после опроса устройств (ввод с устройств логика не видит),
// первый старт — сразу при запуске (PlayerFlow::replayStart), следующие — когда их запросит сама игра (титул, меню),
// данные старта (снимок загрузки, генератор плагинов) — из записи. Хеш, который разошёлся с записанным, — строка
// лога с шагом и частью состояния; воспроизведение идёт до конца записи.

#include <rccfrg/core/jobs.hpp>
#include <rccfrg/data/save_file.hpp>
#include <rccfrg/gameplay/input_record.hpp>
#include <rccfrg/gameplay/save_game.hpp>
#include <rccfrg/input/input.hpp>
#include <rccfrg/script/script_engine.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace rccfrg::player {

class InputRecording {
public:
    // Старт игры — от PlayerFlow, в сборке сцены.
    struct Start {
        bool newGame = true;
        bool fade = true; // перед стартом экран гас (сцены на шаге старта не обновляются)
        int slot = -1; // слот загрузки; -1 — новая игра или снимок «с этого места»
        std::vector<std::uint8_t> save; // снимок загрузки (без миниатюры); пусто — новая игра
    };
    // Запуск — для заголовка записи.
    struct Session {
        std::string project; // ID проекта
        gameplay::RecordNewGame newGame;
        bool virtualPad = false;
        bool screenKeyboard = false;
        bool debugPanel = true;
        bool recordingExport = false;
    };

    InputRecording(script::ScriptEngine& scripts, Session session);
    ~InputRecording();
    InputRecording(const InputRecording&) = delete;
    InputRecording& operator=(const InputRecording&) = delete;

    // --- Запись ---------------------------------------------------------------------------------------------------

    // Писать с ближайшего старта игры. path — файл (пишется раз в 10 секунд, при выходе и в конце записи); пусто —
    // только в памяти (F3 «Сохранить запись»). previous — куда перед первой записью уходит прежний файл path (записи
    // двух последних запусков собранной игры); пусто — прежний файл просто заменяется. Идущая запись заканчивается.
    void arm(std::string path, std::string previous = {});
    // Файлы данных игры для хеша в заголовке (gameplay::dataHashFiles — в главном потоке); хеш считается в фоне.
    void hashData(std::vector<gameplay::HashedFile> files);
    // Запись ждёт старта или идёт.
    [[nodiscard]] bool armed() const noexcept { return m_mode == Mode::Record; }
    // Запись идёт: старт был.
    [[nodiscard]] bool recording() const noexcept { return m_mode == Mode::Record && m_started; }
    // Шагов записано.
    [[nodiscard]] std::uint64_t steps() const noexcept { return m_record.header.steps; }
    [[nodiscard]] const std::string& path() const noexcept { return m_path; }
    // Закончить запись (горячая перезагрузка, выход): файл (если задан) пишется, дальше запись не идёт. reason — в лог.
    void finish(const char* reason);
    // Запись до этого шага — файл .rccrec; пусто — записи нет (старта не было).
    [[nodiscard]] std::vector<std::uint8_t> encode();
    // Записать её копию в path (F3 «Сохранить запись»). false — записи нет или файл не записался (причина в логе).
    bool saveCopy(const std::string& path);

    // --- Воспроизведение ------------------------------------------------------------------------------------------

    // Прочитать запись (до окна: его размер — из записи). Ошибка — текст.
    [[nodiscard]] static data::LoadResult<gameplay::InputRecord> readReplay(const std::string& path);
    // Папка сохранений воспроизведения: настройки игрока из записи и заголовки слотов на начало записи (прежние файлы
    // папки удаляются). false — папка не записалась.
    static bool writeReplaySaves(const gameplay::InputRecord& record, const std::string& directory);
    // Воспроизводить запись. check — --replay-check (расхождение — код возврата 1). Несовпадения версии, платформы и
    // проекта — предупреждения в логе.
    void startReplay(gameplay::InputRecord record, bool check);
    // Воспроизведение идёт (ещё не дошло до конца записи).
    [[nodiscard]] bool replaying() const noexcept { return m_mode == Mode::Replay && !m_replayDone; }
    [[nodiscard]] bool replayCheck() const noexcept { return m_check; }
    // Воспроизведение дошло до конца записи.
    [[nodiscard]] bool replayDone() const noexcept { return m_mode == Mode::Replay && m_replayDone; }
    [[nodiscard]] int divergences() const noexcept { return m_divergences; }
    [[nodiscard]] const gameplay::InputRecord& record() const noexcept { return m_record; }
    // Снимок следующего старта записи для загрузки слота slot; nullopt — в записи его нет (расхождение — в логе).
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> replayLoad(int slot);

    // --- Шаги (главный цикл) --------------------------------------------------------------------------------------

    // Перед обновлением сцен. logicStep — номер шага игры плеера (с запуска). Воспроизведение ставит ввод шага.
    void beforeStep(std::uint64_t logicStep, input::Input& input);
    // Окно шага при воспроизведении (из записи); nullopt — не воспроизведение.
    [[nodiscard]] std::optional<gameplay::RecordWindow> replayWindow() const;
    // На этом шаге нужен контрольный хеш (раз в kRecordHashInterval шагов записи).
    [[nodiscard]] bool hashDue() const noexcept;
    // После шага игры (не ожидания). step — ввод шага, снятый до обновления сцен; hash — если hashDue().
    void afterStep(const input::StepInput& step, const gameplay::RecordWindow& window, const gameplay::StateHash* hash);

    // --- Старты (PlayerFlow, в сборке сцены) ----------------------------------------------------------------------

    // Игра началась на этом шаге. Запись: первый старт начинает её (настройки и слоты — в заголовок); воспроизведение:
    // старт сверяется с записью, генератор плагинов — из неё.
    void started(Start start, const data::Settings& settings, const gameplay::SaveStore& saves);

private:
    enum class Mode { Off, Record, Replay };

    [[nodiscard]] std::uint64_t recordStep() const noexcept;
    void diverged(const std::string& what);
    // Записать файл в фоне (раз в 10 секунд) или сразу (конец записи).
    void flush(bool now);
    void finishReplay();

    script::ScriptEngine& m_scripts;
    Session m_session;
    Mode m_mode = Mode::Off;
    gameplay::InputRecord m_record;
    std::string m_path;
    std::string m_previous; // куда уходит прежний файл (до первой записи)
    bool m_started = false;
    std::uint64_t m_base = 0; // шаг игры плеера первого старта
    std::uint64_t m_logicStep = 0;
    std::uint64_t m_limitHits = 0;

    // Запись.
    std::optional<input::StepInput> m_lastInput;
    std::optional<gameplay::RecordWindow> m_lastWindow;
    core::TaskHandle m_flushTask; // запись файла в фоне
    std::shared_ptr<std::string> m_dataHash; // пишет задача хеша
    core::TaskHandle m_hashTask;

    // Воспроизведение.
    bool m_check = false;
    bool m_replayDone = false;
    int m_divergences = 0;
    std::uint64_t m_firstDivergence = 0;
    std::string m_firstDivergencePart;
    std::size_t m_inputIndex = 0;
    std::size_t m_windowIndex = 0;
    std::size_t m_hashIndex = 0;
    std::size_t m_limitIndex = 0;
    std::size_t m_nextStart = 0;
    bool m_dataChecked = false;
};

} // namespace rccfrg::player
