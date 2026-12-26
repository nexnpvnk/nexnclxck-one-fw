#include "app_input.h"

#include <stddef.h>

#include "app_config.h"
#include "app_ui.h"

#include "bsp_board.h"
#include "bsp_buttons.h"
#include "bsp_time.h"

#include "lwbtn/lwbtn.h"

#define APP_INPUT_PERIOD_MS 5U

_Static_assert(APP_CFG_RESET_HOLD_MS > 0U && APP_CFG_LONG_PRESS_MS > 0U, "Button holds need a positive duration");

static lwbtn_btn_t buttons[BSP_BUTTON_COUNT];
static uint32_t presses[BSP_BUTTON_COUNT];
static bool long_press_reported[BSP_BUTTON_COUNT];
static uint32_t last_process_ms;
static bool consume_fn;

/* Translate board button identities into UI keys; GPIO and lwbtn stay private to input. */
static const app_ui_key_t ui_keys[] = {
    [BSP_BUTTON_RIGHT] = APP_UI_KEY_RIGHT,
    [BSP_BUTTON_OK] = APP_UI_KEY_OK,
    [BSP_BUTTON_LEFT] = APP_UI_KEY_LEFT,
    [BSP_BUTTON_LIGHT] = APP_UI_KEY_FN,
};

_Static_assert(sizeof(ui_keys) / sizeof(ui_keys[0]) == BSP_BUTTON_COUNT, "Map every board button to a UI key");

/**
 * \brief           Read the physical button state during foreground processing.
 * \param[in]       group: Button group, unused.
 * \param[in]       button: Button from the configured `buttons` array.
 * \return          `1` when pressed, otherwise `0`.
 */
static uint8_t prv_button_get_state(lwbtn_t* group, lwbtn_btn_t* button) {
    size_t idx = (size_t)(button - buttons);
    uint8_t pressed = (uint8_t)((bsp_buttons_get_pressed_mask() >> idx) & 1U);

    (void)group;

    if (idx == BSP_BUTTON_LIGHT && consume_fn) {
        consume_fn = pressed != 0U;
        return 0U;
    }
    return pressed;
}

/**
 * \brief           Check Fn once at power-up, before enabling the converter
 * \return          True for a continuous hold of at least `APP_CFG_RESET_HOLD_MS`
 */
bool app_input_reset_requested(void) {
    uint32_t start = bsp_time_ms();

    if (bsp_board_take_power_on()) {
        while ((bsp_buttons_get_pressed_mask() & (1U << BSP_BUTTON_LIGHT)) != 0U) {
            if ((uint32_t)(bsp_time_ms() - start) >= APP_CFG_RESET_HOLD_MS) {
                consume_fn = true;
                return true;
            }
        }
    } else {
        consume_fn = (bsp_buttons_get_pressed_mask() & (1U << BSP_BUTTON_LIGHT)) != 0U;
    }
    return false;
}

/**
 * \brief           Report one long press using the duration tracked by lwbtn.
 * \param[in]       idx: Valid index into the `buttons` array.
 */
static void prv_report_long_press(size_t idx) {
    if (!long_press_reported[idx] && lwbtn_is_btn_pressed_at_least(&buttons[idx], APP_CFG_LONG_PRESS_MS)) {
        long_press_reported[idx] = true;
        app_ui_handle_input(ui_keys[idx], APP_UI_EVENT_LONG_PRESS);
    }
}

/**
 * \brief           Forward debounced button events to the UI.
 * \param[in]       group: Button group, unused.
 * \param[in]       button: Button from the configured `buttons` array.
 * \param[in]       event: Event reported by lwbtn.
 */
static void prv_button_event(lwbtn_t* group, lwbtn_btn_t* button, lwbtn_evt_t event) {
    size_t idx = (size_t)(button - buttons);

    (void)group;

    switch (event) {
        case LWBTN_EVT_ONPRESS:
            ++presses[idx];
            long_press_reported[idx] = false;

            app_ui_handle_input(ui_keys[idx], APP_UI_EVENT_PRESS);
            break;

        case LWBTN_EVT_ONRELEASE:
            /* Duration is still available here and includes release debounce.
             * Report a newly reached threshold before RELEASE clears the UI hold state. */
            prv_report_long_press(idx);
            app_ui_handle_input(ui_keys[idx], APP_UI_EVENT_RELEASE);
            break;

        default:
            break;
    }
}

/**
 * \brief           Initialize foreground button processing.
 * \return          `true` on successful lwbtn initialization, otherwise `false`.
 */
bool app_input_init(void) {
    last_process_ms = bsp_time_ms();

    return lwbtn_init(buttons, BSP_BUTTON_COUNT, prv_button_get_state, prv_button_event) != 0U;
}

/**
 * \brief           Poll buttons and report long presses at the input processing cadence.
 */
void app_input_process(void) {
    size_t idx;
    uint32_t now = bsp_time_ms();

    if ((uint32_t)(now - last_process_ms) < APP_INPUT_PERIOD_MS) {
        return;
    }

    last_process_ms = now;

    (void)lwbtn_process(now);

    for (idx = 0; idx < BSP_BUTTON_COUNT; ++idx) {
        prv_report_long_press(idx);
    }
}

/**
 * \brief           Snapshot physical and accepted key states without advancing debounce
 * \param[out]      keys: One entry per logical UI key
 */
void app_input_get_status(app_input_key_status_t keys[APP_UI_KEY_COUNT]) {
    uint8_t raw;

    if (keys == NULL) {
        return;
    }
    raw = bsp_buttons_get_pressed_mask();
    for (size_t idx = 0U; idx < BSP_BUTTON_COUNT; ++idx) {
        const bool pressed = lwbtn_is_btn_active(&buttons[idx]) != 0U;

        keys[ui_keys[idx]] = (app_input_key_status_t){
            .presses = presses[idx],
            .raw = (raw & (1U << idx)) != 0U,
            .pressed = pressed,
            .held = pressed && long_press_reported[idx],
        };
    }
}
