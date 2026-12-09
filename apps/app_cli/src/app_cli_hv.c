#include "app_cli_hv.h"

#include "app_cli.h"
#include "app_cli_args.h"
#include "app_hv.h"

#include "bsp_hv.h"

enum { OPT_DEFAULT, OPT_HELP, OPT_WATCH, OPT_VOLTAGE, OPT_FREQUENCY, OPT_END };

static const WshShellOption_t read_opts[] = {
    {OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_READ, "Show HV status")},
    {OPT_HELP, WSH_SHELL_OPT_HELP()},
    {OPT_WATCH,
     WSH_SHELL_OPT_WO_PARAM(
         WSH_SHELL_OPT_ACCESS_READ,
         "-w",
         "--watch",
         "Watch voltage, duty, PWM/ADC rates and faults once per second"
     )},
    {OPT_END, WSH_SHELL_OPT_END()},
};

static const WshShellOption_t control_opts[] = {
    {OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_WRITE, "Change HV state")},
    {OPT_HELP, WSH_SHELL_OPT_HELP()},
    {OPT_END, WSH_SHELL_OPT_END()},
};

static const WshShellOption_t set_opts[] = {
    {OPT_DEFAULT, WSH_SHELL_OPT_NO(WSH_SHELL_OPT_ACCESS_WRITE, "Set HV voltage or PWM frequency")},
    {OPT_HELP, WSH_SHELL_OPT_HELP()},
    {OPT_VOLTAGE, WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "-v", "--voltage", "170..220 V")},
    {OPT_FREQUENCY,
     WSH_SHELL_OPT_STR(WSH_SHELL_OPT_ACCESS_WRITE, "-f", "--frequency", "PWM frequency in Hz (20000..50000)")},
    {OPT_END, WSH_SHELL_OPT_END()},
};

static uint32_t last_samples;

static const char* prv_state_name(app_hv_state_t state) {
    switch (state) {
        case APP_HV_OFF:
            return "OFF";
        case APP_HV_STARTING:
            return "STARTING";
        case APP_HV_RUNNING:
            return "RUNNING";
        case APP_HV_FAULT:
            return "FAULT";
        default:
            return "UNKNOWN";
    }
}

static const char* prv_fault_name(app_hv_fault_t fault) {
    switch (fault) {
        case APP_HV_FAULT_NONE:
            return "NONE";
        case APP_HV_FAULT_INIT:
            return "INIT";
        case APP_HV_FAULT_BSP:
            return "BSP";
        case APP_HV_FAULT_NO_REGULATION:
            return "NO_REGULATION";
        default:
            return "UNKNOWN";
    }
}

static const char* prv_bsp_fault_name(uint8_t fault) {
    switch ((bsp_hv_fault_t)fault) {
        case BSP_HV_FAULT_NONE:
            return "NONE";
        case BSP_HV_FAULT_INIT:
            return "INIT";
        case BSP_HV_FAULT_OVERVOLTAGE:
            return "OVERVOLTAGE";
        case BSP_HV_FAULT_TIMEOUT:
            return "TIMEOUT";
        case BSP_HV_FAULT_SHUTDOWN:
            return "SHUTDOWN";
        default:
            return "UNKNOWN";
    }
}

static void prv_print_status(const app_hv_status_t* status) {
    WSH_SHELL_PRINT_SYS(
        "State            : %s\n"
        "Enable requested : %s (automatic retry %s)\n"
        "Target           : %u V\n"
        "Output           : %lu.%03lu V\n"
        "Filtered output  : %lu.%03lu V\n"
        "Duty             : %u.%01u%% (limit %u.%01u%%)\n"
        "PWM frequency    : %lu Hz\n"
        "ADC              : %u\n"
        "PWM available    : %s\n"
        "Fault            : %s / %s\n",
        prv_state_name(status->state),
        status->requested_enabled ? "yes" : "no",
        status->requested_enabled ? "enabled" : "disabled",
        (unsigned)status->target_v,
        (unsigned long)(status->voltage_mv / 1000U),
        (unsigned long)(status->voltage_mv % 1000U),
        (unsigned long)(status->filtered_mv / 1000U),
        (unsigned long)(status->filtered_mv % 1000U),
        (unsigned)(status->duty_permille / 10U),
        (unsigned)(status->duty_permille % 10U),
        (unsigned)(status->duty_limit_permille / 10U),
        (unsigned)(status->duty_limit_permille % 10U),
        (unsigned long)status->pwm_frequency_hz,
        (unsigned)status->adc_raw,
        status->pwm_available ? "yes" : "no",
        prv_fault_name(status->fault),
        prv_bsp_fault_name(status->bsp_fault)
    );
}

