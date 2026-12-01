#include <rccfrg/build/licenses.hpp>

#include <algorithm>
#include <cctype>

namespace rccfrg::build {

namespace {

std::string trim(std::string_view text) {
    const std::size_t first = text.find_first_not_of(" \t");
    if (first == std::string_view::npos) {
        return {};
    }
    const std::size_t last = text.find_last_not_of(" \t");
    return std::string(text.substr(first, last - first + 1));
}

} // namespace

std::vector<std::string> tableCells(std::string_view line) {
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

std::vector<std::string> backtickedPaths(std::string_view line) {
    std::vector<std::string> paths;
    std::size_t at = 0;
    while (true) {
        const std::size_t open = line.find('`', at);
        if (open == std::string_view::npos) {
            break;
        }
        const std::size_t close = line.find('`', open + 1);
        if (close == std::string_view::npos) {
            break;
        }
        const std::string token = trim(line.substr(open + 1, close - open - 1));
        at = close + 1;
        // Путь: без пробелов, с точкой в имени файла и без «..».
        const bool path = !token.empty() && token.find_first_of(" \t") == std::string::npos &&
                          token.find('.') != std::string::npos && token.find("..") == std::string::npos &&
                          token.front() != '/' && token.find("://") == std::string::npos;
        if (path) {
            paths.push_back(token);
        }
    }
    return paths;
}

bool looksLikeLicenseText(std::string_view path) {
    const std::size_t slash = path.rfind('/');
    std::string name(slash == std::string_view::npos ? path : path.substr(slash + 1));
    std::transform(name.begin(), name.end(), name.begin(),
                   [](char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); });
    return name.starts_with("LICENSE") || name.starts_with("LICENCE") || name.starts_with("COPYING") ||
           name.starts_with("OFL") || name.starts_with("NOTICE") || name.ends_with("-LICENSE.TXT") ||
           name.ends_with("_LICENSE.TXT");
}

} // namespace rccfrg::build
