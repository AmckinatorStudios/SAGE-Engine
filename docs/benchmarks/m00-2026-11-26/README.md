# Доказательства M00 — 26.11.2026

Основной отчёт: [audit-baseline.md](../../audit-baseline.md).

- `source-snapshot.json` — SHA-256 файлов исходного рабочего снимка; это не clean HEAD.
- `source-integrity.json` — заключительная проверка исходников: изменённых файлов нет.
- `targets*.dot/json`, `include-edges.json`, `includes.json`, `modules.dot` — графы и exact debt.
- `checks.json`, `check_*.log`, `script-tests.log` — фактические статические проверки.
- `build*.log/json`, `configure*.log` — сборка и configure; общий sage_tests не собран.
- `ctest.log`, `ctest-full.log`, `render*.log/json` — результаты, включая ошибки и timeout debugger.
- `runs.json`, `metrics.json`, `*-memory.json` — команды, настройки и raw samples процесса.
- `bench-*.log`, `bench-summary.json`, `incremental*.log/json` — фактические замеры.
- `player-fixture.json` — hashes копии ранее существовавшего selftest_project, использованной текущим SagePlayer.
- `run_evidence.py.txt` — точный локальный runner. Для повторения поместить его как
  `build/audit-m00/run_evidence.py` после configure/build и подготовки player fixture;
  он рассчитывает root по своему расположению. Root-run и gdb выполнены отдельно.

Полный рабочий patch и бинарники здесь не публикуются. Исходный patch и screenshots
остаются локально в `build/audit-m00/artifacts/`. ANSI escape sequences в raw logs
сохранены. Успешный exit debugger не означал бы успешность теста; текущая попытка
debugger завершилась timeout без stack trace. Подробные ограничения — в отчёте.
