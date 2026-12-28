# app_display

Модуль принимает логические кадры от `app_ui`, применяет яркость и тайминги
и передаёт план сканирования через `nixie` в `bsp_nixie`.
[Аппаратный профиль](src/display_profile.c) фиксируется при сборке.

- [Профили панелей, разводка и пример на четыре лампы](../../docs/firmware/display-profiles.md)
- [Формат кадра, мигание и расчёт сканирования](../../docs/firmware/display.md)
- [Блок DISPLAY на панели `info -w`](../../docs/firmware/cli.md#панель-в-реальном-времени)
- [Экраны и кнопки](../../docs/product/README.md) · [Меню настроек](../../docs/product/settings.md) · [Эффекты](../../docs/product/effects.md)

[Карта прошивки](../../docs/firmware/README.md)
