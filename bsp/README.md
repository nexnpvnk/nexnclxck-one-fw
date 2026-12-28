# BSP STM32F051R8

BSP инициализирует плату и управляет периферией через регистры CMSIS.
Приложения работают с драйверами через [публичные интерфейсы](include/).

- [Порядок инициализации, выводы, DMA и приоритеты IRQ](../docs/firmware/hardware.md)
- [Регулятор HV и обработка отказов](../docs/firmware/high-voltage.md)
- [TIM1 и сканирование ламп](../docs/firmware/display.md)
- [Страница настроек и RTC](../docs/firmware/settings-storage.md)
- [Диагностика UART](../docs/firmware/cli.md) · [Исходники драйверов](src/) · [Конфигурация платы](include/bsp_board_config.h)

[Карта прошивки](../docs/firmware/README.md)
