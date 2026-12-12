#include <rccfrg/editor/assets.hpp>

#include <rccfrg/core/message.hpp>

#include <rccfrg/audio/decode.hpp>
#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/core/vfs.hpp>
#include <rccfrg/data/sound_meta.hpp>
#include <rccfrg/editor/json_utils.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <system_error>
#include <utility>

namespace rccfrg::editor {

namespace {

namespace fs = std::filesystem;

// Пути UTF-8 и виртуальные (project://…, шаг M12b) — через core::fsPath.
using core::fsPath;

std::string utf8(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
}

char lower(char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string lowerAscii(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), lower);
    return out;
}

bool equalIgnoringCase(std::string_view a, std::string_view b) {
    return a.size() == b.size() && lowerAscii(a) == lowerAscii(b);
}

std::string extensionOf(std::string_view path) {
    const std::size_t slash = path.rfind('/');
    const std::size_t dot = path.rfind('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) {
        return {};
    }
    return lowerAscii(path.substr(dot + 1));
}

std::string parentOf(std::string_view path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash));
}

// Скрытый путь: часть начинается с точки; *.bak и *.tmp — служебные копии.
bool hiddenOrJunk(std::string_view path) {
    if (path.ends_with(".bak") || path.ends_with(".tmp")) {
        return true;
    }
    std::size_t start = 0;
    while (start < path.size()) {
        if (path[start] == '.') {
            return true;
        }
        const std::size_t slash = path.find('/', start);
        if (slash == std::string_view::npos) {
            break;
        }
        start = slash + 1;
    }
    return false;
}

// Кириллица → латиница (строчные), по таблице для имён файлов.
constexpr std::array<std::string_view, 32> kCyrillic = {"a",  "b",  "v",  "g",    "d", "e", "zh", "z", "i",  "y", "k",
                                                        "l",  "m",  "n",  "o",    "p", "r", "s",  "t", "u",  "f", "kh",
                                                        "ts", "ch", "sh", "shch", "",  "y", "",   "e", "yu", "ya"};

std::string_view transliterate(char32_t c) {
    if (c >= U'А' && c <= U'Я') {
        return kCyrillic[c - U'А'];
    }
    if (c >= U'а' && c <= U'я') {
        return kCyrillic[c - U'а'];
    }
    switch (c) {
    case U'Ё':
    case U'ё':
        return "yo";
    case U'Є':
    case U'є':
        return "ye";
    case U'І':
    case U'і':
        return "i";
    case U'Ї':
    case U'ї':
        return "yi";
    case U'Ґ':
    case U'ґ':
        return "g";
    default:
        return {};
    }
}

// Следующий символ UTF-8 (неверная последовательность — один байт как U+FFFD).
char32_t nextCodePoint(std::string_view text, std::size_t& i) {
    const auto byte = static_cast<unsigned char>(text[i]);
    int length = byte < 0x80 ? 1 : (byte >> 5) == 0x6 ? 2 : (byte >> 4) == 0xe ? 3 : (byte >> 3) == 0x1e ? 4 : 0;
    if (length == 0 || i + static_cast<std::size_t>(length) > text.size()) {
        ++i;
        return U'�';
    }
    char32_t c = length == 1 ? byte : byte & (0x7f >> length);
    for (int k = 1; k < length; ++k) {
        c = (c << 6) | (static_cast<unsigned char>(text[i + static_cast<std::size_t>(k)]) & 0x3f);
    }
    i += static_cast<std::size_t>(length);
    return c;
}

// Часть имени: латиница, цифры, «_», «-», «.»; остальное — «-» (без повторов и по краям).
std::string sanitize(std::string_view text, bool allowDots) {
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        const char32_t c = nextCodePoint(text, i);
        if ((c >= U'a' && c <= U'z') || (c >= U'0' && c <= U'9') || c == U'_' || (allowDots && c == U'.')) {
            out += static_cast<char>(c);
        } else if (c >= U'A' && c <= U'Z') {
            out += static_cast<char>(c - U'A' + U'a');
        } else if (const std::string_view latin = transliterate(c); !latin.empty()) {
            out += latin;
        } else if (c == U'ъ' || c == U'ь' || c == U'Ъ' || c == U'Ь') {
            // твёрдый и мягкий знак не пишутся
        } else if (!out.empty() && out.back() != '-') {
            out += '-';
        }
    }
    while (!out.empty() && (out.back() == '-' || out.back() == '.')) {
        out.pop_back();
    }
    const std::size_t first = out.find_first_not_of("-.");
    return first == std::string::npos ? std::string() : out.substr(first);
}

bool sameContent(const std::string& a, const std::string& b) {
    std::error_code ec;
    if (fs::file_size(fsPath(a), ec) != fs::file_size(fsPath(b), ec) || ec) {
        return false;
    }
    return core::readFile(a) == core::readFile(b);
}

// --- таблицы LICENSES.md

enum class Column { File, Title, Author, Source, License, Changes, Other };

Column columnOf(std::string_view header) {
    const std::string name = lowerAscii(header);
    if (header == "Файл" || name == "file" || name == "path") {
        return Column::File;
    }
    if (header == "Название" || name == "title" || name == "name") {
        return Column::Title;
    }
    if (header == "Автор" || name == "author") {
        return Column::Author;
    }
    if (header == "Источник" || name == "source") {
        return Column::Source;
    }
    if (header == "Лицензия" || name == "license") {
        return Column::License;
    }
    if (header == "Что изменено" || name == "changes" || name == "modified") {
        return Column::Changes;
    }
    return Column::Other;
}

