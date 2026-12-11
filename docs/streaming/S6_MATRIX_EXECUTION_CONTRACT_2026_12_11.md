# Контракт подготовки матрицы S6

Tracked-кандидат: `S6_COMPLETE_MATRIX_CANDIDATE_2026_12_11.json`.
Статус: **структура проверена; C_MATRIX не утверждён; выполнение не готово**.

Сохранены 50 логических cases, включая 48 функциональных cases с 84 фазами и два performance-профиля. Это не число будущих native-запусков: часть фаз относится к CPU-тестам/reader controls, а адаптеры и повторы ещё не закреплены. Семь исторических core rows и пять historical candidates сохранены целиком. Исходные требования S0–S6 не сокращены.

Исправлены два неподтверждённых отнесения:

- `rgb-air-sync` сохраняет synchronous/unpacked-профиль; он не доказывает фактический CPU backend. CPU parity остаётся за явными CPU-profile rows с будущим actual-path witness.
- `ecology-full-original` — CPU-функциональный тест. Он не является GPU/MDI parity evidence. Принятый полный ecology receipt остаётся кандидатом на REUSE после проверки зависимостей.

## Проверки без запуска приложения

```powershell
. C:\Projects\Cubatarium-migration-20261119\LOCAL_ENV.ps1
python -B tools/engine_s6_execution_contract.py --structure-only
python -B tools/engine_s6_execution_contract.py
python -B -m unittest discover -s tools -p test_engine_s6_execution_contract.py -v
```

Первая команда возвращает 0 при согласованной структуре. Вторая сейчас обязана вернуть 2 (`INCOMPLETE`): все 50 cases требуют конкретных execution bindings, а membership не утверждён. Код 1 означает ошибку контракта. `READY_FOR_EXECUTION`, если он будет достигнут, также не является результатом native/visual/performance-приёмки.

Пройдены 12 офлайн-тестов: допустимый, но не готовый кандидат и 11 отрицательных контролей. Проверяются пропавшие core/candidate cases, неподтверждённое отнесение backend, отсутствие OFF/restored-фазы, готовность без привязок, отсутствующая строка покрытия, повтор case ID, необоснованный REUSE, approval без точного membership hash и CPU-тест, ошибочно посчитанный GPU evidence.

## Переиспользование и сокращение исполнений

Сейчас ни один case не удалён как дубль: достаточной эквивалентности ещё не доказано. Один маршрут не делает эквивалентными разные backend, oracle, control, сохранение или ON/OFF-фазу. Каждый case сохраняет отдельный disposition; REUSE требует неизменности релевантных зависимостей и прямого достаточного receipt. Этот офлайн-инструмент не утверждает REUSE самостоятельно.

Снимки W261/W164 связаны с ранее принятым seal receipt. Их реальный стартовый pose, effective config, готовность адаптера и актуальность изолированного snapshot проверяются перед запуском. Новое перечисление файлов миров на этом шаге не выполнялось.

У квалифицированного performance-baseline GL version `3.3.0 Core Profile Context 22.20.27.09.230330`; в проверенном текущем runtime-логе — `3.3.0 Core Profile Context 26.12.1.261116`. Историческая квалификация сохраняется. Matched comparison требует одинакового релевантного профиля; данные двух разных драйверов нельзя объявлять matched-парой. Перед будущим performance-кандидатом нужны согласованный baseline/profile и численные prelaunch условия V12.

## Следующие закрываемые результаты

1. Конкретный V12 decision packet: пределы frame/startup/memory/queues, длительности/повторы, точный baseline/profile. Незаданные числа остаются незаданными до отдельного согласования.
2. Конечная таблица A10: исходное обязательство → provider domain → метод доказательства → gate; без новых OS/disk enumerations и без подмены source bound наблюдённым пиком.
3. Привязка семи групп `M_SAVE/M_BACKEND/M_OPTICS/M_CHAIN/M_CONTROLS/M_2K/M_PERF_HANDOFF` к реальным входам, argv, oracle и controls. Затем — решения REUSE/REVALIDATE_AFFECTED/EXECUTE_MISSING и доказанные сокращения исполнения.

Это подготовка контрактов. Пакеты S4.02/S6.02–07 и итоговые stage exits остаются открытыми.
