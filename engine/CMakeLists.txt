# Порядок важен: модуль объявляется после всех модулей, от которых он зависит.
# Слои: 0 — платформа, 1 — системы движка, 2 — мир, 3 — геймплей и интерфейс.

add_subdirectory(core)    # 1 · Ядро                         (слой 0)
add_subdirectory(render)  # 2 · Рендерер                     (слой 1)
add_subdirectory(input)   # 9 · Ввод                         (слой 1)
add_subdirectory(data)    # 12 · Данные проекта              (слой 1)
add_subdirectory(audio)   # 7 · Аудио                        (слой 1)
add_subdirectory(scene)   # 5 · Сцена и сущности             (слой 2)
add_subdirectory(physics) # 3 · Физика и столкновения        (слой 2)
add_subdirectory(anim)    # 6 · Анимация                     (слой 2)
add_subdirectory(ai)      # 8 · ИИ: поиск пути               (слой 2)
add_subdirectory(gameplay) # 4 · Логика и геймплей          (слой 3)
add_subdirectory(ui)      # 11 · UI и окна (читает модели Логики) (слой 3)
add_subdirectory(script)  # 4 · Плагины на JavaScript (реализует хост Логики) (слой 3)
