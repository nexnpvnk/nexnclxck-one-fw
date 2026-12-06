#include "app_cli_light.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "app_cli_args.h"
#include "app_light.h"
#include "wsh_shell.h"

enum { OPT_DEFAULT, OPT_HELP, OPT_EFFECT, OPT_PRIMARY, OPT_SECONDARY, OPT_SPEED, OPT_BRIGHTNESS, OPT_END };

static const WshShellOptionEnum_t effect_choices = {
    .Values = ledfx_effect_names,
    .Count = LEDFX_EFFECT_COUNT,
};

static const WshShellOption_t read_opts[] = {
    {OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_READ, "Show lighting parameters")},
    {OPT_HELP, WSH_SHELL_OPT_HELP()},
    {OPT_END, WSH_SHELL_OPT_END()},
};

static const WshShellOption_t reset_opts[] = {
    {OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_WRITE, "Restore startup lighting parameters")},
    {OPT_HELP, WSH_SHELL_OPT_HELP()},
    {OPT_END, WSH_SHELL_OPT_END()},
};

static const WshShellOption_t set_opts[] = {
    {OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_WRITE, "Set one or more lighting parameters")},
    {OPT_HELP, WSH_SHELL_OPT_HELP()},
    {OPT_EFFECT, WSH_SHELL_OPT_ENUM(WSH_SHELL_OPT_ACCESS_WRITE, "-e", "--effect", &effect_choices, "Lighting effect")},
    {OPT_PRIMARY, WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "", "--primary", "Primary color (0xRRGGBB)")},
    {OPT_SECONDARY, WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "", "--secondary", "Secondary color (0xRRGGBB)")},
    {OPT_SPEED,
     WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "-s", "--speed", "Effect speed (0..255; higher is faster)")},
    {OPT_BRIGHTNESS,
     WSH_SHELL_OPT_STR(
         WSH_SHELL_OPT_ACCESS_WRITE,
         "-b",
         "--brightness",
         "Lighting brightness (0..255; 0 turns lighting off)"
     )},
    {OPT_END, WSH_SHELL_OPT_END()},
};

static bool prv_parse_effect(const char* text, ledfx_effect_t* effect) {
    for (unsigned effect_idx = 0U; effect_idx < LEDFX_EFFECT_COUNT; ++effect_idx) {
        if (strcmp(text, ledfx_effect_names[effect_idx]) == 0) {
            *effect = (ledfx_effect_t)effect_idx;
            return true;
        }
    }
    return false;
}

/**
 * \brief           Parse a color written as exactly six hexadecimal digits after `0x` or `0X`
 * \param[in]       text: Non-null option value.
 * \param[out]      color: Destination, written only on success.
 * \return          `true` for a valid color, otherwise `false`.
 */
static bool prv_parse_color(const char* text, ledfx_rgb_t* color) {
    uint32_t rgb = 0U;

    if (text[0] != '0' || (text[1] != 'x' && text[1] != 'X')) {
        return false;
    }

    for (size_t idx = 2U; idx < 8U; ++idx) {
        uint32_t digit;
        char character = text[idx];

        if (character >= '0' && character <= '9') {
            digit = (uint32_t)(character - '0');
        } else if (character >= 'a' && character <= 'f') {
            digit = (uint32_t)(character - 'a') + 10U;
        } else if (character >= 'A' && character <= 'F') {
            digit = (uint32_t)(character - 'A') + 10U;
        } else {
            return false;
        }
        rgb = (rgb << 4U) | digit;
    }

    if (text[8] != '\0') {
        return false;
    }
    *color = (ledfx_rgb_t){
        .r = (uint8_t)(rgb >> 16U),
        .g = (uint8_t)(rgb >> 8U),
        .b = (uint8_t)rgb,
    };
    return true;
}

