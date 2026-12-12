/**
 * \file            bsp_settings.c
 * \brief           STM32F051 Flash page with a trailing CRC-16/CCITT-FALSE
 */

#include "bsp_settings.h"
#include "stm32f0xx.h"

#include <string.h>

#define FLASH_ERRORS (FLASH_SR_PGERR | FLASH_SR_WRPRTERR)

extern volatile uint16_t __settings_page[512];

/**
 * \brief           Compute the checksum over exactly the stored bytes
 * \param[in]       data: Record contents
 * \param[in]       size: Payload size in bytes
 * \return          CRC to program last
 */
static uint16_t prv_crc(const uint8_t* data, uint16_t size) {
    uint16_t crc = UINT16_MAX;

    for (uint16_t index = 0U; index < size; ++index) {
        crc ^= (uint16_t)data[index] << 8U;
        for (uint8_t bit = 0U; bit < 8U; ++bit) {
            crc = (uint16_t)((crc << 1U) ^ ((crc & 0x8000U) != 0U ? 0x1021U : 0U));
        }
    }
    return crc;
}

/**
 * \brief           Read one record and validate its checksum
 * \param[out]      data: Destination, usable only on success
 * \param[in]       size: Expected payload size in bytes
 * \return          True for a matching CRC
 */
bool bsp_settings_read(void* data, uint16_t size) {
    uint8_t* bytes = data;

    if (data == NULL || size == 0U || (size & 1U) != 0U || size >= sizeof(__settings_page)) {
        return false;
    }
    for (uint16_t offset = 0U; offset < size; offset += 2U) {
        uint16_t word = __settings_page[offset / 2U];

        memcpy(bytes + offset, &word, sizeof(word));
    }
    return prv_crc(data, size) == __settings_page[size / 2U];
}

/**
 * \brief           Complete a Flash operation before changing controller mode
 * \return          True if no programming or write protection error was reported
 */
static bool prv_complete(void) {
    while ((FLASH->SR & FLASH_SR_BSY) != 0U) {}
    return (FLASH->SR & FLASH_ERRORS) == 0U;
}

/**
 * \brief           Erase the settings page and optionally replace the record
 * \param[in]       data: Payload or NULL for erase only
 * \param[in]       size: Even payload size in bytes
 * \return          True if the requested operation completed successfully
 */
static bool prv_replace(const uint8_t* data, uint16_t size) {
    bool ok;
    uint16_t word;

    if ((FLASH->SR & FLASH_SR_BSY) != 0U) {
        return false;
    }
    if ((FLASH->CR & FLASH_CR_LOCK) != 0U) {
        FLASH->KEYR = FLASH_KEY1;
        FLASH->KEYR = FLASH_KEY2;
    }
    if ((FLASH->CR & FLASH_CR_LOCK) != 0U) {
        return false;
    }
    FLASH->SR = FLASH_ERRORS | FLASH_SR_EOP;
    FLASH->CR = FLASH_CR_PER;
    FLASH->AR = (uint32_t)__settings_page;
    FLASH->CR |= FLASH_CR_STRT;
    ok = prv_complete();
    FLASH->CR = 0U;
    if (data != NULL && ok) {
        FLASH->CR = FLASH_CR_PG;
        for (uint16_t offset = 0U; offset <= size; offset += 2U) {
            if (offset == size) {
                word = prv_crc(data, size);
            } else {
                memcpy(&word, data + offset, sizeof(word));
            }
            __settings_page[offset / 2U] = word;
            if (!prv_complete() || __settings_page[offset / 2U] != word) {
                ok = false;
                break;
            }
        }
    }
    FLASH->CR = 0U;
    FLASH->CR = FLASH_CR_LOCK;
    return ok;
}

/**
 * \brief           Replace one complete settings record
 * \param[in]       data: Payload in RAM
 * \param[in]       size: Payload size in bytes
 * \return          True on successful programming
 */
bool bsp_settings_write(const void* data, uint16_t size) {
    return data != NULL && size != 0U && (size & 1U) == 0U && size < sizeof(__settings_page) && prv_replace(data, size);
}

/**
 * \brief           Remove the saved record during factory reset
 * \return          True on successful erase
 */
bool bsp_settings_erase(void) {
    return prv_replace(NULL, 0U);
}
