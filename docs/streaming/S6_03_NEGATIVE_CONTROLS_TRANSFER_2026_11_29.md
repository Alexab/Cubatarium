# Перенос контролей S6.03

Основание ветки `codex/s6-03-negative-controls` — `8ba71ebde16efa51a651692ff41a489abfb6c735`. Из `c4deebb5c76b47b0abee6ecaaaf482cd473d562d` перенесены только оснастка, тест, архивные сертификаты и точка подключения опциональной проверки в штатном smoke runner.

[Исходный контракт S6.03](ENGINE_REMEDIATION_EXECUTION_CONTRACT_2026_11_20.md#L197) требует включать по одному шесть дефектов, получать ожидаемый отказ и проверять восстановленный PASS.

| Контроль | Воспроизведение из нового дерева | Ревизия нативного архива |
| --- | --- | --- |
| Скрытая грань | Реальный Desktop Release пропуск и восстановление. 26 общих пар кадр/проба. Штатный depth verifier дал PASS → FAIL (104) → PASS при 3354 проверенных отсчётах в каждой фазе. [Нативный сертификат](S6_03_HIDDEN_FACE_LIVE_R1_2026_11_29.json) | `03bd7082a3d08738ef25e9b447f103b0d82301fb` |
| Нулевой blocklight | Реальный нативный zero-after-fetch. GPU field PASS на всех 2842 отсчётах, RGB FAIL на 2779. После точного восстановления field и RGB PASS на всех 2974. Оба текущих редуктора воспроизвели исходные отчёты. | `903bce3cfc58258138c79185257261a276a2793b` |
| Устаревшее поле после удаления источника | Штатный camera reducer в исходном нативном архиве подтверждает переход 13 → 11. Одна подстановка прежнего значения после подтверждённого удаления даёт 1 FAIL при том же покрытии 7176. Исходный PASS возвращается после точного восстановления строки. | `d070036e45a37ecf26f9764b7f15f15a2e32e10f` |
| AIR без поля | Одна готовая AIR-проба из cold native-архива с пропущенным `field_incarnation` даёт 1 FAIL, восстановленный отчёт снова PASS для 1100 проб. [Сертификат AIR](S6_03_READY_AIR_FIELD_IDENTITY_NEGATIVE_2026_11_29.json) | `bd7719760e74ec69f45ebd040dfda264ceb23292` |
| Неверная световая привязка | Реальная GPU-квитанция другого кадра приводит к ожидаемому FAIL, восстановленный production replay PASS для 138 отсчётов. [Сертификат GPU-привязки](S6_03_NATIVE_FLOOR_FRAME_BINDING_NEGATIVE_2026_11_29.json) | `903bce3cfc58258138c79185257261a276a2793b` |
| Повреждённый визуальный эталон | Валидный PNG с изменённой красной компонентой и согласованным манифестом отклонён архивным production verifier. После восстановления нативный wet-near replay снова PASS для 136 кадров. [Сертификат эталона](S6_03_WET_REFERENCE_PACK_NEGATIVE_2026_11_29.json) | `b4242a0a76abbc55863be1123c9305ed38b8e351` |

Исполнение использует сохранённые архивы из `C:/Projects/Cubatarium/build/desktop-msvc` и `C:/Projects/Cubatarium/build/parallel-s6-reference`. Архивные логи, материалы, шейдеры и квитанции читаются в их исторических каталогах. Временные копии и новые результаты записываются только в текущее рабочее дерево.

Для исторического wet-near replay из Git-объекта `120ec3b10858e2da0d842dbf40f5ac917adcc56c` извлекаются три проверенных по SHA-256 Python-модуля. Они выполняются во временной папке и удаляются по завершении. Ветке достаточно общих модулей из её базовой ревизии, сохранившихся архивных данных и доступного объекта Git. Нативный R1 replay использует архивные байты обычного шейдера, сверенные с provenance каждой исторической фазы.

Из `C:/Projects/Cubatarium/build/s6-03-negative-controls` проверка выполняется следующим образом.

```powershell
. 'C:/Projects/Cubatarium-migration-20261119/LOCAL_ENV.ps1'
python -B tools/engine_hidden_face_native_control.py --replay C:/Projects/Cubatarium/build/parallel-s6-reference/build/desktop-msvc/s6-03-live-hidden-face-r1
python -B tools/engine_hidden_face_depth_control.py
python -B tools/engine_s6_historical_light_controls.py
python -B tools/engine_air_field_identity_control.py
python -B tools/engine_floor_light_binding_control.py
python -B tools/engine_wet_reference_pack_control.py
python -B -m unittest discover -s tools -p test_engine_hidden_face_native_control.py
python -B -m unittest discover -s tools -p test_engine_smoke_run.py
```

| Вычисленный отчёт | Проверенный SHA-256 |
| --- | --- |
| `s6-03-live-hidden-face-replay/hidden-face-native-replay.json` | `0450f9adecdf9eeae2f775dad8798e64605d6d4e29f65e12a778e1fddbc7e901` |
| `engine_hidden_face_depth_control.json` | `cd4bbaa7724b78b74e430cab91827b412127ede47d5237d4d48875841544d686` |
| `s6-03-historical-light-controls.json` | `f23864526024a61bb69d6a7e176b531979dfd0b265bf18be2dc896917a96dcee` |
| `engine_air_field_identity_control.json` | `35b85d381b1375fc03d92d5405d37df19bec8185545aeaa7b49be5e3aa4d63b8` |
| `engine_floor_light_binding_control.json` | `99e03179a9808bfafff8dfe089c5da05934309a455ce1e1361e6d6af2ab3ab75` |
| `engine_wet_reference_pack_control.json` | `d45aaab24d56f0e9eb26359ae01943e90b48b977c66bc32d9222e7305922bd9b` |

Отчёты лежат в `build/desktop-msvc` нового дерева. Для отчётов stdout проверялся сохранённый UTF-8 с LF, файл нативного replay побайтно соответствует исходному отчёту. Все 40 целевых Python-тестов прошли. Сборка и нативный запуск на новой ревизии требуют отдельной проверки.
