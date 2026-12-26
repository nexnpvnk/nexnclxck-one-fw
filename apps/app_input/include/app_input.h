#ifndef APP_INPUT_H
#define APP_INPUT_H

#include <stdbool.h>
#include <stdint.h>

#include "app_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/** \brief           Foreground state of one logical key since boot */
typedef struct {
    uint32_t presses; /*!< Debounced press count, including long presses. */
    bool raw;         /*!< Physical input before debounce and startup suppression. */
    bool pressed;     /*!< Debounced press accepted by the input handler. */
    bool held;        /*!< Long press reported during the current press. */
} app_input_key_status_t;

bool app_input_reset_requested(void);
bool app_input_init(void);
void app_input_process(void);
void app_input_get_status(app_input_key_status_t keys[APP_UI_KEY_COUNT]);

#ifdef __cplusplus
}
#endif

#endif /* APP_INPUT_H */