static WSH_SHELL_RET_STATE_t prv_print_status(void) {
    app_light_status_t status;
    if (!app_light_get_status(&status)) {
        WSH_SHELL_PRINT_ERR("Lighting unavailable\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    const char* effect_name =
        (unsigned)status.effect < LEDFX_EFFECT_COUNT ? ledfx_effect_names[status.effect] : "unknown";
    WSH_SHELL_PRINT_SYS(
        "LEDs       : %u\n"
        "Effect     : %s\n"
        "Primary    : 0x%02X%02X%02X\n"
        "Secondary  : 0x%02X%02X%02X\n"
        "Speed      : %u/255\n"
        "Brightness : %u/255\n",
        (unsigned)status.led_count,
        effect_name,
        (unsigned)status.primary.r,
        (unsigned)status.primary.g,
        (unsigned)status.primary.b,
        (unsigned)status.secondary.r,
        (unsigned)status.secondary.g,
        (unsigned)status.secondary.b,
        (unsigned)status.speed,
        (unsigned)status.brightness
    );
    return WSH_SHELL_RET_STATE_SUCCESS;
}

/**
 * \brief           Show lighting status after collecting the command arguments
 * \param[in]       cmd: Command descriptor
 * \param[in]       argc: Argument count
 * \param[in]       argv: Argument vector
 * \param[in]       ctx: Shell context
 * \return          Shell command result
 */
static WSH_SHELL_RET_STATE_t prv_read_handler(
    const WshShellCmd_t* cmd,
    WshShell_Size_t argc,
    const WshShell_Char_t* argv[],
    void* ctx
) {
    app_cli_args_result_t result = app_cli_collect_args(cmd, argc, argv, ctx, NULL, 0U);

    if (result != APP_CLI_ARGS_READY) {
        return result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    return prv_print_status();
}

/**
 * \brief           Restore startup lighting parameters after validating command syntax
 * \param[in]       cmd: Command descriptor
 * \param[in]       argc: Argument count
 * \param[in]       argv: Argument vector
 * \param[in]       ctx: Shell context
 * \return          Shell command result
 */
static WSH_SHELL_RET_STATE_t prv_reset_handler(
    const WshShellCmd_t* cmd,
    WshShell_Size_t argc,
    const WshShell_Char_t* argv[],
    void* ctx
) {
    app_cli_args_result_t result = app_cli_collect_args(cmd, argc, argv, ctx, NULL, 0U);

    if (result != APP_CLI_ARGS_READY) {
        return result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (!app_light_reset()) {
        WSH_SHELL_PRINT_ERR("Lighting unavailable\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    WSH_SHELL_PRINT_INFO("Startup lighting parameters restored\n");
    return prv_print_status();
}

/**
 * \brief           Validate all requested lighting parameters before applying any change
 * \param[in]       cmd: Command descriptor
 * \param[in]       argc: Argument count
 * \param[in]       argv: Argument vector
 * \param[in]       ctx: Shell context
 * \return          Shell command result
 */
static WSH_SHELL_RET_STATE_t prv_set_handler(
    const WshShellCmd_t* cmd,
    WshShell_Size_t argc,
    const WshShell_Char_t* argv[],
    void* ctx
) {
    app_light_status_t desired;
    app_cli_args_result_t result;
    uint32_t value;
    const char* values[OPT_END];

    result = app_cli_collect_args(cmd, argc, argv, ctx, values, WSH_SHELL_ARR_LEN(values));
    if (result != APP_CLI_ARGS_READY) {
        return result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (values[OPT_EFFECT] == NULL &&
        values[OPT_PRIMARY] == NULL &&
        values[OPT_SECONDARY] == NULL &&
        values[OPT_SPEED] == NULL &&
        values[OPT_BRIGHTNESS] == NULL) {
        WSH_SHELL_PRINT_WARN("Specify lighting parameters; see light set --help\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }

    if (!app_light_get_status(&desired)) {
        WSH_SHELL_PRINT_ERR("Lighting unavailable\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    if (values[OPT_EFFECT] != NULL && !prv_parse_effect(values[OPT_EFFECT], &desired.effect)) {
        WSH_SHELL_PRINT_WARN("Unknown --effect; see light set --help\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (values[OPT_PRIMARY] != NULL && !prv_parse_color(values[OPT_PRIMARY], &desired.primary)) {
        WSH_SHELL_PRINT_WARN("Invalid primary color: expected 0xRRGGBB\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (values[OPT_SECONDARY] != NULL && !prv_parse_color(values[OPT_SECONDARY], &desired.secondary)) {
        WSH_SHELL_PRINT_WARN("Invalid secondary color: expected 0xRRGGBB\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    value = desired.speed;
    if (!app_cli_read_optional_decimal(values[OPT_SPEED], "--speed", 0U, UINT8_MAX, &value)) {
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    desired.speed = (uint8_t)value;

    value = desired.brightness;
    if (!app_cli_read_optional_decimal(values[OPT_BRIGHTNESS], "--brightness", 0U, UINT8_MAX, &value)) {
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    desired.brightness = (uint8_t)value;

    /* All values are validated. These foreground-only setters cannot fail
     * after successful status read; rendering resumes after the command. */
    if ((values[OPT_EFFECT] != NULL && !app_light_set_effect(desired.effect)) ||
        ((values[OPT_PRIMARY] != NULL || values[OPT_SECONDARY] != NULL) &&
         !app_light_set_colors(desired.primary, desired.secondary)) ||
        (values[OPT_SPEED] != NULL && !app_light_set_speed(desired.speed)) ||
        (values[OPT_BRIGHTNESS] != NULL && !app_light_set_brightness(desired.brightness))) {
        WSH_SHELL_PRINT_ERR("Failed to apply lighting parameters\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    WSH_SHELL_PRINT_INFO("Lighting parameters accepted\n");
    return prv_print_status();
}

static const WshShellCmd_t set_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "set",
    .Descr = "Set lighting effect, colors, speed or brightness",
    .Options = set_opts,
    .OptNum = WSH_SHELL_ARR_LEN(set_opts),
    .Handler = prv_set_handler,
};

static const WshShellCmd_t reset_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "reset",
    .Descr = "Restore startup lighting parameters and restart the effect",
    .Options = reset_opts,
    .OptNum = WSH_SHELL_ARR_LEN(reset_opts),
    .Handler = prv_reset_handler,
};

static const WshShellCmd_t* const subcommands[] = {&set_cmd, &reset_cmd};

const WshShellCmd_t app_cli_light_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "light",
    .Descr = "WS2812 lighting parameters",
    .Options = read_opts,
    .OptNum = WSH_SHELL_ARR_LEN(read_opts),
    .Handler = prv_read_handler,
    .SubCmds = subcommands,
    .SubCmdNum = WSH_SHELL_ARR_LEN(subcommands),
};
