#pragma once

// Правки документов карт и дерева карт: создание, размер, слои, дерево. Документы — JSON
// (project.hpp); после правки их проверяет разборщик движка.

#include <rccfrg/data/map.hpp>
#include <rccfrg/data/sound.hpp>
#include <rccfrg/data/weather.hpp>
#include <rccfrg/editor/project.hpp>
#include <rccfrg/editor/tilemap_documents.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rccfrg::editor {

// Новая карта: тайлмапы tilemaps, слои "ground" (заполнен кодом fillTile) и "decor" (пустой) с назначениями
// slots, без событий.
[[nodiscard]] JsonDocument newMapDocument(const std::string& id, const std::string& name, int width, int height,
                                          const std::vector<std::string>& tilemaps, const SlotLists& slots,
                                          int fillTile);

// Изменить размер: левый верхний угол на месте, новые клетки слоёв пусты, регионов — 0. События
// за новым краем переносятся на край. Возвращает число перенесённых событий.
int resizeMapDocument(JsonDocument& map, int width, int height);

// Клетки слоя (или регионов, layer = kRegionsLayer) как числа; нет регионов — нули.
inline constexpr int kRegionsLayer = -1;
[[nodiscard]] std::vector<int> mapCells(const JsonDocument& map, int layer);
// Записать клетки из прямоугольника [x, x+w) × [y, y+h) в документ.
void writeMapCells(JsonDocument& map, int layer, const std::vector<int>& cells, int x, int y, int w, int h);

// Погода карты по умолчанию (M13b): объект "weather" — вид, сила и эффект частиц (для "effect"); нет объекта или
// вид неизвестен — без погоды.
[[nodiscard]] data::WeatherSetting mapWeather(const JsonDocument& map);
// Записать погоду: без погоды — объект убирается; иначе встаёт после "music" и "battleBackground" (как поля окна
// «Свойства карты»), версия карты — не ниже 4. false — погода та же.
bool setMapWeather(JsonDocument& map, const data::WeatherSetting& weather);

// Фон карты по умолчанию (M15a): nullopt — поля "ambience" нет (при входе фон не меняется); иначе — дорожки по порядку
// (пусто — при входе тишина). Дорожки без файла пропускаются.
[[nodiscard]] std::optional<std::vector<data::SoundSetting>> mapAmbience(const JsonDocument& map);
// Записать фон: nullopt — поле убирается; иначе встаёт после "music" (высота 100 и панорама 0 — без полей). false — тот
// же.
bool setMapAmbience(JsonDocument& map, const std::optional<std::vector<data::SoundSetting>>& tracks);

// Акустика карты (M15c): nullopt — поля "acoustics" нет (при входе — акустика проекта); пустой пресет — без эффектов.
// Шины (M15d, пункт 0) — "music", "ambience", "world": нет поля — шина отмечена.
[[nodiscard]] std::optional<data::AcousticsDef> mapAcoustics(const JsonDocument& map);
// Записать акустику: nullopt — поле убирается; иначе встаёт после фона (доля 100 и отмеченные шины — без полей).
// false — та же.
bool setMapAcoustics(JsonDocument& map, const std::optional<data::AcousticsDef>& acoustics);
// Акустика объектом JSON (карта и "audio.acoustics" проекта) и обратно: поля по умолчанию не пишутся.
[[nodiscard]] data::AcousticsDef acousticsFromJson(const JsonDocument& object);
[[nodiscard]] JsonDocument acousticsToJson(const data::AcousticsDef& acoustics);

// Зацикливание карты (M13c): нет поля или значение неизвестно — без зацикливания.
[[nodiscard]] data::MapLoop mapLoop(const JsonDocument& map);
// Записать зацикливание: "none" — поле убирается; иначе встаёт после погоды, версия карты — не ниже 4.
bool setMapLoop(JsonDocument& map, data::MapLoop loop);
// Записать слои параллакса (массив объектов, M13c): пустой — поле убирается; иначе встаёт после "loop", версия
// карты — не ниже 4. false — слои те же.
bool setMapParallax(JsonDocument& map, JsonDocument layers);

// Освещение карты (M13d): нет объекта "lighting" или режим неизвестен — без освещения.
[[nodiscard]] data::MapLightingDef mapLighting(const JsonDocument& map);
// Записать освещение: режим «нет» — объект убирается; у улицы — только режим (окружение и тени — по кривой суток),
// у помещения — ещё окружение и сила теней. Объект встаёт после слоёв параллакса, версия карты — не ниже 4. false —
// освещение то же.
bool setMapLighting(JsonDocument& map, const data::MapLightingDef& lighting);
// Перевести документ карты версии 3 или 4 в версию 5 (доработка M13d): коды анитайлов — upgradeCellCode, флажок тени
// слоя "shadow" убирается. Редактор переводит каждую карту при чтении: правка пишет коды версии 5, и старые коды в том
// же документе стали бы чужими. true — документ изменился (на диске он прежний, пока карту не запишут).
bool upgradeMapDocument(JsonDocument& map);

// Слои.
// Новый слой сверху с назначениями slots (решение плана M11: новый слой получает назначения текущего).
void addMapLayer(JsonDocument& map, const std::string& name, const SlotLists& slots = {});
void removeMapLayer(JsonDocument& map, int layer);
void moveMapLayer(JsonDocument& map, int layer, int delta);
// Имя слоя, которого ещё нет: base, base 2, base 3…
[[nodiscard]] std::string uniqueLayerName(const JsonDocument& map, const std::string& base);

// Дерево карт (data/maps/index.json).
// Новый ID карты: map001, map002…
[[nodiscard]] std::string uniqueMapId(const JsonDocument& index);
// То же, и файла data/maps/<ID>.json в проекте нет: файл без записи в дереве (дерево правлено вручную) новая
// карта не затирает.
[[nodiscard]] std::string uniqueMapId(const JsonDocument& index, EditorProject& project);
void addMapEntry(JsonDocument& index, const std::string& id, const std::string& file, const std::string& parent);
// Удалить карту из дерева; её дочерние карты переходят к её родителю. Возвращает имя файла карты.
std::string removeMapEntry(JsonDocument& index, const std::string& id);
// Сменить родителя; false — карта стала бы потомком самой себя.
bool setMapParent(JsonDocument& index, const std::string& id, const std::string& parent);
[[nodiscard]] std::string mapParent(const JsonDocument& index, const std::string& id);

} // namespace rccfrg::editor
