#include "app_cli_display.h"

#include <stddef.h>
#include <stdint.h>

#include "app_cli_args.h"
#include "app_display.h"
#include "app_ui.h"
#include "wsh_shell.h"

enum { OPT_DEFAULT, OPT_HELP, OPT_BRIGHTNESS, OPT_REFRESH_RATE, OPT_BLANKING_TIME, OPT_END };

static const WshShellOption_t read_opts[] = {
    {OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_READ, "Show display status and parameters")},
    {OPT_HELP, WSH_SHELL_OPT_HELP()},
    {OPT_END, WSH_SHELL_OPT_END()},
};

static const WshShellOption_t set_opts[] = {
    {OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_WRITE, "Set one or more display parameters")},
    {OPT_HELP, WSH_SHELL_OPT_HELP()},
    {OPT_BRIGHTNESS,
     WSH_SHELL_OPT_STR(
         WSH_SHELL_OPT_ACCESS_WRITE,
         "-b",
         "--brightness",
         "Display brightness (0..100%; digits and separators)"
     )},
    {OPT_REFRESH_RATE,
     WSH_SHELL_OPT_STR(
         WSH_SHELL_OPT_ACCESS_WRITE,
         "-r",
         "--refresh-rate",
         "Full scan refresh rate in Hz (1..400; blanking time must fit the slot)"
     )},
    {OPT_BLANKING_TIME,
     WSH_SHELL_OPT_STR(
         WSH_SHELL_OPT_ACCESS_WRITE,
         "-t",
         "--blanking-time",
         "Anode blanking in us (0..65535; must be shorter than the slot)"
     )},
    {OPT_END, WSH_SHELL_OPT_END()},
};

static const WshShellOption_t exercise_opts[] = {
    {OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_WRITE, "Start a cathode exercise cycle")},
    {OPT_HELP, WSH_SHELL_OPT_HELP()},
    {OPT_END, WSH_SHELL_OPT_END()},
};

enum { EFFECT_DEFAULT, EFFECT_HELP, EFFECT_MAIN, EFFECT_SECONDS, EFFECT_POINTS, EFFECT_EXERCISE, EFFECT_END };

static const WshShellOptionEnum_t effect_choices = {app_ui_effect_names, APP_UI_EFFECT_COUNT};
static const WshShellOptionEnum_t points_choices = {app_ui_points_names, APP_UI_POINTS_COUNT};
static const WshShellOptionEnum_t exercise_choices = {app_ui_exercise_names, APP_UI_EXERCISE_COUNT};

static const WshShellOption_t effect_opts[] = {
    {EFFECT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_READ, "Show settings")},
    {EFFECT_HELP, WSH_SHELL_OPT_HELP()},
    {EFFECT_MAIN, WSH_SHELL_OPT_ENUM(WSH_SHELL_OPT_ACCESS_WRITE, "-m", "--mode", &effect_choices, "Main transition")},
    {EFFECT_SECONDS,
     WSH_SHELL_OPT_ENUM(WSH_SHELL_OPT_ACCESS_WRITE, "-s", "--seconds", &effect_choices, "Seconds transition")},
    {EFFECT_POINTS,
     WSH_SHELL_OPT_ENUM(WSH_SHELL_OPT_ACCESS_WRITE, "-p", "--points", &points_choices, "Separator effect")},
    {EFFECT_EXERCISE,
     WSH_SHELL_OPT_ENUM(WSH_SHELL_OPT_ACCESS_WRITE, "-x", "--exercise", &exercise_choices, "Cathode exercise")},
    {EFFECT_END, WSH_SHELL_OPT_END()},
};

