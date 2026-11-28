#include <rccfrg/data/project.hpp>

#include <rccfrg/core/file.hpp>

#include "json_reader.hpp"

#include <utility>

namespace rccfrg::data {

using namespace detail;

LoadResult<ProjectDef> parseProject(std::span<const std::uint8_t> bytes, std::string_view sourceName) {
    return guard<ProjectDef>(sourceName, [&] {
        const Json document = parseDocument(bytes, "rccfrg.project");
        ProjectDef project;
        project.title = stringField(document, "title", {});
        project.language = stringField(document, "language", {}, "ru");
        project.tileSize = asIntInRange(field(document, "tileSize", {}), "tileSize", 8, 256);

        const std::string filter = stringField(document, "filter", {}, "pixel-art");
        if (filter == "pixel-art") {
            project.filter = FilterMode::PixelArt;
        } else if (filter == "smooth") {
            project.filter = FilterMode::Smooth;
        } else {
            fail("filter", "ожидалось \"pixel-art\" или \"smooth\"");
        }

        const Json& start = requireObject(field(document, "start", {}), "start");
        project.startMap = asNonEmptyString(field(start, "map", "start"), "start.map");
        project.startX = asIntInRange(field(start, "x", "start"), "start.x", 0, 1 << 16);
        project.startY = asIntInRange(field(start, "y", "start"), "start.y", 0, 1 << 16);
        project.startDirection = directionField(start, "direction", "start", Direction::Down);

        const Json& player = requireObject(field(document, "player", {}), "player");
        project.playerSheet = asNonEmptyString(field(player, "sheet", "player"), "player.sheet");

        if (const Json* sounds = optionalField(document, "sounds")) {
            requireObject(*sounds, "sounds");
            project.sounds.cursor = stringField(*sounds, "cursor", "sounds", {});
            project.sounds.ok = stringField(*sounds, "ok", "sounds", {});
            project.sounds.cancel = stringField(*sounds, "cancel", "sounds", {});
        }
        if (const Json* skin = optionalField(document, "windowSkin")) {
            project.windowSkin = asNonEmptyString(*skin, "windowSkin");
        }
        if (const Json* font = optionalField(document, "font")) {
            project.font = asNonEmptyString(*font, "font");
        }
        return project;
    });
}

ProjectPaths::ProjectPaths(std::string root) : m_root(std::move(root)) {
    if (!m_root.empty() && m_root.back() != '/' && m_root.back() != '\\') {
        m_root += '/';
    }
}

ProjectPaths ProjectPaths::fromProjectFile(std::string_view projectFile) {
    const std::size_t slash = projectFile.find_last_of("/\\");
    if (slash == std::string_view::npos) {
        return ProjectPaths{};
    }
    return ProjectPaths{std::string(projectFile.substr(0, slash + 1))};
}

std::string ProjectPaths::resolve(std::string_view relative) const {
    std::string path = m_root;
    path += relative;
    return path;
}

std::string ProjectPaths::map(std::string_view file) const {
    std::string relative = "data/maps/";
    relative += file;
    return resolve(relative);
}

std::string ProjectPaths::strings(std::string_view language) const {
    std::string relative = "data/strings/";
    relative += language;
    relative += ".json";
    return resolve(relative);
}

std::string ProjectPaths::characterImage(std::string_view sheet) const {
    std::string relative = "assets/characters/";
    relative += sheet;
    relative += ".png";
    return resolve(relative);
}

std::string ProjectPaths::characterMeta(std::string_view sheet) const {
    std::string relative = "assets/characters/";
    relative += sheet;
    relative += ".meta.json";
    return resolve(relative);
}

bool readDataFile(const std::string& path, std::vector<std::uint8_t>& bytes, std::string& error) {
    std::optional<std::vector<std::uint8_t>> data = core::readFile(path);
    if (!data) {
        error = path + ": не удалось прочитать файл";
        return false;
    }
    bytes = std::move(*data);
    return true;
}

} // namespace rccfrg::data
