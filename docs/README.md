# Документация nexnclxck-one-fw

[О проекте](../README_RU.md) · [English overview](../README.md)

## Владельцу часов

Начните с [руководства владельца](product/README.md). В нём описаны обе версии
часов, назначение кнопок и форматы показаний.

- [Выставить время и дату, синхронизировать секунды](product/README.md#как-выставить-время-и-дату)
- [Запустить таймер](product/settings.md#09-таймер) · [Поставить будильник](product/settings.md#10-будильник) · [Включить часовой сигнал](product/settings.md#06-звук)
- [Найти пункт меню по номеру](product/settings.md)
- [Выбрать эффект и режим прогона катодов](product/effects.md)
- [Изменить автопоказ](product/settings.md#07-автопоказ) или [настроить ночной режим](product/settings.md#08-ночной-режим)
- [Сбросить настройки при включении](product/README.md#сброс-настроек)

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

## Куда добавлять новые материалы

Действия пользователя и видимое поведение часов описывайте в `product/`.
Реализацию функций и ограничения конкретной платы размещайте в `firmware/`.
Общие решения для других MCU-проектов относятся к `template/`.
В README модуля оставляйте его назначение и ссылки на соответствующие страницы.
