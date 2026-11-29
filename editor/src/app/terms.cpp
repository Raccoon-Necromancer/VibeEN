#include "terms.hpp"

#include <rccfrg/core/file.hpp>
#include <rccfrg/core/log.hpp>
#include <rccfrg/data/json_writer.hpp>

#include <unordered_map>

namespace rccfrg::editor {

namespace {

std::unordered_map<std::string, std::string>& table() {
    static std::unordered_map<std::string, std::string> terms;
    return terms;
}

} // namespace

bool loadTerms(const std::string& dir, const std::string& language) {
    const std::string path = dir + language + ".json";
    const std::optional<std::vector<std::uint8_t>> bytes = core::readFile(path);
    if (!bytes) {
        return false;
    }
    std::string error;
    const std::optional<data::JsonDocument> document = data::parseJsonDocument(*bytes, error);
    if (!document || !document->is_object() || !document->contains("terms") || !(*document)["terms"].is_object()) {
        RCCFRG_LOG_ERROR("editor", "%s: не таблица терминов (%s)", path.c_str(), error.c_str());
        return false;
    }
    table().clear();
    for (const auto& [key, value] : (*document)["terms"].items()) {
        if (value.is_string()) {
            table()[key] = value.get<std::string>();
        }
    }
    RCCFRG_LOG_INFO("editor", "Термины интерфейса: %s, %zu шт.", path.c_str(), table().size());
    return true;
}

const char* tr(const char* key) {
    const auto it = table().find(key);
    return it == table().end() ? key : it->second.c_str();
}

std::string trf(const char* key, const std::string& a0, const std::string& a1, const std::string& a2) {
    std::string text = tr(key);
    const std::string args[] = {a0, a1, a2};
    for (int i = 0; i < 3; ++i) {
        const std::string mark = "{" + std::to_string(i) + "}";
        for (std::size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at + args[i].size())) {
            text.replace(at, mark.size(), args[i]);
        }
    }
    return text;
}

std::string windowTitle(const char* key, const char* id) {
    return std::string(tr(key)) + "###" + id;
}

} // namespace rccfrg::editor
