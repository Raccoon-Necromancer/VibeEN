#pragma once

// Виртуальная файловая система ядра (шаг M12b, решение 3 плана M12): пути вида "схема://путь" одинаковы на всех
// платформах, откуда бы ни читались файлы.
//
//   project://data/maps/meadow.json — игра: папка проекта, архив собранной игры .rccpak или ресурсы APK;
//   user://settings.json            — папка данных пользователя: сохранения, настройки (у редактора — его папка);
//   engine://icons/menu.png         — файлы программы: шаблон проекта и значки редактора, копия демо у плеера.
//
// Схему монтируют в папку на диске (mountDirectory), в архив .rccpak (mountArchive) или в ресурсы APK
// (mountPackage, Android). Функции файлов (file.hpp) понимают и виртуальные пути, и обычные пути диска —
// абсолютные и относительные (аргументы командной строки, окна выбора файла).
//
// Путь внутри схемы — части через "/": без "\", без пустых частей ("a//b", "/a"), ".." не выше корня
// ("a/../b" — это "b", "../b" — ошибка); "." пропускается; "/" на конце — папка. Регистр букв в архиве и APK
// точный; в папке — как у файловой системы (на Windows регистр не различается — о ссылках в другом регистре
// говорит проверка проекта, M6d).
//
// Монтирование и чтение потокобезопасны: поток, который начал читать из архива, дочитает его, даже если схему
// тем временем перемонтировали.

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::core {

class PakArchive;

// Схемы движка.
inline constexpr std::string_view kProjectScheme = "project";
inline constexpr std::string_view kUserScheme = "user";
inline constexpr std::string_view kEngineScheme = "engine";

enum class MountKind : unsigned char {
    Directory, // папка на диске: чтение и запись
    Archive, // архив .rccpak: только чтение
    Package, // ресурсы APK (Android): только чтение, списка файлов нет
};

struct MountInfo {
    MountKind kind = MountKind::Directory;
    std::string source; // папка (с "/" на конце), файл архива или папка внутри APK
};

// Имя схемы: строчные латинские буквы и цифры, от 2 до 16 символов, первая — буква ("C:" диска Windows — не схема).
[[nodiscard]] bool validSchemeName(std::string_view scheme) noexcept;

// Смонтировать схему в папку (путь диска; "/" на конце не обязателен). Схема монтируется заново, прежнее место
// забывается. false — имя схемы не подходит.
bool mountDirectory(std::string_view scheme, std::string_view directory);
// Смонтировать схему в архив .rccpak. false — имя схемы не подходит или архив не открылся (причина — в error).
bool mountArchive(std::string_view scheme, const std::string& archivePath, std::string& error);
// Смонтировать схему в ресурсы APK: относительные пути SDL читает из APK (prefix — папка внутри, "" — корень).
// На компьютере — то же, что папка prefix относительно рабочей папки, но только для чтения.
bool mountPackage(std::string_view scheme, std::string_view prefix);
void unmount(std::string_view scheme);
// Снять все схемы (тесты, выход из программы).
void unmountAll();
// Куда смонтирована схема; nullopt — не смонтирована.
[[nodiscard]] std::optional<MountInfo> mountInfo(std::string_view scheme);

// Путь начинается с "схема://" (схема — validSchemeName). Монтирована ли она — не проверяется.
[[nodiscard]] bool isVirtualPath(std::string_view path) noexcept;

struct VirtualPath {
    std::string scheme;
    std::string relative; // без "схема://", нормализованный ("a/./b/../c" → "a/c"); "" — корень схемы
    bool directory = false; // путь кончался на "/"
};

// Разобрать виртуальный путь и проверить его; nullopt — не виртуальный путь или путь не подходит (причина —
// в error, если задан).
[[nodiscard]] std::optional<VirtualPath> parseVirtualPath(std::string_view path, std::string* error = nullptr);

// Путь на диске: виртуальный путь схемы, смонтированной в папку, → путь в этой папке; обычный путь — как есть.
// Пусто — схема не смонтирована, смонтирована в архив или APK, или путь не подходит. Для «Открыть папку», окон
// системы и других программ (плейтест, сборка).
[[nodiscard]] std::string realPath(std::string_view path);

// "a/b" + "c.json" → "a/b/c.json" ("/" между ними — один); подходит и для "project://" + "data/…".
[[nodiscard]] std::string joinPath(std::string_view base, std::string_view name);

// Папка пути: "a/b/c.json" → "a/b", "project://data/x.json" → "project://data", "c.json" → "". У файла в корне
// схемы — корень схемы: "project://game.rccfrg" → "project://". Отрезать по последней «/» нельзя: "project:/" —
// не виртуальный путь, а папка «project:» в текущей (на Windows — ошибка имени).
[[nodiscard]] std::string parentPath(std::string_view path);

namespace detail {

// Куда ведёт путь (для file.cpp и async.cpp).
struct ResolvedPath {
    enum class Kind : unsigned char {
        Plain, // обычный путь — path как есть
        Disk, // схема в папке — path на диске
        Package, // схема в APK — path относительный, его читает SDL
        Archive, // схема в архиве — entry в archive (nullptr — файла нет), path — путь внутри архива
        Error, // путь не подходит или схема не смонтирована — текст в error
    };
    Kind kind = Kind::Plain;
    std::string path;
    std::shared_ptr<const PakArchive> archive;
    std::string error;
    bool directory = false; // виртуальный путь кончался на "/"
};

[[nodiscard]] ResolvedPath resolvePath(std::string_view path);

} // namespace detail

} // namespace rccfrg::core
