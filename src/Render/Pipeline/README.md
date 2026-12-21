# Рендеринг мира (`src/Render/Pipeline/`)

Папка содержит **общие примитивы OpenGL** и **прозрачный greedy-пайплайн** для Cubatarium. HUD, меню и текст остаются в `GeometryEngine` / `Gui/` — сюда не переносятся.

## Порядок кадра (InGame)

```mermaid
flowchart TD
  App[Application::RenderFrame]
  Clear[glClear color depth stencil]
  Paint[GeometryEngine::Paint]
  Icons[ObjectIconCache warmup]
  GUI[GuiContext overlay]
  App --> Clear --> Paint --> Icons --> GUI
```

Внутри `DrawCubeGeometry` (greedy mesh):

1. **Opaque** — `DrawGreedyOpaqueBatches`
2. `CreatureDraw_` рисует существ и предметы с записью глубины. Эффекты частиц не записывают глубину.
3. Перед прозрачными поверхностями `OpaqueDepthCapture` сохраняет глубину мира и существ.
4. **Transparent** — `GreedyTransparentPipeline::Draw` (три прохода при наличии stencil).
5. Контур, трещины блоков и подписи существ рисуются поверх сцены. Далее выводится HUD.

## Контракт OpenGL

**Перед `Paint()`** (`Application::RenderFrame`):

- FBO 0, viewport, `GL_DEPTH_TEST` + `GL_LESS`, `glDepthMask(GL_TRUE)`
- `glClear(COLOR | DEPTH | STENCIL)`

**Прозрачность** сама сохраняет/восстанавливает depth/stencil/color mask через `GlStateScope`.

**FBO-иконки prefab** обязаны использовать `GlStateScope(kGlMaskIconFbo)` — иначе сломается мир в следующем кадре.

## Фиксированные fragment sampler units

Распределение задаётся в [`RenderTextureUnits.h`](RenderTextureUnits.h). Эти
sampler-ы могут одновременно использовать greedy shader, поэтому unit нельзя
повторно назначать другой карте в том же проходе.

| Unit | Назначение |
|---:|---|
| 0 | Атлас текстур блоков |
| 1 | Высота поверхности жидкости |
| 2 | Индекс жидкости |
| 3 | Нижний блок столба жидкости |
| 4 | Глубина сцены для погоды |
| 5 | Opaque depth для прозрачного прохода |
| 6 | Поле погоды |
| 7, 8 | Освещение секций |
| 9, 10 | Объём жидкости и метки актуальности его страниц |

На ПК оба способа построения мешей используют один алгоритм расчёта длины луча в жидкости.
Выбор CPU или GPU для поиска поверхности столбца не меняет этот расчёт.
Пока данные нужных страниц недоступны, под водой используется запасной расчёт тумана.

Opaque depth остаётся на unit 5, потому что underwater-fog привязывает карту
нижнего блока к unit 3 при настройке того же greedy shader.

## Три прохода прозрачности

Реализация: [`GreedyTransparentPipeline.cpp`](GreedyTransparentPipeline.cpp), таблица: [`TransparentPass.cpp`](TransparentPass.cpp).

| Проход | depth | depthWrite | color | stencil | Шейдер | Назначение |
|--------|-------|------------|-------|---------|--------|------------|
| ShellDepth | LESS | on | off | REPLACE 1 | ShellDepthPrepass | «Оболочка» в depth + метка stencil |
| BehindShell | GREATER | off | on | EQUAL 1 | TransparentColor | Полупрозрачное **за** оболочкой |
| ShellSurface | LEQUAL | off | on | EQUAL 1 | TransparentColor | Плотная часть грани |

По умолчанию `GreedyTransparentSettings::shellAlpha` равен **0.42**. При увеличении порога меньше фрагментов записывают глубину оболочки.

На GLES и на настольном OpenGL без подтверждённого буфера stencil выполняется один проход `TransparentColor` с `GL_LESS`, отключённой записью глубины и отключённой проверкой stencil.

Оба цветовых прохода на ПК сверяют глубину с копией до прохода ShellDepth.
Шейдер использует матрицу проекции этого же кадра и допускает расхождение
в 0,001 блока вдоль оси камеры. Допуск одинаков для перспективы и изометрии.
В GLES эта проверка отключена из-за ограничений копирования буфера глубины.

## С чего начать при баге

| Симптом | Смотреть |
|---------|---------|
| Вода видна **сквозь камень** | `BehindShell` + stencil (должен быть EQUAL 1, не рисовать где stencil 0) |
| Лава/вода **сквозь воду на opaque-блоке** (пень) | `UOpaqueDepthCapture` + `uOpaqueDepthGuard` в `fshader_greedy.glsl` (цветовые проходы) |
| Нет **затемнения** между водой/стеклом | `ShellDepth` + `ShellSurface` |
| Не видно **стекло за водой** | `BehindShell` (GREATER) + сортировка в `GreedyTransparentSort.cpp` |
| Не видно **жидкости на Android** (вода/лава) | `GreedyTransparentPipeline` GLES single-pass; не stencil shell |

Включить лог проходов: `GreedyTransparentSettings settings; settings.logPassNames = true;` перед `GreedyTransparentPipeline::Draw`.

## Правила `#include` (слабая связность)

| Можно | Нельзя |
|-------|--------|
| GLEW, glm, `ChunkMeshCache.h`, `Render/Pipeline/*.h` | `GeometryEngine.h` |
| `ShaderProgram` (forward declare) | `Gui/*`, `Application.h` |

`GreedyTransparentPipeline` знает только **`IUGreedyTransparentBackend`** — реализация в `GeometryEngine`.

## Файлы

| Файл | Роль |
|------|------|
| `GlStateScope` | RAII save/restore GL |
| `GreedyTransparentSort` | Сортировка прозрачных батчей (fluid → default → cross) |
| `TransparentPass` | Имена и параметры трёх проходов |
| `GreedyTransparentPipeline` | Цикл проходов + blend/cull |
| `IUGreedyTransparentBackend` | `PrepareTransparent` + `DrawPreparedTransparent` |
| `GreedyShaderMode` | Режимы fragment shader (`uGreedyShaderMode`) |