std::string trim(std::string_view text) {
    const std::size_t first = text.find_first_not_of(" \t");
    if (first == std::string_view::npos) {
        return {};
    }
    return std::string(text.substr(first, text.find_last_not_of(" \t") - first + 1));
}

// Ячейки строки таблицы (без внешних «|»); не строка таблицы — пусто.
std::vector<std::string> cellsOf(std::string_view line) {
    const std::string text = trim(line);
    if (text.size() < 2 || text.front() != '|') {
        return {};
    }
    std::vector<std::string> cells;
    std::string cell;
    bool code = false;
    for (std::size_t i = 1; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '`') {
            code = !code;
        }
        if (c == '|' && !code && text[i - 1] != '\\') {
            cells.push_back(trim(cell));
            cell.clear();
        } else {
            cell.push_back(c);
        }
    }
    if (!trim(cell).empty()) {
        cells.push_back(trim(cell));
    }
    return cells;
}

// `пути` в тексте ячейки.
std::vector<std::string> pathsIn(std::string_view cell) {
    std::vector<std::string> paths;
    std::size_t at = 0;
    while (true) {
        const std::size_t open = cell.find('`', at);
        if (open == std::string_view::npos) {
            break;
        }
        const std::size_t close = cell.find('`', open + 1);
        if (close == std::string_view::npos) {
            break;
        }
        paths.push_back(trim(cell.substr(open + 1, close - open - 1)));
        at = close + 1;
    }
    return paths;
}

// Путь таблицы (от assets/ или от корня) указывает на файл path (от корня).
bool sameLicensePath(std::string_view written, std::string_view path) {
    return written == path || (path.starts_with(kAssetsDir) && written == path.substr(kAssetsDir.size()));
}

// Путь для таблицы: от assets/, если файл там.
std::string licensePathOf(std::string_view path) {
    return path.starts_with(kAssetsDir) ? std::string(path.substr(kAssetsDir.size())) : std::string(path);
}

std::string escapeCell(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (c == '|') {
            out += "\\|";
        } else if (c == '\n' || c == '\r') {
            out += ' ';
        } else {
            out += c;
        }
    }
    return trim(out);
}

struct Line {
    std::string text; // без перевода строки
    bool cr = false; // строка кончалась \r\n
};

std::vector<Line> splitLines(std::string_view markdown) {
    std::vector<Line> lines;
    std::size_t start = 0;
    while (start < markdown.size()) {
        const std::size_t end = markdown.find('\n', start);
        std::string_view line =
            markdown.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        Line out;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
            out.cr = true;
        }
        out.text = std::string(line);
        lines.push_back(std::move(out));
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }
    return lines;
}

std::string joinLines(const std::vector<Line>& lines, bool finalNewline) {
    std::string out;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        out += lines[i].text;
        if (i + 1 < lines.size() || finalNewline) {
            out += lines[i].cr ? "\r\n" : "\n";
        }
    }
    return out;
}

struct Table {
    std::vector<Column> columns;
    std::size_t header = 0; // строка заголовка
    std::vector<std::size_t> rows; // строки с путями
    bool hasLicense = false;
};

std::vector<Table> tablesOf(const std::vector<Line>& lines) {
    std::vector<Table> tables;
    bool inTable = false;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::vector<std::string> cells = cellsOf(lines[i].text);
        if (cells.empty()) {
            inTable = false;
            continue;
        }
        if (!inTable) {
            inTable = true;
            Table table;
            table.header = i;
            for (const std::string& cell : cells) {
                table.columns.push_back(columnOf(cell));
                table.hasLicense = table.hasLicense || table.columns.back() == Column::License;
            }
            tables.push_back(std::move(table));
            continue;
        }
        if (cells.front().find_first_not_of("-: ") == std::string::npos) {
            continue; // разделитель заголовка
        }
        if (!pathsIn(cells.front()).empty()) {
            tables.back().rows.push_back(i);
        }
    }
    return tables;
}

std::string cellOf(const LicenseEntry& entry, Column column) {
    switch (column) {
    case Column::File:
        return "`" + entry.file + "`";
    case Column::Title:
        return escapeCell(entry.title);
    case Column::Author:
        return escapeCell(entry.author);
    case Column::Source:
        return escapeCell(entry.source);
    case Column::License:
        return escapeCell(entry.license);
    case Column::Changes:
        return escapeCell(entry.changes);
    case Column::Other:
        return {};
    }
    return {};
}

std::string rowOf(const Table& table, const LicenseEntry& entry, const std::vector<std::string>& previous) {
    std::string row = "|";
    for (std::size_t i = 0; i < table.columns.size(); ++i) {
        std::string cell = i == 0 ? "`" + entry.file + "`" : cellOf(entry, table.columns[i]);
        if (table.columns[i] == Column::Other && i < previous.size()) {
            cell = previous[i];
        }
        row += " " + cell + " |";
    }
    return row;
}

struct Found {
    std::size_t table = 0;
    std::size_t line = 0;
    std::vector<std::string> cells;
    std::vector<std::string> paths; // пути первой ячейки
};

std::optional<Found> findRow(const std::vector<Line>& lines, const std::vector<Table>& tables, std::string_view path) {
    for (std::size_t t = 0; t < tables.size(); ++t) {
        for (const std::size_t line : tables[t].rows) {
            std::vector<std::string> cells = cellsOf(lines[line].text);
            std::vector<std::string> paths = pathsIn(cells.front());
            if (std::any_of(paths.begin(), paths.end(),
                            [&](const std::string& p) { return sameLicensePath(p, path); })) {
                return Found{t, line, std::move(cells), std::move(paths)};
            }
        }
    }
    return std::nullopt;
}