static void prv_print_watch_status(const app_hv_status_t* status, const char* rate) {
    WSH_SHELL_PRINT_SYS(
        "HV %s | Out/Set: %lu.%03lu/%u V | Duty: %u.%01u%% | PWM: %lu Hz | ADC: %s | %s/%s\n",
        prv_state_name(status->state),
        (unsigned long)(status->filtered_mv / 1000U),
        (unsigned long)(status->filtered_mv % 1000U),
        (unsigned)status->target_v,
        (unsigned)(status->duty_permille / 10U),
        (unsigned)(status->duty_permille % 10U),
        (unsigned long)status->pwm_frequency_hz,
        rate,
        prv_fault_name(status->fault),
        prv_bsp_fault_name(status->bsp_fault)
    );
}

/**
 * \brief           Print the HV snapshot and the measured ADC rate for this interval
 * \param[in]       elapsed_ms: Time between the monitor's last two updates.
 * \return          Monitor result.
 */
static app_cli_watch_result_t prv_watch_update(uint32_t elapsed_ms) {
    app_hv_status_t status;
    uint32_t samples;
    uint32_t rate_hz;
    char rate[24];

    if (!app_hv_get_status(&status)) {
        return APP_CLI_WATCH_UNAVAILABLE;
    }
    samples = status.samples - last_samples;
    last_samples = status.samples;
    /* Skip an interval that cannot be scaled safely in 32 bits. */
    if (elapsed_ms == 0U || samples > UINT32_MAX / 1000U) {
        prv_print_watch_status(&status, "n/a");
        return APP_CLI_WATCH_PRINTED;
    }
    rate_hz = samples * 1000U / elapsed_ms;
    WSH_SHELL_SNPRINTF(rate, sizeof(rate), "%lu Hz", (unsigned long)rate_hz);
    prv_print_watch_status(&status, rate);
    return APP_CLI_WATCH_PRINTED;
}

static const app_cli_watch_t hv_watch = {
    .name = "HV",
    .update = prv_watch_update,
};

