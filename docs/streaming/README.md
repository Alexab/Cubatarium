# Streaming Visualization

[Указатель рабочих документов и архива по месяцам](INDEX.md)

Этот каталог собирает техническую историю и дорожную карту по проблемам
визуализации мира при входе в новые области.

## Досрочный выпуск Cubatarium · 16 декабря 2026

- [План выпуска R1–R8](RELEASE_PLAN_R1_R8_2026_12_16.md) определяет порядок работы после возобновления цели. Первый шаг — R1.1, измерение плавности при движении.
- [Инженерный бэклог S0–S6](ENGINEERING_BACKLOG_S0_S6_2026_12_16.md) сохраняет десять открытых задач и итоговую приёмку всех этапов. Возврат к полной программе планируется отдельно.
- [Состояние RC16 до разделения](S6_RC16_READINESS_2026_12_16.md) и прежние планы сохраняются как история проверок.

## Документы

- `A31_REAUDIT_2026-09-23.md` — повторная оценка HEAD после A30; актуальные статусы и findings.
- План исправлений после A30, согласованный с A31, доступен по команде `git show fb6bffde5:.cursor/plans/remediation_after_a30_open.plan.md`.
- Исторические планы и результаты полётов можно выгрузить командой `git archive --format=zip -o build/streaming-history.zip fb6bffde5 .cursor/plans bin/iter_reports` из корня репозитория.
- `A30_CONFORMANCE_AUDIT_2026-09-22.md` — исторический итог цикла A30; детали реализации уточнены в A31.

- `ROOT_CAUSE_2026-07.md` — почему фиксы не кончаются (Era 13 / manual_1752).
- `ROOT_CAUSE_2026-08.md` — Era14 frame nest + wall-gated heal (manual_151212).
- `ERA14_POSTMORTEM.md` — KEEP/DISCARD post-1f52bdd5 и V4 execution.
- `EVOLUTION.md` — эволюция streaming/light/mesh (Era 1–14, R1–R24).
- `MEMORY_BUDGET.md` — byte-budget, overflow/expand policies, knobs, gates.
- `ARCHITECTURE_OPTIONS.md` — варианты архитектуры, Era 13–14 decisions, anti-zoo.
- `BEST_PRACTICES.md` — industry gap (Hide⇒Ticket, async floor, SoT, frame contract).
- [IMPLEMENTATION_PLAN.md](archive/2026-07/IMPLEMENTATION_PLAN.md) — целевая архитектура, фазы реализации и критерии
  приёмки.
- [PHASE_EXECUTION.md](archive/2026-07/PHASE_EXECUTION.md) — лог прогонов и memory-crisis notes (`214430` / `220018` / `221846`).

## Текущий pipeline (до V2)

```mermaid
flowchart LR
  Gen[AsyncGen / IO] --> Commit[Commit terrain column]
  Commit --> Relight[Relight queue]
  Commit --> Dirty[Dirty mesh queue]
  Relight --> MarkRelit[MarkRelitChunksForMesh]
  MarkRelit --> Dirty
  Dirty --> Mesh[AsyncMeshBuilder]
  Mesh --> Draw[Greedy draw]
  Commit -.-> Pending[PendingLightBeforeMesh]
```

Проблема: draw возможен при `PendingLight` (preview mesh), поэтому
`visual_holes=0` не означает готовность картинки.

## Целевой pipeline

```mermaid
flowchart LR
  Gen[AsyncGen / IO] --> Commit[Commit terrain column]
  Commit --> Seed[Commit-time skylight seed]
  Seed --> Relight[Relight only when needed]
  Relight --> LitReady[LitReady]
  LitReady --> Mesh[Mesh build]
  Mesh --> RenderReady[RenderReady]
  RenderReady --> Draw[Draw]
```

Целевой инвариант: `видимое = RenderReady`, а не просто `mesh существует`.
PendingLight не должен вести в Draw.
