# Документация nexnclxck-one-fw

[О проекте](../README_RU.md) · [English overview](../README.md)

## Владельцу часов

[Руководство владельца](product/README.md) подходит для часов с четырьмя и шестью лампами.
На плате кнопка **FN** подписана **LIGHT**.

| Что хочется сделать | Где посмотреть |
| --- | --- |
| Настроить часы впервые | [Кнопки](product/README.md#быстрый-доступ) · [Время и дата](product/README.md#как-выставить-время-и-дату) · [Точная минута](product/README.md#как-синхронизировать-секунды) |
| Разобраться в цифрах | [Экраны](product/README.md#что-показывают-лампы) · [Коды меню](product/settings.md#разделы-меню) · [Переходы](product/effects.md) |
| Приглушить свет | [Яркость](product/README.md#быстрая-регулировка-яркости) · [Автояркость](product/settings.md#05-автояркость) · [Ночной режим](product/settings.md#08-ночной-режим) |
| Настроить подсветку | [Эффекты подсветки](product/settings.md#02-подсветка) · [Палитра](product/settings.md#палитра) |
| Управлять сигналами | [Таймер](product/settings.md#09-таймер) · [Будильник](product/settings.md#10-будильник) · [Звук](product/settings.md#06-звук) |
| Оставить только время | [Автопоказ](product/settings.md#07-автопоказ) · [Зачем перебираются цифры](product/effects.md#профилактика-отравления-катодов) |
| Разобраться с неполадкой | [Частые вопросы](product/README.md#если-что-то-пошло-не-так) · [Что сохраняется](product/README.md#что-сохраняется) · [Сброс](product/README.md#сброс-настроек) |

## Разработчику прошивки

[Карта прошивки](firmware/README.md) связывает узлы платы с программными модулями.

- [Запуск и основной цикл](firmware/architecture.md) · [Периферия и IRQ](firmware/hardware.md)
- [Профили на четыре и шесть ламп](firmware/display-profiles.md) · [Формирование кадра и сканирование](firmware/display.md)
- [Регулятор HV](firmware/high-voltage.md) · [Датчик BME280](firmware/environment.md)
- [Flash и RTC](firmware/settings-storage.md) · [Команды UART](firmware/cli.md)

## MCU Template

[Структура MCU-проекта](template/README.md) описывает границы модулей и то,
что потребуется изменить при переносе на другую плату.

- [Сборка, зависимости и цели OpenOCD](template/build-system.md)
- [Версии прошивки, Conventional Commits и выпуск](template/versioning.md)
- [Правила C и настройка инструментов](template/coding-style.md)
- [uControl — концепция сервисного инструмента](template/service-tool.md)

## Куда добавлять новые материалы

Действия пользователя и видимое поведение часов описывайте в `product/`.
Реализацию функций и ограничения конкретной платы размещайте в `firmware/`.
Общие решения для других MCU-проектов относятся к `template/`.
В README модуля оставляйте его назначение и ссылки на соответствующие страницы.