// Убрать путь path из строки с несколькими путями: первая ячейка — остальные пути через запятую.
std::string withoutPath(const Found& found, std::string_view path) {
    std::string first;
    for (const std::string& p : found.paths) {
        if (!sameLicensePath(p, path)) {
            first += (first.empty() ? "`" : ", `") + p + "`";
        }
    }
    std::string row = "| " + first + " |";
    for (std::size_t i = 1; i < found.cells.size(); ++i) {
        row += " " + found.cells[i] + " |";
    }
    return row;
}

const std::string_view kMetaOrder[] = {"format", "version", "frame", "anchor", "directions", "clips"};
const std::string_view kClipOrder[] = {"frames", "frameTime", "loop", "events"};

} // namespace

AssetType assetTypeOf(std::string_view path) noexcept {
    const std::string extension = extensionOf(path);
    if (extension == "png" || extension == "jpg" || extension == "jpeg") {
        return AssetType::Image;
    }
    // AAC (M15e) — звук, который игра не играет: в «Ресурсах» у него «Перевести в Ogg».
    if (extension == "ogg" || extension == "wav" || extension == "mp3" || extension == "flac" || extension == "mid" ||
        extension == "midi" || extension == "m4a" || extension == "aac") {
        return AssetType::Audio;
    }
    if (extension == "sf2") {
        return AssetType::SoundFont;
    }
    if (extension == "ttf" || extension == "otf") {
        return AssetType::Font;
    }
    if (extension == "json") {
        return AssetType::Json;
    }
    if (extension == "md" || extension == "txt") {
        return AssetType::Text;
    }
    return AssetType::Other;
}

std::vector<std::string> listAssets(const EditorProject& project) {
    std::vector<std::string> assets;
    for (const std::string& file : core::listFiles(project.paths().resolve(kAssetsDir))) {
        if (!hiddenOrJunk(file)) {
            assets.push_back(std::string(kAssetsDir) + file);
        }
    }
    std::sort(assets.begin(), assets.end());
    return assets;
}

