# Стиль C

[MCU Template](README.md) · [Сборка и зависимости](build-system.md)

Проект использует [личный форк стиля C](https://github.com/nexnpvnk/c-code-style)
как submodule с зафиксированной версией в `tools/c-code-style`.
[Правила](../../tools/c-code-style/CODING_RULES.md), [конфигурация форматирования](../../tools/c-code-style/.clang-format)
и шаблоны [template.c](../../tools/c-code-style/template.c) и [template.h](../../tools/c-code-style/template.h) хранятся в подмодуле.

Для `clang-format` и `clangd` нужен LLVM 23.x, желательно одной версии.
Корневой `.clang-format` перенаправляет к конфигурации submodule.
Перед форматированием инициализируйте submodules командой из [раздела сборки](build-system.md).
LLVM здесь служит инструментом разработки. Прошивка по-прежнему собирается
Arm GNU Toolchain.

Codex использует [проектный адаптер skill](../../.agents/skills/c-code-style/SKILL.md)
вместе с [AGENTS.md](../../AGENTS.md). Адаптер ссылается на исходный skill и задаёт
нативные команды форматирования для PowerShell. Стиль применяется только
к собственному коду в рамках текущей задачи.

## Область применения

Перед изменением проверьте происхождение файла. Внешние библиотеки, файлы
поставщиков и сгенерированный код сохраняют исходное форматирование.
Это относится и к скопированным или адаптированным файлам за пределами
подмодулей. Перечень исключений приведён в [AGENTS.md](../../AGENTS.md).

## Обновление версии стиля

При намеренном обновлении подмодуля сначала просмотрите изменения.

```powershell
git submodule update --remote -- tools/c-code-style
git diff --submodule=log -- tools/c-code-style
```

Если новая версия подходит, подготовьте изменение указателя.

```powershell
git add tools/c-code-style
```

Сохраните новый указатель submodule коммитом
в репозитории прошивки. Обычный `git submodule update --init --recursive`
восстанавливает зафиксированную версию.
