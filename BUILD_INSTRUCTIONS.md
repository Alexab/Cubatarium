# Сборка Cubatarium для ПК

Команды выполняются из корня репозитория. Основная конфигурация для разработки и проверки Windows — **Release x64**. Для диагностики производительности используйте символы Release. Запуск Debug на Windows ранее зависал.

## Windows

Нужны Git с Git LFS, Python 3, CMake с поддержкой установленной Visual Studio, компилятор MSVC с Windows SDK, vcpkg и доступный CMake инструмент pkg-config. Для игры и графических тестов нужен рабочий контекст OpenGL. Для автономной проверки шейдеров нужен `glslangValidator` в PATH.

Манифест [vcpkg.json](vcpkg.json) перечисляет GLFW, GLEW, GLM, FreeType, nlohmann/json и glog. CMake выбирает `x64-windows-static`. Сборка MSVC использует собственную копию glog 0.7.1 с изменениями из [cmake/CubatariumGlog.cmake](cmake/CubatariumGlog.cmake). При первой настройке CMake скачивает архив. Для сборки с уже имеющимся архивом укажите путь параметром `-DCUBATARIUM_GLOG_ARCHIVE=...`.

### Первая настройка

Укажите в `VCPKG_ROOT` каталог инициализированного vcpkg. Для Visual Studio 2026 используйте следующий пример PowerShell.

```powershell
$toolchain = Join-Path $env:VCPKG_ROOT 'scripts/buildsystems/vcpkg.cmake'
if (!(Test-Path -LiteralPath $toolchain)) { throw 'Проверьте VCPKG_ROOT' }
cmake -S . -B build/desktop-msvc -G "Visual Studio 18 2026" -A x64 "-DCMAKE_TOOLCHAIN_FILE=$toolchain"
```

Для Visual Studio 2022 укажите генератор `Visual Studio 17 2022`. Пресет `windows-msvc` в [CMakePresets.json](CMakePresets.json) рассчитан на VS 2022 и конкретный путь `E:/vcpkg`. При другом расположении vcpkg подходит команда выше. При смене генератора используйте отдельное дерево сборки или другую рабочую копию проекта.

При наличии настроенного кэша достаточно повторить сборку. Для генерации PDB при профилировании можно предварительно выполнить `cmake -S . -B build/desktop-msvc -DCUBATARIUM_RELEASE_SYMBOLS=ON`. Для возврата к обычному режиму укажите `OFF`.

### Сборка и запуск

```powershell
cmake --build build/desktop-msvc --config Release --target Cubatarium --parallel 8
if ($LASTEXITCODE) { throw 'Сборка не завершена' }
& .\bin\Cubatarium.exe
```

CMake помещает исполняемый файл и ресурсы в `bin/`. Локальные настройки хранятся в `bin/config.json`, сохранения — в `bin/worlds/`. Не очищайте этот каталог для пересборки. Сборка приложения не создаёт весь набор тестов. Для быстрого запуска тестов без графического контекста подходят следующие команды.

```powershell
cmake --build build/desktop-msvc --config Release --target dense_sky_rows_test environment_registry_test miss_first_mesh_class_test --parallel 8
if ($LASTEXITCODE) { throw 'Ошибка сборки тестов' }
ctest --test-dir build/desktop-msvc -C Release -R '^(dense_sky_rows_test|environment_registry_test|miss_first_mesh_class_test)$' --no-tests=error --output-on-failure
```

## Проверки перед интеграцией