std::vector<std::string> listFolderFiles(const EditorProject& project, const std::string& folder,
                                         std::span<const std::string_view> extensions, bool recursive) {
    std::vector<std::string> files;
    const fs::path root = fsPath(project.paths().resolve(folder));
    const auto consider = [&](const fs::directory_entry& entry) {
        const std::string name = lowerAscii(utf8(entry.path().filename()));
        const bool wanted = std::any_of(extensions.begin(), extensions.end(),
                                        [&](std::string_view extension) { return name.ends_with(extension); });
        std::error_code status;
        if (wanted && entry.is_regular_file(status)) {
            // Путь — по месту файла в папке, без раскрытия ссылок (fs::relative раскрывает их: ссылка на файл
            // вне проекта давала путь с «..», который проект не принимает, а ссылка на файл той же папки —
            // повтор того файла).
            files.push_back(folder + "/" + utf8(entry.path().lexically_relative(root)));
        }
    };
    std::error_code ec;
    if (recursive) {
        for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            consider(*it);
        }
    } else {
        for (auto it = fs::directory_iterator(root, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            consider(*it);
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

std::vector<gameplay::AssetRef> projectAssetRefs(EditorProject& project) {
    return gameplay::collectAssetRefs(project.game(), project.files(), project.projectFileName());
}

std::vector<gameplay::AssetRef> assetUses(const std::vector<gameplay::AssetRef>& refs, std::string_view path) {
    std::vector<gameplay::AssetRef> uses;
    const std::string sheet = sheetNameOf(path);
    const std::string png = sheet.empty() ? std::string() : std::string(kCharactersDir) + sheet + ".png";
    const std::string meta = sheet.empty() ? std::string() : sheetMetaPath(sheet);
    std::set<std::pair<std::string, std::string>> seen; // у листа две ссылки на одно поле
    for (const gameplay::AssetRef& ref : refs) {
        const bool match = sheet.empty() ? ref.path == path : ref.path == png || ref.path == meta;
        if (match && seen.emplace(ref.file, ref.field).second) {
            uses.push_back(ref);
        }
    }
    return uses;
}

std::string importFileName(std::string_view name) {
    const std::size_t slash = name.find_last_of("/\\");
    if (slash != std::string_view::npos) {
        name = name.substr(slash + 1);
    }
    const std::size_t dot = name.rfind('.');
    std::string stem = sanitize(dot == std::string_view::npos || dot == 0 ? name : name.substr(0, dot), true);
    const std::string extension =
        dot == std::string_view::npos || dot == 0 ? std::string() : sanitize(name.substr(dot + 1), false);
    if (stem.empty()) {
        stem = "file";
    }
    return extension.empty() ? stem : stem + "." + extension;
}

namespace {

// Папка импорта (от корня, без «/» в конце) создана, имя файла name в ней — свободное или занятое таким же файлом
// (same). Ответ — имя файла в папке и флаг «такой же уже есть»; пусто — папку не создать (error).
std::pair<std::string, bool> importTarget(const EditorProject& project, std::string& dir, const std::string& name,
                                          const std::function<bool(const std::string&)>& same, std::string& error) {
    while (!dir.empty() && dir.back() == '/') {
        dir.pop_back();
    }
    const std::string fullDir = project.paths().resolve(dir);
    if (!core::createDirectories(fullDir)) {
        error = core::msg("editor.mkdirFailed", "{0}: не удалось создать папку", dir);
        return {};
    }
    const std::size_t dot = name.rfind('.');
    const std::string stem = dot == std::string::npos ? name : name.substr(0, dot);
    const std::string extension = dot == std::string::npos ? std::string() : name.substr(dot);
    std::string target = name;
    for (int n = 2; core::fileExists(fullDir + "/" + target); ++n) {
        if (same(fullDir + "/" + target)) {
            return {target, true};
        }
        target = stem + "-" + std::to_string(n) + extension;
    }
    return {target, false};
}

} // namespace

std::string importAsset(const EditorProject& project, const std::string& source, const std::string& folder,
                        std::string& error) {
    const fs::path from = fsPath(source);
    std::string dir = folder;
    const auto [target, existing] = importTarget(
        project, dir, importFileName(utf8(from.filename())),
        [&](const std::string& candidate) {
            std::error_code ec;
            return fs::equivalent(from, fsPath(candidate), ec) || sameContent(source, candidate);
        },
        error);
    if (target.empty()) {
        return {};
    }
    if (existing) {
        return dir + "/" + target; // такой же файл уже в проекте
    }
    std::error_code ec;
    fs::copy_file(from, fsPath(project.paths().resolve(dir) + "/" + target), ec);
    if (ec) {
        error = source + ": " + ec.message();
        return {};
    }
    RCCFRG_LOG_INFO("editor", "Файл добавлен в проект: %s/%s", dir.c_str(), target.c_str());
    return dir + "/" + target;
}

bool isAacFile(std::string_view path) noexcept {
    const std::string extension = extensionOf(path);
    return extension == "m4a" || extension == "aac";
}

std::string importConvertedSound(const EditorProject& project, std::string_view sourceName,
                                 std::span<const std::uint8_t> ogg, const std::string& folder, std::string& error) {
    std::string name = importFileName(sourceName);
    const std::size_t dot = name.rfind('.');
    name = (dot == std::string::npos ? name : name.substr(0, dot)) + ".ogg";
    std::string dir = folder;
    const auto [target, existing] = importTarget(
        project, dir, name,
        [&](const std::string& candidate) {
            const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(candidate);
            return bytes && std::equal(bytes->begin(), bytes->end(), ogg.begin(), ogg.end());
        },
        error);
    if (target.empty()) {
        return {};
    }
    if (!existing && !core::writeFileAtomic(project.paths().resolve(dir) + "/" + target, ogg)) {
        error = core::msg("editor.writeFailed", "{0}: не удалось записать файл", dir + "/" + target);
        return {};
    }
    RCCFRG_LOG_INFO("editor", "Звук %.*s переведён в Ogg Vorbis и добавлен в проект: %s/%s",
                    static_cast<int>(sourceName.size()), sourceName.data(), dir.c_str(), target.c_str());
    return dir + "/" + target;
}

std::string oggPathFor(std::string_view path) {
    const std::size_t slash = path.rfind('/');
    const std::size_t dot = path.rfind('.');
    const std::string_view stem = dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash + 1)
                                      ? path.substr(0, dot)
                                      : path;
    return std::string(stem) + ".ogg";
}

RenameResult convertAssetToOgg(EditorProject& project, History& history, const std::string& path,
                               std::span<const std::uint8_t> ogg, const std::string& label) {
    RenameResult result;
    const data::ProjectPaths& paths = project.paths();
    const std::string target = oggPathFor(path);
    if (target == path || !validAssetFilePath(path) || assetTypeOf(path) != AssetType::Audio) {
        result.error = core::msg("assets.notConvertible", "{0}: в Ogg переводится только звук из assets/", path);
        return result;
    }
    if (!core::fileExists(paths.resolve(path))) {
        result.error = core::msg("editor.noFile", "{0}: файла нет", path);
        return result;
    }
    if (project.unsaved(target) || core::fileExists(paths.resolve(target))) {
        result.error = core::msg("assets.fileExists", "{0}: такой файл уже есть", target);
        return result;
    }
    // Место в корзине (.trash/<путь>, занято — с номером): там ждёт новый Ogg и туда уходит исходный файл.
    const auto trashPlace = [&](const std::string& file) {
        const std::size_t slash = file.rfind('/');
        const std::size_t dot = file.find('.', slash == std::string::npos ? 0 : slash + 1);
        const std::string stem = dot == std::string::npos ? file : file.substr(0, dot);
        const std::string extension = dot == std::string::npos ? std::string() : file.substr(dot);
        std::string place = std::string(kTrashDir) + file;
        for (int n = 2; core::fileExists(paths.resolve(place)); ++n) {
            place = std::string(kTrashDir) + stem + "-" + std::to_string(n) + extension;
        }
        return place;
    };
    // Новый файл пишется в корзину и переносится на место шагом истории: отмена уносит его обратно в корзину.
    const std::string staged = trashPlace(target);
    const std::string stagedFull = paths.resolve(staged);
    if (!core::createDirectories(utf8(fsPath(stagedFull).parent_path())) || !core::writeFileAtomic(stagedFull, ogg)) {
        result.error = core::msg("editor.writeFailed", "{0}: не удалось записать файл", staged);
        return result;
    }

    project.refresh();
    const std::vector<gameplay::AssetRef> uses = assetUses(projectAssetRefs(project), path);
    Transaction edit(project, label, {});
    edit.setSaved();
    // Исходный файл: на место нового (строка LICENSES.md — тоже), оттуда — в корзину; затем новый — на место.
    const std::string trashed = trashPlace(path);
    for (FileMove move :
         {FileMove{path, target, true}, FileMove{target, trashed, false}, FileMove{staged, target, false}}) {
        std::string error;
        if (!moveProjectFile(project, move, error)) {
            edit.cancel();
            std::error_code ec;
            fs::remove(fsPath(stagedFull), ec);
            result.error = error;
            return result;
        }
        edit.addMove(std::move(move));
    }
    for (const gameplay::AssetRef& ref : uses) {
        const std::optional<JsonPointer> pointer = ref.field.empty() ? std::nullopt : pointerFromEnginePath(ref.field);
        const JsonDocument* document = project.document(ref.file);
        const JsonDocument* value = pointer && document != nullptr ? resolve(*document, *pointer) : nullptr;
        if (value == nullptr || !value->is_string() || value->get<std::string>() != path) {
            result.missed.push_back(ref);
            continue;
        }
        edit.touch(ref.file);
        if (JsonDocument* writable = project.edit(ref.file)) {
            if (JsonDocument* place = resolve(*writable, *pointer)) {
                *place = target;
                ++result.rewritten;
            }
        }
    }
    const std::vector<std::string> touched = edit.paths();
    edit.commit(history);
    std::string error;
    if (!project.saveFiles(touched, error)) {
        result.error = error;
        return result;
    }
    RCCFRG_LOG_INFO("editor", "Переведено в Ogg Vorbis: %s → %s (%zu байт), ссылок переписано %d, исходный файл — в %s",
                    path.c_str(), target.c_str(), ogg.size(), result.rewritten, trashed.c_str());
    result.ok = true;
    return result;
}

bool importLoopTags(const EditorProject& project, const std::string& path, std::string& error) {
    if (assetTypeOf(path) != AssetType::Audio) {
        return false;
    }
    const std::string metaPath = data::soundMetaPath(path);
    if (core::fileExists(project.paths().resolve(metaPath))) {
        return false; // метаданные уже есть — их не трогаем
    }
    const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(project.paths().resolve(path));
    if (!bytes) {
        return false;
    }
    const std::optional<audio::LoopPoints> loop = audio::readLoopTags(*bytes);
    if (!loop) {
        return false;
    }
    data::SoundMeta meta;
    meta.loop = data::SoundLoop{static_cast<std::int64_t>(loop->start), static_cast<std::int64_t>(loop->length)};
    const std::string text = data::writeJson(data::soundMetaDocument(meta), data::jsonStyleForPath(metaPath));
    if (!core::writeFileAtomic(project.paths().resolve(metaPath),
                               std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()))) {
        error = core::msg("editor.writeFailed", "{0}: не удалось записать файл", metaPath);
        return false;
    }
    RCCFRG_LOG_INFO("editor", "Петля из тегов файла %s: %llu–%llu — в %s", path.c_str(),
                    static_cast<unsigned long long>(loop->start),
                    static_cast<unsigned long long>(loop->start + loop->length), metaPath.c_str());
    return true;
}

bool validAssetFilePath(std::string_view path) noexcept {
    return path.starts_with(kAssetsDir) && path.size() > kAssetsDir.size() && gameplay::validAssetPath(path) &&
           !hiddenOrJunk(path);
}

RenameResult renameAsset(EditorProject& project, History& history, const std::string& from, const std::string& to,
                         const std::string& label) {
    RenameResult result;
    if (from == to) {
        result.ok = true;
        return result;
    }
    if (!validAssetFilePath(to)) {
        result.error = core::msg(
            "assets.badTarget",
            "«{0}» — неподходящий путь: нужен файл в assets/, через «/», без пробелов по краям частей и «..»", to);
        return result;
    }
    const data::ProjectPaths& paths = project.paths();
    if (!core::fileExists(paths.resolve(from))) {
        result.error = core::msg("editor.noFile", "{0}: файла нет", from);
        return result;
    }
    // Только регистр: цель «есть» и на Windows (тот же файл), а на Linux рядом может лежать другой файл
    // с таким именем — его переименование затёрло бы. Несохранённое содержимое цели в памяти (документ от
    // «Создать метаданные», байты, которые вернула отмена) — тоже занятое место: раньше смотрелся только диск,
    // и переименование молча заменяло это содержимое.
    const auto taken = [&](const std::string& source, const std::string& target) {
        if (project.unsaved(target)) {
            return true;
        }
        if (!core::fileExists(paths.resolve(target))) {
            return false;
        }
        if (!equalIgnoringCase(source, target)) {
            return true;
        }
        std::error_code ec;
        return !std::filesystem::equivalent(fsPath(paths.resolve(source)), fsPath(paths.resolve(target)), ec);
    };
    if (taken(from, to)) {
        result.error = core::msg("assets.fileExists", "{0}: такой файл уже есть", to);
        return result;
    }
    // Лист персонажа: картинка и метаданные — вместе, ссылки — по имени листа.
    const std::string oldSheet = sheetNameOf(from);
    const std::string newSheet = sheetNameOf(to);
    if (!oldSheet.empty() && (newSheet.empty() || from.ends_with(".png") != to.ends_with(".png"))) {
        result.error =
            core::msg("assets.sheetStays",
                      "лист персонажа остаётся листом: assets/characters/<имя>.png (метаданные — <имя>.meta.json)");
        return result;
    }
    std::vector<std::pair<std::string, std::string>> files{{from, to}};
    // Звук: метаданные (M15b) — вместе с ним.
    if (assetTypeOf(from) == AssetType::Audio) {
        const std::string oldMeta = data::soundMetaPath(from);
        const std::string newMeta = data::soundMetaPath(to);
        if (oldMeta != newMeta && (core::fileExists(paths.resolve(oldMeta)) || project.document(oldMeta) != nullptr)) {
            if (taken(oldMeta, newMeta)) {
                result.error = core::msg("assets.fileExists", "{0}: такой файл уже есть", newMeta);
                return result;
            }
            files.emplace_back(oldMeta, newMeta);
        }
    }
    if (!oldSheet.empty()) {
        const std::string oldPng = std::string(kCharactersDir) + oldSheet + ".png";
        const std::string newPng = std::string(kCharactersDir) + newSheet + ".png";
        files = {{oldPng, newPng}};
        if (core::fileExists(paths.resolve(sheetMetaPath(oldSheet))) ||
            project.document(sheetMetaPath(oldSheet)) != nullptr) {
            files.emplace_back(sheetMetaPath(oldSheet), sheetMetaPath(newSheet));
        }
        for (const auto& [source, target] : files) {
            if (taken(source, target)) {
                result.error = core::msg("assets.fileExists", "{0}: такой файл уже есть", target);
                return result;
            }
        }
    }

    // Ссылки — по данным, проверенным заново (номера записей в путях полей — как сейчас в документах).
    project.refresh();
    const std::vector<gameplay::AssetRef> uses = assetUses(projectAssetRefs(project), from);

    Transaction edit(project, label, {});
    // Шаг записывается на диск сразу (ниже) — его отмена и повтор тоже.
    edit.setSaved();
    // Файлы: JSON — документом (шаг истории), остальное — на диске (файловая операция шага). JSON с
    // ошибкой разбора — тоже файлом: документа у него нет, «до» шага было бы «файла нет», и шаг удалял
    // бы файл насовсем (и отмена — тоже). Только он: JSON, удалённый в редакторе (отменённое создание),
    // документа тоже не имеет, но переносить его на диске нельзя — он появился бы под новым именем.
    for (const auto& [source, target] : files) {
        // Запомненное в памяти неизменённым могло устареть: «файла нет» у метаданных листа, которые потом
        // добавили «Добавить файл» (память он не трогает), уводило их в путь документа — снимок «файла нет»
        // ничего не менял на диске, и метаданные оставались под старым именем. Так же у цели: документ файла,
        // удалённого вне редактора, становился «до» шага, и отмена (она сразу пишет на диск) возвращала этот
        // файл. Решает файл на диске; несохранённое (и удаление в памяти) остаётся — у цели это только удаление:
        // несохранённое содержимое цели отвергла проверка занятости (taken) выше.
        if (assetTypeOf(source) == AssetType::Json) {
            project.forgetClean(source);
            project.forgetClean(target);
        }
        if (assetTypeOf(source) == AssetType::Json && !project.broken(source)) {
            edit.touch(source);
            edit.touch(target);
            std::optional<JsonDocument> content = project.snapshot(source);
            project.setDocument(source, std::nullopt);
            project.setDocument(target, std::move(content));
            continue;
        }
        std::vector<FileMove> moves;
        if (equalIgnoringCase(source, target)) {
            // Только регистр букв: через временное имя (на Windows и macOS имена без учёта регистра).
            // LICENSES.md — на обоих переносах: строка файла идёт source → tmp → target (раньше второй
            // перенос искал в LICENSES.md временное имя, и строка оставалась со старым регистром).
            const std::string temporary = source + ".rename.tmp";
            moves = {{source, temporary, true}, {temporary, target, true}};
        } else {
            moves = {{source, target, true}};
        }
        for (FileMove& move : moves) {
            std::string error;
            if (!moveProjectFile(project, move, error)) {
                edit.cancel();
                result.error = error;
                return result;
            }
            edit.addMove(std::move(move));
        }
    }
    // Ссылки данных.
    for (const gameplay::AssetRef& ref : uses) {
        const std::optional<JsonPointer> pointer = ref.field.empty() ? std::nullopt : pointerFromEnginePath(ref.field);
        const JsonDocument* document = project.document(ref.file);
        const JsonDocument* value = pointer && document != nullptr ? resolve(*document, *pointer) : nullptr;
        std::string replacement;
        if (value != nullptr && value->is_string()) {
            const std::string text = value->get<std::string>();
            if (text == from) {
                replacement = to;
            } else if (!oldSheet.empty() && text == oldSheet) {
                replacement = newSheet;
            } else if (!oldSheet.empty() && text == sheetMetaPath(oldSheet)) {
                replacement = sheetMetaPath(newSheet);
            }
        }
        if (replacement.empty()) {
            result.missed.push_back(ref);
            continue;
        }
        edit.touch(ref.file);
        if (JsonDocument* writable = project.edit(ref.file)) {
            if (JsonDocument* target = resolve(*writable, *pointer)) {
                *target = replacement;
                ++result.rewritten;
            }
        }
    }
    const std::vector<std::string> touched = edit.paths();
    edit.commit(history);
    std::string error;
    if (!project.saveFiles(touched, error)) {
        result.error = error;
        return result;
    }
    RCCFRG_LOG_INFO("editor", "Переименовано: %s → %s, ссылок переписано %d", from.c_str(), to.c_str(),
                    result.rewritten);
    result.ok = true;
    return result;
}

bool trashAsset(EditorProject& project, History& history, const std::string& path,
                const std::vector<gameplay::AssetRef>& uses, const std::string& label, std::string& error) {
    if (!uses.empty()) {
        error = core::msg("assets.inUse", "{0}: файл используется ({1}) — удалить можно только неиспользуемый", path,
                          uses.size());
        return false;
    }
    const data::ProjectPaths& paths = project.paths();
    std::vector<std::string> files{path};
    if (const std::string sheet = sheetNameOf(path); !sheet.empty()) {
        files = {std::string(kCharactersDir) + sheet + ".png", sheetMetaPath(sheet)};
    } else if (assetTypeOf(path) == AssetType::Audio) {
        files.push_back(data::soundMetaPath(path)); // метаданные звука (M15b) — вместе с ним
    }
    Transaction edit(project, label, {});
    for (const std::string& file : files) {
        if (!core::fileExists(paths.resolve(file))) {
            continue;
        }
        // Документ JSON: несохранённые правки — на диск, сам документ редактор забывает (корзина — вне проекта).
        if (!project.saveFiles({file}, error)) {
            edit.cancel();
            return false;
        }
        project.forgetClean(file);
        // В корзине уже есть такой — имя с номером: .trash/assets/a-2.png.
        const std::size_t slash = file.rfind('/');
        const std::size_t dot = file.find('.', slash == std::string::npos ? 0 : slash + 1);
        const std::string stem = dot == std::string::npos ? file : file.substr(0, dot);
        const std::string extension = dot == std::string::npos ? std::string() : file.substr(dot);
        std::string target = std::string(kTrashDir) + file;
        for (int n = 2; core::fileExists(paths.resolve(target)); ++n) {
            target = std::string(kTrashDir) + stem + "-" + std::to_string(n) + extension;
        }
        FileMove move{file, target, false};
        if (!moveProjectFile(project, move, error)) {
            edit.cancel();
            return false;
        }
        edit.addMove(std::move(move));
    }
    if (!edit.commit(history)) {
        error = core::msg("editor.noFile", "{0}: файла нет", path);
        return false;
    }
    return true;
}

std::optional<LicenseEntry> findLicense(std::string_view markdown, std::string_view path) {
    const std::vector<Line> lines = splitLines(markdown);
    const std::vector<Table> tables = tablesOf(lines);
    const std::optional<Found> found = findRow(lines, tables, path);
    if (!found) {
        return std::nullopt;
    }
    LicenseEntry entry;
    for (const std::string& p : found->paths) {
        if (sameLicensePath(p, path)) {
            entry.file = p;
        }
    }
    const Table& table = tables[found->table];
    for (std::size_t i = 1; i < table.columns.size() && i < found->cells.size(); ++i) {
        const std::string& cell = found->cells[i];
        switch (table.columns[i]) {
        case Column::Title:
            entry.title = cell;
            break;
        case Column::Author:
            entry.author = cell;
            break;
        case Column::Source:
            entry.source = cell;
            break;
        case Column::License:
            entry.license = cell;
            break;
        case Column::Changes:
            entry.changes = cell;
            break;
        case Column::File:
        case Column::Other:
            break;
        }
    }
    return entry;
}

std::string setLicense(std::string_view markdown, std::string_view path, LicenseEntry entry) {
    if (entry.file.empty()) {
        entry.file = licensePathOf(path);
    }
    std::string text(markdown);
    if (trim(text).empty()) {
        text = core::msg("assets.licensesHead", "# Сторонние ресурсы\n\nФайлы, сделанные не автором игры: откуда они "
                                                "и по какой лицензии. Остальные файлы assets/ — работа автора игры.\n");
    }
    std::vector<Line> lines = splitLines(text);
    const bool finalNewline = text.ends_with('\n');
    std::vector<Table> tables = tablesOf(lines);
    if (const std::optional<Found> found = findRow(lines, tables, path)) {
        const Table& table = tables[found->table];
        const std::string row = rowOf(table, entry, found->cells);
        if (found->paths.size() == 1) {
            lines[found->line].text = row;
        } else {
            lines[found->line].text = withoutPath(*found, path);
            lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(found->line + 1),
                         Line{row, lines[found->line].cr});
        }
        return joinLines(lines, finalNewline);
    }
    // Таблица, где есть файлы той же папки, иначе последняя со столбцом «Лицензия».
    const std::string folder = parentOf(path);
    const Table* chosen = nullptr;
    for (const Table& table : tables) {
        for (const std::size_t line : table.rows) {
            for (const std::string& p : pathsIn(cellsOf(lines[line].text).front())) {
                // Путь в таблице — от assets/ или от корня проекта.
                if (parentOf(std::string(kAssetsDir) + p) == folder || parentOf(p) == folder) {
                    chosen = &table;
                }
            }
        }
    }
    if (chosen == nullptr) {
        for (const Table& table : tables) {
            if (table.hasLicense && !table.columns.empty() && table.columns.front() == Column::File) {
                chosen = &table;
            }
        }
    }
    if (chosen != nullptr) {
        const std::size_t header = chosen->header;
        const bool cr = lines[header].cr;
        std::size_t after = header + 1; // строка-разделитель «|---|»
        if (!chosen->rows.empty()) {
            after = chosen->rows.back();
        } else if (header + 1 >= lines.size() || cellsOf(lines[header + 1].text).empty()) {
            // Заголовок без разделителя — последняя строка файла или перед пустой строкой: раньше строка
            // вставлялась за конец файла (выход за границы) или вне таблицы, где её не находил разбор.
            std::string separator = "|";
            for (std::size_t c = 0; c < chosen->columns.size(); ++c) {
                separator += "---|";
            }
            lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(header + 1), Line{std::move(separator), cr});
        }
        lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(after + 1), Line{rowOf(*chosen, entry, {}), cr});
        return joinLines(lines, finalNewline);
    }
    Table table;
    table.columns = {Column::File, Column::Title, Column::Author, Column::Source, Column::License, Column::Changes};
    std::string out = joinLines(lines, true);
    if (!out.ends_with("\n\n")) {
        out += "\n";
    }
    // Заголовки столбцов — на языке редактора: columnOf узнаёт и русские, и английские.
    out += core::msg("assets.licensesTable",
                     "## Сторонние файлы\n\n| Файл | Название | Автор | Источник | Лицензия | Что изменено |\n") +
           "|---|---|---|---|---|---|\n" + rowOf(table, entry, {}) + "\n";
    return out;
}

