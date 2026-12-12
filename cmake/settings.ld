/* Supplement the platform script. The last KiB is never part of the load image. */
__settings_page = ORIGIN(FLASH) + LENGTH(FLASH) - 1024;
ASSERT(_sidata + (_edata - _sdata) <= __settings_page, "Firmware overlaps the settings page")
