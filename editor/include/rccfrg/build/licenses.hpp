#pragma once

// Лицензии собранной игры (решение 3 плана M6d): сторонние файлы проекта — из assets/LICENSES.md
// (таблицы Markdown: путь в первом столбце в `обратных кавычках`, от папки assets/ или от корня
// проекта, лицензия — столбец «Лицензия» или «License», иначе последний), тексты лицензий, на которые
// он ссылается (`fonts/OFL.txt`), и лицензии библиотек движка (папка licenses/ рядом с rccfrg-build —
// её собирает CMake из исходников библиотек).

#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::build {

struct LicensedFile {
    std::string path; // от корня проекта ("assets/fonts/Inter-Regular.ttf")
    std::string license; // текст ячейки «Лицензия»
};

struct LicenseList {
    std::vector<LicensedFile> files;
    std::vector<std::string> texts; // тексты лицензий, на которые ссылается LICENSES.md (от корня проекта)
    std::vector<std::string> missing; // пути из LICENSES.md, которых нет в проекте (как написаны)
};

// Разобрать LICENSES.md. exists — есть ли файл (путь от корня проекта).
template <typename Exists>
[[nodiscard]] LicenseList parseLicenses(std::string_view markdown, std::string_view assetsDir, Exists exists);

// Похоже ли имя на текст лицензии (OFL.txt, LICENSE, COPYING…).
[[nodiscard]] bool looksLikeLicenseText(std::string_view path);

// Все `пути` из строки Markdown.
[[nodiscard]] std::vector<std::string> backtickedPaths(std::string_view line);

// Ячейки строки таблицы ("| a | b |" → {"a", "b"}); не строка таблицы — пусто.
[[nodiscard]] std::vector<std::string> tableCells(std::string_view line);

template <typename Exists>
LicenseList parseLicenses(std::string_view markdown, std::string_view assetsDir, Exists exists) {
    LicenseList list;
    std::set<std::string> seen;
    int licenseColumn = -1;
    std::size_t start = 0;
    const auto resolve = [&](const std::string& path) -> std::string {
        const std::string inAssets = std::string(assetsDir) + path;
        if (exists(inAssets)) {
            return inAssets;
        }
        return exists(path) ? path : std::string();
    };
    while (start < markdown.size()) {
        const std::size_t end = markdown.find('\n', start);
        std::string_view line =
            markdown.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        start = end == std::string_view::npos ? markdown.size() : end + 1;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        const std::vector<std::string> cells = tableCells(line);
        if (!cells.empty()) {
            const bool separator = cells.front().find_first_not_of("-: ") == std::string::npos;
            if (separator) {
                continue;
            }
            // Заголовок таблицы: столбец лицензии.
            if (backtickedPaths(cells.front()).empty()) {
                licenseColumn = -1;
                for (std::size_t i = 0; i < cells.size(); ++i) {
                    if (cells[i] == "Лицензия" || cells[i] == "License") {
                        licenseColumn = static_cast<int>(i);
                    }
                }
            } else {
                const std::size_t column = licenseColumn >= 0 && static_cast<std::size_t>(licenseColumn) < cells.size()
                                               ? static_cast<std::size_t>(licenseColumn)
                                               : cells.size() - 1;
                for (const std::string& path : backtickedPaths(cells.front())) {
                    const std::string resolved = resolve(path);
                    if (resolved.empty()) {
                        if (seen.insert("?" + path).second) {
                            list.missing.push_back(path);
                        }
                    } else if (seen.insert(resolved).second) {
                        list.files.push_back({resolved, cells[column]});
                    }
                }
            }
        }
        // Тексты лицензий — в любом месте файла.
        for (const std::string& path : backtickedPaths(line)) {
            if (!looksLikeLicenseText(path)) {
                continue;
            }
            const std::string resolved = resolve(path);
            if (!resolved.empty() && seen.insert("text:" + resolved).second) {
                list.texts.push_back(resolved);
            }
        }
    }
    return list;
}

} // namespace rccfrg::build