std::string removeLicense(std::string_view markdown, std::string_view path) {
    std::vector<Line> lines = splitLines(markdown);
    const std::vector<Table> tables = tablesOf(lines);
    const std::optional<Found> found = findRow(lines, tables, path);
    if (!found) {
        return std::string(markdown);
    }
    if (found->paths.size() == 1) {
        lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(found->line));
    } else {
        lines[found->line].text = withoutPath(*found, path);
    }
    return joinLines(lines, markdown.ends_with('\n'));
}

std::string renameInLicenses(std::string_view markdown, std::string_view from, std::string_view to) {
    std::string out;
    std::size_t at = 0;
    while (at < markdown.size()) {
        const std::size_t open = markdown.find('`', at);
        if (open == std::string_view::npos) {
            break;
        }
        const std::size_t close = markdown.find('`', open + 1);
        if (close == std::string_view::npos) {
            break;
        }
        const std::string_view token = markdown.substr(open + 1, close - open - 1);
        out += markdown.substr(at, open + 1 - at);
        if (token == from) {
            out += to;
        } else if (from.starts_with(kAssetsDir) && token == from.substr(kAssetsDir.size())) {
            out += licensePathOf(to);
        } else {
            out += token;
        }
        out += '`';
        at = close + 1;
    }
    out += markdown.substr(std::min(at, markdown.size()));
    return out;
}