* **G0** выполняется без GPU. Начните с `git lfs pull --include="tests/fixtures/worlds/*.zip"`, если локально лежат только указатели LFS. Команды проверки приведены ниже. Полный набор модулей Python задан в [рабочем процессе G0](.github/workflows/shader-gate.yml).
* **G1** запускается командой `python -B tools/run_visual_gate.py`. Сценарий собирает нужные цели, сверяет набор CTest с перечнем в CMake и требует прохождения всех тестов. Пропущенный тест не засчитывается. Для точных проверок памяти нужна поддерживаемая версия STL из [StlSourceStorage.h](src/Core/Memory/StlSourceStorage.h). Эталонная конфигурация использует MSVC 14.52. При отличиях на другой версии сначала проверьте `develop` тем же компилятором.
* **Полёты и снимки** выполняются через [flight_sim_run.py](tools/flight_sim_run.py) на `bin/Cubatarium.exe`. Для закреплённых миров используйте команды `engine_smoke_run.py --gate-flight` из [AGENTS.md](AGENTS.md). Они запускают полётный сценарий с контролем конфигурации и архивов. Каждый результат сохраняйте в отдельном каталоге под `build/`. Сравнение без утверждённых порогов SSIM даёт калибровочные данные. Статус `UNTESTED` оставляет проверку открытой.

```powershell
python -B tools/validate_shaders.py
python -B tools/fixture_worlds.py --verify
python -B tools/check_environment.py
python -B tools/check_test_includes.py
python -B tools/check_large_files.py
python -B packaging/windows/installer/stage.py --check-config
Push-Location tools
try {
    python -B -m unittest test_validate_shaders test_run_visual_gate test_fixture_worlds test_shipping_config test_engine_smoke_run test_engine_smoke_verdict test_engine_route_path_evidence test_compare_views test_engine_terrain_probe_evidence test_git_version_env test_profile_flight_cpu test_check_environment test_check_large_files test_check_test_includes
} finally {
    Pop-Location
}
```

Проверка размера читает индекс Git после `git add`. Для новых или изменённых файлов объёмом свыше 1 000 000 байт используйте Git LFS или внешнее хранилище. [Список ранее добавленных файлов](.github/large-files.json) фиксирует пути и идентификаторы объектов Git в `fb6bffde5`. При переносе прежнего файла без изменения содержимого переместите соответствующую запись с сохранением идентификатора. Локально распакованные файлы LFS проверяются по размеру указателя в индексе.

Проверяйте код возврата каждой команды. Нулевой код отдельного теста не подтверждает прохождение всего набора.

## Исторические материалы проверок

В ревизии `fb6bffde5a7024f7d7094710ad91923d7631f6e2` сохранён исходный каталог `docs/research`. Текстовые протоколы и два указателя Git LFS остались в текущем дереве. Обычные двоичные файлы доступны в прежней ревизии. Для просмотра старых ссылок и проверки хешей откройте отчёты вместе с материалами из одного снимка. Сборка приложения не требует распаковки.

Для восстановления в отдельный каталог нужны история с указанной ревизией, Git LFS и доступ к двум объектам LFS из неё. Отключите `GIT_LFS_SKIP_SMUDGE`, если он задан. В PowerShell из корня репозитория выполните

```powershell
$revision = 'fb6bffde5a7024f7d7094710ad91923d7631f6e2'
$destination = 'build/research-fb6bffde5'
New-Item -ItemType Directory -Path $destination -ErrorAction Stop | Out-Null
git archive --format=tar --output="$destination/snapshot.tar" $revision docs/research
if ($LASTEXITCODE) { throw 'git archive failed' }
tar -xf "$destination/snapshot.tar" -C $destination
if ($LASTEXITCODE) { throw 'tar failed' }
```

Открывайте отчёты из `build/research-fb6bffde5/docs/research`. Для проверки моделей передавайте путь к восстановленному JSON в `--review`. Сохраняйте относительное расположение его изображений. Некоторые старые отчёты ссылались на локальные снимки, которых уже не было в Git на момент этой ревизии. Проверка отклонит такие неполные наборы. Новые результаты сохраняйте в каталоге сборки или в хранилище артефактов.

## Другие настольные системы

Для Linux с Ninja предусмотрен пресет `linux-ninja-release`. Нужны компилятор C++17, OpenGL и те же библиотеки разработки, что перечислены выше, включая FreeType и glog. Поиск зависимостей выполняет CMake. Для macOS предусмотрена стандартная настройка CMake с установленными библиотеками и доступным pkg-config. Поддержка вычислительных шейдеров зависит от графического контекста.

```sh
cmake --preset linux-ninja-release
cmake --build build/desktop-linux --target Cubatarium --parallel 8
```
