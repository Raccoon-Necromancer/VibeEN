# Правила для Claude в этом репозитории

## Проверки

- **Проверку APK в эмуляторе Android всегда пропускать.** Не запускать задачу `android-emulator` из `.github/workflows/ci.yml` (Run workflow), не ждать её результатов и не поднимать эмулятор локально. APK на устройстве проверяет пользователь сам.
- Достаточные проверки перед пушем: сборка и `ctest` для `linux-debug` (и по возможности `linux-clang-debug`) с `-DRCCFRG_WARNINGS_AS_ERRORS=ON`, запуск плеера под Xvfb со снимком кадра. Windows и сборку APK проверяет CI.