std::string readLicenses(const EditorProject& project) {
    const auto bytes = core::readFile(project.paths().resolve(kLicensesPath));
    return bytes ? std::string(bytes->begin(), bytes->end()) : std::string();
}

bool writeLicenses(const EditorProject& project, std::string_view markdown, std::string& error) {
    const std::string path = project.paths().resolve(kLicensesPath);
    if (!core::createDirectories(core::parentPath(path)) ||
        !core::writeFileAtomic(path, {reinterpret_cast<const std::uint8_t*>(markdown.data()), markdown.size()})) {
        error = core::msg("editor.writeFailed", "{0}: не удалось записать файл", path);
        return false;
    }
    return true;
}

std::string sheetNameOf(std::string_view path) {
    if (!path.starts_with(kCharactersDir)) {
        return {};
    }
    std::string_view name = path.substr(kCharactersDir.size());
    if (name.find('/') != std::string_view::npos) {
        return {};
    }
    if (name.ends_with(".meta.json")) {
        name.remove_suffix(std::string_view(".meta.json").size());
    } else if (name.ends_with(".png")) {
        name.remove_suffix(4);
    } else {
        return {};
    }
    return std::string(name);
}

std::string sheetMetaPath(std::string_view sheet) {
    return std::string(kCharactersDir) + std::string(sheet) + ".meta.json";
}