static WSH_SHELL_RET_STATE_t prv_print_status(void) {
    app_display_status_t status;
    if (!app_display_get_status(&status)) {
        WSH_SHELL_PRINT_ERR("Display unavailable; check startup profile\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    WSH_SHELL_PRINT_SYS(
        "Scan state   : %s\n"
        "Brightness   : %u.%u %%\n"
        "Refresh rate : %u Hz (full scan target)\n"
        "Blanking     : %u us\n"
        "Separators   : %s (multiplexed RTC gate)\n",
        status.running ? "running" : "stopped",
        (unsigned)(status.brightness_pm / 10U),
        (unsigned)(status.brightness_pm % 10U),
        (unsigned)status.refresh_rate_hz,
        (unsigned)status.blanking_time_us,
        status.separators_on ? "on" : "off"
    );
    return WSH_SHELL_RET_STATE_SUCCESS;
}

/**
 * \brief           Show display status after validating command syntax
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
    app_cli_args_result_t args_result = app_cli_collect_args(cmd, argc, argv, ctx, NULL, 0U);

    if (args_result != APP_CLI_ARGS_READY) {
        return args_result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    return prv_print_status();
}

/**
 * \brief           Validate and publish the complete display parameter combination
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
    app_display_status_t current;
    nixie_status_t result;
    app_cli_args_result_t args_result;
    uint32_t brightness = 0U;
    uint32_t refresh_rate = 0U;
    uint32_t blanking_time = 0U;
    uint16_t brightness_pm;
    uint16_t refresh_rate_hz;
    uint16_t blanking_time_us;
    const char* values[OPT_END];
    const char* brightness_text;
    const char* refresh_rate_text;
    const char* blanking_time_text;

    args_result = app_cli_collect_args(cmd, argc, argv, ctx, values, WSH_SHELL_ARR_LEN(values));
    if (args_result != APP_CLI_ARGS_READY) {
        return args_result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    brightness_text = values[OPT_BRIGHTNESS];
    refresh_rate_text = values[OPT_REFRESH_RATE];
    blanking_time_text = values[OPT_BLANKING_TIME];
    if (brightness_text == NULL && refresh_rate_text == NULL && blanking_time_text == NULL) {
        WSH_SHELL_PRINT_WARN("Specify --brightness, --refresh-rate or --blanking-time; see display set --help\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (!app_cli_read_optional_decimal(brightness_text, "--brightness", 0U, 100U, &brightness) ||
        !app_cli_read_optional_decimal(
            refresh_rate_text,
            "--refresh-rate",
            APP_DISPLAY_REFRESH_RATE_MIN_HZ,
            APP_DISPLAY_REFRESH_RATE_MAX_HZ,
            &refresh_rate
        ) ||
        !app_cli_read_optional_decimal(blanking_time_text, "--blanking-time", 0U, UINT16_MAX, &blanking_time)) {
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (!app_display_get_status(&current)) {
        WSH_SHELL_PRINT_ERR("Display unavailable; check startup profile\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    brightness_pm = brightness_text != NULL ? (uint16_t)(brightness * 10U) : current.brightness_pm;
    refresh_rate_hz = refresh_rate_text != NULL ? (uint16_t)refresh_rate : current.refresh_rate_hz;
    blanking_time_us = blanking_time_text != NULL ? (uint16_t)blanking_time : current.blanking_time_us;
    /* Validate the complete combination before changing any setting. */
    result = app_display_set_parameters(brightness_pm, refresh_rate_hz, blanking_time_us);
    if (result == NIXIE_INVALID_TIMING) {
        WSH_SHELL_PRINT_WARN(
            "Refresh-rate/blanking-time combination does not fit the scan slot or timer period; "
            "settings unchanged\n"
        );
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (result == NIXIE_BUSY) {
        WSH_SHELL_PRINT_WARN("A display frame is pending; settings unchanged, retry command\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    if (result != NIXIE_OK) {
        WSH_SHELL_PRINT_ERR("Display parameters rejected: %s; settings unchanged\n", nixie_status_name(result));
        return WSH_SHELL_RET_STATE_ERROR;
    }
    WSH_SHELL_PRINT_INFO("Display parameters accepted\n");
    return prv_print_status();
}

static const WshShellCmd_t set_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "set",
    .Descr = "Set display brightness and scan timing",
    .Options = set_opts,
    .OptNum = WSH_SHELL_ARR_LEN(set_opts),
    .Handler = prv_set_handler,
};

/**
 * \brief           Request one cathode exercise cycle
 * \param[in]       cmd: Command descriptor.
 * \param[in]       argc: Argument count.
 * \param[in]       argv: Argument vector.
 * \param[in]       ctx: Shell context.
 * \return          Shell command result.
 */
static WSH_SHELL_RET_STATE_t prv_exercise_handler(
    const WshShellCmd_t* cmd,
    WshShell_Size_t argc,
    const WshShell_Char_t* argv[],
    void* ctx
) {
    app_cli_args_result_t args_result = app_cli_collect_args(cmd, argc, argv, ctx, NULL, 0U);

    if (args_result != APP_CLI_ARGS_READY) {
        return args_result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    switch (app_ui_request_cathode_exercise()) {
        case NIXIE_OK:
            WSH_SHELL_PRINT_INFO("Cathode exercise requested\n");
            return WSH_SHELL_RET_STATE_SUCCESS;
        case NIXIE_BUSY:
            WSH_SHELL_PRINT_WARN("Cathode exercise or manual display control already active\n");
            return WSH_SHELL_RET_STATE_WARNING;
        default:
            WSH_SHELL_PRINT_WARN("Cathode exercise requires an active display at nonzero brightness\n");
            return WSH_SHELL_RET_STATE_WARNING;
    }
}

static const WshShellCmd_t exercise_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "exercise",
    .Descr = "Run cathode exercise once",
    .Options = exercise_opts,
    .OptNum = WSH_SHELL_ARR_LEN(exercise_opts),
    .Handler = prv_exercise_handler,
};

/** \brief Read or update the display effect settings. */
static WSH_SHELL_RET_STATE_t prv_effect_handler(
    const WshShellCmd_t* cmd,
    WshShell_Size_t argc,
    const WshShell_Char_t* argv[],
    void* ctx
) {
    app_ui_effect_settings_t settings = app_ui_get_effect_settings();
    const char* values[EFFECT_END];
    app_cli_args_result_t result = app_cli_collect_args(cmd, argc, argv, ctx, values, WSH_SHELL_ARR_LEN(values));

    if (result != APP_CLI_ARGS_READY) {
        return result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (values[EFFECT_MAIN] != NULL ||
        values[EFFECT_SECONDS] != NULL ||
        values[EFFECT_POINTS] != NULL ||
        values[EFFECT_EXERCISE] != NULL) {
        settings.effect = app_cli_enum_index(&effect_choices, values[EFFECT_MAIN], settings.effect);
        settings.seconds = app_cli_enum_index(&effect_choices, values[EFFECT_SECONDS], settings.seconds);
        settings.points = app_cli_enum_index(&points_choices, values[EFFECT_POINTS], settings.points);
        settings.exercise = app_cli_enum_index(&exercise_choices, values[EFFECT_EXERCISE], settings.exercise);
        if (!app_ui_set_effect_settings(&settings)) {
            return WSH_SHELL_RET_STATE_ERR_PARAM;
        }
    }
    WSH_SHELL_PRINT_SYS(
        "Mode: %s | Seconds: %s | Points: %s | Exercise: %s\n",
        app_ui_effect_names[settings.effect],
        app_ui_effect_names[settings.seconds],
        app_ui_points_names[settings.points],
        app_ui_exercise_names[settings.exercise]
    );
    return WSH_SHELL_RET_STATE_SUCCESS;
}

static const WshShellCmd_t effect_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "effect",
    .Descr = "Display effects",
    .Options = effect_opts,
    .OptNum = WSH_SHELL_ARR_LEN(effect_opts),
    .Handler = prv_effect_handler,
};

static const WshShellCmd_t* const subcommands[] = {&set_cmd, &exercise_cmd, &effect_cmd};

const WshShellCmd_t app_cli_display_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "display",
    .Descr = "Nixie display status and parameters",
    .Options = read_opts,
    .OptNum = WSH_SHELL_ARR_LEN(read_opts),
    .Handler = prv_read_handler,
    .SubCmds = subcommands,
    .SubCmdNum = WSH_SHELL_ARR_LEN(subcommands),
};
