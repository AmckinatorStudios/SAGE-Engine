# Проверка перед публикацией изменений — 3 декабря 2026

Канал: Development Build. Это не релизная валидация и не решение о Stable.

Проверки текущих исходников:

- `git diff HEAD~4 HEAD --check`: успешно.
- `python scripts/check_layers.py`: успешно, существующая база архитектурного долга сохранена.
- `python -X utf8 scripts/check_rhi_boundary.py`: успешно.
- `python -X utf8 scripts/check_components.py`: успешно, 0 нарушений.
- `python -X utf8 -m unittest discover -s scripts/tests -v`: 9 тестов успешно.

`ctest --test-dir build/development --output-on-failure` на существующих
бинарниках: 14 из 15 наборов успешно. В `sage_tests` прошло 1628 из 1650
тестов, 22 провалено. Вывод содержит ошибки доступа к временным файлам,
проверки UI, путей, конфигурации и аудиоданных; причины всех падений не
установлены. Полный локальный журнал: `build/development/Testing/Temporary/LastTest.log`.
Render, texture upload, shader lifetime и MinGW startup прошли.

Новая сборка не запускалась. Соответствие существующих бинарников всем
опубликованным исходникам не подтверждено. Ручные проверки проекта и
Play/Stop не выполнялись. Перед релизом нужны чистая сборка и полная
валидация с исправлением или документированием оставшихся проблем.