std::span<const std::string_view> characterMetaOrder() {
    return kMetaOrder;
}

std::span<const std::string_view> characterClipOrder() {
    return kClipOrder;
}

JsonDocument newCharacterMeta(int imageWidth, int imageHeight, int columns, int rows) {
    columns = std::max(1, columns);
    rows = std::clamp(rows, 1, 4);
    const int frameWidth = imageWidth % columns == 0 ? imageWidth / columns : imageWidth;
    const int frameHeight = imageHeight % rows == 0 ? imageHeight / rows : imageHeight;
    const int usedColumns = frameWidth == imageWidth ? 1 : columns;
    JsonDocument meta = JsonDocument::object();
    meta["format"] = "rccfrg.character";
    meta["version"] = 1;
    meta["frame"] = {{"width", std::max(1, frameWidth)}, {"height", std::max(1, frameHeight)}};
    const char* directions[] = {"down", "left", "right", "up"};
    meta["directions"] = JsonDocument::array();
    for (int i = 0; i < rows; ++i) {
        meta["directions"].push_back(directions[i]);
    }
    JsonDocument idle = JsonDocument::object();
    idle["frames"] = JsonDocument::array({0});
    idle["loop"] = true;
    meta["clips"] = JsonDocument::object();
    meta["clips"]["idle"] = idle;
    if (usedColumns > 1) {
        JsonDocument walk = JsonDocument::object();
        walk["frames"] = JsonDocument::array();
        for (int i = 0; i < usedColumns; ++i) {
            walk["frames"].push_back(i);
        }
        walk["frameTime"] = 8;
        walk["loop"] = true;
        meta["clips"]["walk"] = walk;
    }
    return meta;
}

data::LoadResult<data::CharacterSheetDef> parseCharacterMeta(const JsonDocument& meta, std::string_view source) {
    const std::string text = meta.dump();
    return data::parseCharacterSheet({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, source);
}

} // namespace rccfrg::editor