/**
 * \brief           Read an initial HV snapshot before showing status or starting a monitor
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
    app_hv_status_t status;
    app_cli_args_result_t args_result;
    const char* values[OPT_END];

    args_result = app_cli_collect_args(cmd, argc, argv, ctx, values, WSH_SHELL_ARR_LEN(values));
    if (args_result != APP_CLI_ARGS_READY) {
        return args_result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (!app_hv_get_status(&status)) {
        WSH_SHELL_PRINT_ERR("HV unavailable\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    if (values[OPT_WATCH] != NULL) {
        last_samples = status.samples;
        app_cli_watch_start(&hv_watch);
        prv_print_watch_status(&status, "n/a");
    } else {
        prv_print_status(&status);
    }
    return WSH_SHELL_RET_STATE_SUCCESS;
}

/**
 * \brief           Validate requested voltage and frequency before changing HV parameters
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
    app_hv_status_t status;
    app_cli_args_result_t args_result;
    uint32_t voltage_v = 0U;
    uint32_t frequency_hz = 0U;
    const char* values[OPT_END];
    bool has_voltage;
    bool has_frequency;

    args_result = app_cli_collect_args(cmd, argc, argv, ctx, values, WSH_SHELL_ARR_LEN(values));
    if (args_result != APP_CLI_ARGS_READY) {
        return args_result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    has_voltage = values[OPT_VOLTAGE] != NULL;
    has_frequency = values[OPT_FREQUENCY] != NULL;
    if (!has_voltage && !has_frequency) {
        WSH_SHELL_PRINT_WARN("Specify --voltage or --frequency (or both); see hv set --help\n");
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (!app_cli_read_optional_decimal(
            values[OPT_VOLTAGE],
            "--voltage",
            APP_HV_MIN_VOLTAGE_V,
            APP_HV_MAX_VOLTAGE_V,
            &voltage_v
        ) ||
        !app_cli_read_optional_decimal(
            values[OPT_FREQUENCY],
            "--frequency",
            BSP_HV_PWM_MIN_HZ,
            BSP_HV_PWM_MAX_HZ,
            &frequency_hz
        )) {
        return WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    /* Validate all arguments before changing either parameter. */
    if (has_frequency && !app_hv_set_frequency(frequency_hz)) {
        WSH_SHELL_PRINT_ERR("HV unavailable; PWM frequency unchanged\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    if (has_voltage && !app_hv_set_voltage((uint16_t)voltage_v)) {
        WSH_SHELL_PRINT_ERR("HV unavailable; target unchanged\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    if (!app_hv_get_status(&status)) {
        WSH_SHELL_PRINT_ERR("Parameters updated, but HV status unavailable\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    WSH_SHELL_PRINT_INFO(
        "HV parameters: target %u V, PWM %lu Hz\n",
        (unsigned)status.target_v,
        (unsigned long)status.pwm_frequency_hz
    );
    return WSH_SHELL_RET_STATE_SUCCESS;
}

/**
 * \brief           Change the HV enable request after validating command syntax
 * \param[in]       cmd: Command descriptor
 * \param[in]       argc: Argument count
 * \param[in]       argv: Argument vector
 * \param[in]       ctx: Shell context
 * \param[in]       enabled: Requested HV state
 * \return          Shell command result
 */
static WSH_SHELL_RET_STATE_t prv_control_handler(
    const WshShellCmd_t* cmd,
    WshShell_Size_t argc,
    const WshShell_Char_t* argv[],
    void* ctx,
    bool enabled
) {
    app_hv_status_t status;
    app_cli_args_result_t args_result = app_cli_collect_args(cmd, argc, argv, ctx, NULL, 0U);

    if (args_result != APP_CLI_ARGS_READY) {
        return args_result == APP_CLI_ARGS_HELP ? WSH_SHELL_RET_STATE_SUCCESS : WSH_SHELL_RET_STATE_ERR_PARAM;
    }
    if (!app_hv_set_enabled(enabled)) {
        WSH_SHELL_PRINT_ERR("HV unavailable\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    if (enabled) {
        WSH_SHELL_PRINT_INFO("HV enable requested; automatic retry enabled\n");
    } else {
        WSH_SHELL_PRINT_INFO("HV disabled; automatic retry disabled\n");
    }
    if (!app_hv_get_status(&status)) {
        WSH_SHELL_PRINT_ERR("Request accepted, but HV status unavailable\n");
        return WSH_SHELL_RET_STATE_ERROR;
    }
    WSH_SHELL_PRINT_SYS(
        "State: %s | Fault: %s/%s\n",
        prv_state_name(status.state),
        prv_fault_name(status.fault),
        prv_bsp_fault_name(status.bsp_fault)
    );
    return WSH_SHELL_RET_STATE_SUCCESS;
}

/**
 * \brief           Request HV startup from the `on` subcommand
 * \param[in]       cmd: Subcommand descriptor.
 * \param[in]       argc: Argument count.
 * \param[in]       argv: Argument vector.
 * \param[in]       ctx: Shell context.
 * \return          Shell command result.
 */
static WSH_SHELL_RET_STATE_t prv_on_handler(
    const WshShellCmd_t* cmd,
    WshShell_Size_t argc,
    const WshShell_Char_t* argv[],
    void* ctx
) {
    return prv_control_handler(cmd, argc, argv, ctx, true);
}

/**
 * \brief           Disable HV and automatic retry from the `off` subcommand
 * \param[in]       cmd: Subcommand descriptor.
 * \param[in]       argc: Argument count.
 * \param[in]       argv: Argument vector.
 * \param[in]       ctx: Shell context.
 * \return          Shell command result.
 */
static WSH_SHELL_RET_STATE_t prv_off_handler(
    const WshShellCmd_t* cmd,
    WshShell_Size_t argc,
    const WshShell_Char_t* argv[],
    void* ctx
) {
    return prv_control_handler(cmd, argc, argv, ctx, false);
}

static const WshShellCmd_t on_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "on",
    .Descr = "Enable HV with automatic retry",
    .Options = control_opts,
    .OptNum = WSH_SHELL_ARR_LEN(control_opts),
    .Handler = prv_on_handler,
};
static const WshShellCmd_t off_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "off",
    .Descr = "Disable HV and automatic retry",
    .Options = control_opts,
    .OptNum = WSH_SHELL_ARR_LEN(control_opts),
    .Handler = prv_off_handler,
};
static const WshShellCmd_t set_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "set",
    .Descr = "Set HV target and PWM frequency",
    .Options = set_opts,
    .OptNum = WSH_SHELL_ARR_LEN(set_opts),
    .Handler = prv_set_handler,
};
static const WshShellCmd_t* const subcommands[] = {
    &on_cmd,
    &off_cmd,
    &set_cmd,
};

const WshShellCmd_t app_cli_hv_cmd = {
    .Groups = WSH_SHELL_CMD_GROUP_USER,
    .Name = "hv",
    .Descr = "High voltage: status / watch / set / on / off",
    .Options = read_opts,
    .OptNum = WSH_SHELL_ARR_LEN(read_opts),
    .Handler = prv_read_handler,
    .SubCmds = subcommands,
    .SubCmdNum = WSH_SHELL_ARR_LEN(subcommands),
};
